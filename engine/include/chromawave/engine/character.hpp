#pragma once
// Character (WP-12, docs/CHARACTER.md): settings layered on the clean oscillator.
// Every default is the clean value, and a voice whose settings are all clean plays the
// WP-11 oscillator unchanged. The oscillator code that uses these lives in engine.hpp;
// this header holds the settings, the seeded random numbers and the built-in tables.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace chromawave::engine {

enum class StartPhase { Reset, Free, Random };
enum class Wavetable { None, Harmonic, Odd };

struct Character {
    std::uint32_t seed = 0;
    StartPhase startPhase = StartPhase::Reset;
    float startPhaseAmount = 1.0f;   // Random: spread, in cycles (0-1)
    float driftCents = 0.0f;         // wander, +- cents (0-50)
    float driftOffsetCents = 0.0f;   // fixed per-voice offset, +- cents (0-50)
    float driftRateHz = 0.5f;        // wander rate (0.01-20 Hz)
    float pulseWidth = 0.5f;         // square duty (0.05-0.95)
    int unisonVoices = 1;            // 1-8
    float unisonDetuneCents = 0.0f;  // outermost voices at +- this (0-100)
    float unisonSpread = 0.0f;       // stereo spread (0-1)
    float shape = 0.0f;              // edge softening (0-1)
    float syncRatio = 1.0f;          // slave / master frequency (1-16)
    float drive = 0.0f;              // saturation (0-1)
    Wavetable wavetable = Wavetable::None;
    float wavePosition = 0.0f;       // 0-1

    // True when any setting differs from the clean oscillator. Parameters that only
    // matter together with another (seed, rate, spread, the random spread, position)
    // do not count on their own.
    bool active() const {
        return startPhase != StartPhase::Reset || driftCents > 0.0f || driftOffsetCents > 0.0f ||
               pulseWidth != 0.5f || unisonVoices > 1 || shape > 0.0f || syncRatio != 1.0f ||
               drive > 0.0f || wavetable != Wavetable::None;
    }
};

inline constexpr int kMaxUnison = 8;

namespace character {

// Seeded per voice and per note (CHARACTER.md principle 2): murmur3's finaliser mixes
// the preset seed, the note's serial number and the unison index into a xorshift32 state.
inline std::uint32_t mix(std::uint32_t h) {
    h ^= h >> 16; h *= 0x85EBCA6Bu;
    h ^= h >> 13; h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return h;
}

struct Rng {
    std::uint32_t s = 1;
    static Rng seeded(std::uint32_t seed, std::uint64_t serial, int index) {
        Rng r;
        r.s = mix(seed ^ mix(static_cast<std::uint32_t>(serial) ^ mix(static_cast<std::uint32_t>(serial >> 32))) ^
                  mix(0x9E3779B9u * static_cast<std::uint32_t>(index + 1)));
        if (r.s == 0) r.s = 1;
        return r;
    }
    std::uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    double unit() { return static_cast<double>(next()) / 4294967296.0; }   // [0, 1)
    double signedUnit() { return 2.0 * unit() - 1.0; }                     // [-1, 1)
};

// Built-in wavetables (ours, CHARACTER.md §8). kFrames frames at positions f / (kFrames-1);
// each frame stored at kLevels band limits, the highest harmonic of level L being
// kMaxHarmonic[L]. Frames are scaled so level 0 peaks at 1.
class Tables {
public:
    static constexpr int kSize = 1024;
    static constexpr int kFrames = 33;
    static constexpr int kLevels = 9;
    static constexpr int kMaxHarmonic[kLevels] = {511, 255, 127, 63, 31, 15, 7, 3, 1};

    // Allocates; not for the audio thread.
    void build(Wavetable w) {
        type_ = w;
        data_.clear();
        if (w == Wavetable::None) return;
        data_.assign(static_cast<std::size_t>(kFrames * kLevels * (kSize + 1)), 0.0f);
        std::vector<double> sine(kSize), frame(kSize);
        for (int j = 0; j < kSize; ++j) sine[static_cast<std::size_t>(j)] = std::sin(2.0 * 3.14159265358979323846 * j / kSize);
        for (int f = 0; f < kFrames; ++f) {
            const double p = static_cast<double>(f) / (kFrames - 1);
            double scale = 1.0;
            for (int L = 0; L < kLevels; ++L) {
                std::fill(frame.begin(), frame.end(), 0.0);
                for (int n = 1; n <= kMaxHarmonic[L]; ++n) {
                    const double a = amplitude(w, n, p);
                    if (a == 0.0) continue;
                    for (int j = 0; j < kSize; ++j)
                        frame[static_cast<std::size_t>(j)] += a * sine[static_cast<std::size_t>((n * j) & (kSize - 1))];
                }
                if (L == 0) {
                    double peak = 0.0;
                    for (double v : frame) peak = std::max(peak, std::fabs(v));
                    scale = peak > 0.0 ? 1.0 / peak : 1.0;
                }
                float* out = at(f, L);
                for (int j = 0; j < kSize; ++j) out[j] = static_cast<float>(frame[static_cast<std::size_t>(j)] * scale);
                out[kSize] = out[0];   // guard sample for interpolation
            }
        }
    }

    Wavetable type() const { return type_; }
    bool empty() const { return data_.empty(); }

    // Harmonic n's amplitude at position p (ours): p^(n-1) / n, all harmonics for
    // Harmonic, odd ones for Odd. Position 0 is a sine; 1 has a saw's or a square's
    // 1/n series.
    static double amplitude(Wavetable w, int n, double p) {
        if (w == Wavetable::Odd && n % 2 == 0) return 0.0;
        return std::pow(p, n - 1) / n;
    }

    // Level whose harmonics all lie below Nyquist at dt cycles per sample.
    static int level(double dt) {
        for (int L = 0; L < kLevels; ++L)
            if (kMaxHarmonic[L] * dt < 0.5) return L;
        return kLevels - 1;
    }

    // Value (and slope per cycle) at phase t in [0, 1), position 0-1. Never allocates.
    double value(double t, double dt, double pos, double* slope = nullptr) const {
        const int L = level(dt);
        const double fp = std::clamp(pos, 0.0, 1.0) * (kFrames - 1);
        const int f0 = std::min(static_cast<int>(fp), kFrames - 2);
        const double ff = fp - f0;
        const double x = t * kSize;
        const int i = std::min(static_cast<int>(x), kSize - 1);
        const double fr = x - i;
        const float* a = at(f0, L);
        const float* b = at(f0 + 1, L);
        const double a0 = a[i] + ff * (b[i] - a[i]);
        const double a1 = a[i + 1] + ff * (b[i + 1] - a[i + 1]);
        if (slope) *slope = (a1 - a0) * kSize;
        return a0 + fr * (a1 - a0);
    }

private:
    float* at(int f, int L) { return data_.data() + static_cast<std::size_t>((f * kLevels + L) * (kSize + 1)); }
    const float* at(int f, int L) const {
        return data_.data() + static_cast<std::size_t>((f * kLevels + L) * (kSize + 1));
    }
    Wavetable type_ = Wavetable::None;
    std::vector<float> data_;
};

}  // namespace character
}  // namespace chromawave::engine
