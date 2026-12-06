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

private:
    struct BiquadState {
        double x1 = 0.0;
        double x2 = 0.0;
        double y1 = 0.0;
        double y2 = 0.0;
    };

    BiquadState highPass_[2];
    BiquadState lowPass_[2];
    
    double envelope_ = 0.0;
    double noiseFloor_ = 1000.0;
    double gain_ = 1.0;
};