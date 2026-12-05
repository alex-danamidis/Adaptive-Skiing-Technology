#include "microphone.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>

#define MA_NO_NULL
#define MINIAUDIO_IMPLEMENTATION
#include "third_party/miniaudio/miniaudio.h"

namespace {
constexpr ma_uint32 kChannelCount = 1;
constexpr ma_uint32 kQueueSlices = 2;
// Miniaudio reserves a bit in its ring offsets for wraparound.
constexpr auto kMaxSliceSamples = std::numeric_limits<std::int32_t>::max() /
                                  (kQueueSlices * sizeof(std::int16_t));

bool audioFailure(std::string& error, const char* operation, ma_result result) {
    error = std::string(operation) + ": " + ma_result_description(result);
    return false;
}
} // namespace

struct MicrophoneCapture::Impl {
    explicit Impl(std::size_t slice) : sliceSamples(slice) {}

    ~Impl() {
        if (deviceOpen) {
            stopRequested.store(true, std::memory_order_release);
            ma_device_uninit(&device);
        }
        if (ringInitialized) {
            ma_pcm_rb_uninit(&ring);
        }
    }

    const std::size_t sliceSamples;
    ma_device device{};
    ma_pcm_rb ring{};
    bool ringInitialized = false;
    bool deviceOpen = false;
    std::atomic<CaptureReadStatus> fault{CaptureReadStatus::Ready};
    std::atomic<bool> stopRequested{false};
    static_assert(decltype(fault)::is_always_lock_free && decltype(stopRequested)::is_always_lock_free);

    // Ready represents a healthy stream. The first fault holds until the next session.
    void latchFault(CaptureReadStatus status) {
        auto healthy = CaptureReadStatus::Ready;
        fault.compare_exchange_strong(healthy, status, std::memory_order_release,
                                      std::memory_order_relaxed);
    }

    static void captureCallback(ma_device* device, void*, const void* input, ma_uint32 frames) {
        auto& self = *static_cast<Impl*>(device->pUserData);
        if (frames == 0 || self.fault.load(std::memory_order_acquire) != CaptureReadStatus::Ready) {
            return;
        }
        if (input == nullptr) {
            self.latchFault(CaptureReadStatus::DeviceError);
            return;
        }
        // Only the reader can change free space now, and it can only increase it.
        if (frames > ma_pcm_rb_available_write(&self.ring)) {
            self.latchFault(CaptureReadStatus::Overrun);
            return;
        }

        const auto* source = static_cast<const std::int16_t*>(input);
        while (frames != 0) {
            void* destination;
            auto chunk = frames;
            if (ma_pcm_rb_acquire_write(&self.ring, &chunk, &destination) != MA_SUCCESS || chunk == 0) {
                self.latchFault(CaptureReadStatus::DeviceError);
                return;
            }
            std::memcpy(destination, source, chunk * sizeof(*source));
            // Commit publishes only the samples already copied into this contiguous region.
            if (ma_pcm_rb_commit_write(&self.ring, chunk) != MA_SUCCESS) {
                self.latchFault(CaptureReadStatus::DeviceError);
                return;
            }
            source += chunk;
            frames -= chunk;
        }
    }

    static void deviceNotification(const ma_device_notification* event) {
        auto& self = *static_cast<Impl*>(event->pDevice->pUserData);
        // A reroute can leave the device running even though the stream was interrupted.
        if (event->type == ma_device_notification_type_rerouted ||
            event->type == ma_device_notification_type_interruption_began ||
            (event->type == ma_device_notification_type_stopped &&
             !self.stopRequested.load(std::memory_order_acquire))) {
            self.latchFault(CaptureReadStatus::DeviceError);
        }
    }

    CaptureReadStatus status() {
        if (!deviceOpen) {
            return CaptureReadStatus::Inactive;
        }
        if (!ma_device_is_started(&device)) {
            latchFault(CaptureReadStatus::DeviceError);
        }
        return fault.load(std::memory_order_acquire);
    }

    CaptureReadResult read(std::int16_t* destination, std::size_t capacity, bool exact) {
        if (destination == nullptr && capacity != 0) {
            return {CaptureReadStatus::InvalidArgument, 0};
        }
        const auto available = static_cast<std::size_t>(ma_pcm_rb_available_read(&ring));
        if (capacity == 0 || available == 0 || (exact && available < capacity)) {
            return {CaptureReadStatus::Pending, 0};
        }

        const auto requested = static_cast<ma_uint32>(std::min(available, capacity));
        auto remaining = requested;
        while (remaining != 0) {
            void* source;
            auto chunk = remaining;
            if (ma_pcm_rb_acquire_read(&ring, &chunk, &source) != MA_SUCCESS || chunk == 0) {
                latchFault(CaptureReadStatus::DeviceError);
                return {CaptureReadStatus::DeviceError, 0};
            }
            std::memcpy(destination, source, chunk * sizeof(*destination));
            // The producer can reuse this region as soon as the caller's copy is complete.
            if (ma_pcm_rb_commit_read(&ring, chunk) != MA_SUCCESS) {
                latchFault(CaptureReadStatus::DeviceError);
                return {CaptureReadStatus::DeviceError, 0};
            }
            destination += chunk;
            remaining -= chunk;
        }
        return {CaptureReadStatus::Ready, requested};
    }

    CaptureReadResult readActive(std::int16_t* destination, std::size_t capacity, bool exact) {
        const auto before = status();
        if (before != CaptureReadStatus::Ready) {
            return {before, 0};
        }
        const auto result = read(destination, capacity, exact);
        const auto after = status();
        return after == CaptureReadStatus::Ready ? result : CaptureReadResult{after, 0};
    }

    bool closeDevice(std::string& error) {
        if (!deviceOpen) {
            return true;
        }
        stopRequested.store(true, std::memory_order_release);
        const auto result = ma_device_stop(&device);
        // Uninitialize even on a stop error, before the caller can reset the queue.
        ma_device_uninit(&device);
        deviceOpen = false;
        return result == MA_SUCCESS || audioFailure(error, "Could not stop microphone capture", result);
    }

    void resetQueue() {
        if (ringInitialized) {
            ma_pcm_rb_reset(&ring);
        }
    }
};

const char* captureReadError(CaptureReadStatus status) {
    switch (status) {
        case CaptureReadStatus::Overrun: return "Microphone queue overrun.";
        case CaptureReadStatus::DeviceError: return "The microphone stopped or could not deliver valid audio.";
        case CaptureReadStatus::Inactive: return "Microphone capture is inactive.";
        case CaptureReadStatus::InvalidArgument: return "Invalid microphone destination buffer.";
        case CaptureReadStatus::Ready:
        case CaptureReadStatus::Pending: return "";
    }
    return "Unknown microphone capture error.";
}

MicrophoneCapture::MicrophoneCapture(std::size_t sliceSamples)
    : impl_(std::make_unique<Impl>(sliceSamples)) {}

MicrophoneCapture::~MicrophoneCapture() = default;

bool MicrophoneCapture::start(std::string& error) {
    error.clear();
    if (impl_->deviceOpen) {
        error = "Microphone capture is already active.";
        return false;
    }
    if (impl_->sliceSamples == 0 || impl_->sliceSamples > kMaxSliceSamples) {
        error = "Invalid microphone slice size.";
        return false;
    }
    if (!impl_->ringInitialized) {
        const auto frames = static_cast<ma_uint32>(capacitySamples());
        const auto result = ma_pcm_rb_init(ma_format_s16, kChannelCount, frames, nullptr, nullptr, &impl_->ring);
        if (result != MA_SUCCESS) {
            return audioFailure(error, "Could not allocate the microphone queue", result);
        }
        impl_->ringInitialized = true;
    }
    impl_->resetQueue();
    impl_->fault.store(CaptureReadStatus::Ready, std::memory_order_relaxed);
    impl_->stopRequested.store(false, std::memory_order_relaxed);

    auto config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_s16;
    config.capture.channels = kChannelCount;
    config.sampleRate = kMicrophoneSampleRate;
    config.dataCallback = Impl::captureCallback;
    config.notificationCallback = Impl::deviceNotification;
    config.pUserData = impl_.get();

    auto result = ma_device_init(nullptr, &config, &impl_->device);
    if (result != MA_SUCCESS) {
        return audioFailure(error, "Could not open the default microphone", result);
    }
    result = ma_device_start(&impl_->device);
    if (result != MA_SUCCESS) {
        impl_->stopRequested.store(true, std::memory_order_release);
        ma_device_uninit(&impl_->device);
        impl_->resetQueue();
        return audioFailure(error, "Could not start microphone capture", result);
    }
    impl_->deviceOpen = true;
    return true;
}

CaptureReadStatus MicrophoneCapture::tryReadSlice(std::int16_t* destination, std::size_t capacity) {
    if (capacity < impl_->sliceSamples || destination == nullptr) {
        return CaptureReadStatus::InvalidArgument;
    }
    return impl_->readActive(destination, impl_->sliceSamples, true).status;
}

CaptureReadResult MicrophoneCapture::readAvailable(std::int16_t* destination, std::size_t capacity) {
    return impl_->readActive(destination, capacity, false);
}

bool MicrophoneCapture::stop(std::string& error) {
    error.clear();
    const bool stopped = impl_->closeDevice(error);
    impl_->resetQueue();
    return stopped;
}

bool MicrophoneCapture::stopAndDrain(std::int16_t* destination, std::size_t capacity,
                                     std::size_t& samplesRead, std::string& error) {
    error.clear();
    samplesRead = 0;
    const auto before = impl_->status();
    if (!impl_->closeDevice(error)) {
        impl_->resetQueue();
        return false;
    }
    // There is no producer now. Check for late faults before preserving the remaining PCM.
    auto status = before == CaptureReadStatus::Ready ? impl_->fault.load(std::memory_order_acquire) : before;
    if (status == CaptureReadStatus::Ready) {
        const auto drained = impl_->read(destination, capacity, false);
        status = drained.status;
        samplesRead = drained.samples;
    }
    impl_->resetQueue();
    if (status != CaptureReadStatus::Ready && status != CaptureReadStatus::Pending) {
        error = captureReadError(status);
        return false;
    }
    return true;
}

std::size_t MicrophoneCapture::queuedSamples() const {
    return impl_->ringInitialized ? ma_pcm_rb_available_read(&impl_->ring) : 0;
}

std::size_t MicrophoneCapture::capacitySamples() const {
    return impl_->sliceSamples <= kMaxSliceSamples ? kQueueSlices * impl_->sliceSamples : 0;
}
