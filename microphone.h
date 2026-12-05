#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>

inline constexpr std::chrono::milliseconds kMinRecordingDuration{1};
inline constexpr std::chrono::milliseconds kMaxRecordingDuration{10000};

// Blocks until a complete 16 kHz mono PCM WAV is published at a new path.
// Returns false with an error message if this call did not publish a recording.
bool recordMicrophoneToWav(const std::filesystem::path& outputPath,
                           std::chrono::milliseconds duration,
                           std::string& error);

enum class RecordingAction { Continue, Save, Discard };
enum class RecordingResult { Saved, SavedAtLimit, Discarded, Failed };

// Polls control on the calling thread after the device starts. The callback must not block.
// Saves on request or at the limit. Discard takes priority. Failed supplies an error message.
RecordingResult recordMicrophoneToWavUntil(const std::filesystem::path& outputPath,
                                          std::chrono::milliseconds maxDuration,
                                          const std::function<RecordingAction()>& control,
                                          std::string& error);
