#define DOCTEST_CONFIG_IMPLEMENT
#include "third_party/doctest/doctest.h"

#include "audio_filter.h"
#include "audio_inference.h"
#include "speaker_feedback.h"
#include "wav_recording.h"

#define MA_NO_NULL
#define MINIAUDIO_IMPLEMENTATION
#include "third_party/miniaudio/miniaudio.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
struct DeviceStub {
    ma_device* device = nullptr;
    ma_device_data_proc callback = nullptr;
    ma_device_notification_proc notify = nullptr;
    bool started = false;
    bool failStart = false;
    bool failStop = false;
    std::vector<std::int16_t> firstBatch;
    std::vector<std::int16_t> finalBatch;
    std::vector<std::int16_t> scheduledSlice;
    unsigned slicesToDeliver = 0;
    bool deliverOnNextCheck = true;

    void feed(const std::int16_t* data, ma_uint32 frames) const {
        const bool ready = started && device != nullptr && callback != nullptr;
        CHECK(ready);
        if (!ready) return;
        callback(device, nullptr, data, frames);
    }

    void feed(const std::vector<std::int16_t>& data) const {
        feed(data.data(), static_cast<ma_uint32>(data.size()));
    }

    void sendNotification(ma_device_notification_type type) const {
        ma_device_notification notification{};
        notification.pDevice = device;
        notification.type = type;
        CHECK(notify != nullptr);
        if (notify) notify(&notification);
    }
};

DeviceStub simulatedDevice;
DeviceStub* stub = &simulatedDevice;
float sessionPredictionConfidence = 1.0f;
std::vector<Command> spokenCommands;

ma_result testDeviceInit(ma_context* context, const ma_device_config* config, ma_device* device) {
    if (stub == nullptr) {
        return ma_device_init(context, config, device);
    }
    const bool valid = stub->device == nullptr && config->capture.format == ma_format_s16 &&
                       config->capture.channels == 1 && config->sampleRate == 16000;
    CHECK(valid);
    if (!valid) return MA_ERROR;
    stub->device = device;
    stub->callback = config->dataCallback;
    stub->notify = config->notificationCallback;
    device->pUserData = config->pUserData;
    return MA_SUCCESS;
}

ma_result testDeviceStart(ma_device* device) {
    if (stub == nullptr) {
        return ma_device_start(device);
    }
    if (stub->failStart) {
        return MA_ERROR;
    }
    stub->started = true;
    stub->feed(stub->firstBatch);
    return MA_SUCCESS;
}

ma_bool32 testDeviceIsStarted(const ma_device* device) {
    if (stub == nullptr) {
        return ma_device_is_started(device);
    }
    if (stub->started && stub->slicesToDeliver != 0) {
        // Active reads check device health before and after copying. Deliver once per read.
        if (stub->deliverOnNextCheck) {
            --stub->slicesToDeliver;
            stub->feed(stub->scheduledSlice);
        }
        stub->deliverOnNextCheck = !stub->deliverOnNextCheck;
    }
    return stub->started;
}

ma_result testDeviceStop(ma_device* device) {
    if (stub == nullptr) {
        return ma_device_stop(device);
    }
    if (stub->failStop) {
        return MA_ERROR;
    }
    if (stub->started) {
        stub->feed(stub->finalBatch);
    }
    stub->started = false;
    stub->sendNotification(ma_device_notification_type_stopped);
    return MA_SUCCESS;
}

void testDeviceUninit(ma_device* device) {
    if (stub == nullptr) {
        ma_device_uninit(device);
    } else {
        CHECK(stub->device == device);
        stub->device = nullptr;
        stub->started = false;
    }
}

AudioInferenceResult classifySessionTestSlice(const std::int16_t* samples, std::size_t count) {
    auto result = classifySlice(samples, count);
    // Keep real warm-up and errors while making dispatch independent of model accuracy.
    if (result.status == AudioInferenceStatus::Prediction) {
        const auto& labels = audioModelInfo().labels;
        const auto go = std::find(labels.begin(), labels.end(), std::string_view("go"));
        REQUIRE(go != labels.end());
        result.scores.fill(0.0f);
        result.scores[go - labels.begin()] = sessionPredictionConfidence;
    }
    return result;
}
} // namespace

void SpeakerFeedback::speakCommand(Command command) const {
    spokenCommands.push_back(command);
}

// Exercise the production capture logic and Miniaudio ring, replacing only the device calls.
#define ma_device_init testDeviceInit
#define ma_device_start testDeviceStart
#define ma_device_is_started testDeviceIsStarted
#define ma_device_stop testDeviceStop
#define ma_device_uninit testDeviceUninit
#include "../host/microphone.cpp"
#undef ma_device_init
#undef ma_device_start
#undef ma_device_is_started
#undef ma_device_stop
#undef ma_device_uninit

// Exercise the app's session loop with scripted input while keeping the test's own entry point.
#define main astApplicationMain
#define classifySlice classifySessionTestSlice
#include "../host/main.cpp"
#undef classifySlice
#undef main

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

struct SimulatedCapture {
    ~SimulatedCapture() {
        endContinuousSession();
        simulatedDevice = {};
        sessionPredictionConfidence = 1.0f;
        spokenCommands.clear();
    }
};

struct RedirectStream {
    std::ostream& stream;
    std::ios::fmtflags flags = stream.flags();
    std::streamsize precision = stream.precision();
    std::streambuf* original;

    RedirectStream(std::ostream& output, std::ostringstream& log)
        : stream(output), original(output.rdbuf(log.rdbuf())) {}

    ~RedirectStream() {
        stream.rdbuf(original);
        stream.flags(flags);
        stream.precision(precision);
    }
};

struct TemporaryDirectory {
    fs::path path;
    bool created = fs::create_directory(path);

    ~TemporaryDirectory() {
        if (!created) return;
        std::error_code error;
        fs::remove_all(path, error);
        CHECK_FALSE(error);
    }
};

TEST_CASE_FIXTURE(SimulatedCapture, "Capture queue handles boundaries, restart, and device faults") {
    std::string error;
    MicrophoneCapture invalid(0);
    CHECK(!invalid.start(error));

    MicrophoneCapture capture(4);
    std::array<std::int16_t, 4> first{}, next{};
    CHECK(capture.capacitySamples() == 8);
    CHECK(capture.tryReadSlice(first.data(), first.size()) == CaptureReadStatus::Inactive);
    REQUIRE(capture.start(error));
    CHECK(!capture.start(error));

    stub->feed({1, 2});
    CHECK(capture.queuedSamples() == 2);
    CHECK(capture.tryReadSlice(first.data(), first.size()) == CaptureReadStatus::Pending);
    CHECK((capture.queuedSamples() == 2 && first[0] == 0));
    stub->feed({3, 4, 5, 6, 7});
    CHECK(capture.tryReadSlice(first.data(), 3) == CaptureReadStatus::InvalidArgument);
    CHECK(capture.tryReadSlice(first.data(), first.size()) == CaptureReadStatus::Ready);
    CHECK((first == std::array<std::int16_t, 4>{1, 2, 3, 4}));

    stub->feed({8, 9, 10, 11, 12}); // The write and the next read cross the ring boundary.
    CHECK(capture.queuedSamples() == capture.capacitySamples());
    CHECK(capture.tryReadSlice(next.data(), next.size()) == CaptureReadStatus::Ready);
    CHECK((next == std::array<std::int16_t, 4>{5, 6, 7, 8}));
    CHECK(capture.tryReadSlice(next.data(), next.size()) == CaptureReadStatus::Ready);
    CHECK((next == std::array<std::int16_t, 4>{9, 10, 11, 12}));
    CHECK((first == std::array<std::int16_t, 4>{1, 2, 3, 4}));

    stub->feed({13, 14, 15});
    CHECK((capture.stop(error) && capture.queuedSamples() == 0 && stub->device == nullptr));
    REQUIRE(capture.start(error));
    CHECK(capture.tryReadSlice(next.data(), next.size()) == CaptureReadStatus::Pending);
    stub->feed({21, 22, 23, 24, 25, 26, 27});
    stub->feed({28, 29});
    CHECK(capture.queuedSamples() == 7);
    CHECK(capture.tryReadSlice(next.data(), next.size()) == CaptureReadStatus::Overrun);
    stub->feed({30});
    CHECK(capture.queuedSamples() == 7);
    CHECK((next == std::array<std::int16_t, 4>{9, 10, 11, 12}));
    CHECK((!capture.stop(error) && error == captureReadError(CaptureReadStatus::Overrun)));
    CHECK((stub->device == nullptr && capture.queuedSamples() == 0));
    CHECK((capture.stop(error) && error.empty()));

    REQUIRE(capture.start(error));
    stub->feed(nullptr, 1);
    CHECK(capture.tryReadSlice(next.data(), next.size()) == CaptureReadStatus::DeviceError);
    CHECK((!capture.stop(error) && error == captureReadError(CaptureReadStatus::DeviceError)));
    REQUIRE(capture.start(error));
    stub->sendNotification(ma_device_notification_type_rerouted);
    CHECK(capture.tryReadSlice(next.data(), next.size()) == CaptureReadStatus::DeviceError);
    CHECK((!capture.stop(error) && error == captureReadError(CaptureReadStatus::DeviceError)));
    REQUIRE(capture.start(error));
    stub->started = false;
    CHECK(capture.readAvailable(next.data(), next.size()).status == CaptureReadStatus::DeviceError);
    CHECK((!capture.stop(error) && stub->device == nullptr));

    stub->failStart = true;
    CHECK((!capture.start(error) && stub->device == nullptr));
    stub->failStart = false;
    REQUIRE(capture.start(error));
    stub->feed({91, 92});
    stub->finalBatch = {93};
    CHECK(capture.stop(error));
    stub->finalBatch.clear();
    CHECK(capture.queuedSamples() == 0);

    REQUIRE(capture.start(error));
    stub->failStop = true;
    CHECK((!capture.stop(error) && stub->device == nullptr && capture.queuedSamples() == 0));
    stub->failStop = false;
    CHECK((capture.start(error) && capture.stop(error)));
}

TEST_CASE("Empty filter input preserves the response to extreme samples") {
    const std::array<std::int16_t, 4> original{std::numeric_limits<std::int16_t>::min(), 0, -37,
                                               std::numeric_limits<std::int16_t>::max()};
    auto samples = original;
    AudioFilter filter;
    filter.reset();
    filter.process(nullptr, 0);
    filter.process(samples.data(), 0);
    CHECK(samples == original);
    filter.process(samples.data(), samples.size());

    auto expected = original;
    AudioFilter reference;
    reference.reset();
    reference.process(expected.data(), expected.size());
    CHECK(samples == expected);
    filter.reset();
    filter.process(nullptr, 0);
}

TEST_CASE_FIXTURE(SimulatedCapture, "Concurrent capture delivers every slice in order") {
    constexpr std::size_t sliceSize = 16;
    constexpr std::size_t sliceCount = 200;
    std::array<std::int16_t, sliceSize * sliceCount> input;
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<std::int16_t>(i);
    }
    MicrophoneCapture capture(sliceSize);
    std::string error;
    REQUIRE(capture.start(error));
    std::atomic<std::size_t> consumed{0};
    std::atomic<bool> cancel{false};
    std::thread producer([&] {
        for (std::size_t slice = 0; slice < sliceCount; ++slice) {
            // Bound this test's producer to two slices ahead. Overflow is tested separately.
            while (slice - consumed.load(std::memory_order_acquire) >= 2) {
                if (cancel.load()) return;
                std::this_thread::yield();
            }
            const auto* samples = input.data() + slice * sliceSize;
            stub->feed(samples, 3);
            stub->feed(samples + 3, 9);
            stub->feed(samples + 12, 4);
        }
    });
    std::array<std::int16_t, sliceSize> output;
    const auto deadline = Clock::now() + 5s;
    for (std::size_t slice = 0; slice < sliceCount; ++slice) {
        CaptureReadStatus status;
        do {
            status = capture.tryReadSlice(output.data(), output.size());
            if (status == CaptureReadStatus::Pending) {
                std::this_thread::yield();
            }
        } while (status == CaptureReadStatus::Pending && Clock::now() < deadline);
        CHECK(status == CaptureReadStatus::Ready);
        if (status != CaptureReadStatus::Ready) break;
        CHECK(std::equal(output.begin(), output.end(), input.data() + slice * sliceSize));
        consumed.store(slice + 1, std::memory_order_release);
    }
    cancel.store(true);
    producer.join();
    CHECK(consumed.load() == sliceCount);
    CHECK(Clock::now() < deadline);
    CHECK(capture.stop(error));
}

void checkWav(const fs::path& path, const std::vector<std::int16_t>& expected) {
    REQUIRE(fs::file_size(path) == 44 + expected.size() * 2);
    std::ifstream wav(path, std::ios::binary);
    REQUIRE(wav.seekg(44).good());
    for (auto sample : expected) {
        const auto bits = static_cast<std::uint16_t>(sample);
        CHECK(wav.get() == (bits & 0xff));
        CHECK(wav.get() == (bits >> 8));
    }
    CHECK(wav.peek() == std::char_traits<char>::eof());
}

TEST_CASE_FIXTURE(SimulatedCapture, "WAV recording preserves samples and cleans up failed recordings") {
    const TemporaryDirectory temp{fs::temp_directory_path() /
                                  ("ast-wav-test-" + std::to_string(Clock::now().time_since_epoch().count()))};
    REQUIRE(temp.created);
    const auto& directory = temp.path;
    const auto fixed = directory / "fixed.wav";
    const auto rejected = directory / "rejected.wav";
    std::string error;

    stub->firstBatch.resize(5400);
    for (std::size_t i = 0; i < stub->firstBatch.size(); ++i) {
        stub->firstBatch[i] = static_cast<std::int16_t>(static_cast<int>(i) - 2700);
    }
    REQUIRE(recordMicrophoneToWav(fixed, 333ms, error));
    checkWav(fixed, {stub->firstBatch.begin(), stub->firstBatch.begin() + 5328});
    std::vector<std::int16_t> window;
    REQUIRE(read_wav_file(fixed.string(), window));
    REQUIRE(window.size() == audioModelInfo().windowSamples);
    CHECK(std::equal(window.begin(), window.begin() + 5328, stub->firstBatch.begin()));
    CHECK(std::all_of(window.begin() + 5328, window.end(), [](auto sample) { return sample == 0; }));
    CHECK(!recordMicrophoneToWav(fixed, 333ms, error));
    checkWav(fixed, {stub->firstBatch.begin(), stub->firstBatch.begin() + 5328});

    stub->firstBatch.resize(16);
    stub->finalBatch.resize(8001); // A callback at shutdown can still invalidate the recording.
    CHECK(!recordMicrophoneToWav(rejected, 1ms, error));
    CHECK(error == captureReadError(CaptureReadStatus::Overrun));
    CHECK((!fs::exists(rejected) && stub->device == nullptr));

    stub->finalBatch.clear();
    stub->firstBatch.resize(15);
    const auto started = Clock::now();
    CHECK(!recordMicrophoneToWav(rejected, 1ms, error));
    CHECK((Clock::now() - started >= 1s && error.find("Timed out") != std::string::npos));
    CHECK((!fs::exists(rejected) && stub->device == nullptr));
    stub->firstBatch.clear();

    CHECK(fs::remove(fixed));
    CHECK(fs::remove(directory)); // Also verifies no .ast-recording directories remain.
}

void testLiveCommands(bool verbose) {
    using Result = HapticLink::SendResult;
    vector<CommandPrediction> scores;
    AudioInferenceResult result;
    result.scores[0] = result.scores[1] = 0.75f;
    const auto selected = selectPrediction(result, scores);
    CHECK((selected.label == audioModelInfo().labels[0] && selected.confidence == 0.75f));

    std::ostringstream log;
    const RedirectStream output(std::cout, log);
    HapticLink link;
    link.setCooldownMs(60000);
    auto previous = Command::INVALID;
    const CommandPrediction left{"left", 0.90f}, right{"right", 0.90f}, stop{"stop", 0.90f};

    CHECK(liveCommandEvent(left, previous, verbose) == Command::LEFT);
    REQUIRE(link.send(Command::LEFT, verbose) == Result::Success);
    CHECK(liveCommandEvent(left, previous, verbose) == Command::INVALID);
    CHECK(liveCommandEvent(right, previous, verbose) == Command::RIGHT);
    CHECK(link.send(Command::RIGHT, verbose) == Result::Suppressed);
    CHECK(liveCommandEvent(right, previous, verbose) == Command::INVALID);
    CHECK(liveCommandEvent(stop, previous, verbose) == Command::STOP);
    CHECK(link.send(Command::STOP, verbose) == Result::Success);
    CHECK(liveCommandEvent(stop, previous, verbose) == Command::INVALID);
    CHECK(liveCommandEvent(left, previous, verbose) == Command::LEFT);
    CHECK(link.send(Command::LEFT, verbose) == Result::Suppressed);
    // Disable cooldown to verify the blocked prediction stays a duplicate.
    link.setCooldownMs(0);
    CHECK(liveCommandEvent(left, previous, verbose) == Command::INVALID);

    for (const CommandPrediction& rejected : {CommandPrediction{"left", 0.89f}, {"noise", 0.99f},
                                               {"unknown", 0.99f}}) {
        CHECK(liveCommandEvent(rejected, previous, verbose) == Command::INVALID);
        CHECK(liveCommandEvent(left, previous, verbose) == Command::LEFT);
    }
    if (verbose) {
        CHECK(log.str().find("left 90.0% - Accepted\n[haptic] (dry run) LEFT -> '1'") != std::string::npos);
        CHECK(log.str().find("right 90.0% - Accepted\n[haptic] RIGHT suppressed (cooldown)") != std::string::npos);
        CHECK(log.str().find("right 90.0% - Duplicate\n") != std::string::npos);
        CHECK(log.str().find("[haptic] (dry run) STOP -> '3'") != std::string::npos);
        CHECK(log.str().find("left 89.0% - Rejected\n") != std::string::npos);
    } else {
        CHECK(log.str() == "[haptic] (dry run) LEFT -> '1'\n[haptic] (dry run) STOP -> '3'\n");
    }
    CHECK(!link.isOpen());
}

void testListeningSession(bool verbose) {
    enum class Finish { Space, Quit, Deadline, Fault, InferenceError, Rejected, Mapped, Cooldown, SerialError };
    const auto& model = audioModelInfo();
    MicrophoneCapture capture(model.sliceSamples);
    std::vector<std::int16_t> samples(model.sliceSamples);
    constexpr unsigned pollsPerSlice = 3; // Before reading, before inference, and after inference.
    const auto firstPredictionPoll = model.slicesPerWindow * pollsPerSlice;
    const SpeakerFeedback speaker;
    // Test Space, Q, deadline, and capture fault both after inference and before dispatch.
    const std::pair<Finish, unsigned> scenarios[] = {
             {Finish::Space, firstPredictionPoll}, {Finish::Quit, firstPredictionPoll},
             {Finish::Deadline, firstPredictionPoll}, {Finish::Fault, firstPredictionPoll},
             {Finish::Space, firstPredictionPoll + 1}, {Finish::Quit, firstPredictionPoll + 1},
             {Finish::Deadline, firstPredictionPoll + 1}, {Finish::Fault, firstPredictionPoll + 1},
             {Finish::InferenceError, firstPredictionPoll - 1},
             {Finish::Quit, pollsPerSlice + 1},
             {Finish::Rejected, firstPredictionPoll + 2},
             // Keep listening for a second GO after the successful mapping.
             {Finish::Mapped, firstPredictionPoll + 6},
             {Finish::Cooldown, firstPredictionPoll + 2},
             {Finish::SerialError, firstPredictionPoll + 2}};
    for (const auto& scenario : scenarios) {
        const auto [finish, finishPoll] = scenario;
        sessionPredictionConfidence = finish == Finish::Rejected ? 0.50f : 1.0f;
        spokenCommands.clear();
        HapticLink link;
        if (finish == Finish::Cooldown) {
            link.setCooldownMs(60000);
            REQUIRE(link.send(Command::LEFT) == HapticLink::SendResult::Success);
        } else {
            link.setCooldownMs(0);
        }
        CAPTURE(verbose);
        CAPTURE(finish);
        CAPTURE(finishPoll);
        auto simulatedNow = Clock::time_point{};
        std::ostringstream log;
        std::ostringstream errors;
        const RedirectStream output(std::cout, log);
        const RedirectStream diagnostics(std::cerr, errors);
        unsigned polls = 0;
        unsigned dispatches = 0;
        const auto [key, serialFailed] = listenSession(capture, samples, 10s, verbose, speaker, [&](bool allowSpace) {
            if (!allowSpace) {
                return Key::None;
            }
            ++polls;
            if (polls == finishPoll) {
                switch (finish) {
                    case Finish::Space: return Key::Space;
                    case Finish::Quit: return Key::Quit;
                    case Finish::Deadline: simulatedNow += 10s; return Key::None;
                    case Finish::Fault:
                        stub->sendNotification(ma_device_notification_type_rerouted);
                        return Key::None;
                    case Finish::InferenceError:
                        endContinuousSession();
                        return Key::None;
                    case Finish::Rejected:
                    case Finish::Mapped:
                    case Finish::SerialError:
                    case Finish::Cooldown: return Key::Quit;
                }
            }
            if (polls < firstPredictionPoll && polls % pollsPerSlice == 1) {
                stub->feed(samples);
            }
            if (finish == Finish::Mapped && polls == firstPredictionPoll + 2) {
                stub->feed(samples);
            }
            return Key::None;
        }, [&] { return simulatedNow; }, [&](Command command) {
            CHECK(spokenCommands.empty());
            ++dispatches;
            return finish == Finish::SerialError ? HapticLink::SendResult::Failed : link.send(command, verbose);
        });
        const bool logged = log.str().find("% - ") != std::string::npos;
        CHECK((logged == (verbose && finishPoll > firstPredictionPoll)));
        CHECK((log.str().find("(dry run)") != std::string::npos) == (finish == Finish::Mapped));
        CHECK((log.str().find("suppressed (cooldown)") != std::string::npos) ==
               (verbose && finish == Finish::Cooldown));
        CHECK(serialFailed == (finish == Finish::SerialError));
        CHECK((errors.str().find("Serial dispatch failed.") != std::string::npos) == serialFailed);
        const bool dispatched = finish == Finish::Mapped || finish == Finish::Cooldown || serialFailed;
        CHECK(dispatches == (dispatched ? 1u : 0u));
        const auto expectedSpeech = finish == Finish::Mapped ? std::vector{Command::GO} : std::vector<Command>{};
        CHECK(spokenCommands == expectedSpeech);
        CHECK((log.str().find("Duplicate") != std::string::npos) == (verbose && finish == Finish::Mapped));
        CHECK((errors.str().empty() == (finish != Finish::Fault && finish != Finish::InferenceError && !serialFailed)));
        CHECK((key == (finish == Finish::Space ? Key::Space :
                       finish == Finish::Deadline || finish == Finish::Fault || finish == Finish::InferenceError || serialFailed
                           ? Key::None : Key::Quit)));
        CHECK((stub->device == nullptr && capture.queuedSamples() == 0));
        CHECK(classifySlice(samples.data(), samples.size()).error == AudioInferenceError::InvalidSession);
    }

}

TEST_CASE_FIXTURE(SimulatedCapture, "Listening stops when no complete slice arrives") {
    const auto& model = audioModelInfo();
    MicrophoneCapture capture(model.sliceSamples);
    std::vector<std::int16_t> samples(model.sliceSamples);
    const SpeakerFeedback speaker;
    HapticLink link;
    auto simulatedNow = Clock::time_point{};
    std::ostringstream errors;
    const RedirectStream diagnostics(std::cerr, errors);
    const auto [key, serialFailed] = listenSession(capture, samples, 10s, false, speaker, [&](bool allowSpace) {
        if (allowSpace) {
            simulatedNow += 2s;
        }
        return Key::None;
    }, [&] { return simulatedNow; }, [&](Command command) { return link.send(command, false); });
    CHECK((key == Key::None && !serialFailed &&
           errors.str().find("No complete microphone slice") != std::string::npos));
    CHECK((stub->device == nullptr && capture.queuedSamples() == 0));
}

int runLiveSmokeTest() {
    const auto& model = audioModelInfo();
    if (model.sampleRate != kMicrophoneSampleRate) {
        std::cerr << "The microphone and model sample rates differ.\n";
        return 1;
    }

    MicrophoneCapture capture(model.sliceSamples);
    std::vector<std::int16_t> samples(model.sliceSamples);
    AudioFilter filter;
    filter.reset();
    std::string error;
    if (!capture.start(error)) {
        std::cerr << error << '\n';
        return 1;
    }
    if (!beginContinuousSession()) {
        std::cerr << "Could not initialize continuous inference.\n";
        return 1;
    }

    constexpr std::size_t targetSlices = 8;
    const auto start = Clock::now();
    auto lastDelivery = start;
    std::size_t received = 0;
    std::size_t maxQueued = 0;
    std::cout << "Listening for " << targetSlices << " slices. Queue capacity "
              << capture.capacitySamples() << " samples.\n" << std::flush;
    while (received < targetSlices) {
        const auto queued = capture.queuedSamples();
        maxQueued = std::max(maxQueued, queued);
        const auto status = capture.tryReadSlice(samples.data(), samples.size());
        const auto now = Clock::now();
        if (status == CaptureReadStatus::Pending) {
            if (now - lastDelivery >= 2s) {
                error = "No complete microphone slice arrived for two seconds.";
                break;
            }
            std::this_thread::sleep_for(2ms);
            continue;
        }
        if (status != CaptureReadStatus::Ready) {
            error = captureReadError(status);
            break;
        }

        ++received;
        const auto gap = std::chrono::duration<double, std::milli>(now - lastDelivery).count();
        const auto elapsed = std::chrono::duration<double, std::milli>(now - start).count();
        lastDelivery = now;
        filter.process(samples.data(), samples.size());
        const auto result = classifySlice(samples.data(), samples.size());
        const bool warmup = received < model.slicesPerWindow;
        if (result.status != (warmup ? AudioInferenceStatus::WarmingUp : AudioInferenceStatus::Prediction)) {
            error = "Unexpected inference status at slice " + std::to_string(received) +
                    " (SDK status " + std::to_string(result.sdkError) + ").";
            break;
        }

        std::cout << "Slice " << received << " at " << elapsed << " ms, gap " << gap
                  << " ms, queued before read " << queued << ", DSP " << result.dspMicros
                  << " us, inference " << result.inferenceMicros << " us";
        if (warmup) {
            std::cout << ", warming up\n";
        } else {
            const auto best = std::max_element(result.scores.begin(), result.scores.end());
            std::cout << ", " << model.labels[best - result.scores.begin()] << ' ' << *best << '\n';
        }
        std::cout << std::flush;
    }

    std::string stopError;
    const bool stopped = capture.stop(stopError);
    endContinuousSession();
    if (!error.empty() || !stopped) {
        std::cerr << (error.empty() ? stopError : error) << '\n';
        return 1;
    }
    std::cout << "Capture stopped. Peak sampled queue occupancy " << maxQueued << " samples.\n";
    return 0;
}
} // namespace

TEST_CASE("Live validation and duplicate handling work with and without diagnostics") {
    SUBCASE("Quiet") { testLiveCommands(false); }
    SUBCASE("Verbose") { testLiveCommands(true); }
}

TEST_CASE_FIXTURE(SimulatedCapture, "Listening handles cancellation, dispatch, and feedback") {
    SUBCASE("Quiet") { testListeningSession(false); }
    SUBCASE("Verbose") { testListeningSession(true); }
}

TEST_CASE_FIXTURE(SimulatedCapture, "Simulated microphone runs the continuous inference pipeline") {
    stub->scheduledSlice.resize(audioModelInfo().sliceSamples);
    stub->slicesToDeliver = 8;
    CHECK(runLiveSmokeTest() == 0);
    CHECK((stub->device == nullptr && stub->slicesToDeliver == 0));
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--live") {
        stub = nullptr;
        return runLiveSmokeTest();
    }
    std::ostream report(std::cout.rdbuf());
    doctest::Context context(argc, argv);
    context.setCout(&report);
    return context.run();
}
