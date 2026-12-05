#include "wav_recording.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr auto kMinSpaceQuietPeriod = 600ms;

enum class Key { None, Space, Quit, Error };

// Only the calling thread restores the terminal and shuts down capture.
std::atomic<bool> interrupted{false};
static_assert(decltype(interrupted)::is_always_lock_free);

#ifdef _WIN32
BOOL WINAPI handleInterrupt(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) {
        return FALSE;
    }
    interrupted.store(true, std::memory_order_relaxed);
    return TRUE;
}
#else
void handleInterrupt(int) {
    interrupted.store(true, std::memory_order_relaxed);
}
#endif

class Keyboard {
public:
    bool open();
    ~Keyboard();
    Key read(bool allowSpace = true);
    Key discardQueuedSpace();

private:
    Clock::time_point acceptSpaceAfter_{};
#ifdef _WIN32
    HANDLE console_ = INVALID_HANDLE_VALUE;
    bool handlerInstalled_ = false;
    std::chrono::milliseconds spaceQuietPeriod_{1125};
#else
    enum class Escape { None, Prefix, Sequence };

    termios original_{};
    bool terminalChanged_ = false;
    struct sigaction previousInterrupt_{};
    struct sigaction previousTerminate_{};
    bool interruptInstalled_ = false;
    bool terminateInstalled_ = false;
    Clock::time_point escapeDeadline_{};
    Escape escape_ = Escape::None;
#endif
};

#ifdef _WIN32
bool Keyboard::open() {
    console_ = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    if (!GetConsoleMode(console_, &mode)) {
        return false;
    }
    // Allow for the first repeat delay, which is longer than the interval between repeats.
    int repeatDelay;
    if (SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &repeatDelay, 0) &&
        repeatDelay >= 0 && repeatDelay <= 3) {
        spaceQuietPeriod_ = std::max(kMinSpaceQuietPeriod, (repeatDelay + 1) * 250ms + 125ms);
    }
    handlerInstalled_ = SetConsoleCtrlHandler(handleInterrupt, TRUE);
    return handlerInstalled_;
}

Keyboard::~Keyboard() {
    if (handlerInstalled_) {
        SetConsoleCtrlHandler(handleInterrupt, FALSE);
    }
}

Key Keyboard::read(bool allowSpace) {
    if (interrupted.load(std::memory_order_relaxed)) {
        return Key::Quit;
    }
    DWORD queued;
    if (!GetNumberOfConsoleInputEvents(console_, &queued)) {
        return Key::Error;
    }

    Key key = Key::None;
    while (queued != 0) {
        INPUT_RECORD events[32];
        DWORD count;
        if (!ReadConsoleInputW(console_, events, std::min<DWORD>(queued, 32), &count) || count == 0) {
            return Key::Error;
        }
        queued -= count;
        for (DWORD i = 0; i < count; ++i) {
            if (events[i].EventType != KEY_EVENT) {
                continue;
            }
            const auto& event = events[i].Event.KeyEvent;
            const auto character = event.uChar.UnicodeChar;
            if (event.bKeyDown && (character == L'q' || character == L'Q')) {
                return Key::Quit;
            }
            if (event.bKeyDown && event.wVirtualKeyCode == VK_SPACE && character == L' ') {
                // Some terminals synthesize releases. Rearm only after Space events go quiet.
                const auto now = Clock::now();
                if (allowSpace && now >= acceptSpaceAfter_) {
                    key = Key::Space;
                }
                acceptSpaceAfter_ = now + spaceQuietPeriod_;
            }
        }
    }
    return interrupted.load(std::memory_order_relaxed) ? Key::Quit : key;
}
#else
bool Keyboard::open() {
    if (tcgetattr(STDIN_FILENO, &original_) != 0) {
        return false;
    }
    struct sigaction action{};
    action.sa_handler = handleInterrupt;
    sigemptyset(&action.sa_mask);
    interruptInstalled_ = sigaction(SIGINT, &action, &previousInterrupt_) == 0;
    terminateInstalled_ = sigaction(SIGTERM, &action, &previousTerminate_) == 0;
    if (!interruptInstalled_ || !terminateInstalled_) {
        return false;
    }

    auto mode = original_;
    mode.c_lflag &= ~(ICANON | ECHO);
    mode.c_cc[VMIN] = 0;
    mode.c_cc[VTIME] = 0;
    terminalChanged_ = tcsetattr(STDIN_FILENO, TCSANOW, &mode) == 0;
    return terminalChanged_;
}

Keyboard::~Keyboard() {
    if (terminalChanged_) {
        while (tcsetattr(STDIN_FILENO, TCSANOW, &original_) == -1 && errno == EINTR) {
        }
    }
    if (interruptInstalled_) {
        sigaction(SIGINT, &previousInterrupt_, nullptr);
    }
    if (terminateInstalled_) {
        sigaction(SIGTERM, &previousTerminate_, nullptr);
    }
}

Key Keyboard::read(bool allowSpace) {
    Key key = Key::None;
    // Bound each poll so a stream of pasted input cannot starve the capture deadline.
    for (int batch = 0; batch < 4; ++batch) {
        if (interrupted.load(std::memory_order_relaxed)) {
            return Key::Quit;
        }
        pollfd input{STDIN_FILENO, POLLIN, 0};
        const int ready = ::poll(&input, 1, 0);
        if (ready < 0 && errno == EINTR) {
            continue;
        }
        if (ready < 0 || (input.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            return Key::Error;
        }
        if (ready == 0) {
            return key;
        }

        char bytes[64];
        const auto count = ::read(STDIN_FILENO, bytes, sizeof(bytes));
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            return Key::Error;
        }
        if (count <= 0) {
            return key;
        }
        const auto now = Clock::now();
        if (now >= escapeDeadline_) {
            escape_ = Escape::None;
        }
        for (int i = 0; i < count; ++i) {
            const auto byte = static_cast<unsigned char>(bytes[i]);
            // Ignore terminal key sequences, including F2 on terminals that send ESC O Q.
            if (escape_ == Escape::Prefix) {
                escape_ = byte == '[' || byte == 'O' ? Escape::Sequence : Escape::None;
            } else if (escape_ == Escape::Sequence) {
                if (byte >= 0x40 && byte <= 0x7e) {
                    escape_ = Escape::None;
                }
            } else if (byte == 0x1b) {
                escape_ = Escape::Prefix;
                escapeDeadline_ = now + 50ms;
            } else if (byte == 'q' || byte == 'Q') {
                return Key::Quit;
            } else if (byte == ' ') {
                // A TTY reports bytes without key-up events. Every repeat extends the quiet period.
                if (allowSpace && now >= acceptSpaceAfter_) {
                    key = Key::Space;
                }
                acceptSpaceAfter_ = now + kMinSpaceQuietPeriod;
            }
        }
    }
    return key;
}
#endif

Key Keyboard::discardQueuedSpace() {
#ifndef _WIN32
    // Repeats can arrive after the buffered bytes have been consumed.
    acceptSpaceAfter_ = Clock::now() + kMinSpaceQuietPeriod;
#endif
    return read(false);
}

fs::path nextOutputPath(const fs::path& directory, unsigned& nextNumber, std::error_code& ec) {
    for (;;) {
        std::ostringstream filename;
        filename << "recording-" << std::setfill('0') << std::setw(3) << nextNumber++ << ".wav";
        auto path = directory / filename.str();
        const auto status = fs::symlink_status(path, ec);
        if (status.type() == fs::file_type::not_found) {
            ec.clear();
            return path;
        }
        if (ec) {
            return {};
        }
    }
}

int runInteractive(const fs::path& directory, std::chrono::milliseconds maxDuration) {
    std::error_code ec;
    if (!fs::is_directory(directory, ec)) {
        std::cerr << "The output directory must exist.\n";
        return 1;
    }
    Keyboard keyboard;
    if (!keyboard.open()) {
        std::cerr << "Interactive recording requires a usable console or terminal.\n";
        return 1;
    }

    unsigned nextNumber = 1;
    Key key = keyboard.read(false);
    while (key != Key::Quit && key != Key::Error) {
        std::cout << "Ready. Space starts recording. Q exits.\n" << std::flush;
        while ((key = keyboard.read()) == Key::None) {
            std::this_thread::sleep_for(5ms);
        }
        if (key != Key::Space) {
            break;
        }

        const auto outputPath = nextOutputPath(directory, nextNumber, ec);
        if (ec) {
            std::cerr << "Could not choose an output filename: " << ec.message() << '\n';
            return 1;
        }
        // Space events queued during device initialization cannot stop the new recording.
        bool announced = false;
        std::string error;
        const auto result = recordMicrophoneToWavUntil(outputPath, maxDuration, [&] {
            if (!announced) {
                key = keyboard.read(false);
                if (key != Key::Quit && key != Key::Error) {
                    std::cout << "Recording (limit " << maxDuration.count()
                              << " ms). Space stops. Q cancels and exits.\n" << std::flush;
                }
                announced = true;
            } else {
                key = keyboard.read();
            }
            if (key == Key::Quit || key == Key::Error) {
                return RecordingAction::Discard;
            }
            return key == Key::Space ? RecordingAction::Save : RecordingAction::Continue;
        }, error);

        switch (result) {
            case RecordingResult::Saved:
                std::cout << "Saved " << outputPath << '\n';
                break;
            case RecordingResult::SavedAtLimit:
                std::cout << "Recording limit reached. Saved " << outputPath << '\n';
                break;
            case RecordingResult::Discarded:
                std::cout << "Recording cancelled.\n";
                break;
            case RecordingResult::Failed:
                std::cerr << "Recording failed. " << error << '\n';
                break;
        }
        if (key != Key::Quit && key != Key::Error) {
            key = keyboard.discardQueuedSpace();
        }
    }
    if (key == Key::Error) {
        std::cerr << "Could not read keyboard input.\n";
        return 1;
    }
    std::cout << "Exiting recorder.\n";
    return 0;
}
} // namespace

int main(int argc, char** argv) {
    const auto printUsage = [&](std::ostream& out) {
        out << "Usage: " << argv[0] << " <output.wav> [--duration-ms <1-10000>]\n";
        out << "       " << argv[0] << " --interactive <output-directory> [--max-duration-ms <1-10000>]\n";
    };
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        printUsage(std::cout);
        return 0;
    }
    const bool interactive = argc >= 2 && std::string_view(argv[1]) == "--interactive";
    const int pathIndex = interactive ? 2 : 1;
    const int optionIndex = pathIndex + 1;
    const std::string_view option = interactive ? "--max-duration-ms" : "--duration-ms";
    if (argc != optionIndex && (argc != optionIndex + 2 || argv[optionIndex] != option)) {
        printUsage(std::cerr);
        return 2;
    }

    auto duration = interactive ? 3000ms : 1000ms;
    if (argc == optionIndex + 2) {
        const std::string_view argument = argv[optionIndex + 1];
        const auto end = argument.data() + argument.size();
        std::chrono::milliseconds::rep milliseconds = 0;
        const auto parsed = std::from_chars(argument.data(), end, milliseconds);
        duration = std::chrono::milliseconds{milliseconds};
        if (parsed.ec != std::errc{} || parsed.ptr != end ||
            duration < kMinRecordingDuration || duration > kMaxRecordingDuration) {
            std::cerr << "Recording duration must be an integer between 1 and 10000 milliseconds.\n";
            return 2;
        }
    }

    const fs::path outputPath = argv[pathIndex];
    if (interactive) {
        return runInteractive(outputPath, duration);
    }
    std::cout << "Requesting " << duration.count() << " ms from the default microphone.\n" << std::flush;
    std::string error;
    if (!recordMicrophoneToWav(outputPath, duration, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::cout << "Saved " << outputPath << '\n';
    return 0;
}
