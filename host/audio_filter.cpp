#include "audio_filter.h"

void AudioFilter::reset() noexcept {}

void AudioFilter::process(std::int16_t*, std::size_t) noexcept {
    // The initial filter is a pass-through.
}
