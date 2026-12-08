#include "audio_filter.h"

#include <algorithm>
#include <cmath>
namespace {

constexpr double kSampleRateHz = 16000.0;
constexpr double kHighPassHz = 200.0;   
constexpr double kLowPassHz = 4000.0;

constexpr double kGateOpenRatio = 2.5;  
constexpr double kGateMinGain = 0.25;   


constexpr double kPi = 3.14159265358979323846;
constexpr double kButterworthQ[2] = {0.5412, 1.3066};

constexpr double kInitialNoiseFloor = 1000.0; 
constexpr double kMinNoiseFloor = 5.0;

struct Coefficients {
    double b0, b1, b2, a1, a2;
};

Coefficients designBiquad(double cutoffHz, double q, bool highPass) noexcept {
    const double w0 = 2.0 * kPi * cutoffHz / kSampleRateHz;
    const double c = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * q);
    const double a0 = 1.0 + alpha;

    Coefficients k{};
    if (highPass) {
        k.b0 = (1.0 + c) / 2.0 / a0;
        k.b1 = -(1.0 + c) / a0;
    } else {
        k.b0 = (1.0 - c) / 2.0 / a0;
        k.b1 = (1.0 - c) / a0;
    }
    k.b2 = k.b0;
    k.a1 = -2.0 * c / a0;
    k.a2 = (1.0 - alpha) / a0;
    return k;
}

struct FilterDesign {
    Coefficients highPass[2];
    Coefficients lowPass[2];
};

const FilterDesign& design() noexcept {
    static const FilterDesign d = [] {
        FilterDesign out{};
        for (int i = 0; i < 2; ++i) {
            out.highPass[i] = designBiquad(kHighPassHz, kButterworthQ[i], true);
            out.lowPass[i] = designBiquad(kLowPassHz, kButterworthQ[i], false);
        }
        return out;
    }();
    return d;
}

template <typename State>
double runBiquad(const Coefficients& k, State& s, double in) noexcept {
    const double out = k.b0 * in + k.b1 * s.x1 + k.b2 * s.x2 - k.a1 * s.y1 - k.a2 * s.y2;
    s.x2 = s.x1;
    s.x1 = in;
    s.y2 = s.y1;
    s.y1 = out;
    return out;
}

} // namespace

void AudioFilter::reset() noexcept {
    for (auto& s : highPass_) {
        s = BiquadState{};
    }
    for (auto& s : lowPass_) {
        s = BiquadState{};
    }
    envelope_ = 0.0;
    noiseFloor_ = kInitialNoiseFloor;
    gain_ = 1.0;
}

void AudioFilter::process(std::int16_t* samples, std::size_t count) noexcept {
    if (samples == nullptr || count == 0) {
        return;
    }
    const FilterDesign& d = design();

    for (std::size_t i = 0; i < count; ++i) {
        double x = samples[i];
        x = runBiquad(d.highPass[0], highPass_[0], x);
        x = runBiquad(d.highPass[1], highPass_[1], x);
        x = runBiquad(d.lowPass[0], lowPass_[0], x);
        x = runBiquad(d.lowPass[1], lowPass_[1], x);

        const double level = std::fabs(x);
        envelope_ += (level - envelope_) * (level > envelope_ ? 0.01 : 0.001);

        noiseFloor_ += (envelope_ - noiseFloor_) * (envelope_ < noiseFloor_ ? 0.01 : 0.00005);
        noiseFloor_ = std::max(noiseFloor_, kMinNoiseFloor);

        const double target = envelope_ > noiseFloor_ * kGateOpenRatio ? 1.0 : kGateMinGain;
        gain_ += (target - gain_) * (target > gain_ ? 0.05 : 0.002);
        x *= gain_;

        const long rounded = std::lround(x);
        samples[i] = static_cast<std::int16_t>(std::clamp(rounded, -32768L, 32767L));
    }
}
