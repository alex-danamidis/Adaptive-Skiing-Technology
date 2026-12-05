#include "pcm_filter.h"

void PcmFilter::reset() noexcept {}

void PcmFilter::process(std::int16_t*, std::size_t) noexcept {
    // The initial filter is a pass-through.
}
