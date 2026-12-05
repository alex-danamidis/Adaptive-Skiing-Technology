#pragma once

#include <cstddef>
#include <cstdint>

class AudioFilter {
public:
    // Clear filter history before the first chunk of a new listening session.
    void reset() noexcept;

    // Process each consecutive 16 kHz mono PCM16 chunk once, in place.
    // Preserve sample count and order. Borrow the buffer for the call. Empty chunks are allowed.
    void process(std::int16_t* samples, std::size_t count) noexcept;
};
