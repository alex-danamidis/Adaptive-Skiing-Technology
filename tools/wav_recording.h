#pragma once

#include <chrono>
#include <filesystem>
#include <string>

inline constexpr std::chrono::milliseconds kMinRecordingDuration{1};
inline constexpr std::chrono::milliseconds kMaxRecordingDuration{10000};

// Blocks until a complete 16 kHz mono PCM WAV is published at a new path.
// Returns false with an error message if this call did not publish a recording.
bool recordMicrophoneToWav(const std::filesystem::path& outputPath,
                           std::chrono::milliseconds duration,
                           std::string& error);
