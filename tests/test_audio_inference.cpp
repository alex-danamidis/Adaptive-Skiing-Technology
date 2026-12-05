// Compile the adapter here to test private SDK result handling without a public fault hook.
#include "../host/audio_inference.cpp"

#include <cassert>
#include <iostream>
#include <limits>

int main() {
    const auto& model = audioModelInfo();
    assert(model.sampleRate == 16000);
    assert(model.sliceSamples == 4000 && model.windowSamples == 16000 && model.slicesPerWindow == 4);

    // Exercise the same callback used by both paths, including nonzero offsets and PCM extremes.
    const std::int16_t pcm[] = {23, std::numeric_limits<std::int16_t>::min(), 0, 32767};
    auto signal = makePcmSignal(pcm, 4);
    float data[3];
    assert(signal.get_data(1, 3, data) == EIDSP_OK);
    assert(data[0] == -32768.0f && data[1] == 0.0f && data[2] == 32767.0f);
    assert(signal.get_data(3, 2, data) == EIDSP_OUT_OF_BOUNDS);
    assert(signal.get_data(std::numeric_limits<std::size_t>::max(), 1, data) == EIDSP_OUT_OF_BOUNDS);

    std::array<std::int16_t, EI_CLASSIFIER_RAW_SAMPLE_COUNT> quiet{};
    assert(classifySlice(quiet.data(), model.sliceSamples).error == AudioInferenceError::InvalidSession);
    assert(classifyWindow(nullptr, model.windowSamples).error == AudioInferenceError::InvalidInput);
    assert(classifyWindow(quiet.data(), model.windowSamples - 1).error == AudioInferenceError::InvalidInput);
    assert(classifyWindow(quiet.data(), model.windowSamples).status == AudioInferenceStatus::Prediction);

    assert(beginContinuousSession());
    assert(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    assert(!beginContinuousSession());
    assert(classifyWindow(quiet.data(), model.windowSamples).error == AudioInferenceError::InvalidSession);
    assert(classifySlice(nullptr, model.sliceSamples).error == AudioInferenceError::InvalidInput);
    assert(classifySlice(quiet.data(), 0).error == AudioInferenceError::InvalidInput);
    assert(classifySlice(quiet.data(), model.sliceSamples + 1).error == AudioInferenceError::InvalidInput);
    for (std::size_t i = 1; i < model.slicesPerWindow - 1; ++i) {
        assert(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    }
    const auto first = classifySlice(quiet.data(), model.sliceSamples);
    assert(first.status == AudioInferenceStatus::Prediction);
    assert(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::Prediction);

    // Leave nonzero audio history behind before starting another session on silence.
    std::array<std::int16_t, EI_CLASSIFIER_SLICE_SIZE> biased;
    biased.fill(10000);
    assert(classifySlice(biased.data(), biased.size()).status == AudioInferenceStatus::Prediction);
    endContinuousSession();
    endContinuousSession();
    assert(beginContinuousSession());
    for (std::size_t i = 0; i < model.slicesPerWindow - 1; ++i) {
        assert(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    }
    const auto restarted = classifySlice(quiet.data(), model.sliceSamples);
    assert(restarted.status == AudioInferenceStatus::Prediction && restarted.scores == first.scores);

    // Inject only the SDK status passed to the same handler used by classifySlice.
    const auto sdkFailure = completeSlice(EI_IMPULSE_DSP_ERROR, {});
    assert(sdkFailure.status == AudioInferenceStatus::Error);
    assert(sdkFailure.error == AudioInferenceError::SdkFailure && sdkFailure.sdkError == EI_IMPULSE_DSP_ERROR);
    assert(classifySlice(quiet.data(), model.sliceSamples).error == AudioInferenceError::InvalidSession);
    assert(beginContinuousSession());
    assert(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    endContinuousSession();

    // Reject scores before the first full window and all-zero scores once it is due.
    ei_impulse_result_t unexpected{};
    for (std::size_t i = 0; i < model.labels.size(); ++i) {
        unexpected.classification[i].label = model.labels[i];
    }
    unexpected.classification[0].value = 1.0f;
    assert(beginContinuousSession());
    assert(completeSlice(EI_IMPULSE_OK, unexpected).error == AudioInferenceError::InvalidScores);
    assert(classifySlice(quiet.data(), model.sliceSamples).error == AudioInferenceError::InvalidSession);
    unexpected.classification[0].value = 0.0f;
    assert(beginContinuousSession());
    for (std::size_t i = 1; i < model.slicesPerWindow; ++i) {
        assert(completeSlice(EI_IMPULSE_OK, unexpected).status == AudioInferenceStatus::WarmingUp);
    }
    assert(completeSlice(EI_IMPULSE_OK, unexpected).error == AudioInferenceError::InvalidScores);
    assert(classifySlice(quiet.data(), model.sliceSamples).error == AudioInferenceError::InvalidSession);

    std::cout << "Audio inference tests passed. Native predictions start on slice "
              << model.slicesPerWindow << ".\n";
}
