#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

inline constexpr unsigned kMicrophoneSampleRate = 16000;

enum class CaptureReadStatus { Ready, Pending, Overrun, DeviceError, Inactive, InvalidArgument };

struct CaptureReadResult {
    CaptureReadStatus status;
    std::size_t samples;
};

const char* captureReadError(CaptureReadStatus status);

// One calling thread owns the device and consumes samples. Miniaudio's callback is the sole producer.
class MicrophoneCapture {
public:
    explicit MicrophoneCapture(std::size_t sliceSamples);
    ~MicrophoneCapture();

    MicrophoneCapture(const MicrophoneCapture&) = delete;
    MicrophoneCapture& operator=(const MicrophoneCapture&) = delete;

    // Allocates two slices of queue storage on first start and reuses it on later sessions.
    bool start(std::string& error);

    // Pending consumes no samples. Ready copies a complete slice into caller-owned storage.
    CaptureReadStatus tryReadSlice(std::int16_t* destination, std::size_t capacity);

    // The WAV recorder may consume partial slices.
    CaptureReadResult readAvailable(std::int16_t* destination, std::size_t capacity);

    // Stop discards queued audio. On a healthy shutdown, stopAndDrain preserves up to capacity
    // samples for the recorder, discarding the rest. Failed shutdown publishes no samples.
    bool stop(std::string& error);
    bool stopAndDrain(std::int16_t* destination, std::size_t capacity,
                      std::size_t& samplesRead, std::string& error);

    std::size_t queuedSamples() const;
    std::size_t capacitySamples() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
