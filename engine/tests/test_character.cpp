// WP-12: character on top of the clean oscillator (docs/CHARACTER.md).
//
// Expected values come from outside the implementation: amount 0 is compared with the
// untouched clean oscillator sample for sample; frequencies from cents
// (f * 2^(c/1200)); duty cycles and edge widths from the definitions in CHARACTER.md;
// spectra from the additive recipes of the built-in tables; tanh for drive; naive
// (aliasing) versions of each waveform computed here as the reference the band-limited
// one must beat; and the pressure recorded in captures/002_slide_glide.jsonl.
#include "chromawave/engine/engine.hpp"
#include "chromawave/input.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <new>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace chromawave;
using namespace chromawave::engine;

// --- allocation counter: noteEvent() and render() must not allocate (CHARACTER.md principle 4)
static std::atomic<bool> g_countAllocs{false};
static std::atomic<int> g_allocs{0};
void* operator new(std::size_t n) {
    if (g_countAllocs) ++g_allocs;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++checks;                                                            \
        if (!(cond)) {                                                       \
            ++failures;                                                      \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

static constexpr double kRate = 48000.0;
static constexpr double kPi = 3.14159265358979323846;

static double hzOf(double midi) { return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0); }
static double cents(double hz, double ref) { return 1200.0 * std::log2(hz / ref); }

static NoteEvent noteOn(int id, double pitch, float velocity = 1.0f) {
    NoteEvent e; e.id = id; e.pitch = pitch; e.velocity = velocity; return e;
}
static NoteEvent noteOff(int id, double pitch, float lift = 0.5f) {
    NoteEvent e; e.kind = NoteKind::Off; e.id = id; e.pitch = pitch; e.lift = lift; return e;
}
static NoteEvent bend(int id, double pitch, float semis) {
    NoteEvent e; e.kind = NoteKind::Update; e.id = id; e.pitch = pitch; e.bendSemis = semis; return e;
}
static NoteEvent pressure(int id, double pitch, float p) {
    NoteEvent e; e.kind = NoteKind::Update; e.id = id; e.pitch = pitch; e.pressure = p; return e;
}

// amp_veltrack=0: velocity does not scale the level, so levels compare with the ideal waves.
static sfz::Instrument gen(const std::string& name, const std::string& extra = "") {
    return sfz::parse("<region> sample=" + name + " amp_veltrack=0 " + extra + "\n");
}

struct Stereo { std::vector<float> l, r; };

struct Setup {
    Character character;
    ExpressionMap map;
    std::optional<float> press;     // sent after the note-on
    std::optional<float> bendSemis; // sent after the note-on
};

static Stereo playStereo(const sfz::Instrument& in, double pitch, int frames, const Setup& s = {}) {
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    eng.setCharacter(s.character);
    eng.setExpression(s.map);
    eng.noteEvent(noteOn(1, pitch));
    if (s.press) eng.noteEvent(pressure(1, pitch, *s.press));
    if (s.bendSemis) eng.noteEvent(bend(1, pitch, *s.bendSemis));
    Stereo out{std::vector<float>(static_cast<std::size_t>(frames)), std::vector<float>(static_cast<std::size_t>(frames))};
    eng.render(out.l.data(), out.r.data(), frames);
    return out;
}
static std::vector<float> play(const sfz::Instrument& in, double pitch, int frames, const Setup& s = {}) {
    return playStereo(in, pitch, frames, s).l;
}

// Frequency from rising zero crossings, interpolated, between the first and last.
static double measureHz(const std::vector<float>& x, std::size_t from = 0, std::size_t to = 0) {
    if (to == 0 || to > x.size()) to = x.size();
    double first = -1, last = -1;
    int n = 0;
    for (std::size_t i = from + 1; i < to; ++i) {
        if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
            double t = (i - 1) + x[i - 1] / (x[i - 1] - x[i]);
            if (first < 0) first = t; else ++n;
            last = t;
        }
    }
    if (n == 0) return 0.0;
    return n * kRate / (last - first);
}

static double rms(const std::vector<float>& x, std::size_t from = 0) {
    double s = 0;
    for (std::size_t i = from; i < x.size(); ++i) s += double(x[i]) * x[i];
    return std::sqrt(s / double(x.size() - from));
}

static double maxAbsDiff(const std::vector<float>& a, const std::vector<float>& b, std::size_t from = 0) {
    double m = 0;
    for (std::size_t i = from; i < std::min(a.size(), b.size()); ++i) m = std::max(m, std::fabs(double(a[i]) - b[i]));
    return m;
}

static void fft(std::vector<std::complex<double>>& a) {
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2 * kPi / double(len);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (std::size_t k = 0; k < len / 2; ++k) {
                auto u = a[i + k], v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
}

// Bin-aligned test tone, as in test_osc: kCycles periods in kN samples, so harmonics
// land on multiples of kCycles and anything else is aliasing.
static constexpr std::size_t kN = 32768;
static constexpr std::size_t kCycles = 2000;   // 2929.7 Hz
static double binPitch(std::size_t cycles) {
    return 69 + 12 * std::log2(kRate * double(cycles) / kN / 440.0);
}

static std::vector<std::complex<double>> spectrum(const std::vector<float>& x, std::size_t from) {
    std::vector<std::complex<double>> a(kN);
    for (std::size_t i = 0; i < kN; ++i) a[i] = x[from + i];
    fft(a);
    return a;
}

static double aliasDb(const std::vector<float>& x, std::size_t from, std::size_t cycles = kCycles) {
    auto a = spectrum(x, from);
    double harm = 0, alias = 0;
    for (std::size_t b = 1; b < kN / 2; ++b) (b % cycles == 0 ? harm : alias) += std::norm(a[b]);
    return 10 * std::log10(alias / harm);
}

// Spectral peaks of a Hann-windowed block, parabolically interpolated, at least
// `floorDb` below the largest.
static std::vector<double> peaksHz(const std::vector<float>& x, std::size_t from, std::size_t n, double floorDb = -20) {
    std::vector<std::complex<double>> a(n);
    for (std::size_t i = 0; i < n; ++i)
        a[i] = x[from + i] * (0.5 - 0.5 * std::cos(2 * kPi * double(i) / double(n)));
    fft(a);
    std::vector<double> mag(n / 2);
    double top = 0;
    for (std::size_t b = 0; b < n / 2; ++b) { mag[b] = std::abs(a[b]); top = std::max(top, mag[b]); }
    std::vector<double> out;
    const double floor = top * std::pow(10.0, floorDb / 20);
    for (std::size_t b = 2; b + 2 < n / 2; ++b) {
        if (mag[b] < floor || mag[b] < mag[b - 1] || mag[b] <= mag[b + 1]) continue;
        const double l = std::log(mag[b - 1]), c = std::log(mag[b]), r = std::log(mag[b + 1]);
        const double d = 0.5 * (l - r) / (l - 2 * c + r);
        out.push_back((double(b) + d) * kRate / double(n));
    }
    return out;
}

static std::uint64_t hashOf(const std::vector<float>& a, const std::vector<float>& b) {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto* v : {&a, &b})
        for (float f : *v) {
            std::uint32_t bits;
            std::memcpy(&bits, &f, 4);
            for (int k = 0; k < 4; ++k) { h ^= (bits >> (8 * k)) & 0xFFu; h *= 1099511628211ull; }
        }
    return h;
}

// --- 0. amount 0 is the clean oscillator --------------------------------------------

// A chord with pressure, bend and release, rendered in blocks.
static Stereo scenario(Engine& eng) {
    Stereo out;
    float l[512], r[512];
    auto run = [&](int blocks) {
        for (int i = 0; i < blocks; ++i) {
            eng.render(l, r, 512);
            out.l.insert(out.l.end(), l, l + 512);
            out.r.insert(out.r.end(), r, r + 512);
        }
    };
    const double pitches[] = {48, 55, 60, 64.5, 71};
    for (int i = 0; i < 5; ++i) { eng.noteEvent(noteOn(i, pitches[i], 0.4f + 0.1f * i)); run(3); }
    for (int i = 0; i < 5; ++i) eng.noteEvent(pressure(i, pitches[i], 0.2f * i));
    run(10);
    for (int i = 0; i < 5; ++i) eng.noteEvent(bend(i, pitches[i], 0.5f * (i - 2)));
    run(10);
    for (int i = 0; i < 5; ++i) { eng.noteEvent(noteOff(i, pitches[i], 0.3f)); run(2); }
    run(10);
    return out;
}

static Stereo renderScenario(const sfz::Instrument& in, const Character* c, const ExpressionMap& m) {
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    if (c) eng.setCharacter(*c);
    eng.setExpression(m);
    return scenario(eng);
}

// Every character setting at its neutral value, but with the other parameters (seed,
// rate, spread, ...) set to something else: still the clean output, bit for bit.
static Character neutralButBusy() {
    Character c;
    c.seed = 12345;
    c.startPhase = StartPhase::Reset;
    c.startPhaseAmount = 0.7f;
    c.driftCents = 0; c.driftOffsetCents = 0; c.driftRateHz = 3.0f;
    c.pulseWidth = 0.5f;
    c.unisonVoices = 1; c.unisonDetuneCents = 25; c.unisonSpread = 1.0f;
    c.shape = 0; c.syncRatio = 1; c.drive = 0;
    c.wavetable = Wavetable::None; c.wavePosition = 0.6f;
    return c;
}

static void testAmountZeroIsClean() {
    const Target oscTargets[] = {Target::OscDrift, Target::OscPulseWidth, Target::OscUnisonDetune,
                                 Target::OscShape, Target::OscSync, Target::OscDrive, Target::OscWavePosition};
    int compared = 0, differ = 0;
    for (const char* g : {"*sine", "*saw", "*square", "*triangle", "*noise"}) {
        auto in = sfz::parse(std::string("<region> sample=") + g + " ampeg_release=0.05\n");
        ExpressionMap base;
        base.press = Mapping{Target::FilterCutoff, 2.0f, Curve::Linear, 800.0f};
        const Stereo clean = renderScenario(in, nullptr, base);
        const std::uint64_t want = hashOf(clean.l, clean.r);
        CHECK(rms(clean.l) > 0.01);

        // Default character, and neutral character with busy side parameters.
        const Character def;
        const Character busy = neutralButBusy();
        for (const Character* c : {&def, &busy}) {
            const Stereo s = renderScenario(in, c, base);
            ++compared;
            if (hashOf(s.l, s.r) != want) { ++differ; std::printf("  %s: neutral character differs\n", g); }
        }
        // Expression mapped to character targets but contributing nothing: slide is never
        // sent (no value: target stays at base) and lift's amount is 0.
        ExpressionMap m = base;
        m.slide = Mapping{Target::OscPulseWidth, 0.4f, Curve::Linear, std::nullopt};
        m.lift = Mapping{Target::OscShape, 0.0f, Curve::Linear, std::nullopt};
        {
            const Stereo s = renderScenario(in, &busy, m);
            ++compared;
            if (hashOf(s.l, s.r) != want) { ++differ; std::printf("  %s: unsent expression differs\n", g); }
        }
        // Pressure is sent, mapped to each character target with amount 0.
        ExpressionMap none;   // press unmapped
        const Stereo dry = renderScenario(in, nullptr, none);
        for (Target t : oscTargets) {
            ExpressionMap p;
            p.press = Mapping{t, 0.0f, Curve::Linear, std::nullopt};
            const Stereo s = renderScenario(in, &busy, p);
            ++compared;
            if (hashOf(s.l, s.r) != hashOf(dry.l, dry.r)) {
                ++differ;
                std::printf("  %s: press -> target %d at amount 0 differs\n", g, static_cast<int>(t));
            }
        }
    }
    std::printf("  amount 0: %d renders compared with the clean oscillator, %d differ\n", compared, differ);
    CHECK(compared == 50);
    CHECK(differ == 0);
}

// Character is an oscillator feature: sample voices play exactly as before.
static void testSamplesUntouched() {
    auto in = sfz::parse("<region> sample=a.wav pitch_keycenter=60 amp_veltrack=0\n");
    sample::SampleData s;
    s.sampleRate = 48000; s.channels = 1; s.frames = 48000;
    for (std::uint64_t i = 0; i < s.frames; ++i) s.samples.push_back(float(std::sin(2 * kPi * 330.0 * double(i) / 48000.0)));
    in.samples.push_back(s);
    in.samplePaths.push_back("a.wav");
    in.regions[0].sampleIndex = 0;
    in.regions[0].loopMode = sfz::LoopMode::NoLoop;
    Setup busy;
    busy.character.startPhase = StartPhase::Random;
    busy.character.driftCents = 10; busy.character.driftOffsetCents = 10;
    busy.character.unisonVoices = 4; busy.character.unisonDetuneCents = 30;
    busy.character.drive = 0.8f; busy.character.syncRatio = 2.0f;
    auto clean = play(in, 62, 24000), withChar = play(in, 62, 24000, busy);
    CHECK(rms(clean) > 0.5);
    CHECK(clean == withChar);
}

// --- 1. start phase --------------------------------------------------------------------

// Phase (cycles) of a unit sine from its first two samples.
static double sinePhase(const std::vector<float>& y, double hz) {
    const double w = 2 * kPi * hz / kRate;
    const double c = (y[1] - y[0] * std::cos(w)) / std::sin(w);
    double p = std::atan2(double(y[0]), c) / (2 * kPi);
    return p < 0 ? p + 1 : p;
}

// Plays `count` notes one after another in one engine and returns each note's start phase.
static std::vector<double> startPhases(const Character& c, int count, double pitch = 69) {
    auto in = gen("*sine", "ampeg_release=0");
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    eng.setCharacter(c);
    std::vector<double> out;
    std::vector<float> l(64), r(64);
    for (int i = 0; i < count; ++i) {
        eng.noteEvent(noteOn(i, pitch));
        eng.render(l.data(), r.data(), 64);
        out.push_back(sinePhase(l, hzOf(pitch)));
        eng.noteEvent(noteOff(i, pitch));
        eng.render(l.data(), r.data(), 64);
        eng.render(l.data(), r.data(), 64);   // silent again: only the next note sounds
    }
    return out;
}

static void testStartPhase() {
    Character reset;
    for (double p : startPhases(reset, 4)) CHECK(std::fabs(p) < 1e-6 || std::fabs(p - 1) < 1e-6);

    Character rnd;
    rnd.startPhase = StartPhase::Random;
    rnd.seed = 7;
    auto a = startPhases(rnd, 32);
    double lo = 1, hi = 0;
    std::set<long> distinct;
    for (double p : a) { lo = std::min(lo, p); hi = std::max(hi, p); distinct.insert(std::lround(p * 1000)); }
    std::printf("  random start phase: 32 notes span %.3f..%.3f cycles, %zu distinct\n", lo, hi, distinct.size());
    CHECK(distinct.size() == 32);
    CHECK(hi - lo > 0.8);
    CHECK(startPhases(rnd, 32) == a);           // repeats: seeded, per note, not per run
    Character other = rnd;
    other.seed = 8;
    CHECK(startPhases(other, 32) != a);
    // amount limits the spread to a fraction of a cycle.
    Character quarter = rnd;
    quarter.startPhaseAmount = 0.25f;
    bool inside = true;
    for (double p : startPhases(quarter, 32)) inside = inside && p >= 0 && p < 0.25 + 1e-6;
    CHECK(inside);

    // Free-running: each note joins an oscillator that has run since the engine started.
    Character fr;
    fr.startPhase = StartPhase::Free;
    auto in = gen("*sine");
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    eng.setCharacter(fr);
    std::vector<float> l(4000), r(4000);
    eng.render(l.data(), r.data(), 1000);
    eng.noteEvent(noteOn(1, 69));
    eng.render(l.data(), r.data(), 200);
    double err = 0;
    for (int i = 0; i < 200; ++i) err = std::max(err, std::fabs(l[i] - std::sin(2 * kPi * 440.0 * (1000 + i) / kRate)));
    eng.render(l.data(), r.data(), 3137);   // first note keeps going
    eng.noteEvent(noteOn(2, 76));           // second note starts at frame 4337
    std::vector<float> l2(200), r2(200);
    Engine ref;                              // the first note alone, for subtraction
    ref.prepare(kRate, 4);
    ref.setInstrument(&in);
    ref.setCharacter(fr);
    std::vector<float> rl(4537), rr(4537);
    ref.render(rl.data(), rr.data(), 1000);
    ref.noteEvent(noteOn(1, 69));
    ref.render(rl.data(), rr.data(), 3337);
    eng.render(l2.data(), r2.data(), 200);
    ref.render(rl.data(), rr.data(), 200);
    double err2 = 0;
    for (int i = 0; i < 200; ++i)
        err2 = std::max(err2, std::fabs((l2[i] - rl[i]) - std::sin(2 * kPi * hzOf(76) * (4337 + i) / kRate)));
    std::printf("  free-running phase: error %.2g (first note), %.2g (second)\n", err, err2);
    CHECK(err < 1e-5);
    CHECK(err2 < 1e-5);
}

// --- 2. drift ------------------------------------------------------------------------------

static void testDrift() {
    auto in = gen("*sine", "ampeg_release=0");
    // Fixed per-voice offset: each note is detuned by a constant within +-offset.
    Character off;
    off.driftOffsetCents = 10;
    off.seed = 3;
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    eng.setCharacter(off);
    std::vector<float> l(48000), r(48000);
    double lo = 1e9, hi = -1e9, steady = 0;
    for (int i = 0; i < 24; ++i) {
        eng.noteEvent(noteOn(i, 69));
        eng.render(l.data(), r.data(), 48000);
        const double c = cents(measureHz(l, 0, 24000), 440.0), c2 = cents(measureHz(l, 24000), 440.0);
        lo = std::min(lo, c); hi = std::max(hi, c);
        steady = std::max(steady, std::fabs(c - c2));
        eng.noteEvent(noteOff(i, 69));
        eng.render(l.data(), r.data(), 256);
    }
    std::printf("  drift offset 10 cents: 24 notes span %.2f..%.2f cents, steady within %.4f\n", lo, hi, steady);
    CHECK(lo >= -10.02 && hi <= 10.02);
    CHECK(hi - lo > 8.0);
    CHECK(steady < 0.01);

    // Wander: slow, bounded by its amount, and moving.
    Character wan;
    wan.driftCents = 8;
    wan.driftRateHz = 1.0f;
    wan.seed = 11;
    Setup s;
    s.character = wan;
    auto y = play(in, 69, 480000, s);   // 10 s
    std::vector<double> win;
    for (std::size_t w = 0; w + 12000 <= y.size(); w += 12000) win.push_back(cents(measureHz(y, w, w + 12000), 440.0));
    double wlo = 1e9, whi = -1e9, step = 0;
    for (std::size_t i = 0; i < win.size(); ++i) {
        wlo = std::min(wlo, win[i]); whi = std::max(whi, win[i]);
        if (i) step = std::max(step, std::fabs(win[i] - win[i - 1]));
    }
    std::printf("  drift 8 cents at 1 Hz: 0.25 s windows span %.2f..%.2f cents, largest step %.2f\n", wlo, whi, step);
    CHECK(wlo >= -8.05 && whi <= 8.05);
    CHECK(whi - wlo > 4.0);
    CHECK(step < 6.5);   // smoothstep wander: slope <= 1.5 * 2 * amount * rate = 24 cents/s
    CHECK(play(in, 69, 48000, s) == std::vector<float>(y.begin(), y.begin() + 48000));   // deterministic

    // Expression: pressure sets the wander amount (press -> osc.drift).
    Setup e;
    e.character.driftRateHz = 2.0f;
    e.map.press = Mapping{Target::OscDrift, 20.0f, Curve::Linear, std::nullopt};
    e.press = 0.0f;
    auto still = play(in, 69, 96000, e);
    CHECK(std::fabs(cents(measureHz(still, 0, 48000), 440.0)) < 0.01);
    CHECK(std::fabs(cents(measureHz(still, 48000), 440.0)) < 0.01);
    e.press = 1.0f;
    auto moving = play(in, 69, 240000, e);
    double mlo = 1e9, mhi = -1e9;
    for (std::size_t w = 2400; w + 12000 <= moving.size(); w += 12000) {
        const double c = cents(measureHz(moving, w, w + 12000), 440.0);
        mlo = std::min(mlo, c); mhi = std::max(mhi, c);
    }
    std::printf("  press -> osc.drift (20 cents): windows span %.2f..%.2f cents\n", mlo, mhi);
    CHECK(mhi - mlo > 4.0 && mlo >= -20.05 && mhi <= 20.05);
}

// --- 3. pulse width ------------------------------------------------------------------

static double duty(const std::vector<float>& y, std::size_t from) {
    std::size_t hi = 0;
    for (std::size_t i = from; i < y.size(); ++i) hi += y[i] > 0.0f;
    return double(hi) / double(y.size() - from);
}
static double mean(const std::vector<float>& y, std::size_t from = 0) {
    double s = 0;
    for (std::size_t i = from; i < y.size(); ++i) s += y[i];
    return s / double(y.size() - from);
}

static void testPulseWidth() {
    auto sq = gen("*square", "pitch_keycenter=31");   // ~49 Hz: ~980 samples per cycle
    const double period = kRate / hzOf(31);
    // 48000 frames = 49.0 cycles; measure over whole cycles.
    const std::size_t whole = static_cast<std::size_t>(std::floor(49 * period));
    for (float w : {0.05f, 0.1f, 0.25f, 0.5f, 0.75f, 0.95f}) {
        Setup s;
        s.character.pulseWidth = w;
        auto y = play(sq, 31, 48000, s);
        y.resize(whole);
        const double d = duty(y, 0), m = mean(y);
        std::printf("  pulse width %.2f: duty %.4f, mean %.4f (want %.4f)\n", w, d, m, 2.0 * w - 1);
        CHECK(std::fabs(d - w) < 0.002);
        CHECK(std::fabs(m - (2.0 * w - 1)) < 0.005);
    }
    // Band-limited: aliasing well below a naive pulse of the same width.
    const double hz = kRate * kCycles / kN;
    Setup q;
    q.character.pulseWidth = 0.25f;
    auto out = play(gen("*square"), binPitch(kCycles), int(4800 + kN), q);
    std::vector<float> naive(4800 + kN);
    for (std::size_t i = 0; i < naive.size(); ++i) naive[i] = std::fmod(i * hz / kRate, 1.0) < 0.25 ? 1.0f : -1.0f;
    const double ours = aliasDb(out, 4800), ref = aliasDb(naive, 4800);
    std::printf("  pulse 0.25 at %.1f Hz: aliasing %.1f dB, naive %.1f dB\n", hz, ours, ref);
    CHECK(ours < ref - 10.0);

    // Expression: press -> osc.pulse_width, width = base + amount * x, clamped 0.05-0.95.
    Setup e;
    e.map.press = Mapping{Target::OscPulseWidth, 0.4f, Curve::Linear, std::nullopt};
    e.press = 1.0f;
    auto y = play(sq, 31, 48000 + 2400, e);
    y.erase(y.begin(), y.begin() + 2400);   // the 5 ms ramp
    CHECK(std::fabs(duty(y, 0) - 0.9) < 0.003);
    e.character.pulseWidth = 0.8f;
    y = play(sq, 31, 48000 + 2400, e);
    y.erase(y.begin(), y.begin() + 2400);
    CHECK(std::fabs(duty(y, 0) - 0.95) < 0.003);
    // VoiceState reports the smoothed width.
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&sq);
    Character c;
    eng.setCharacter(c);
    eng.setExpression(e.map);
    eng.noteEvent(noteOn(1, 31));
    eng.noteEvent(pressure(1, 31, 0.5f));
    std::vector<float> l(4800), r(4800);
    eng.render(l.data(), r.data(), 4800);
    auto v = eng.voices();
    CHECK(v.size() == 1 && std::fabs(v[0].pulseWidth - 0.7f) < 1e-5f);
}

// --- 4. unison ----------------------------------------------------------------------

static bool peaksMatch(const std::vector<double>& got, const std::vector<double>& want, double tolHz) {
    if (got.size() != want.size()) return false;
    for (std::size_t i = 0; i < got.size(); ++i)
        if (std::fabs(got[i] - want[i]) > tolHz) return false;
    return true;
}

static void testUnison() {
    auto sine = gen("*sine");
    constexpr std::size_t n = 131072;   // 0.37 Hz bins
    auto check = [&](int voices, float detune, const Setup& base) {
        Setup s = base;
        s.character.unisonVoices = voices;
        s.character.unisonDetuneCents = detune;
        auto y = play(sine, 69, int(4800 + n), s);
        auto got = peaksHz(y, 4800, n);
        std::vector<double> want;
        for (int k = 0; k < voices; ++k)
            want.push_back(440.0 * std::pow(2.0, detune * (voices == 1 ? 0.0 : 2.0 * k / (voices - 1) - 1.0) / 1200.0));
        std::printf("  unison %d x %.0f cents: %zu peaks:", voices, detune, got.size());
        for (double g : got) std::printf(" %.2f", g);
        std::printf(" Hz\n");
        return peaksMatch(got, want, 0.05);
    };
    CHECK(check(3, 20, {}));
    CHECK(check(5, 30, {}));
    CHECK(check(2, 50, {}));

    // Stereo spread 1 with two voices: the low one hard left, the high one hard right.
    Setup sp;
    sp.character.unisonVoices = 2;
    sp.character.unisonDetuneCents = 10;
    sp.character.unisonSpread = 1.0f;
    auto st = playStereo(sine, 69, 96000, sp);
    const double fl = measureHz(st.l, 2400), fr = measureHz(st.r, 2400);
    std::printf("  spread 1: left %.3f Hz (want %.3f), right %.3f Hz (want %.3f)\n",
                fl, 440.0 * std::pow(2.0, -10 / 1200.0), fr, 440.0 * std::pow(2.0, 10 / 1200.0));
    CHECK(std::fabs(fl - 440.0 * std::pow(2.0, -10 / 1200.0)) < 0.01);
    CHECK(std::fabs(fr - 440.0 * std::pow(2.0, 10 / 1200.0)) < 0.01);
    // Spread 0: both channels carry the same mix.
    sp.character.unisonSpread = 0.0f;
    auto mono = playStereo(sine, 69, 4800, sp);
    CHECK(mono.l == mono.r);

    // Level: N detuned voices sum to about the level of one (1/sqrt(N), ours).
    Setup lv;
    lv.character.unisonVoices = 4;
    lv.character.unisonDetuneCents = 50;
    const double level = rms(play(sine, 69, 96000, lv));
    std::printf("  unison 4 x 50 cents: rms %.3f (one voice 0.707)\n", level);
    CHECK(std::fabs(level - 1 / std::sqrt(2.0)) < 0.08);

    // Unison voices have their own budget: one engine voice per note.
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&sine);
    Character c;
    c.unisonVoices = 8;
    c.unisonDetuneCents = 10;
    eng.setCharacter(c);
    for (int i = 0; i < 4; ++i) eng.noteEvent(noteOn(i, 60 + i));
    std::vector<float> l(4800), r(4800);
    eng.render(l.data(), r.data(), 4800);
    CHECK(eng.activeVoices() == 4);
    CHECK(rms(l) > 0.3);

    // Expression: press -> osc.unison_detune.
    Setup e;
    e.map.press = Mapping{Target::OscUnisonDetune, 20.0f, Curve::Linear, std::nullopt};
    e.press = 1.0f;
    Setup e2 = e;
    e2.character.unisonVoices = 3;
    auto y = play(sine, 69, int(4800 + n), e2);
    CHECK(peaksMatch(peaksHz(y, 4800, n),
                     {440.0 * std::pow(2.0, -20 / 1200.0), 440.0, 440.0 * std::pow(2.0, 20 / 1200.0)}, 0.05));
    e2.press.reset();   // no pressure: detune stays at base 0, the three voices coincide
    y = play(sine, 69, int(4800 + n), e2);
    CHECK(peaksMatch(peaksHz(y, 4800, n), {440.0}, 0.05));
}

// --- 5. waveform shape ----------------------------------------------------------------

static double fallingFraction(const std::vector<float>& y, std::size_t from) {
    std::size_t f = 0;
    for (std::size_t i = from + 1; i < y.size(); ++i) f += y[i] < y[i - 1];
    return double(f) / double(y.size() - from - 1);
}
static double edgeFraction(const std::vector<float>& y, std::size_t from, float band) {
    std::size_t f = 0;
    for (std::size_t i = from; i < y.size(); ++i) f += std::fabs(y[i]) < band;
    return double(f) / double(y.size() - from);
}

static void testShape() {
    auto saw = gen("*saw", "pitch_keycenter=31");
    const double period = kRate / hzOf(31);
    const std::size_t whole = static_cast<std::size_t>(std::floor(49 * period));
    // Saw: the falling edge takes d = shape / 2 of a cycle.
    for (float s : {0.0f, 0.1f, 0.4f, 1.0f}) {
        Setup st;
        st.character.shape = s;
        auto y = play(saw, 31, 48000, st);
        y.resize(whole);
        const double f = fallingFraction(y, 0);
        std::printf("  saw shape %.1f: falling %.4f of the cycle (want %.4f)\n", s, f, s / 2.0);
        CHECK(std::fabs(f - s / 2.0) < 0.004);   // the clean edge itself spans ~2 samples a cycle
    }
    // At shape 1 the saw is a triangle (rising from -1 at phase 0).
    Setup tri;
    tri.character.shape = 1.0f;
    auto y = play(saw, 31, 48000, tri);
    double err = 0;
    for (std::size_t i = 0; i < y.size(); ++i) {
        const double t = std::fmod(i * hzOf(31) / kRate, 1.0);
        err += std::pow(y[i] - (t < 0.5 ? 4 * t - 1 : 3 - 4 * t), 2);
    }
    err = std::sqrt(err / double(y.size()));
    CHECK(err < 0.01);
    CHECK(std::fabs(rms(y) - 1 / std::sqrt(3.0)) < 0.01);

    // Square: each edge takes d = shape * min(w, 1 - w) of a cycle, centred on the clean
    // edge, so the duty cycle is unchanged.
    auto sq = gen("*square", "pitch_keycenter=31");
    struct Case { float w, s; };
    for (const Case c : {Case{0.5f, 0.2f}, Case{0.25f, 0.5f}, Case{0.5f, 1.0f}}) {
        Setup st;
        st.character.pulseWidth = c.w;
        st.character.shape = c.s;
        auto q = play(sq, 31, 48000, st);
        q.resize(whole);
        const double d = c.s * std::min(c.w, 1 - c.w);
        const double between = edgeFraction(q, 0, 0.9f), want = 2 * d * 0.9;
        std::printf("  square w %.2f shape %.1f: duty %.4f, |y| < 0.9 for %.4f (want %.4f)\n",
                    c.w, c.s, duty(q, 0), between, want);
        CHECK(std::fabs(duty(q, 0) - c.w) < 0.002);
        CHECK(std::fabs(between - want) < 0.004);
    }
    // Centred: the shaped square crosses zero where the clean one has its edges, phase 0
    // and phase w.
    {
        Setup st;
        st.character.pulseWidth = 0.3f;
        auto clean = play(sq, 31, 48000, st);
        st.character.shape = 0.6f;
        auto soft = play(sq, 31, 48000, st);
        auto crossings = [](const std::vector<float>& y) {
            std::vector<double> c;
            for (std::size_t i = 1; i < y.size(); ++i)
                if ((y[i - 1] < 0.0f) != (y[i] < 0.0f)) c.push_back((i - 1) + y[i - 1] / (y[i - 1] - y[i]));
            return c;
        };
        auto a = crossings(clean), b = crossings(soft);
        double worst = a.size() == b.size() ? 0.0 : 1e9;
        for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) worst = std::max(worst, std::fabs(a[i] - b[i]));
        std::printf("  square w 0.30 shape 0.6: %zu zero crossings, worst offset from the clean edges %.3f samples\n",
                    b.size(), worst);
        CHECK(b.size() > 90 && worst < 0.5);
    }
    // Sine and triangle have no edges to soften: shape leaves them exactly as they are.
    for (const char* g : {"*sine", "*triangle"}) {
        Setup st;
        st.character.shape = 0.7f;
        CHECK(play(gen(g), 57, 9600, st) == play(gen(g), 57, 9600));
    }
    // Band-limited: a shaped saw aliases well below the naive shaped saw.
    const double hz = kRate * kCycles / kN;
    Setup st;
    st.character.shape = 0.2f;
    auto out = play(gen("*saw"), binPitch(kCycles), int(4800 + kN), st);
    std::vector<float> naive(4800 + kN);
    const double d = 0.1;
    for (std::size_t i = 0; i < naive.size(); ++i) {
        const double t = std::fmod(i * hz / kRate, 1.0);
        naive[i] = float(t < 1 - d ? -1 + 2 * t / (1 - d) : 1 - 2 * (t - (1 - d)) / d);
    }
    const double ours = aliasDb(out, 4800), ref = aliasDb(naive, 4800);
    std::printf("  saw shape 0.2 at %.1f Hz: aliasing %.1f dB, naive %.1f dB\n", hz, ours, ref);
    CHECK(ours < ref - 10.0);

    // Expression: press -> osc.shape.
    Setup e;
    e.map.press = Mapping{Target::OscShape, 1.0f, Curve::Linear, std::nullopt};
    e.press = 0.4f;
    auto p = play(saw, 31, 2400 + 48000, e);
    p.erase(p.begin(), p.begin() + 2400);
    p.resize(whole);
    CHECK(std::fabs(fallingFraction(p, 0) - 0.2) < 0.003);
}

// --- 6. hard sync -------------------------------------------------------------------

// Naive synced saw: the slave restarts at each master wrap, no band-limiting.
static double naiveWave(char g, double t) {
    switch (g) {
        case 'w': return 2 * t - 1;                              // saw
        case 'q': return t < 0.5 ? 1.0 : -1.0;                   // square
        case 't': return t < 0.5 ? 4 * t - 1 : 3 - 4 * t;        // triangle
        default: return std::sin(2 * kPi * t);                   // sine
    }
}
static std::vector<float> naiveSync(double hz, double ratio, std::size_t n, char g = 'w') {
    std::vector<float> y(n);
    double tm = 0, ts = 0;
    const double dtm = hz / kRate, dts = dtm * ratio;
    for (std::size_t i = 0; i < n; ++i) {
        y[i] = float(naiveWave(g, ts));
        tm += dtm; ts += dts;
        if (tm >= 1) { tm -= 1; ts = tm * ratio; }
        ts -= std::floor(ts);
    }
    return y;
}

static void testSync() {
    auto saw = gen("*saw");
    // Ratio 2: the slave restarts exactly where it would wrap anyway: a saw an octave up.
    Setup two;
    two.character.syncRatio = 2.0f;
    auto y = play(saw, 45, 48000, two), up = play(saw, 57, 48000);
    const double diff = maxAbsDiff(y, up, 4);
    std::printf("  sync ratio 2: max difference from the saw an octave up %.2g\n", diff);
    CHECK(diff < 1e-4);
    // The sound repeats at the master's period whatever the ratio.
    const double hz = kRate * kCycles / kN;
    Setup r25;
    r25.character.syncRatio = 2.5f;
    auto out = play(saw, binPitch(kCycles), int(4800 + kN), r25);
    auto naive = naiveSync(hz, 2.5, 4800 + kN);
    const double ours = aliasDb(out, 4800), ref = aliasDb(naive, 4800);
    std::printf("  sync ratio 2.5 at %.1f Hz: aliasing %.1f dB, naive %.1f dB\n", hz, ours, ref);
    CHECK(ours < ref - 10.0);
    // Square, triangle and sine slaves are band-limited too, each against its naive sync.
    struct W { const char* name; char g; };
    for (const W w : {W{"*square", 'q'}, W{"*triangle", 't'}, W{"*sine", 's'}}) {
        auto o = play(gen(w.name), binPitch(kCycles), int(4800 + kN), r25);
        const double db = aliasDb(o, 4800), nref = aliasDb(naiveSync(hz, 2.5, 4800 + kN, w.g), 4800);
        std::printf("  sync 2.5 %s: aliasing %.1f dB, naive %.1f dB\n", w.name, db, nref);
        CHECK(db < nref - 10.0);
    }

    // Expression: press -> osc.sync adds semitones to the ratio: ratio = base * 2^(amount * x / 12).
    Setup e;
    e.map.press = Mapping{Target::OscSync, 12.0f, Curve::Linear, std::nullopt};
    e.press = 1.0f;
    auto p = play(saw, 45, 48000, e);
    CHECK(maxAbsDiff(p, up, 2400) < 1e-3);
    e.press = 0.0f;   // ratio 1: the clean saw, exactly
    CHECK(play(saw, 45, 48000, e) == play(saw, 45, 48000));
    // Glide can drive the ratio instead of the pitch: x is the bend in semitones.
    Setup g;
    g.map.glide = Mapping{Target::OscSync, 1.0f, Curve::Linear, std::nullopt};
    g.bendSemis = 12.0f;
    auto b = play(saw, 45, 48000, g);
    CHECK(maxAbsDiff(b, up, 2400) < 1e-3);   // an octave of sync, the pitch unbent
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&saw);
    Character c;
    c.syncRatio = 1.5f;
    eng.setCharacter(c);
    eng.setExpression(e.map);
    eng.noteEvent(noteOn(1, 45));
    eng.noteEvent(pressure(1, 45, 0.5f));
    std::vector<float> l(4800), r(4800);
    eng.render(l.data(), r.data(), 4800);
    auto v = eng.voices();
    CHECK(v.size() == 1 && std::fabs(v[0].syncRatio - 1.5f * std::sqrt(2.0f)) < 1e-4f);
}

// --- 7. drive -----------------------------------------------------------------------

// f(x) = tanh(k x) / tanh(k) averaged along the line from x0 to x1 (Simpson's rule, 64
// steps): what the anti-aliased shaper is defined to output (CHARACTER.md §7).
static double meanDrive(double k, double x0, double x1) {
    auto f = [&](double x) { return std::tanh(k * x) / std::tanh(k); };
    double s = f(x0) + f(x1);
    for (int i = 1; i < 64; ++i) s += (i % 2 ? 4 : 2) * f(x0 + (x1 - x0) * i / 64.0);
    return s / (3.0 * 64.0);
}

static double driveError(const std::vector<float>& y, double k, double hz, std::size_t from) {
    double err = 0;
    for (std::size_t i = std::max<std::size_t>(from, 1); i < y.size(); ++i) {
        const double x0 = std::sin(2 * kPi * hz * double(i - 1) / kRate), x1 = std::sin(2 * kPi * hz * double(i) / kRate);
        err = std::max(err, std::fabs(y[i] - meanDrive(k, x0, x1)));
    }
    return err;
}

static void testDrive() {
    auto sine = gen("*sine", "pitch_keycenter=31");
    Setup s;
    s.character.drive = 0.5f;   // k = 10 * drive
    auto y = play(sine, 31, 48000, s);
    const double k = 5.0;
    double peak = 0, tanhErr = 0;
    for (std::size_t i = 1; i < y.size(); ++i) {   // sample 0 has no previous input
        peak = std::max(peak, std::fabs(double(y[i])));
        const double x = std::sin(2 * kPi * hzOf(31) * (double(i) - 0.5) / kRate);   // half a sample late
        tanhErr = std::max(tanhErr, std::fabs(y[i] - std::tanh(k * x) / std::tanh(k)));
    }
    const double err = driveError(y, k, hzOf(31), 1);
    std::printf("  drive 0.5 on a sine: error from the mean of tanh(5x)/tanh(5) %.2g, from tanh half a "
                "sample late %.2g, peak %.4f\n", err, tanhErr, peak);
    CHECK(err < 1e-6);
    CHECK(tanhErr < 2e-4);
    CHECK(peak <= 1.0 + 1e-6);
    // Level-dependent: small signals gain about k / tanh(k), the peak stays at 1.
    std::size_t at = 0;   // a sample where the (half-sample-late) input is about 0.1
    for (std::size_t i = 1; i < y.size() && !at; ++i)
        if (std::fabs(std::sin(2 * kPi * hzOf(31) * (double(i) - 0.5) / kRate) - 0.1) < 0.005) at = i;
    const double x = std::sin(2 * kPi * hzOf(31) * (double(at) - 0.5) / kRate);
    std::printf("  drive 0.5: gain %.3f at x = %.3f (tanh: %.3f), 1 at the peak\n", y[at] / x, x,
                std::tanh(k * x) / std::tanh(k) / x);
    CHECK(at > 0 && std::fabs(y[at] / x - std::tanh(k * x) / std::tanh(k) / x) < 0.01 && y[at] / x > 4.5);
    // Driven band-limited saw against a driven naive saw.
    const double hz = kRate * kCycles / kN;
    Setup d;
    d.character.drive = 0.3f;
    auto out = play(gen("*saw"), binPitch(kCycles), int(4800 + kN), d);
    std::vector<float> naive(4800 + kN);
    for (std::size_t i = 0; i < naive.size(); ++i)
        naive[i] = float(std::tanh(3.0 * (2 * std::fmod(i * hz / kRate, 1.0) - 1)) / std::tanh(3.0));
    const double ours = aliasDb(out, 4800), ref = aliasDb(naive, 4800);
    std::printf("  drive 0.3 saw at %.1f Hz: aliasing %.1f dB, naive %.1f dB\n", hz, ours, ref);
    CHECK(ours < ref - 10.0);
    // Noise is driven too; it stays within +-1.
    auto n = play(gen("*noise"), 60, 48000, d), clean = play(gen("*noise"), 60, 48000);
    double np = 0;
    for (float v : n) np = std::max(np, std::fabs(double(v)));
    CHECK(np <= 1.0 + 1e-6 && n != clean && rms(n) > rms(clean));
    // Expression: press -> osc.drive.
    Setup e;
    e.map.press = Mapping{Target::OscDrive, 1.0f, Curve::Linear, std::nullopt};
    e.press = 0.5f;
    auto p = play(sine, 31, 2400 + 48000, e);
    CHECK(driveError(p, k, hzOf(31), 2400) < 1e-6);
}

// --- 8. wavetables -------------------------------------------------------------------

static void testWavetable() {
    auto sine = gen("*sine");
    const std::size_t cyc = 200;   // 293 Hz: harmonics up to the 81st below Nyquist
    auto harmonics = [&](Wavetable t, float pos) {
        Setup s;
        s.character.wavetable = t;
        s.character.wavePosition = pos;
        auto y = play(sine, binPitch(cyc), int(4800 + kN), s);
        auto a = spectrum(y, 4800);
        std::vector<double> h(10);
        for (std::size_t n = 1; n < 10; ++n) h[n] = std::abs(a[n * cyc]) / std::abs(a[cyc]);
        return h;
    };
    // Built-in "harmonic" table: harmonic n has amplitude p^(n-1) / n at position p.
    for (float p : {0.0f, 0.5f, 1.0f}) {
        auto h = harmonics(Wavetable::Harmonic, p);
        double worst = 0;
        for (std::size_t n = 2; n < 10; ++n) worst = std::max(worst, std::fabs(h[n] - std::pow(p, double(n - 1)) / double(n)));
        std::printf("  harmonic table at %.1f: h2 %.4f h3 %.4f, worst error %.2g\n", p, h[2], h[3], worst);
        CHECK(worst < 0.002);
    }
    // "odd": odd harmonics only, the same law.
    auto o = harmonics(Wavetable::Odd, 1.0f);
    double oworst = 0;
    for (std::size_t n = 2; n < 10; ++n) oworst = std::max(oworst, std::fabs(o[n] - (n % 2 ? 1.0 / double(n) : 0.0)));
    CHECK(oworst < 0.002);
    // Position 0 is a sine; the table replaces the generator's own wave (a saw here).
    Setup s0;
    s0.character.wavetable = Wavetable::Harmonic;
    auto y = play(gen("*saw"), binPitch(kCycles), int(4800 + kN), s0);
    auto a = spectrum(y, 4800);
    double rest = 0;
    for (std::size_t b = 1; b < kN / 2; ++b) if (b != kCycles) rest += std::norm(a[b]);
    CHECK(10 * std::log10(rest / std::norm(a[kCycles])) < -60.0);
    // Band-limited by mip level: no harmonic above Nyquist, little aliasing.
    Setup s1;
    s1.character.wavetable = Wavetable::Harmonic;
    s1.character.wavePosition = 1.0f;
    auto hi = play(sine, binPitch(kCycles), int(4800 + kN), s1);
    const double db = aliasDb(hi, 4800);
    std::printf("  harmonic table at 1.0, %.1f Hz: aliasing %.1f dB\n", kRate * kCycles / kN, db);
    CHECK(db < -40.0);
    // Expression: press -> osc.wave_position.
    Setup e = s0;
    e.map.press = Mapping{Target::OscWavePosition, 1.0f, Curve::Linear, std::nullopt};
    e.press = 0.5f;
    auto w = play(sine, binPitch(cyc), int(4800 + kN), e);
    auto wa = spectrum(w, 4800);
    CHECK(std::fabs(std::abs(wa[2 * cyc]) / std::abs(wa[cyc]) - 0.25) < 0.002);
}

// --- determinism, allocation, capture --------------------------------------------------

static Character everything() {
    Character c;
    c.seed = 99;
    c.startPhase = StartPhase::Random;
    c.driftCents = 5; c.driftOffsetCents = 3; c.driftRateHz = 0.7f;
    c.pulseWidth = 0.3f;
    c.unisonVoices = 4; c.unisonDetuneCents = 15; c.unisonSpread = 0.6f;
    c.shape = 0.2f;
    c.syncRatio = 1.7f;
    c.drive = 0.3f;
    return c;
}

static void testDeterministic() {
    int same = 0, total = 0;
    for (const char* g : {"*saw", "*square", "*triangle", "*sine"}) {
        auto in = gen(g, "ampeg_release=0.05");
        Character c = everything();
        ExpressionMap m;
        m.press = Mapping{Target::OscPulseWidth, 0.3f, Curve::Linear, std::nullopt};
        const Stereo a = renderScenario(in, &c, m), b = renderScenario(in, &c, m);
        ++total;
        same += (a.l == b.l && a.r == b.r);
        c.seed = 100;
        const Stereo d = renderScenario(in, &c, m);
        CHECK(d.l != a.l);
    }
    auto wt = gen("*sine", "ampeg_release=0.05");
    Character c = everything();
    c.wavetable = Wavetable::Odd;
    c.wavePosition = 0.4f;
    const Stereo a = renderScenario(wt, &c, {}), b = renderScenario(wt, &c, {});
    ++total;
    same += (a.l == b.l && a.r == b.r);
    CHECK(same == total);
}

static void testNoAllocationOnAudioThread() {
    auto in = sfz::parse("<region> sample=*saw\n<region> sample=*square cutoff=900\n<region> sample=*noise\n");
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    Character c = everything();
    c.wavetable = Wavetable::Harmonic;
    eng.setCharacter(c);   // builds the table here, off the audio thread
    ExpressionMap m;
    m.press = Mapping{Target::OscWavePosition, 1.0f, Curve::Linear, std::nullopt};
    m.slide = Mapping{Target::OscUnisonDetune, 20.0f, Curve::Linear, std::nullopt};
    m.glide = Mapping{Target::OscSync, 1.0f, Curve::Linear, std::nullopt};
    eng.setExpression(m);
    std::vector<float> l(256), r(256);
    g_allocs = 0;
    g_countAllocs = true;
    for (int i = 0; i < 10; ++i) {
        eng.noteEvent(noteOn(i, 50 + i));
        eng.noteEvent(pressure(i, 50 + i, 0.5f));
        NoteEvent t; t.kind = NoteKind::Update; t.id = i; t.pitch = 50 + i; t.timbre = 0.3f;
        eng.noteEvent(t);
        eng.noteEvent(bend(i, 50 + i, 3.0f));
        eng.render(l.data(), r.data(), 256);
        eng.noteEvent(noteOff(i, 50 + i));
    }
    g_countAllocs = false;
    CHECK(g_allocs == 0);
}

struct CaptureLine { double dt = 0; std::vector<std::uint8_t> bytes; };

static std::vector<CaptureLine> readCapture(const std::string& path) {
    std::vector<CaptureLine> out;
    std::ifstream fh(path);
    std::string line;
    while (std::getline(fh, line)) {
        auto key = line.find("\"bytes\"");
        if (key == std::string::npos) continue;
        CaptureLine c;
        auto dt = line.find("\"t_delta\"");
        if (dt != std::string::npos) c.dt = std::atof(line.c_str() + line.find(':', dt) + 1);
        auto open = line.find('[', key), close = line.find(']', open);
        int value = -1;
        for (std::size_t i = open + 1; i < close; ++i) {
            char ch = line[i];
            if (ch >= '0' && ch <= '9') value = (value < 0 ? 0 : value * 10) + (ch - '0');
            else if (value >= 0) { c.bytes.push_back(static_cast<std::uint8_t>(value)); value = -1; }
        }
        if (value >= 0) c.bytes.push_back(static_cast<std::uint8_t>(value));
        out.push_back(c);
    }
    return out;
}

static DeviceProfile lumi() {   // as core/tools/replay.cpp --device lumi
    DeviceProfile p;
    p.caps.press = Press::ChannelAt;
    p.caps.glide = Glide::PerNoteBend;
    p.caps.lift = Lift::NoteOffVelocity;
    p.caps.zones = Zones::MpeLower;
    p.bendRangeSemitones = 48.0f;
    return p;
}

// 002 through a unison square: pulse width follows the recorded pressure
// (press -> osc.pulse_width), every note sounds throughout.
static void testCapturePressure002() {
    auto lines = readCapture(std::string(CAPTURES_DIR) + "/002_slide_glide.jsonl");
    CHECK(!lines.empty());
    InputAdapter input(lumi());
    auto in = gen("*square");
    Engine eng;
    eng.prepare(kRate, 16);
    eng.setInstrument(&in);
    Character c;
    c.unisonVoices = 3;
    c.unisonDetuneCents = 8;
    c.driftCents = 2;
    eng.setCharacter(c);
    ExpressionMap m;
    m.press = Mapping{Target::OscPulseWidth, 0.4f, Curve::Linear, std::nullopt};
    eng.setExpression(m);
    struct Chan { int id = -1; std::optional<int> press; };
    Chan ch[16];
    std::vector<float> l(48000), r(48000);
    int checksDone = 0, fails = 0, silent = 0;
    for (const auto& line : lines) {
        int frames = static_cast<int>(std::lround(line.dt * kRate));
        const bool settled = frames >= 240;
        bool sounding = false;
        while (frames > 0) {
            int n = std::min(frames, 48000);
            eng.render(l.data(), r.data(), n);
            for (int k = 0; k < n; ++k) sounding = sounding || l[k] != 0.0f;
            frames -= n;
        }
        if (settled) {
            auto voices = eng.voices();
            for (const auto& cc : ch) {
                if (cc.id < 0 || !cc.press) continue;
                for (const auto& v : voices) {
                    if (v.noteId != cc.id) continue;
                    ++checksDone;
                    const double want = 0.5 + 0.4 * *cc.press / 127.0;
                    if (std::fabs(v.pulseWidth - want) > 1e-4) ++fails;
                    if (!sounding) ++silent;
                }
            }
        }
        const auto& b = line.bytes;
        if (b.size() < 2 || b.size() > 3 || b[0] < 0x80 || b[0] >= 0xF0) continue;
        const int type = b[0] & 0xF0, cn = b[0] & 0x0F;
        const std::uint8_t d2 = b.size() == 3 ? b[2] : 0;
        input.feed({b[0], b[1], d2}, [&](const NoteEvent& e) {
            if (type == 0x90 && d2 > 0) ch[cn] = Chan{e.id, std::nullopt};
            eng.noteEvent(e);
        });
        if (type == 0xD0) ch[cn].press = b[1];
        if (type == 0x80 || (type == 0x90 && d2 == 0)) ch[cn].id = -1;
    }
    std::printf("  002: %d pulse-width checks (%d failed, %d silent)\n", checksDone, fails, silent);
    CHECK(checksDone > 100);
    CHECK(fails == 0);
    CHECK(silent == 0);
}

int main() {
    testAmountZeroIsClean();
    testSamplesUntouched();
    testStartPhase();
    testDrift();
    testPulseWidth();
    testUnison();
    testShape();
    testSync();
    testDrive();
    testWavetable();
    testDeterministic();
    testNoAllocationOnAudioThread();
    testCapturePressure002();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
