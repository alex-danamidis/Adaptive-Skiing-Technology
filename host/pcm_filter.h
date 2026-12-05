#pragma once

#include <cstddef>
#include <cstdint>

class PcmFilter {
public:
    void reset() noexcept;

    // Process ordered 16 kHz mono PCM16 in place without retaining the buffer.
    // Sample count and timing are preserved. An empty span is allowed.
    void process(std::int16_t* samples, std::size_t count) noexcept;
};
