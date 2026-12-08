#define DOCTEST_CONFIG_IMPLEMENT
#include "third_party/doctest/doctest.h"

#include "audio_filter.h"
#include "voice_recognition.h"
#include "speaker_feedback.h"

#define MA_NO_NULL
#define MINIAUDIO_IMPLEMENTATION
#include "third_party/miniaudio/miniaudio.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <initializer_list>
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
#include "../src/microphone.cpp"
#undef ma_device_init
#undef ma_device_start
#undef ma_device_is_started
#undef ma_device_stop
#undef ma_device_uninit

// Exercise the app's session loop with scripted input while keeping the test's own entry point.
#define main astApplicationMain
#define classifySlice classifySessionTestSlice
#include "../src/main.cpp"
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
    CHECK(capture.tryReadSlice(next.data(), next.size()) == CaptureReadStatus::DeviceError);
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
    stub->finalBatch.resize(capture.capacitySamples() + 1);
    CHECK((!capture.stop(error) && error == captureReadError(CaptureReadStatus::Overrun)));
    CHECK((stub->device == nullptr && capture.queuedSamples() == 0));
    stub->finalBatch.clear();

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
    filter.process(nullptr, 0);
    filter.process(samples.data(), 0);
    CHECK(samples == original);
    filter.process(samples.data(), samples.size());

    auto expected = original;
    AudioFilter reference;
    reference.process(expected.data(), expected.size());
    CHECK(samples == expected);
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

TEST_CASE("WAV loader pads short input and rejects malformed audio") {
    const TemporaryDirectory temp{fs::temp_directory_path() /
                                  ("ast-wav-test-" + std::to_string(Clock::now().time_since_epoch().count()))};
    REQUIRE(temp.created);
    const auto path = temp.path / "short.wav";
    // A canonical 16 kHz mono PCM16 file with two samples, -37 and 1234.
    unsigned char shortWav[] = {
        'R', 'I', 'F', 'F', 40, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
        0x80, 0x3e, 0, 0, 0x00, 0x7d, 0, 0, 2, 0, 16, 0,
        'd', 'a', 't', 'a', 4, 0, 0, 0, 0xdb, 0xff, 0xd2, 0x04,
    };
    auto bytesToWrite = sizeof(shortWav);
    bool valid = false;
    SUBCASE("Short PCM input") { valid = true; }
    SUBCASE("Truncated payload") { bytesToWrite -= 2; }
    SUBCASE("Non-PCM format") {
        shortWav[20] = 3; // WAV format tag for IEEE float.
    }
    SUBCASE("Wrong sample rate") {
        shortWav[24] = 0x40; // 8 kHz mono PCM16 with a matching byte rate.
        shortWav[25] = 0x1f;
        shortWav[28] = 0x80;
        shortWav[29] = 0x3e;
    }
    std::ofstream wav(path, std::ios::binary);
    REQUIRE(wav.write(reinterpret_cast<const char*>(shortWav), bytesToWrite).good());
    wav.close();
    REQUIRE(wav.good());

    std::vector<std::int16_t> window;
    if (!valid) {
        std::ostringstream errors;
        const RedirectStream diagnostics(std::cerr, errors);
        CHECK_FALSE(read_wav_file(path.string(), window));
        return;
    }
    REQUIRE(read_wav_file(path.string(), window));
    REQUIRE(window.size() == audioModelInfo().windowSamples);
    CHECK(window[0] == -37);
    CHECK(window[1] == 1234);
    CHECK(std::all_of(window.begin() + 2, window.end(), [](auto sample) { return sample == 0; }));
}

TEST_CASE("Live command events suppress duplicates and rearm after rejection") {
    using Result = HapticLink::SendResult;
    vector<CommandPrediction> scores;
    AudioInferenceResult result;
    result.scores[0] = result.scores[1] = 0.75f;
    const auto selected = selectPrediction(result, scores);
    CHECK((selected.label == audioModelInfo().labels[0] && selected.confidence == 0.75f));

    HapticLink link;
    link.setCooldownMs(60000);
    auto previous = Command::INVALID;
    const CommandPrediction left{"left", 0.90f}, right{"right", 0.90f}, stop{"stop", 0.90f};

    CHECK(liveCommandEvent(left, previous, false) == Command::LEFT);
    REQUIRE(link.send(Command::LEFT) == Result::Success);
    CHECK(liveCommandEvent(right, previous, false) == Command::RIGHT);
    CHECK(link.send(Command::RIGHT) == Result::Suppressed);
    // A suppressed event stays a duplicate even after cooldown is lifted.
    link.setCooldownMs(0);
    CHECK(liveCommandEvent(right, previous, false) == Command::INVALID);

    CHECK(liveCommandEvent(stop, previous, false) == Command::STOP);
    CHECK(liveCommandEvent(stop, previous, false) == Command::INVALID);
    CHECK(liveCommandEvent({"stop", 0.89f}, previous, false) == Command::INVALID);
    CHECK(liveCommandEvent(stop, previous, false) == Command::STOP);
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
        const bool stopBeforeSend = finish == Finish::Space && finishPoll == firstPredictionPoll + 1;
        if (verbose && !stopBeforeSend && finish != Finish::Mapped && finish != Finish::Cooldown &&
            finish != Finish::SerialError) {
            continue;
        }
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
        const auto [key, serialFailed] = listenSession(capture, samples, verbose, speaker, [&](bool allowSpace) {
            if (!allowSpace) {
                return Key::None;
            }
            ++polls;
            if (polls == finishPoll) {
                switch (finish) {
                    case Finish::Space: return Key::Space;
                    case Finish::Quit: return Key::Quit;
                    case Finish::Deadline: simulatedNow += 30s; return Key::None;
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
            if (finish == Finish::Mapped && polls == firstPredictionPoll) {
                simulatedNow += 29999ms;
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
        if (verbose) CHECK(log.str().find("Accepted") != std::string::npos);
        if (finish == Finish::Deadline) CHECK(log.str().find("limit reached") != std::string::npos);
        CHECK(serialFailed == (finish == Finish::SerialError));
        const bool dispatched = finish == Finish::Mapped || finish == Finish::Cooldown || serialFailed;
        CHECK(dispatches == (dispatched ? 1u : 0u));
        const auto expectedSpeech = finish == Finish::Mapped ? std::vector{Command::GO} : std::vector<Command>{};
        CHECK(spokenCommands == expectedSpeech);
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
    const auto [key, serialFailed] = listenSession(capture, samples, false, speaker, [&](bool allowSpace) {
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

TEST_CASE("App rejects invalid arguments before opening devices") {
    struct InvalidInvocation {
        std::initializer_list<const char*> args;
        const char* diagnostic;
    };
    const InvalidInvocation cases[] = {
        {{"--bogus", "-f", "."}, "Unknown argument '--bogus'"},
        {{"--listen", "--bogus"}, "Unknown argument '--bogus'"},
        {{"-f"}, "-f requires a file path"},
        {{"--file", ""}, "--file requires a file path"},
        {{"-d"}, "-d requires a directory path"},
        {{"--dir", "--listen"}, "--dir requires a directory path"},
        {{"-d", ".", "--listen"}, "WAV paths are file-mode arguments"},
        {{"-d", ".", "-f", "one.wav"}, "Specify only one WAV input path"},
        {{"--port", "--verbose", "--listen"}, "--port requires a serial port"},
        {{"--listen", "-p", ""}, "-p requires a serial port"},
        {{"--listen", "--embedded"}, "--embedded requires --listen and --port"},
        {{"--embedded", "-p", "COM5", "file.wav"}, "--embedded requires --listen and --port"},
        {{"--listen", "--session-ms", "3000"}, "Unknown argument '--session-ms'"},
        {{"--verbose", "."}, "--verbose requires --listen"},
        {{"--listen", "."}, "WAV paths are file-mode arguments"},
        {{"--file", "."}, "as a WAV file"},
        {{"."}, "as a WAV file"},
        {{"-f", "one.wav", "two.wav"}, "Specify only one WAV input path"},
        {{"--listen", "-p", "COM5", "--port", "COM6"}, "Specify only one serial port"},
        {{""}, "Empty argument"},
    };
    for (const auto& invocation : cases) {
        CAPTURE(invocation.diagnostic);
        std::vector<std::string> arguments{"app"};
        arguments.insert(arguments.end(), invocation.args.begin(), invocation.args.end());
        std::vector<char*> argv;
        for (auto& argument : arguments) {
            argv.push_back(argument.data());
        }
        std::ostringstream errors;
        const RedirectStream diagnostics(std::cerr, errors);
        CHECK(astApplicationMain(static_cast<int>(argv.size()), argv.data()) == 1);
        CHECK(errors.str().find(invocation.diagnostic) != std::string::npos);
    }
}

TEST_CASE("Embedded framing preserves PCM and resynchronizes after an interrupted slice") {
    namespace wire = embedded;
    wire::Reader<wire::kSliceBytes> reader;
    std::array<std::uint8_t, wire::kSliceBytes> pcm;
    pcm.fill(wire::kDelimiter);
    pcm[1] = wire::kEscape;
    std::array<std::uint8_t, wire::encodedCapacity(wire::kSliceBytes)> frame;
    const auto bytes = wire::encode(wire::Type::Slice, 42, 7, pcm.data(), frame.data());
    for (std::size_t i = 0; i + 1 < bytes; ++i) reader.push(frame[i]);
    REQUIRE(reader.push(frame[bytes - 1]) == wire::Read::Ready);
    CHECK(reader.type() == wire::Type::Slice);
    CHECK(reader.session() == 42);
    CHECK(reader.sequence() == 7);
    CHECK(std::equal(pcm.begin(), pcm.end(), reader.payload()));

    // Corruption must invalidate the whole frame even when its length is intact.
    frame[2] ^= 1;
    for (std::size_t i = 0; i + 1 < bytes; ++i) reader.push(frame[i]);
    CHECK(reader.push(frame[bytes - 1]) == wire::Read::Invalid);

    for (std::size_t i = 0; i < 40; ++i) reader.push(frame[i]);
    const auto endBytes = wire::encode(wire::Type::End, 42, 7, nullptr, frame.data());
    CHECK(reader.push(frame[0]) == wire::Read::Invalid);
    for (std::size_t i = 1; i + 1 < endBytes; ++i) reader.push(frame[i]);
    REQUIRE(reader.push(frame[endBytes - 1]) == wire::Read::Ready);
    CHECK(reader.type() == wire::Type::End);

    const auto helloBytes = wire::encode(wire::Type::Hello, 0, 0, nullptr, frame.data());
    CHECK(std::none_of(frame.begin(), frame.begin() + helloBytes,
                       [](auto byte) { return byte >= '1' && byte <= '4'; }));
}

TEST_CASE_FIXTURE(SimulatedCapture, "Listening handles cancellation, dispatch, and feedback") {
    SUBCASE("Full behavior matrix") { testListeningSession(false); }
    SUBCASE("Representative verbose paths") { testListeningSession(true); }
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
