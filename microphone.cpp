#include "microphone.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#define MA_NO_NULL
#define MINIAUDIO_IMPLEMENTATION
#include "third_party/miniaudio/miniaudio.h"

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr unsigned kSampleRate = 16000;
constexpr unsigned kChannelCount = 1;
constexpr unsigned kBytesPerFrame = sizeof(std::int16_t) * kChannelCount;
constexpr auto kFixedFrameDeliveryGrace = 1s;

enum class CaptureEnd { Complete, AtLimit, Discarded, Failed };

struct CaptureBuffer {
    std::vector<std::int16_t>& samples;
    std::atomic<std::size_t> frameCount{0};
};

// Copy each capture batch into the preallocated buffer, capped at the remaining mono frames.
void captureCallback(ma_device* device, void*, const void* input, ma_uint32 frameCount) {
    auto& buffer = *static_cast<CaptureBuffer*>(device->pUserData);
    const auto offset = buffer.frameCount.load(std::memory_order_relaxed);
    const auto frames = std::min<std::size_t>(frameCount, buffer.samples.size() - offset);
    if (input == nullptr || frames == 0) {
        return;
    }

    // The device callback is the sole writer. Publish only the frames already copied.
    std::memcpy(buffer.samples.data() + offset, input, frames * kBytesPerFrame);
    buffer.frameCount.store(offset + frames, std::memory_order_release);
}

bool audioFailure(std::string& error, const char* operation, ma_result result) {
    error = std::string(operation) + ": " + ma_result_description(result);
    return false;
}

// Fill the caller's buffer from the default microphone and release the device before returning.
CaptureEnd captureFrames(std::vector<std::int16_t>& samples, std::chrono::milliseconds duration,
                         const std::function<RecordingAction()>& control, std::string& error) {
    CaptureBuffer buffer{samples};
    auto config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_s16;
    config.capture.channels = kChannelCount;
    config.sampleRate = kSampleRate;
    config.dataCallback = captureCallback;
    config.pUserData = &buffer;

    ma_device device;
    auto result = ma_device_init(nullptr, &config, &device);
    if (result != MA_SUCCESS) {
        audioFailure(error, "Could not open the default microphone", result);
        return CaptureEnd::Failed;
    }
    // Uninitialization stops the device and quiesces its callback before buffer destruction.
    std::unique_ptr<ma_device, decltype(&ma_device_uninit)> deviceHandle(
        &device, ma_device_uninit);
    result = ma_device_start(&device);
    if (result != MA_SUCCESS) {
        audioFailure(error, "Could not start microphone capture", result);
        return CaptureEnd::Failed;
    }

    // Fixed mode waits for the requested frames. Controlled capture has a strict limit.
    const auto deadline = std::chrono::steady_clock::now() + duration +
                          (control ? 0s : kFixedFrameDeliveryGrace);
    bool atLimit = false;
    for (;;) {
        // Observe discard before the frame cap or deadline so cancellation wins this poll.
        const auto action = control ? control() : RecordingAction::Continue;
        if (action == RecordingAction::Discard) {
            return CaptureEnd::Discarded;
        }
        const bool full = buffer.frameCount.load(std::memory_order_acquire) == samples.size();
        if (full && !control) {
            break;
        }
        if (!ma_device_is_started(&device)) {
            error = "The microphone stopped before the recording was complete.";
            return CaptureEnd::Failed;
        }
        if (full || std::chrono::steady_clock::now() >= deadline) {
            if (!control) {
                error = "Timed out before receiving all microphone frames.";
                return CaptureEnd::Failed;
            }
            atLimit = true;
            break;
        }
        if (action == RecordingAction::Save) {
            break;
        }
        std::this_thread::sleep_until(std::min(deadline, std::chrono::steady_clock::now() + 5ms));
    }

    result = ma_device_stop(&device);
    if (result != MA_SUCCESS) {
        audioFailure(error, "Could not stop microphone capture", result);
        return CaptureEnd::Failed;
    }
    // Release the device before shrinking the buffer the callback borrows.
    deviceHandle.reset();
    samples.resize(buffer.frameCount.load(std::memory_order_acquire) * kChannelCount);
    if (samples.empty()) {
        error = "No audio frames were captured.";
        return CaptureEnd::Failed;
    }
    return atLimit ? CaptureEnd::AtLimit : CaptureEnd::Complete;
}

// Decode a two- or four-byte WAV field independently of host byte order and alignment.
std::uint32_t readLittleEndian(const unsigned char* bytes, unsigned count) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < count; ++i) {
        value |= static_cast<std::uint32_t>(bytes[i]) << (8 * i);
    }
    return value;
}

// Check the finalized PCM header and file size against the inference loader's fixed 44-byte layout.
bool hasExpectedWavLayout(const fs::path& path, std::uint32_t payloadSize) {
    std::array<unsigned char, 44> header;
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(header.data()), header.size())) {
        return false;
    }

    std::error_code ec;
    const auto fileSize = fs::file_size(path, ec);
    const auto* bytes = header.data();
    return !ec && fileSize == header.size() + payloadSize &&
           std::memcmp(bytes, "RIFF", 4) == 0 && readLittleEndian(bytes + 4, 4) == fileSize - 8 &&
           std::memcmp(bytes + 8, "WAVEfmt ", 8) == 0 && readLittleEndian(bytes + 16, 4) == 16 &&
           readLittleEndian(bytes + 20, 2) == 1 && readLittleEndian(bytes + 22, 2) == kChannelCount &&
           readLittleEndian(bytes + 24, 4) == kSampleRate &&
           readLittleEndian(bytes + 28, 4) == kSampleRate * kBytesPerFrame &&
           readLittleEndian(bytes + 32, 2) == kBytesPerFrame && readLittleEndian(bytes + 34, 2) == 16 &&
           std::memcmp(bytes + 36, "data", 4) == 0 && readLittleEndian(bytes + 40, 4) == payloadSize;
}

// Encode captured PCM to a temporary file and check its integrity before publication.
bool encodeWav(const fs::path& path, const std::vector<std::int16_t>& samples, std::string& error) {
    const auto config = ma_encoder_config_init(ma_encoding_format_wav, ma_format_s16,
                                               kChannelCount, kSampleRate);
    ma_encoder encoder;
#ifdef _WIN32
    auto result = ma_encoder_init_file_w(path.c_str(), &config, &encoder);
#else
    auto result = ma_encoder_init_file(path.c_str(), &config, &encoder);
#endif
    if (result != MA_SUCCESS) {
        return audioFailure(error, "Could not open the temporary WAV", result);
    }

    ma_uint64 framesWritten = 0;
    result = ma_encoder_write_pcm_frames(&encoder, samples.data(), samples.size(), &framesWritten);
    // Finalization patches the RIFF and data sizes and closes the file. It returns no status.
    ma_encoder_uninit(&encoder);
    if (result != MA_SUCCESS) {
        return audioFailure(error, "Could not write the WAV audio", result);
    }
    if (framesWritten != samples.size() || !hasExpectedWavLayout(path, samples.size() * kBytesPerFrame)) {
        error = "The finalized WAV is incomplete or has an unexpected format.";
        return false;
    }
    return true;
}

struct TemporaryWav {
    fs::path directory;
    fs::path file;

    ~TemporaryWav() {
        std::error_code ignored;
        fs::remove(file, ignored);
        fs::remove(directory, ignored);
    }
};

bool publishWav(const fs::path& temporaryPath, const fs::path& outputPath, std::string& error) {
    // Both operations publish the finished file without replacing an existing directory entry.
#ifdef _WIN32
    if (MoveFileW(temporaryPath.c_str(), outputPath.c_str())) {
        return true;
    }
    const std::error_code ec(static_cast<int>(GetLastError()), std::system_category());
#else
    std::error_code ec;
    fs::create_hard_link(temporaryPath, outputPath, ec);
    if (!ec) {
        return true;
    }
#endif
    error = "Could not publish the WAV: " + ec.message();
    return false;
}

RecordingResult recordToWav(const fs::path& outputPath, std::chrono::milliseconds duration,
                            const std::function<RecordingAction()>& control, std::string& error) {
    error.clear();
    if (duration < kMinRecordingDuration || duration > kMaxRecordingDuration) {
        error = "Recording duration must be between 1 and 10000 milliseconds.";
        return RecordingResult::Failed;
    }
    if (!outputPath.has_filename()) {
        error = "An output filename is required.";
        return RecordingResult::Failed;
    }

    std::error_code ec;
    const auto outputStatus = fs::symlink_status(outputPath, ec);
    if (outputStatus.type() != fs::file_type::not_found) {
        error = ec ? "Could not check the output path: " + ec.message() : "The output path already exists.";
        return RecordingResult::Failed;
    }

    auto temporaryDirectory = outputPath;
    temporaryDirectory += ".ast-recording";
    auto temporaryFile = temporaryDirectory / "audio.wav";
    if (!fs::create_directory(temporaryDirectory, ec)) {
        error = ec ? "Could not create the temporary WAV directory: " + ec.message()
                   : "The temporary WAV directory already exists.";
        return RecordingResult::Failed;
    }
    const TemporaryWav temporary{std::move(temporaryDirectory), std::move(temporaryFile)};

    const auto frameCount = static_cast<std::size_t>(duration.count()) * kSampleRate / 1000;
    std::vector<std::int16_t> samples(frameCount * kChannelCount);
    const auto end = captureFrames(samples, duration, control, error);
    switch (end) {
        case CaptureEnd::Discarded:
            return RecordingResult::Discarded;
        case CaptureEnd::Failed:
            return RecordingResult::Failed;
        case CaptureEnd::Complete:
        case CaptureEnd::AtLimit:
            if (encodeWav(temporary.file, samples, error) && publishWav(temporary.file, outputPath, error)) {
                return end == CaptureEnd::AtLimit ? RecordingResult::SavedAtLimit : RecordingResult::Saved;
            }
            return RecordingResult::Failed;
    }
    return RecordingResult::Failed;
}
} // namespace

bool recordMicrophoneToWav(const fs::path& outputPath, std::chrono::milliseconds duration,
                          std::string& error) {
    return recordToWav(outputPath, duration, {}, error) == RecordingResult::Saved;
}

RecordingResult recordMicrophoneToWavUntil(const fs::path& outputPath,
                                          std::chrono::milliseconds maxDuration,
                                          const std::function<RecordingAction()>& control,
                                          std::string& error) {
    if (!control) {
        error = "Controlled recording requires a control callback.";
        return RecordingResult::Failed;
    }
    return recordToWav(outputPath, maxDuration, control, error);
}
