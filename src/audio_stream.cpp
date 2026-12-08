#include "audio_stream.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <thread>

#include "usb_protocol.h"
#include "haptic_link.h"
#include "microphone.h"
#include "speaker_feedback.h"

namespace {
using namespace embedded;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr auto kAuthorizationMargin = 40ms;

class UsbSession {
public:
    explicit UsbSession(HapticLink& link) : link_(link) {}

    template<class Active>
    bool send(Type type, std::uint32_t session, std::uint16_t sequence, const std::uint8_t* data,
              Clock::time_point deadline, Active active) {
        const auto size = encode(type, session, sequence, data, output_.data());
        // The hello must be harmless even if the port belongs to the legacy bridge.
        if (type == Type::Hello && std::any_of(output_.begin(), output_.begin() + size,
                                              [](auto byte) { return byte >= '1' && byte <= '4'; })) return false;
        for (std::size_t sent = 0; sent < size;) {
            if (!active() || Clock::now() >= deadline) return false;
            const auto count = link_.writeBytes(output_.data() + sent, std::min<std::size_t>(512, size - sent));
            if (count < 0) return false;
            if (count == 0) std::this_thread::sleep_for(1ms);
            sent += count;
        }
        return true;
    }

    template<class Active>
    bool receive(std::uint32_t session, std::uint16_t sequence, Clock::time_point deadline, Active active) {
        while (active() && Clock::now() < deadline) {
            std::uint8_t bytes[32];
            const auto count = link_.readBytes(bytes, sizeof(bytes));
            if (count < 0) return false;
            if (count == 0) std::this_thread::sleep_for(1ms);
            for (int i = 0; i < count; ++i) {
                const auto status = reply.push(bytes[i]);
                if (status == Read::Invalid) return false;
                if (status == Read::Ready && reply.session() == session && reply.sequence() == sequence) {
                    return active() && Clock::now() < deadline;
                }
            }
        }
        return false;
    }

    Reader<1> reply;

private:
    HapticLink& link_;
    std::array<std::uint8_t, encodedCapacity(kSliceBytes)> output_;
};

const char* sliceStatus(Type type) {
    switch (type) {
        case Type::Warmup: return "warming up";
        case Type::Rejected: return "rejected";
        case Type::Duplicate: return "duplicate";
        case Type::Cooldown: return "cooldown";
        default: return nullptr;
    }
}
} // namespace

std::pair<Key, bool> listenEmbeddedSession(Keyboard& keyboard, MicrophoneCapture& capture,
                                           HapticLink& link, const SpeakerFeedback& speaker,
                                           bool verbose) {
    static std::uint32_t nextSession = std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now().time_since_epoch()).count();
    if (++nextSession == 0) ++nextSession;
    const auto session = nextSession;
    UsbSession usb(link);
    auto key = keyboard.read(false);
    const auto starting = [&] {
        if (key == Key::None) key = keyboard.read(false);
        return key == Key::None;
    };
    auto deadline = Clock::now() + 500ms;
    if (!usb.send(Type::Hello, 0, 0, nullptr, deadline, starting) ||
        !usb.receive(0, 0, deadline, starting) || usb.reply.type() != Type::Hello) {
        if (key == Key::None) std::cerr << "No embedded instructor response. Check the firmware and USB port.\n";
        return {key, key == Key::None};
    }

    std::string error;
    if (!capture.start(error)) {
        std::cerr << error << '\n';
        return {Key::None, false};
    }

    const auto sessionDeadline = Clock::now() + std::chrono::milliseconds(kSessionMs);
    auto lastDelivery = Clock::now();
    std::uint16_t sequence = 0;
    bool expired = false;
    bool serialFailed = false;
    const auto active = [&] {
        if (key == Key::None) key = keyboard.read();
        expired = Clock::now() >= sessionDeadline;
        if (key != Key::None || expired || !error.empty()) return false;
        const auto health = capture.health();
        if (health != CaptureReadStatus::Ready) error = captureReadError(health);
        return error.empty();
    };
    const auto communicationFailure = [&](const char* message) {
        if (active()) {
            error = message;
            serialFailed = true;
        }
    };
    const auto elapsedMs = [&] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - lastDelivery).count();
    };

    deadline = Clock::now() + 250ms;
    if (!usb.send(Type::Begin, session, 0, nullptr, deadline, active) ||
        !usb.receive(session, 0, deadline, active) || usb.reply.type() != Type::Ready) {
        communicationFailure("Instructor did not start the session.");
    }
    if (active()) std::cout << "Listening on instructor (limit 30 s). Space stops. Q exits.\n" << std::flush;

    std::array<std::int16_t, kSliceSamples> samples;
    std::array<std::uint8_t, kSliceBytes> pcm;
    while (active()) {
        const auto read = capture.tryReadSlice(samples.data(), samples.size());
        if (read == CaptureReadStatus::Pending) {
            if (Clock::now() - lastDelivery >= 2s) {
                error = "No complete microphone slice arrived for two seconds.";
                break;
            }
            std::this_thread::sleep_for(2ms);
            continue;
        }
        if (read != CaptureReadStatus::Ready) {
            error = captureReadError(read);
            break;
        }
        lastDelivery = Clock::now();
        // A queued complete slice means this audio is already one interval old.
        if (capture.queuedSamples() >= samples.size()) {
            error = "Audio transfer fell behind capture.";
            break;
        }
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const auto sample = static_cast<std::uint16_t>(samples[i]);
            pcm[2 * i] = sample;
            pcm[2 * i + 1] = sample >> 8;
        }

        ++sequence;
        deadline = lastDelivery + std::chrono::milliseconds(kSliceMs);
        if (!usb.send(Type::Slice, session, sequence, pcm.data(), deadline, active) ||
            !usb.receive(session, sequence, deadline, active)) {
            communicationFailure("Instructor slice transfer failed or exceeded 250 ms.");
            break;
        }
        if (const auto* status = sliceStatus(usb.reply.type())) {
            if (verbose) std::cout << "[embedded] slice " << sequence << ' ' << status
                                   << " (" << elapsedMs() << " ms)\n";
            continue;
        }
        const auto command = usb.reply.type() == Type::Candidate
            ? commandFromByte(usb.reply.payload()[0]) : Command::INVALID;
        if (command == Command::INVALID) {
            communicationFailure("Instructor inference failed or returned an invalid reply.");
            break;
        }
        if (capture.queuedSamples() >= samples.size()) {
            error = "Audio transfer fell behind capture before dispatch.";
            break;
        }
        // Leave room for the USB write and scheduled repeat before either deadline.
        const auto authorizeBy = std::min(deadline, sessionDeadline) - kAuthorizationMargin;
        if (!usb.send(Type::Permit, session, sequence, nullptr, authorizeBy, active)) {
            if (Clock::now() < authorizeBy) communicationFailure("Instructor authorization write failed.");
            else if (active()) error = "Too little time left to authorize instructor dispatch.";
            break;
        }
        if (!usb.receive(session, sequence, deadline, active) || usb.reply.type() != Type::Dispatched ||
            commandFromByte(usb.reply.payload()[0]) != command) {
            communicationFailure("Instructor did not confirm local dispatch.");
            break;
        }
        if (active()) speaker.speakCommand(command);
        std::cout << "[embedded] local ESP-NOW dispatch '" << commandToByte(command)
                  << "' (" << elapsedMs() << " ms)\n" << std::flush;
    }

    // Delimit the end even after an interrupted slice. A failed write leaves the board's lease to expire.
    usb.send(Type::End, session, sequence, nullptr, Clock::now() + 25ms, [] { return true; });
    std::string stopError;
    const bool stopped = capture.stop(stopError);
    if (!error.empty() || !stopped) {
        std::cerr << "Listening stopped. " << (error.empty() ? stopError : error) << '\n';
    } else if (expired) {
        std::cout << "Listening limit reached.\n";
    } else if (key == Key::Space) {
        std::cout << "Listening stopped.\n";
    }
    return {key, serialFailed};
}
