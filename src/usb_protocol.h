#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace embedded {
constexpr std::size_t kSliceSamples = 4000;
constexpr std::size_t kSliceBytes = 2 * kSliceSamples;
constexpr unsigned kSliceMs = 250;
constexpr unsigned kSessionMs = 30000;
constexpr std::size_t kHeaderBytes = 7;
constexpr std::size_t kCrcBytes = 2;
constexpr std::uint8_t kDelimiter = 0xc0;
constexpr std::uint8_t kEscape = 0xdb;

enum class Type : std::uint8_t {
    Hello = 1, Begin, End, Slice, Permit,
    Ready, Warmup, Rejected, Duplicate, Cooldown, Candidate, Dispatched, Error
};

constexpr std::size_t payloadBytes(Type type) {
    if (type == Type::Slice) return kSliceBytes;
    return type == Type::Candidate || type == Type::Dispatched ? 1 : 0;
}

constexpr std::size_t encodedCapacity(std::size_t payload) {
    return 2 + 2 * (kHeaderBytes + payload + kCrcBytes);
}

inline std::uint16_t crcByte(std::uint16_t crc, std::uint8_t byte) {
    crc ^= static_cast<std::uint16_t>(byte) << 8;
    for (unsigned bit = 0; bit < 8; ++bit) {
        crc = (crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0);
    }
    return crc;
}

// Delimiters let a new control frame terminate an interrupted PCM write.
inline std::size_t encode(Type type, std::uint32_t session, std::uint16_t sequence,
                          const std::uint8_t* payload, std::uint8_t* out) {
    std::size_t count = 0;
    out[count++] = kDelimiter;
    const auto escape = [&](std::uint8_t byte) {
        if (byte == kDelimiter || byte == kEscape) {
            out[count++] = kEscape;
            byte = byte == kDelimiter ? 0xdc : 0xdd;
        }
        out[count++] = byte;
    };
    std::uint16_t crc = 0xffff;
    const auto write = [&](std::uint8_t byte) {
        escape(byte);
        crc = crcByte(crc, byte);
    };
    write(static_cast<std::uint8_t>(type));
    for (unsigned shift = 0; shift < 32; shift += 8) write(session >> shift);
    write(sequence);
    write(sequence >> 8);
    for (std::size_t i = 0; i < payloadBytes(type); ++i) write(payload[i]);
    escape(crc);
    escape(crc >> 8);
    out[count++] = kDelimiter;
    return count;
}

enum class Read { Pending, Ready, Invalid };

template<std::size_t MaxPayload>
class Reader {
public:
    Read push(std::uint8_t byte) {
        if (byte == kDelimiter) {
            auto result = Read::Pending;
            if (invalid_ || escaped_ || count_ != 0) {
                result = complete() ? Read::Ready : Read::Invalid;
            }
            reset();
            started_ = true;
            return result;
        }
        if (!started_ || invalid_) return Read::Pending;
        if (escaped_) {
            escaped_ = false;
            if (byte == 0xdc) byte = kDelimiter;
            else if (byte == 0xdd) byte = kEscape;
            else {
                invalid_ = true;
                return Read::Pending;
            }
        } else if (byte == kEscape) {
            escaped_ = true;
            return Read::Pending;
        }
        if (count_ == bytes_.size()) invalid_ = true;
        else bytes_[count_++] = byte;
        return Read::Pending;
    }

    void reset() { count_ = 0; started_ = false; escaped_ = false; invalid_ = false; }
    Type type() const { return static_cast<Type>(bytes_[0]); }
    std::uint32_t session() const {
        std::uint32_t id = 0;
        for (unsigned i = 0; i < 4; ++i) id |= std::uint32_t(bytes_[1 + i]) << (8 * i);
        return id;
    }
    std::uint16_t sequence() const { return bytes_[5] | (bytes_[6] << 8); }
    const std::uint8_t* payload() const { return bytes_.data() + kHeaderBytes; }

private:
    bool complete() const {
        if (invalid_ || escaped_ || bytes_[0] < 1 || bytes_[0] > static_cast<std::uint8_t>(Type::Error) ||
            count_ != kHeaderBytes + payloadBytes(type()) + kCrcBytes) return false;
        std::uint16_t crc = 0xffff;
        for (std::size_t i = 0; i < count_ - kCrcBytes; ++i) crc = crcByte(crc, bytes_[i]);
        return crc == (bytes_[count_ - 2] | (bytes_[count_ - 1] << 8));
    }

    std::array<std::uint8_t, kHeaderBytes + MaxPayload + kCrcBytes> bytes_{};
    std::size_t count_ = 0;
    bool started_ = false;
    bool escaped_ = false;
    bool invalid_ = false;
};
} // namespace embedded
