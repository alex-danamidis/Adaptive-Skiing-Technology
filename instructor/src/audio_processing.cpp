#include <Arduino.h>
#include <tusb.h>

#include "audio_filter.h"
#include "voice_recognition.h"
#include "commands.h"
#include "usb_protocol.h"

bool sendWristCommand(char command);

namespace {
using namespace embedded;
static_assert(EI_CLASSIFIER_SLICE_SIZE == kSliceSamples && EI_CLASSIFIER_FREQUENCY == 16000);

Reader<kSliceBytes> reader;
std::array<std::int16_t, kSliceSamples> samples;
AudioFilter filter;
std::vector<CommandPrediction> scores;
std::uint32_t session = 0;
std::uint16_t sequence = 0;
unsigned long started = 0;
unsigned long sliceReceived = 0;
unsigned long lastDispatch = 0;
bool dispatchedBefore = false;
bool greeted = false;
Command previous = Command::INVALID;

bool sendReply(Type type, std::uint8_t command) {
    std::uint8_t bytes[encodedCapacity(1)];
    const auto count = encode(type, reader.session(), reader.sequence(), &command, bytes);
    return Serial.write(bytes, count) == count;
}

void endSession() {
    endContinuousSession();
    session = 0;
}

bool active(unsigned long now) {
    return session != 0 && tud_cdc_connected() && now - started < kSessionMs &&
        now - sliceReceived < 2000;
}

void reply(Type type, std::uint8_t command = 0) {
    if (!sendReply(type, command)) endSession();
}

void failSession() {
    endSession();
    sendReply(Type::Error, 0);
}

void processSlice() {
    sequence = reader.sequence();
    sliceReceived = millis();
    const auto* bytes = reader.payload();
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<std::int16_t>(bytes[2 * i] | (bytes[2 * i + 1] << 8));
    }
    filter.process(samples.data(), samples.size());
    const auto result = classifySlice(samples.data(), samples.size());
    const auto now = millis();
    if (!active(now) || now - sliceReceived >= kSliceMs ||
        result.status == AudioInferenceStatus::Error) {
        failSession();
    } else if (result.status == AudioInferenceStatus::WarmingUp) {
        reply(Type::Warmup);
    } else {
        for (std::size_t i = 0; i < scores.size(); ++i) scores[i].confidence = result.scores[i];
        const auto command = validateCommand(classifyCommand(scores));
        const bool fresh = isNewCommand(command, previous);
        if (command == Command::INVALID) reply(Type::Rejected);
        else if (!fresh) reply(Type::Duplicate);
        else if (dispatchedBefore && waitsForCooldown(command) && now - lastDispatch < kCommandCooldownMs) {
            reply(Type::Cooldown);
        } else {
            const char byte = commandToByte(command);
            if (sendWristCommand(byte)) {
                lastDispatch = millis();
                dispatchedBefore = true;
                reply(Type::Dispatched, byte);
            } else {
                failSession();
            }
        }
    }
}

void handleFrame() {
    const auto type = reader.type();
    if (type == Type::Hello && reader.session() == 0 && reader.sequence() == 0) {
        endSession();
        greeted = true;
        reply(Type::Hello);
        return;
    }
    if (type == Type::Begin && greeted && session == 0 && reader.session() != 0 && reader.sequence() == 0) {
        greeted = false;
        if (!beginContinuousSession()) {
            failSession();
            return;
        }
        filter.reset();
        previous = Command::INVALID;
        sequence = 0;
        started = sliceReceived = millis();
        session = reader.session();
        reply(Type::Ready);
        return;
    }
    if (reader.session() == 0 || reader.session() != session) return;
    if (type == Type::End) {
        endSession();
        reply(Type::Ready);
    } else if (type == Type::Slice && active(millis()) && reader.sequence() == sequence + 1) {
        processSlice();
    } else {
        failSession();
    }
}

} // namespace

bool beginEmbeddedUsb() {
    // An interrupted slice can be followed by a cancellation frame before the queue drains.
    const auto capacity = encodedCapacity(kSliceBytes) + encodedCapacity(0);
    const bool allocated = Serial.setRxBufferSize(capacity) == capacity;
    Serial.begin(115200);
    Serial.setTxTimeoutMs(20);
    if (!allocated) {
        Serial.println("ERROR: embedded USB receive buffer allocation failed");
        return false;
    }
    for (const auto* label : audioModelInfo().labels) scores.push_back({label, 0.0f});
    return true;
}

void pollEmbeddedUsb() {
    if (!tud_cdc_connected()) {
        if (session != 0) endSession();
        greeted = false;
        reader.reset();
        while (Serial.read() >= 0) {}
        delay(1);
        return;
    }
    if (session != 0 && !active(millis())) {
        endSession();
        reader.reset();
    }
    while (Serial.available() > 0) {
        std::uint8_t bytes[128];
        const auto count = Serial.read(bytes, sizeof(bytes));
        if (count > sizeof(bytes)) {
            endSession();
            break;
        }
        for (std::size_t i = 0; i < count; ++i) {
            const auto status = reader.push(bytes[i]);
            if (status == Read::Ready) handleFrame();
            else if (status == Read::Invalid) endSession();
        }
    }
    delay(1);
}
