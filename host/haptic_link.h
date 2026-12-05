#pragma once
#include <chrono>
#include <cstdint>
#include <string>
#include "commands.h"

// Returns the instructor's ASCII command byte, or 0 for an unmapped command.
char commandToByte(Command cmd);

class HapticLink {
public:
    enum class SendResult { Success, Suppressed, Failed };

    HapticLink() = default;
    ~HapticLink() { close(); }
    HapticLink(const HapticLink&) = delete;
    HapticLink& operator=(const HapticLink&) = delete;
    bool open(const std::string& port, bool nonblocking = false);
    bool isOpen() const { return handle_ != kInvalid; }

    void setCooldownMs(unsigned ms) { cooldown_ms_ = ms; }
    // Success records a dry-run mapping or a local serial write. showCooldown only controls logging.
    SendResult send(Command cmd, bool showCooldown = true);

private:
    void close();
    static constexpr intptr_t kInvalid = -1;
    intptr_t handle_ = kInvalid;
    unsigned cooldown_ms_ = 1500;
    bool has_last_ = false;
    std::chrono::steady_clock::time_point last_sent_;
};
