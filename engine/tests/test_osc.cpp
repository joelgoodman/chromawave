// WP-11 criterion 3: the oscillator source (SFZ built-in generators, SFZ-SUPPORT §5)
// plays through the same voice core as samples.
//
// Expected values come from outside the implementation: equal-temperament
// frequencies, the RMS of the ideal waveforms, the per-note bend recorded in
// captures/005_studio_mode_bend_long.jsonl, the pressure recorded in
// captures/002_slide_glide.jsonl, and a naive (aliasing) oscillator computed here
// as the reference the band-limited one must beat.
#include "chromawave/engine/engine.hpp"
#include "chromawave/input.hpp"

#include <atomic>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace chromawave;
using namespace chromawave::engine;
using sfz::Generator;

// --- allocation counter: noteEvent() and render() must not allocate (WP-11 criterion 4)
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

static const sfz::ReportEntry* find(const sfz::Instrument& in, sfz::ReportKind k, const std::string& op) {
    for (const auto& e : in.report)
        if (e.kind == k && e.opcode == op) return &e;
    return nullptr;
}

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

static std::vector<float> play(const sfz::Instrument& in, double pitch, int frames,
                               const ExpressionMap* map = nullptr, std::optional<float> bendSemis = {}) {
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    if (map) eng.setExpression(*map);
    eng.noteEvent(noteOn(1, pitch));
    if (bendSemis) {
        eng.noteEvent(bend(1, pitch, *bendSemis));
        std::vector<float> l(2400), r(2400);
        eng.render(l.data(), r.data(), 2400);   // let the 5 ms glide ramp finish
    }
    std::vector<float> l(static_cast<std::size_t>(frames)), r(static_cast<std::size_t>(frames));
    eng.render(l.data(), r.data(), frames);
    return l;
}

// Frequency from rising zero crossings, interpolated, between the first and last.
static double measureHz(const std::vector<float>& x, std::size_t from = 0) {
    double first = -1, last = -1;
    int n = 0;
    for (std::size_t i = from + 1; i < x.size(); ++i) {
        if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
            double t = (i - 1) + x[i - 1] / (x[i - 1] - x[i]);
            if (first < 0) first = t; else ++n;
            last = t;
        }
    }
    if (n == 0) return 0.0;
    return n * kRate / (last - first);
}

// RMS of the first difference: weights each harmonic by its frequency, so it
// measures how much upper-harmonic content a filter lets through.
static double diffRms(const std::vector<float>& x, std::size_t from) {
    double s = 0;
    for (std::size_t i = from + 1; i < x.size(); ++i) s += std::pow(double(x[i]) - x[i - 1], 2);
    return std::sqrt(s / double(x.size() - from - 1));
}

static double rms(const std::vector<float>& x, std::size_t from = 0) {
    double s = 0;
    for (std::size_t i = from; i < x.size(); ++i) s += double(x[i]) * x[i];
    return std::sqrt(s / double(x.size() - from));
}

// --- loader ------------------------------------------------------------------

static void testGeneratorsParse() {
    const std::pair<const char*, Generator> cases[] = {
        {"*sine", Generator::Sine}, {"*saw", Generator::Saw}, {"*square", Generator::Square},
        {"*triangle", Generator::Triangle}, {"*tri", Generator::Triangle}, {"*noise", Generator::Noise},
    };
    for (const auto& [name, g] : cases) {
        auto in = sfz::parse(std::string("<region> sample=") + name + "\n");
        CHECK(in.regions.size() == 1);
        if (in.regions.size() != 1) continue;
        CHECK(in.regions[0].plays);
        CHECK(in.regions[0].generator == g);
        CHECK(in.report.empty());
    }
    // *silence stays a region that plays nothing; unknown names are still reported.
    auto in = sfz::parse("<region> sample=*silence\n<region> sample=*pulse\n<region> sample=a.wav\n");
    CHECK(in.regions.size() == 3);
    if (in.regions.size() != 3) return;
    CHECK(in.regions[0].plays && in.regions[0].generator == Generator::None);
    CHECK(!in.regions[1].plays && in.regions[1].generator == Generator::None);
    CHECK(find(in, sfz::ReportKind::UnsupportedOpcode, "sample") != nullptr);
    CHECK(in.regions[2].generator == Generator::None);
}

// Frame positions and loops have no meaning for a generator: reported, not applied.
static void testFrameOpcodesReportedOnGenerators() {
    auto in = sfz::parse("<region> sample=*saw offset=100 end=5000 loop_mode=one_shot "
                         "loop_start=10 loop_end=20\n"
                         "<region> sample=a.wav offset=100 loop_mode=one_shot\n");
    CHECK(in.regions.size() == 2);
    if (in.regions.size() != 2) return;
    const auto& g = in.regions[0];
    CHECK(g.plays);
    CHECK(g.offset == 0 && !g.end && !g.loopStart && !g.loopEnd);
    CHECK(!g.loopMode.has_value());
    for (const char* op : {"offset", "end", "loop_mode", "loop_start", "loop_end"})
        CHECK(find(in, sfz::ReportKind::UnsupportedOpcode, op) != nullptr);
    const auto& s = in.regions[1];   // the sample region keeps its values
    CHECK(s.offset == 100 && s.loopMode == sfz::LoopMode::OneShot);
    // end=-1 still means "never plays" for a generator.
    auto off = sfz::parse("<region> sample=*sine end=-1\n");
    CHECK(off.regions.size() == 1 && !off.regions[0].plays);
}

// --- pitch ---------------------------------------------------------------------

static void testPitch() {
    auto sine = gen("*sine");
    // Default pitch_keycenter is 60: the generator sounds at the played key.
    CHECK(std::fabs(measureHz(play(sine, 60, 48000)) - hzOf(60)) < 0.05);
    CHECK(std::fabs(measureHz(play(sine, 69, 48000)) - 440.0) < 0.05);
    CHECK(std::fabs(measureHz(play(sine, 33, 48000)) - 55.0) < 0.05);
    // pitch_keycenter, transpose, tune and pitch_keytrack act as for samples.
    auto kc = gen("*sine", "pitch_keycenter=69");
    CHECK(std::fabs(measureHz(play(kc, 69, 48000)) - 440.0) < 0.05);
    auto tr = gen("*sine", "transpose=12 tune=-100");
    CHECK(std::fabs(measureHz(play(tr, 69, 48000)) - hzOf(80)) < 0.05);
    auto fixed = gen("*sine", "pitch_keytrack=0");
    CHECK(std::fabs(measureHz(play(fixed, 81, 48000)) - hzOf(60)) < 0.05);
    // Every pitched waveform follows the same pitch.
    for (const char* w : {"*saw", "*square", "*triangle"})
        CHECK(std::fabs(measureHz(play(gen(w), 57, 48000)) - 220.0) < 0.05);
}

static void testGlideMovesOscillatorPitch() {
    auto sine = gen("*sine");
    ExpressionMap m;   // default glide: pitch, 1 semitone per semitone
    CHECK(std::fabs(measureHz(play(sine, 60, 48000, &m, 2.0f)) - hzOf(62)) < 0.05);
    CHECK(std::fabs(measureHz(play(sine, 60, 48000, &m, -12.5f)) - hzOf(47.5)) < 0.05);
}

// --- waveform shape and level ---------------------------------------------------

// Ideal (naive) waveforms at phase t in [0,1), starting at t = 0.
static double ideal(Generator g, double t) {
    switch (g) {
        case Generator::Sine: return std::sin(2 * kPi * t);
        case Generator::Saw: return 2 * t - 1;
        case Generator::Square: return t < 0.5 ? 1.0 : -1.0;
        case Generator::Triangle: return t < 0.5 ? 4 * t - 1 : 3 - 4 * t;
        default: return 0.0;
    }
}

static void testWaveShapeAndLevel() {
    struct Case { const char* name; Generator g; double rms; };
    const Case cases[] = {
        {"*sine", Generator::Sine, 1 / std::sqrt(2.0)},
        {"*saw", Generator::Saw, 1 / std::sqrt(3.0)},
        {"*square", Generator::Square, 1.0},
        {"*triangle", Generator::Triangle, 1 / std::sqrt(3.0)},
    };
    const double hz = hzOf(31);   // ~49 Hz: band-limiting touches only a few samples per cycle
    for (const auto& c : cases) {
        auto out = play(gen(c.name, "pitch_keycenter=31"), 31, 48000);
        CHECK(std::fabs(rms(out) - c.rms) < 0.01 * c.rms);
        // Shape: matches the ideal wave, phase from 0, apart from the edges.
        double err = 0;
        for (std::size_t i = 0; i < out.size(); ++i) {
            double t = std::fmod(i * hz / kRate, 1.0);
            err += std::pow(out[i] - ideal(c.g, t), 2);
        }
        err = std::sqrt(err / out.size());
        std::printf("  %-9s rms %.4f (want %.4f), shape error %.4f\n", c.name, rms(out), c.rms, err);
        CHECK(err < 0.03);
    }
}

// --- aliasing ------------------------------------------------------------------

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

// Power in non-harmonic bins relative to harmonic bins, in dB. The frequency puts
// exactly kCycles periods in kN samples, so every harmonic and every alias lands on
// a bin and there is no leakage; aliases of 2000*k fold to bins that are not
// multiples of 2000 (kN is not a multiple of 2000).
static constexpr std::size_t kN = 32768;
static constexpr std::size_t kCycles = 2000;   // f = 48000 * 2000 / 32768 = 2929.7 Hz

static double aliasDb(const std::vector<float>& x, std::size_t from) {
    std::vector<std::complex<double>> a(kN);
    for (std::size_t i = 0; i < kN; ++i) a[i] = x[from + i];
    fft(a);
    double harm = 0, alias = 0;
    for (std::size_t b = 1; b < kN / 2; ++b) {
        double p = std::norm(a[b]);
        (b % kCycles == 0 ? harm : alias) += p;
    }
    return 10 * std::log10(alias / harm);
}

static void testBandLimited() {
    const double hz = kRate * kCycles / kN;
    const double pitch = 69 + 12 * std::log2(hz / 440.0);
    const std::size_t skip = 4800;
    struct Case { const char* name; Generator g; };
    const Case cases[] = {{"*saw", Generator::Saw}, {"*square", Generator::Square},
                          {"*triangle", Generator::Triangle}};
    for (const auto& c : cases) {
        auto out = play(gen(c.name), pitch, int(skip + kN));
        std::vector<float> naive(skip + kN);
        for (std::size_t i = 0; i < naive.size(); ++i)
            naive[i] = float(ideal(c.g, std::fmod(i * hz / kRate, 1.0)));
        const double ours = aliasDb(out, skip), ref = aliasDb(naive, skip);
        std::printf("  %-9s at %.1f Hz: aliasing %.1f dB, naive %.1f dB\n", c.name, hz, ours, ref);
        CHECK(ours < ref - 10.0);
    }
    // A sine has no harmonics to alias: what is left is rounding.
    auto s = play(gen("*sine"), pitch, int(skip + kN));
    const double sineDb = aliasDb(s, skip);
    std::printf("  *sine     at %.1f Hz: non-fundamental %.1f dB\n", hz, sineDb);
    CHECK(sineDb < -80.0);
}

// --- noise ---------------------------------------------------------------------

static void testNoise() {
    auto noise = gen("*noise");
    auto a = play(noise, 60, 48000), b = play(noise, 60, 48000);
    CHECK(a == b);   // deterministic
    double mean = 0;
    for (float v : a) mean += v;
    mean /= a.size();
    CHECK(std::fabs(mean) < 0.01);
    CHECK(std::fabs(rms(a) - 1 / std::sqrt(3.0)) < 0.01);   // uniform on [-1, 1)
    // White: neighbouring samples are uncorrelated.
    double c = 0;
    for (std::size_t i = 1; i < a.size(); ++i) c += double(a[i]) * a[i - 1];
    CHECK(std::fabs(c / (a.size() * rms(a) * rms(a))) < 0.02);
    // Two noise voices at once are not the same signal.
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&noise);
    eng.noteEvent(noteOn(1, 60));
    eng.noteEvent(noteOn(2, 64));
    std::vector<float> l(48000), r(48000);
    eng.render(l.data(), r.data(), 48000);
    CHECK(std::fabs(rms(l) - std::sqrt(2.0 / 3.0)) < 0.02);   // uncorrelated sum
}

// --- voice core --------------------------------------------------------------

static void testReleaseEndsGeneratorVoice() {
    auto in = gen("*saw", "ampeg_release=0.01 loop_mode=one_shot");   // one_shot reported, not applied
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    eng.noteEvent(noteOn(1, 60));
    std::vector<float> l(4800), r(4800);
    eng.render(l.data(), r.data(), 4800);
    CHECK(eng.activeVoices() == 1);
    CHECK(rms(l) > 0.5);
    eng.noteEvent(noteOff(1, 60));
    eng.render(l.data(), r.data(), 4800);
    CHECK(eng.activeVoices() == 0);
}

static void testFilterAndPressureApply() {
    // A low cutoff takes most of the energy out of a saw's upper harmonics.
    auto open = play(gen("*saw"), 45, 48000);
    auto shut = play(gen("*saw", "cutoff=200"), 45, 48000);
    CHECK(diffRms(shut, 4800) < 0.2 * diffRms(open, 4800));
    // Pressure opens the filter (press -> filter.cutoff), as for samples.
    auto in = gen("*saw", "cutoff=200");
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    ExpressionMap m;
    m.press = Mapping{Target::FilterCutoff, 4.0f, Curve::Linear, std::nullopt};
    eng.setExpression(m);
    eng.noteEvent(noteOn(1, 45));
    std::vector<float> l(48000), r(48000);
    eng.render(l.data(), r.data(), 48000);
    const double before = diffRms(l, 4800);
    eng.noteEvent(pressure(1, 45, 1.0f));
    eng.render(l.data(), r.data(), 48000);
    CHECK(diffRms(l, 4800) > 3.0 * before);
    auto v = eng.voices();
    CHECK(v.size() == 1 && v[0].cutoffHz && std::fabs(*v[0].cutoffHz - 3200.0f) < 1.0f);
}

static void testNoAllocationOnAudioThread() {
    auto in = sfz::parse("<region> sample=*saw\n<region> sample=*noise\n<region> sample=*triangle cutoff=900\n");
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    std::vector<float> l(256), r(256);
    g_allocs = 0;
    g_countAllocs = true;
    for (int i = 0; i < 10; ++i) {
        eng.noteEvent(noteOn(i, 60 + i));
        eng.noteEvent(pressure(i, 60 + i, 0.5f));
        eng.noteEvent(bend(i, 60 + i, 1.0f));
        eng.render(l.data(), r.data(), 256);
        eng.noteEvent(noteOff(i, 60 + i));
    }
    g_countAllocs = false;
    CHECK(g_allocs == 0);
}

// --- capture replay ----------------------------------------------------------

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

// Every (note, 14-bit bend) the LUMI held in 005, read straight from the bytes.
static std::set<std::pair<int, int>> heldBends(const std::string& file) {
    std::set<std::pair<int, int>> out;
    int note[16];
    for (int& n : note) n = -1;
    for (const auto& line : readCapture(std::string(CAPTURES_DIR) + "/" + file)) {
        const auto& b = line.bytes;
        if (b.size() != 3 || b[0] < 0x80 || b[0] >= 0xF0) continue;
        const int type = b[0] & 0xF0, c = b[0] & 0x0F;
        if (type == 0x90 && b[2] > 0) note[c] = b[1];
        else if (type == 0x80 || type == 0x90) note[c] = -1;
        else if (type == 0xE0 && note[c] >= 0) out.insert({note[c], (b[2] << 7) | b[1]});
    }
    return out;
}

// The oscillator's sounding frequency follows the glide recorded in 005: each held
// (note, bend) pair goes through InputAdapter (the LUMI profile, 48-semitone range)
// and the engine, and the rendered frequency is measured.
static void testCaptureGlide005() {
    auto pairs = heldBends("005_studio_mode_bend_long.jsonl");
    CHECK(pairs.size() > 50);
    auto sine = gen("*sine");
    int measured = 0, bad = 0;
    for (const auto& [note, bend14] : pairs) {
        InputAdapter input(lumi());
        Engine eng;
        eng.prepare(kRate, 4);
        eng.setInstrument(&sine);
        const std::uint8_t lsb = bend14 & 0x7F, msb = (bend14 >> 7) & 0x7F;
        auto sink = [&](const NoteEvent& e) { eng.noteEvent(e); };
        input.feed({0x91, std::uint8_t(note), 100}, sink);
        input.feed({0xE1, lsb, msb}, sink);
        std::vector<float> l(24000), r(24000);
        eng.render(l.data(), r.data(), 24000);
        const double want = hzOf(note + (bend14 - 8192) / 8192.0 * 48.0);
        if (want < 20 || want > 8000) continue;   // keep the zero-crossing count meaningful
        ++measured;
        const double got = measureHz(l, 2400);
        if (std::fabs(got - want) > want * 5e-4) {
            ++bad;
            std::printf("  005: note %d bend %d: %.3f Hz, want %.3f Hz\n", note, bend14, got, want);
        }
    }
    std::printf("  005: %zu held (note, bend) pairs, %d measured, %d off pitch\n",
                pairs.size(), measured, bad);
    CHECK(measured > 40);
    CHECK(bad == 0);
}

// 002 through a saw with a filter: cutoff follows the recorded pressure, as it does
// for sample voices in test_voices, and the voices sound throughout.
static void testCapturePressure002() {
    auto lines = readCapture(std::string(CAPTURES_DIR) + "/002_slide_glide.jsonl");
    CHECK(!lines.empty());
    InputAdapter input(lumi());
    auto in = gen("*saw", "cutoff=500");
    Engine eng;
    eng.prepare(kRate, 16);
    eng.setInstrument(&in);
    ExpressionMap m;
    m.press = Mapping{Target::FilterCutoff, 2.0f, Curve::Linear, std::nullopt};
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
            for (const auto& c : ch) {
                if (c.id < 0 || !c.press) continue;
                for (const auto& v : voices) {
                    if (v.noteId != c.id) continue;
                    ++checksDone;
                    const double want = 500.0 * std::pow(2.0, 2.0 * *c.press / 127.0);
                    if (!v.cutoffHz || std::fabs(*v.cutoffHz - want) > want * 1e-3) ++fails;
                    if (!sounding) ++silent;
                }
            }
        }
        const auto& b = line.bytes;
        if (b.size() < 2 || b.size() > 3 || b[0] < 0x80 || b[0] >= 0xF0) continue;
        const int type = b[0] & 0xF0, c = b[0] & 0x0F;
        const std::uint8_t d2 = b.size() == 3 ? b[2] : 0;
        input.feed({b[0], b[1], d2}, [&](const NoteEvent& e) {
            if (type == 0x90 && d2 > 0) ch[c] = Chan{e.id, std::nullopt};
            eng.noteEvent(e);
        });
        if (type == 0xD0) ch[c].press = b[1];
        if (type == 0x80 || (type == 0x90 && d2 == 0)) ch[c].id = -1;
    }
    std::printf("  002: %d pressure checks (%d failed, %d silent)\n", checksDone, fails, silent);
    CHECK(checksDone > 100);
    CHECK(fails == 0);
    CHECK(silent == 0);
}

int main() {
    testGeneratorsParse();
    testFrameOpcodesReportedOnGenerators();
    testPitch();
    testGlideMovesOscillatorPitch();
    testWaveShapeAndLevel();
    testBandLimited();
    testNoise();
    testReleaseEndsGeneratorVoice();
    testFilterAndPressureApply();
    testNoAllocationOnAudioThread();
    testCaptureGlide005();
    testCapturePressure002();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
