#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include "commands.h"

class HapticLink {
public:
    enum class SendResult { Success, Suppressed, Failed };

    HapticLink() = default;
    ~HapticLink() { close(); }
    HapticLink(const HapticLink&) = delete;
    HapticLink& operator=(const HapticLink&) = delete;
    bool open(const std::string& port, bool nonblocking = false, bool streaming = false);
    bool isOpen() const { return handle_ != kInvalid; }
    // Streaming I/O returns a byte count, zero while waiting, or -1 on error.
    int readBytes(std::uint8_t* data, std::size_t count);
    int writeBytes(const std::uint8_t* data, std::size_t count);

    void setCooldownMs(unsigned ms) { cooldown_ms_ = ms; }
    // Success records a dry-run mapping or a local serial write. showCooldown only controls logging.
    SendResult send(Command cmd, bool showCooldown = true);

private:
    void close();
    int writeRaw(const std::uint8_t* data, std::size_t count);
    static constexpr intptr_t kInvalid = -1;
    intptr_t handle_ = kInvalid;
    unsigned cooldown_ms_ = kCommandCooldownMs;
    bool has_last_ = false;
    std::chrono::steady_clock::time_point last_sent_;
};
