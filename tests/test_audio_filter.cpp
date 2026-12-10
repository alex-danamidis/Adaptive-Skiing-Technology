#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "third_party/doctest/doctest.h"

#include "audio_filter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace {

constexpr double kRate = 16000.0;
constexpr double kPi = 3.14159265358979323846;

using Samples = std::vector<std::int16_t>;

Samples sine(double hz, double amplitude, std::size_t count) {
    Samples out(count);
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = static_cast<std::int16_t>(std::lround(amplitude * std::sin(2.0 * kPi * hz * i / kRate)));
    }
    return out;
}

Samples concat(Samples a, const Samples& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// Deterministic pseudo-random noise so failures are reproducible.
Samples noise(double amplitude, std::size_t count, std::uint32_t seed = 12345) {
    Samples out(count);
    std::uint32_t state = seed;
    for (auto& s : out) {
        state = state * 1664525u + 1013904223u;
        const double unit = (static_cast<double>(state >> 8) / 8388608.0) - 1.0;  // [-1, 1)
        s = static_cast<std::int16_t>(std::lround(unit * amplitude));
    }
    return out;
}

double rms(const Samples& s, std::size_t from, std::size_t to) {
    double sum = 0.0;
    for (std::size_t i = from; i < to; ++i) {
        sum += static_cast<double>(s[i]) * s[i];
    }
    return std::sqrt(sum / static_cast<double>(to - from));
}

Samples filtered(const Samples& input) {
    AudioFilter filter;
    filter.reset();
    Samples out = input;
    filter.process(out.data(), out.size());
    return out;
}

TEST_CASE("Preserves speech-band gain") {
    const Samples in = sine(1000.0, 20000.0, 4000);
    const Samples out = filtered(in);
    const double ratio = rms(out, 1000, 4000) / rms(in, 1000, 4000);
    CHECK(ratio > 0.85);
    CHECK(ratio < 1.15);
}

TEST_CASE("Attenuates low-frequency wind rumble") {
    const Samples in = sine(50.0, 20000.0, 16000);
    const Samples out = filtered(in);
    const double ratio = rms(out, 8000, 16000) / rms(in, 8000, 16000);
    CHECK(ratio < 0.02);
}

TEST_CASE("Removes DC offset") {
    const Samples in(16000, 10000);
    const Samples out = filtered(in);
    CHECK(rms(out, 8000, 16000) < 100.0);
}

TEST_CASE("Attenuates high-frequency hiss") {
    const Samples in = sine(7000.0, 20000.0, 4000);
    const Samples out = filtered(in);
    const double ratio = rms(out, 1000, 4000) / rms(in, 1000, 4000);
    CHECK(ratio < 0.2);
}

TEST_CASE("Gate reduces steady low-level noise") {
    // A quiet, steady in-band signal looks like background noise to the gate.
    const Samples in = sine(1000.0, 100.0, 48000);  // 3 seconds
    const Samples out = filtered(in);
    const double ratio = rms(out, 32000, 48000) / rms(in, 32000, 48000);
    CHECK(ratio < 0.35);  // should settle near kGateMinGain (0.25)
    CHECK(ratio > 0.10);  // but never fully mute
}

TEST_CASE("Gate reopens for speech after noise") {
    const Samples in = concat(sine(1000.0, 100.0, 32000), sine(1000.0, 10000.0, 4800));
    const Samples out = filtered(in);
    const std::size_t burst = 32000;
    const double ratio = rms(out, burst + 2400, burst + 4800) / rms(in, burst + 2400, burst + 4800);
    CHECK(ratio > 0.85);
}

TEST_CASE("Chunked filtering matches a single call") {
    Samples input = sine(800.0, 8000.0, 16000);
    const Samples hiss = noise(1500.0, 16000);
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = static_cast<std::int16_t>(input[i] + hiss[i]);
    }
    const Samples expected = filtered(input);

    AudioFilter filter;
    filter.reset();
    Samples actual = input;
    const std::size_t sizes[] = {1, 7, 160, 3, 512, 1024, 33};
    std::size_t pos = 0, k = 0;
    while (pos < actual.size()) {
        const std::size_t n = std::min(sizes[k++ % 7], actual.size() - pos);
        filter.process(actual.data() + pos, n);
        pos += n;
    }
    CHECK(actual == expected);
}

TEST_CASE("Reset restores initial filter state") {
    const Samples input = concat(sine(1000.0, 15000.0, 4000), noise(200.0, 4000));
    AudioFilter filter;
    filter.reset();
    Samples first = input;
    filter.process(first.data(), first.size());

    filter.reset();
    Samples second = input;
    filter.process(second.data(), second.size());
    CHECK(first == second);
}

TEST_CASE("Fresh filter behaves like a reset filter") {
    // The default member initializers must match what reset() assigns.
    const Samples input = sine(1000.0, 15000.0, 4000);
    AudioFilter fresh;
    Samples a = input;
    fresh.process(a.data(), a.size());
    CHECK(a == filtered(input));
}

TEST_CASE("Empty and null inputs are no-ops") {
    const Samples input = sine(1000.0, 15000.0, 2000);
    const Samples expected = filtered(input);

    AudioFilter filter;
    filter.reset();
    Samples buffer = input;
    filter.process(nullptr, 0);
    filter.process(buffer.data(), 0);
    filter.process(nullptr, 10);  // must not crash or touch state
    filter.process(buffer.data(), buffer.size());
    CHECK(buffer == expected);
}

TEST_CASE("Filtering stays within the sample buffer") {
    constexpr std::int16_t kCanary = 12345;
    Samples buffer(1002, kCanary);
    const Samples tone = sine(1000.0, 10000.0, 1000);
    for (std::size_t i = 0; i < tone.size(); ++i) {
        buffer[i + 1] = tone[i];
    }
    AudioFilter filter;
    filter.reset();
    filter.process(buffer.data() + 1, 1000);
    CHECK(buffer.front() == kCanary);
    CHECK(buffer.back() == kCanary);
}

TEST_CASE("Silence stays silent") {
    const Samples out = filtered(Samples(4000, 0));
    for (auto s : out) {
        CHECK(s == 0);
    }
}

} // namespace
