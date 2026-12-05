#include "audio_inference.h"

#include "edge-impulse-sdk/classifier/ei_run_classifier.h"

#include <algorithm>
#include <cmath>

namespace {
static_assert(EI_CLASSIFIER_LABEL_COUNT == kAudioLabelCount);
static_assert(EI_CLASSIFIER_RAW_SAMPLES_PER_FRAME == 1);
static_assert(EI_CLASSIFIER_RAW_SAMPLE_COUNT ==
              EI_CLASSIFIER_SLICE_SIZE * EI_CLASSIFIER_SLICES_PER_MODEL_WINDOW);

bool continuousActive = false;
std::size_t warmupSlices = 0;

signal_t makePcmSignal(const std::int16_t* samples, std::size_t count) {
    signal_t signal{};
    signal.total_length = count;
    signal.get_data = [samples, count](std::size_t offset, std::size_t length, float* output) {
        if (offset > count || length > count - offset || (length != 0 && output == nullptr)) {
            return EIDSP_OUT_OF_BOUNDS;
        }
        for (std::size_t i = 0; i < length; ++i) {
            // Match the WAV classifier's signed PCM amplitude scale.
            output[i] = static_cast<float>(samples[offset + i]);
        }
        return EIDSP_OK;
    };
    return signal;
}

AudioInferenceResult failure(AudioInferenceError error, int sdkError = 0) {
    AudioInferenceResult result;
    result.error = error;
    result.sdkError = sdkError;
    return result;
}

AudioInferenceResult collectScores(const ei_impulse_result_t& sdk, bool allowWarmup) {
    AudioInferenceResult result;
    result.dspMicros = sdk.timing.dsp_us;
    result.inferenceMicros = sdk.timing.classification_us;
    result.anomalyMicros = sdk.timing.anomaly_us;
    bool hasScores = false;
    for (std::size_t i = 0; i < result.scores.size(); ++i) {
        const auto& classification = sdk.classification[i];
        if (classification.label == nullptr || !std::isfinite(classification.value) ||
            classification.value < 0.0f || classification.value > 1.0f) {
            return failure(AudioInferenceError::InvalidScores);
        }
        result.scores[i] = classification.value;
        hasScores |= classification.value > 0.0f;
    }
    // During warm-up the SDK leaves scores at zero. This export's softmax cannot emit six zeros.
    if (!hasScores && !allowWarmup) {
        return failure(AudioInferenceError::InvalidScores);
    }
    result.status = hasScores ? AudioInferenceStatus::Prediction : AudioInferenceStatus::WarmingUp;
    return result;
}

AudioInferenceResult completeSlice(EI_IMPULSE_ERROR status, const ei_impulse_result_t& sdk) {
    if (status != EI_IMPULSE_OK) {
        endContinuousSession();
        return failure(AudioInferenceError::SdkFailure, status);
    }
    if (warmupSlices < EI_CLASSIFIER_SLICES_PER_MODEL_WINDOW) {
        ++warmupSlices;
    }
    auto result = collectScores(sdk, warmupSlices < EI_CLASSIFIER_SLICES_PER_MODEL_WINDOW);
    if (result.status == AudioInferenceStatus::Error) {
        endContinuousSession();
    }
    return result;
}
} // namespace

const AudioModelInfo& audioModelInfo() {
    static const AudioModelInfo info = [] {
        AudioModelInfo model{EI_CLASSIFIER_FREQUENCY, EI_CLASSIFIER_SLICE_SIZE,
                             EI_CLASSIFIER_RAW_SAMPLE_COUNT, EI_CLASSIFIER_SLICES_PER_MODEL_WINDOW, {}};
        std::copy_n(ei_classifier_inferencing_categories, kAudioLabelCount, model.labels.begin());
        return model;
    }();
    return info;
}

bool beginContinuousSession() {
    if (continuousActive) {
        return false;
    }
    run_classifier_init();
    warmupSlices = 0;
    continuousActive = true;
    return true;
}

void endContinuousSession() {
    if (continuousActive) {
        run_classifier_deinit();
        continuousActive = false;
    }
}

AudioInferenceResult classifySlice(const std::int16_t* samples, std::size_t count) {
    if (!continuousActive) {
        return failure(AudioInferenceError::InvalidSession);
    }
    if (samples == nullptr || count != EI_CLASSIFIER_SLICE_SIZE) {
        return failure(AudioInferenceError::InvalidInput);
    }

    auto signal = makePcmSignal(samples, count);
    ei_impulse_result_t result{};
    const auto status = run_classifier_continuous(&signal, &result);
    return completeSlice(status, result);
}

AudioInferenceResult classifyWindow(const std::int16_t* samples, std::size_t count) {
    if (continuousActive) {
        return failure(AudioInferenceError::InvalidSession);
    }
    if (samples == nullptr || count != EI_CLASSIFIER_RAW_SAMPLE_COUNT) {
        return failure(AudioInferenceError::InvalidInput);
    }

    auto signal = makePcmSignal(samples, count);
    ei_impulse_result_t result{};
    const auto status = run_classifier(&signal, &result);
    if (status != EI_IMPULSE_OK) {
        return failure(AudioInferenceError::SdkFailure, status);
    }
    return collectScores(result, false);
}
