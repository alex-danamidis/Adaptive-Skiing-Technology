#include "keyboard_input.h"

#include <atomic>
#include <chrono>

#ifdef _WIN32
#include <algorithm>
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
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr auto kMinSpaceQuietPeriod = 600ms;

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

} // namespace

struct Keyboard::Impl {
    bool open();
    ~Impl();
    Key read(bool allowSpace);
    Key discardQueuedSpace();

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
bool Keyboard::Impl::open() {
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

Keyboard::Impl::~Impl() {
    if (handlerInstalled_) {
        SetConsoleCtrlHandler(handleInterrupt, FALSE);
    }
}

Key Keyboard::Impl::read(bool allowSpace) {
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
bool Keyboard::Impl::open() {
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

Keyboard::Impl::~Impl() {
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

Key Keyboard::Impl::read(bool allowSpace) {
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

Key Keyboard::Impl::discardQueuedSpace() {
#ifndef _WIN32
    // Wait for quiet because more repeats can arrive after the current buffer is drained.
    acceptSpaceAfter_ = Clock::now() + kMinSpaceQuietPeriod;
#endif
    return read(false);
}

Keyboard::Keyboard() : impl_(std::make_unique<Impl>()) {}

Keyboard::~Keyboard() = default;

bool Keyboard::open() {
    return impl_->open();
}

Key Keyboard::read(bool allowSpace) {
    return impl_->read(allowSpace);
}

Key Keyboard::discardQueuedSpace() {
    return impl_->discardQueuedSpace();
}
