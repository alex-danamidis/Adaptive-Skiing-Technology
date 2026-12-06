#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "third_party/doctest/doctest.h"

// Compile the adapter here to test private SDK result handling without a public fault hook.
#include "../host/audio_inference.cpp"

#include <limits>

namespace {
struct EndInference {
    ~EndInference() { endContinuousSession(); }
};
} // namespace

TEST_CASE("Model uses a one-second window and quarter-second slices") {
    const auto& model = audioModelInfo();
    CHECK(model.sampleRate == 16000);
    CHECK(model.sliceSamples == 4000);
    CHECK(model.windowSamples == 16000);
    CHECK(model.slicesPerWindow == 4);
}

TEST_CASE("PCM callback reads offsets and rejects out-of-bounds reads") {
    // Exercise the same callback used by both paths, including nonzero offsets and PCM extremes.
    const std::int16_t pcm[] = {23, std::numeric_limits<std::int16_t>::min(), 0, 32767};
    auto signal = makePcmSignal(pcm, 4);
    float data[3];
    REQUIRE(signal.get_data(1, 3, data) == EIDSP_OK);
    CHECK(data[0] == -32768.0f);
    CHECK(data[1] == 0.0f);
    CHECK(data[2] == 32767.0f);
    CHECK(signal.get_data(3, 2, data) == EIDSP_OUT_OF_BOUNDS);
    CHECK(signal.get_data(std::numeric_limits<std::size_t>::max(), 1, data) == EIDSP_OUT_OF_BOUNDS);
}

TEST_CASE("Full-window inference validates its input and requires an idle session") {
    const auto& model = audioModelInfo();
    std::array<std::int16_t, EI_CLASSIFIER_RAW_SAMPLE_COUNT> quiet{};
    CHECK(classifySlice(quiet.data(), model.sliceSamples).error == AudioInferenceError::InvalidSession);
    CHECK(classifyWindow(nullptr, model.windowSamples).error == AudioInferenceError::InvalidInput);
    CHECK(classifyWindow(quiet.data(), model.windowSamples - 1).error == AudioInferenceError::InvalidInput);
    CHECK(classifyWindow(quiet.data(), model.windowSamples).status == AudioInferenceStatus::Prediction);
}

TEST_CASE("Continuous inference warms up and clears history on restart") {
    const EndInference cleanup;
    const auto& model = audioModelInfo();
    std::array<std::int16_t, EI_CLASSIFIER_RAW_SAMPLE_COUNT> quiet{};
    REQUIRE(beginContinuousSession());
    CHECK(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    CHECK(!beginContinuousSession());
    CHECK(classifyWindow(quiet.data(), model.windowSamples).error == AudioInferenceError::InvalidSession);
    CHECK(classifySlice(nullptr, model.sliceSamples).error == AudioInferenceError::InvalidInput);
    CHECK(classifySlice(quiet.data(), 0).error == AudioInferenceError::InvalidInput);
    CHECK(classifySlice(quiet.data(), model.sliceSamples + 1).error == AudioInferenceError::InvalidInput);
    for (std::size_t i = 1; i < model.slicesPerWindow - 1; ++i) {
        CHECK(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    }
    const auto first = classifySlice(quiet.data(), model.sliceSamples);
    REQUIRE(first.status == AudioInferenceStatus::Prediction);
    CHECK(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::Prediction);

    // Leave nonzero audio history behind before starting another session on silence.
    std::array<std::int16_t, EI_CLASSIFIER_SLICE_SIZE> biased;
    biased.fill(10000);
    CHECK(classifySlice(biased.data(), biased.size()).status == AudioInferenceStatus::Prediction);
    endContinuousSession();
    endContinuousSession();
    REQUIRE(beginContinuousSession());
    for (std::size_t i = 0; i < model.slicesPerWindow - 1; ++i) {
        CHECK(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    }
    const auto restarted = classifySlice(quiet.data(), model.sliceSamples);
    REQUIRE(restarted.status == AudioInferenceStatus::Prediction);
    CHECK(restarted.scores == first.scores);
}

TEST_CASE("An SDK failure ends the session and allows a fresh start") {
    const EndInference cleanup;
    const auto& model = audioModelInfo();
    std::array<std::int16_t, EI_CLASSIFIER_RAW_SAMPLE_COUNT> quiet{};
    REQUIRE(beginContinuousSession());
    for (std::size_t i = 1; i < model.slicesPerWindow; ++i) {
        REQUIRE(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    }
    REQUIRE(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::Prediction);
    const auto sdkFailure = completeSlice(EI_IMPULSE_DSP_ERROR, {});
    CHECK(sdkFailure.status == AudioInferenceStatus::Error);
    CHECK(sdkFailure.error == AudioInferenceError::SdkFailure);
    CHECK(sdkFailure.sdkError == EI_IMPULSE_DSP_ERROR);
    CHECK(classifySlice(quiet.data(), model.sliceSamples).error == AudioInferenceError::InvalidSession);
    REQUIRE(beginContinuousSession());
    CHECK(classifySlice(quiet.data(), model.sliceSamples).status == AudioInferenceStatus::WarmingUp);
    endContinuousSession();
}

TEST_CASE("Unexpected scores during and after warm-up end the session") {
    const EndInference cleanup;
    const auto& model = audioModelInfo();
    std::array<std::int16_t, EI_CLASSIFIER_RAW_SAMPLE_COUNT> quiet{};
    ei_impulse_result_t unexpected{};
    for (std::size_t i = 0; i < model.labels.size(); ++i) {
        unexpected.classification[i].label = model.labels[i];
    }
    unexpected.classification[0].value = 1.0f;
    REQUIRE(beginContinuousSession());
    CHECK(completeSlice(EI_IMPULSE_OK, unexpected).error == AudioInferenceError::InvalidScores);
    CHECK(classifySlice(quiet.data(), model.sliceSamples).error == AudioInferenceError::InvalidSession);
    unexpected.classification[0].value = 0.0f;
    REQUIRE(beginContinuousSession());
    for (std::size_t i = 1; i < model.slicesPerWindow; ++i) {
        CHECK(completeSlice(EI_IMPULSE_OK, unexpected).status == AudioInferenceStatus::WarmingUp);
    }
    CHECK(completeSlice(EI_IMPULSE_OK, unexpected).error == AudioInferenceError::InvalidScores);
    CHECK(classifySlice(quiet.data(), model.sliceSamples).error == AudioInferenceError::InvalidSession);
}
