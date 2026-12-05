#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "model-parameters/model_metadata.h"

inline constexpr std::size_t kAudioLabelCount = EI_CLASSIFIER_LABEL_COUNT;

struct AudioModelInfo {
    std::size_t sampleRate;
    std::size_t sliceSamples;
    std::size_t windowSamples;
    std::size_t slicesPerWindow;
    std::array<const char*, kAudioLabelCount> labels;
};

enum class AudioInferenceStatus { WarmingUp, Prediction, Error };
enum class AudioInferenceError { None, InvalidInput, InvalidSession, SdkFailure, InvalidScores };

struct AudioInferenceResult {
    AudioInferenceStatus status = AudioInferenceStatus::Error;
    AudioInferenceError error = AudioInferenceError::None;
    int sdkError = 0;
    // Scores are in audioModelInfo().labels order and are usable only for Prediction.
    std::array<float, kAudioLabelCount> scores{};
    std::int64_t dspMicros = 0;
    std::int64_t inferenceMicros = 0;
    std::int64_t anomalyMicros = 0;
};

const AudioModelInfo& audioModelInfo();

// The exported SDK shares state. All calls must be serialized by one owner.
// A second begin fails without resetting the active session. End is safe to repeat.
bool beginContinuousSession();
void endContinuousSession();

// Feed consecutive slices from one session. PCM is borrowed for the call.
// Invalid input does not advance warm-up.
// An SDK failure or invalid scores ends the session, which must be begun again.
AudioInferenceResult classifySlice(const std::int16_t* samples, std::size_t count);

// The reference path requires exactly one model window and an idle session.
AudioInferenceResult classifyWindow(const std::int16_t* samples, std::size_t count);
