#include "wav_recording.h"

#include <charconv>
#include <iostream>
#include <string_view>

int main(int argc, char** argv) {
    const auto printUsage = [&](std::ostream& out) {
        out << "Usage: " << argv[0] << " <output.wav> [--duration-ms <1-10000>]\n";
    };
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        printUsage(std::cout);
        return 0;
    }
    if ((argc != 2 && argc != 4) || std::string_view(argv[1]) == "--interactive" ||
        (argc == 4 && std::string_view(argv[2]) != "--duration-ms")) {
        printUsage(std::cerr);
        return 2;
    }

    auto duration = std::chrono::milliseconds{1000};
    if (argc == 4) {
        const std::string_view argument = argv[3];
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

    const std::filesystem::path outputPath = argv[1];
    std::cout << "Requesting " << duration.count() << " ms from the default microphone.\n" << std::flush;
    std::string error;
    if (!recordMicrophoneToWav(outputPath, duration, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::cout << "Saved " << outputPath << '\n';
    return 0;
}
