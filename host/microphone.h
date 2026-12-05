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

    // Copies up to capacity samples. Pending means no samples were consumed.
    CaptureReadResult readAvailable(std::int16_t* destination, std::size_t capacity);

    // Ready means capture is active and no fault is latched, regardless of queue occupancy.
    CaptureReadStatus health();

    // Stop always releases the device and discards queued audio, even when it reports a fault.
    // Stopping an inactive device succeeds.
    bool stop(std::string& error);

    std::size_t queuedSamples() const;
    std::size_t capacitySamples() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
