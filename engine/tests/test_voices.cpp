// Voice tests for the sound engine (WP-11). Expected values come from the SFZ
// reference (via docs/SFZ-SUPPORT.md), docs/PRESET-FORMAT.md, and the capture corpus,
// not from what the engine happens to output.

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <new>
#include <string>
#include <vector>

#include "chromawave/engine/engine.hpp"
#include "chromawave/input.hpp"

#include <fstream>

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
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

using namespace chromawave;
using namespace chromawave::engine;

static bool near(double a, double b, double tol = 1e-4) { return std::fabs(a - b) <= tol; }

static constexpr double kRate = 48000.0;

// Instrument from SFZ text plus in-memory samples keyed by the region's sample path.
static sfz::Instrument instrument(const std::string& text,
                                  const std::map<std::string, sample::SampleData>& samples) {
    auto in = sfz::parse(text);
    for (auto& r : in.regions) {
        auto it = samples.find(r.sample);
        if (it == samples.end()) continue;
        int idx = -1;
        for (std::size_t i = 0; i < in.samplePaths.size(); ++i)
            if (in.samplePaths[i] == r.sample) idx = static_cast<int>(i);
        if (idx < 0) {
            in.samples.push_back(it->second);
            in.samplePaths.push_back(r.sample);
            idx = static_cast<int>(in.samples.size() - 1);
        }
        r.sampleIndex = idx;
        if (!r.loopMode) r.loopMode = sfz::LoopMode::NoLoop;
    }
    return in;
}

static sample::SampleData constant(float value, std::uint64_t frames, std::uint32_t rate = 48000) {
    sample::SampleData s;
    s.sampleRate = rate; s.channels = 1; s.frames = frames;
    s.samples.assign(frames, value);
    return s;
}

static sample::SampleData ramp(std::uint64_t frames, std::uint32_t rate = 48000) {
    sample::SampleData s;
    s.sampleRate = rate; s.channels = 1; s.frames = frames;
    for (std::uint64_t i = 0; i < frames; ++i) s.samples.push_back(static_cast<float>(i) / 1000.0f);
    return s;
}

static NoteEvent noteOn(int id, double pitch, float velocity = 1.0f) {
    NoteEvent e; e.id = id; e.pitch = pitch; e.velocity = velocity; return e;
}
static NoteEvent noteOff(int id, double pitch, float lift = 0.5f) {
    NoteEvent e; e.kind = NoteKind::Off; e.id = id; e.pitch = pitch; e.lift = lift; return e;
}
static NoteEvent pressure(int id, double pitch, float p) {
    NoteEvent e; e.kind = NoteKind::Update; e.id = id; e.pitch = pitch; e.pressure = p; return e;
}
static NoteEvent bend(int id, double pitch, float semis) {
    NoteEvent e; e.kind = NoteKind::Update; e.id = id; e.pitch = pitch; e.bendSemis = semis; return e;
}

struct Rendered { std::vector<float> l, r; };
static Rendered render(Engine& eng, int frames) {
    Rendered out{std::vector<float>(static_cast<std::size_t>(frames)),
                 std::vector<float>(static_cast<std::size_t>(frames))};
    g_countAllocs = true;
    eng.render(out.l.data(), out.r.data(), frames);
    g_countAllocs = false;
    return out;
}
static void send(Engine& eng, const NoteEvent& e) {
    g_countAllocs = true;
    eng.noteEvent(e);
    g_countAllocs = false;
}

// --- voice allocation --------------------------------------------------------

static void testRegionMatching() {
    auto in = instrument("<region> sample=a lokey=60 hikey=64 lovel=1 hivel=63\n"
                         "<region> sample=a lokey=60 hikey=64 lovel=64 hivel=127\n"
                         "<region> sample=a lokey=60 hikey=60\n",
                         {{"a", constant(0.5f, 48000)}});
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);

    send(eng, noteOn(1, 62, 0.25f));          // velocity 32: region 0 only
    auto v = eng.voices();
    CHECK(v.size() == 1);
    if (v.size() == 1) { CHECK(v[0].noteId == 1); CHECK(v[0].region == 0); }

    send(eng, noteOn(2, 60, 1.0f));           // velocity 127: regions 1 and 2 (layer)
    v = eng.voices();
    CHECK(v.size() == 3);
    if (v.size() == 3) { CHECK(v[1].region == 1 && v[1].noteId == 2); CHECK(v[2].region == 2); }

    send(eng, noteOn(3, 70, 1.0f));           // outside every key range
    CHECK(eng.activeVoices() == 3);
}

static void testNoteOffReleasesAndFrees() {
    auto in = instrument("<region> sample=a ampeg_release=0.01\n", {{"a", constant(0.5f, 48000)}});
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    send(eng, noteOn(7, 60));
    render(eng, 64);
    send(eng, noteOff(-1, 60));               // unknown note: ignored
    CHECK(eng.activeVoices() == 1);
    send(eng, noteOff(7, 60, 0.5f));
    auto v = eng.voices();
    CHECK(v.size() == 1 && v[0].releasing);
    render(eng, 48 * 20);                     // 20 ms > 10 ms release
    CHECK(eng.activeVoices() == 0);
}

static void testOneShotIgnoresNoteOff() {
    // /opcodes/loop_mode/: one_shot plays through and ignores note-off.
    auto in = instrument("<region> sample=a loop_mode=one_shot\n", {{"a", constant(0.5f, 480)}});
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    send(eng, noteOn(1, 60));
    send(eng, noteOff(1, 60));
    auto v = eng.voices();
    CHECK(v.size() == 1 && !v[0].releasing);
    render(eng, 600);                         // past the 480-frame sample
    CHECK(eng.activeVoices() == 0);
}

static void testVoiceStealing() {
    auto in = instrument("<region> sample=a\n", {{"a", constant(0.5f, 48000)}});
    Engine eng;
    eng.prepare(kRate, 2);
    eng.setInstrument(&in);
    send(eng, noteOn(1, 60));
    send(eng, noteOn(2, 61));
    send(eng, noteOff(2, 61));                // releasing voices are stolen first
    send(eng, noteOn(3, 62));
    auto v = eng.voices();
    CHECK(v.size() == 2);
    if (v.size() == 2) { CHECK(v[0].noteId == 1); CHECK(v[1].noteId == 3); }
    send(eng, noteOn(4, 63));                 // none releasing: oldest is stolen
    v = eng.voices();
    CHECK(v.size() == 2);
    if (v.size() == 2) { CHECK(v[0].noteId == 3); CHECK(v[1].noteId == 4); }
}

static void testRoundRobin() {
    // /opcodes/seq_length/, /opcodes/seq_position/.
    auto in = instrument("<region> sample=a seq_length=2 seq_position=1\n"
                         "<region> sample=a seq_length=2 seq_position=2\n",
                         {{"a", constant(0.5f, 48000)}});
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    std::vector<int> regions;
    for (int i = 0; i < 4; ++i) {
        send(eng, noteOn(i, 60));
        auto v = eng.voices();
        regions.push_back(v.empty() ? -1 : v.back().region);
    }
    CHECK(regions == (std::vector<int>{0, 1, 0, 1}));
    CHECK(eng.activeVoices() == 4);
}

static void testReleaseTrigger() {
    // trigger=release plays on note-off (/opcodes/trigger/), with the note-on velocity.
    auto in = instrument("<region> sample=a hivel=63\n<region> sample=r trigger=release hivel=63\n",
                         {{"a", constant(0.5f, 48000)}, {"r", constant(0.25f, 4800)}});
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    send(eng, noteOn(1, 60, 0.25f));
    CHECK(eng.activeVoices() == 1);
    send(eng, noteOff(1, 60, 1.0f));
    auto v = eng.voices();
    CHECK(v.size() == 2);
    if (v.size() == 2) { CHECK(v[0].releasing); CHECK(v[1].region == 1 && !v[1].releasing); }
}

static void testNoAllocationOnAudioThread() {
    auto in = instrument("<region> sample=a\n", {{"a", constant(0.5f, 48000)}});
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    g_allocs = 0;
    for (int i = 0; i < 10; ++i) {
        send(eng, noteOn(i, 60 + i));
        send(eng, pressure(i, 60 + i, 0.5f));
        send(eng, bend(i, 60 + i, 1.0f));
        render(eng, 256);
        send(eng, noteOff(i, 60 + i));
    }
    CHECK(g_allocs == 0);
}


// --- playback ----------------------------------------------------------------

static Engine engineFor(const sfz::Instrument& in, int voices = 8) {
    Engine eng;
    eng.prepare(kRate, voices);
    eng.setInstrument(&in);
    return eng;
}

static void testOutputLevelAndVelocity() {
    // velocity 127, amp_veltrack 100: gain 1 (/opcodes/amp_veltrack/). Centre pan: both
    // channels at full level (our balance law, SFZ-SUPPORT §3).
    auto in = instrument("<region> sample=a\n", {{"a", constant(0.5f, 48000)}});
    auto eng = engineFor(in);
    send(eng, noteOn(1, 60, 1.0f));
    auto out = render(eng, 16);
    CHECK(near(out.l[8], 0.5) && near(out.r[8], 0.5));

    // velocity 64: amplitude (64/127)^2 (SFZ-SUPPORT §3.1, t = 1).
    auto eng2 = engineFor(in);
    send(eng2, noteOn(1, 60, 64.0f / 127.0f));
    out = render(eng2, 16);
    CHECK(near(out.l[8], 0.5 * std::pow(64.0 / 127.0, 2)));

    // amp_veltrack=0: velocity ignored. volume=-6.0206 dB: half amplitude.
    auto in3 = instrument("<region> sample=a amp_veltrack=0 volume=-6.0206\n", {{"a", constant(0.5f, 48000)}});
    auto eng3 = engineFor(in3);
    send(eng3, noteOn(1, 60, 0.1f));
    out = render(eng3, 16);
    CHECK(near(out.l[8], 0.25, 1e-3));

    // amp_veltrack=50, velocity 64: 1 - 0.5 * (1 - c) (SFZ-SUPPORT §3.1).
    auto in4 = instrument("<region> sample=a amp_veltrack=50\n", {{"a", constant(0.5f, 48000)}});
    auto eng4 = engineFor(in4);
    send(eng4, noteOn(1, 60, 64.0f / 127.0f));
    out = render(eng4, 16);
    const double c = std::pow(64.0 / 127.0, 2);
    CHECK(near(out.l[8], 0.5 * (1.0 - 0.5 * (1.0 - c))));
}

static void testPan() {
    auto in = instrument("<region> sample=a pan=-100\n<region> sample=b pan=50\n",
                         {{"a", constant(0.5f, 48000)}, {"b", constant(0.5f, 48000)}});
    auto eng = engineFor(in);
    send(eng, noteOn(1, 60));
    auto out = render(eng, 16);
    // pan=-100 -> left only; pan=50 -> left 0.5, right 1 (balance law).
    CHECK(near(out.l[8], 0.5 + 0.25));
    CHECK(near(out.r[8], 0.5));
}

static void testPitchFollowsKey() {
    // Output frame k reads sample position k * ratio (from offset). An octave above
    // pitch_keycenter reads the sample at twice the speed.
    auto in = instrument("<region> sample=a pitch_keycenter=60\n", {{"a", ramp(4800)}});
    auto eng = engineFor(in);
    send(eng, noteOn(1, 72));
    auto out = render(eng, 8);
    CHECK(near(out.l[1], 2 / 1000.0) && near(out.l[3], 6 / 1000.0));

    // pitch_keytrack=0: every key plays at the root pitch.
    auto in2 = instrument("<region> sample=a pitch_keytrack=0\n", {{"a", ramp(4800)}});
    auto eng2 = engineFor(in2);
    send(eng2, noteOn(1, 72));
    out = render(eng2, 8);
    CHECK(near(out.l[3], 3 / 1000.0));

    // 24 kHz file in a 48 kHz engine: half speed, linear interpolation between frames.
    auto in3 = instrument("<region> sample=a\n", {{"a", ramp(4800, 24000)}});
    auto eng3 = engineFor(in3);
    send(eng3, noteOn(1, 60));
    out = render(eng3, 8);
    CHECK(near(out.l[1], 0.5 / 1000.0) && near(out.l[3], 1.5 / 1000.0));

    // transpose=12 equals one octave; tune=100 cents equals one semitone.
    auto in4 = instrument("<region> sample=a transpose=12\n", {{"a", ramp(4800)}});
    auto eng4 = engineFor(in4);
    send(eng4, noteOn(1, 60));
    out = render(eng4, 4);
    CHECK(near(out.l[1], 2 / 1000.0));
}

static void testLoopAndEnd() {
    // loop_continuous over frames 10..19 (end inclusive): playback wraps to 10 after 19.
    auto in = instrument("<region> sample=a loop_mode=loop_continuous loop_start=10 loop_end=19\n",
                         {{"a", ramp(100)}});
    auto eng = engineFor(in);
    send(eng, noteOn(1, 60));
    auto out = render(eng, 30);
    CHECK(near(out.l[19], 19 / 1000.0));
    CHECK(near(out.l[20], 10 / 1000.0));
    CHECK(near(out.l[29], 19 / 1000.0));
    CHECK(eng.activeVoices() == 1);

    // offset and end: frames 5..9 play, then the voice stops.
    auto in2 = instrument("<region> sample=a offset=5 end=9\n", {{"a", ramp(100)}});
    auto eng2 = engineFor(in2);
    send(eng2, noteOn(1, 60));
    out = render(eng2, 8);
    CHECK(near(out.l[0], 5 / 1000.0) && near(out.l[4], 9 / 1000.0));
    CHECK(near(out.l[5], 0.0));
    CHECK(eng2.activeVoices() == 0);
}

static void testEnvelope() {
    // ampeg_attack=0.01 s at 48 kHz: 480 frames to full level; sustain 50 % after decay.
    auto in = instrument("<region> sample=a ampeg_attack=0.01 ampeg_decay=0.01 ampeg_sustain=50 "
                         "ampeg_release=0.01\n", {{"a", constant(1.0f, 48000)}});
    auto eng = engineFor(in);
    send(eng, noteOn(1, 60));
    auto out = render(eng, 2000);
    CHECK(near(out.l[239], 0.5, 0.01));       // halfway through the attack
    CHECK(near(out.l[479], 1.0, 0.01));       // end of attack
    CHECK(near(out.l[1500], 0.5, 0.01));      // sustain
    send(eng, noteOff(1, 60));
    out = render(eng, 480);
    CHECK(near(out.l[239], 0.25, 0.01));      // halfway down from 0.5
    CHECK(eng.activeVoices() == 0);
}

static double rms(const std::vector<float>& x, std::size_t from) {
    double acc = 0;
    for (std::size_t i = from; i < x.size(); ++i) acc += x[i] * x[i];
    return std::sqrt(acc / static_cast<double>(x.size() - from));
}

static sample::SampleData alternating(std::uint64_t frames) {
    sample::SampleData s;
    s.sampleRate = 48000; s.channels = 1; s.frames = frames;
    for (std::uint64_t i = 0; i < frames; ++i) s.samples.push_back(i % 2 ? -0.5f : 0.5f);
    return s;
}

static void testLowpassFilter() {
    // A 24 kHz square (Nyquist) through lpf_2p at 200 Hz is strongly attenuated; DC passes.
    auto in = instrument("<region> sample=a fil_type=lpf_2p cutoff=200 lokey=60 hikey=60\n<region> sample=b fil_type=lpf_2p cutoff=200 lokey=61 hikey=61\n",
                         {{"a", alternating(48000)}, {"b", constant(0.5f, 48000)}});
    auto eng = engineFor(in);
    send(eng, noteOn(1, 60));
    auto out = render(eng, 4800);
    CHECK(rms(out.l, 2400) < 0.005);
    auto eng2 = engineFor(in);
    send(eng2, noteOn(1, 61));
    out = render(eng2, 9600);
    CHECK(near(out.l[9000], 0.5, 0.01));
    auto v = eng2.voices();
    CHECK(v.size() == 1 && v[0].cutoffHz.has_value() && near(*v[0].cutoffHz, 200));

    // hpf_2p at 200 Hz: DC is removed, Nyquist passes.
    auto in3 = instrument("<region> sample=a fil_type=hpf_2p cutoff=200\n", {{"a", constant(0.5f, 48000)}});
    auto eng3 = engineFor(in3);
    send(eng3, noteOn(1, 60));
    out = render(eng3, 9600);
    CHECK(std::fabs(out.l[9000]) < 0.01);
}

static void testStereoSample() {
    sample::SampleData s;
    s.sampleRate = 48000; s.channels = 2; s.frames = 100;
    for (int i = 0; i < 100; ++i) { s.samples.push_back(0.25f); s.samples.push_back(-0.25f); }
    auto in = instrument("<region> sample=a\n", {{"a", s}});
    auto eng = engineFor(in);
    send(eng, noteOn(1, 60));
    auto out = render(eng, 8);
    CHECK(near(out.l[4], 0.25) && near(out.r[4], -0.25));
}


// --- per-note expression (docs/PRESET-FORMAT.md §5, §7) ---------------------------

static constexpr int kRamp = 240;   // 5 ms at 48 kHz (PRESET-FORMAT §7)

static VoiceState only(const Engine& eng) {
    auto v = eng.voices();
    return v.empty() ? VoiceState{} : v.front();
}

static void testGlideToPitch() {
    auto in = instrument("<region> sample=a\n", {{"a", ramp(48000)}});
    auto eng = engineFor(in);
    send(eng, noteOn(1, 60));
    send(eng, bend(1, 60, 2.0f));
    CHECK(near(only(eng).pitch, 60.0));        // not applied before any audio is rendered
    render(eng, kRamp / 2);
    CHECK(near(only(eng).pitch, 61.0));        // halfway through the linear ramp
    render(eng, kRamp);
    CHECK(near(only(eng).pitch, 62.0));        // pitch = note + amount * bend, amount 1

    ExpressionMap m;
    m.glide.amount = 0.5f;
    eng.setExpression(m);
    send(eng, bend(1, 60, -4.0f));
    render(eng, kRamp);
    CHECK(near(only(eng).pitch, 58.0));

    // Playback speed follows: +12 semitones of glide reads the sample at double speed.
    auto eng2 = engineFor(in);
    send(eng2, noteOn(1, 60));
    send(eng2, bend(1, 60, 12.0f));
    render(eng2, kRamp);
    auto out = render(eng2, 3);
    CHECK(near(out.l[2] - out.l[1], 2 / 1000.0, 1e-5));
}

static void testGlideWithNoMapping() {
    auto in = instrument("<region> sample=a\n", {{"a", ramp(48000)}});
    auto eng = engineFor(in);
    ExpressionMap m;
    m.glide = Mapping{};                        // target none
    eng.setExpression(m);
    send(eng, noteOn(1, 60));
    send(eng, bend(1, 60, 5.0f));
    render(eng, kRamp);
    CHECK(near(only(eng).pitch, 60.0));
}

static void testPressToCutoff() {
    auto in = instrument("<region> sample=a cutoff=500\n", {{"a", constant(0.5f, 48000)}});
    ExpressionMap m;
    m.press = Mapping{Target::FilterCutoff, 2.0f, Curve::Linear, std::nullopt};

    auto eng = engineFor(in);
    eng.setExpression(m);
    send(eng, noteOn(1, 60));
    render(eng, 16);
    CHECK(only(eng).cutoffHz && near(*only(eng).cutoffHz, 500));   // absent so far: base
    send(eng, pressure(1, 60, 0.5f));
    render(eng, kRamp);
    CHECK(only(eng).cutoffHz && near(*only(eng).cutoffHz, 1000, 0.01));   // 500 * 2^(2*0.5)

    m.press.curve = Curve::Square;              // 0.5^2 = 0.25 -> 500 * 2^0.5
    eng.setExpression(m);
    send(eng, pressure(1, 60, 0.5f));
    render(eng, kRamp);
    CHECK(near(*only(eng).cutoffHz, 500 * std::sqrt(2.0), 0.01));

    m.press.curve = Curve::Sqrt;                // sqrt(0.25) = 0.5 -> 1000
    eng.setExpression(m);
    send(eng, pressure(1, 60, 0.25f));
    render(eng, kRamp);
    CHECK(near(*only(eng).cutoffHz, 1000, 0.01));

    // Pressure for another note does not touch this voice.
    send(eng, pressure(2, 61, 1.0f));
    render(eng, kRamp);
    CHECK(near(*only(eng).cutoffHz, 1000, 0.01));
}

static void testCutoffBaseHz() {
    auto in = instrument("<region> sample=a\n", {{"a", constant(0.5f, 48000)}});
    ExpressionMap m;
    m.press = Mapping{Target::FilterCutoff, 1.0f, Curve::Linear, 400.0f};
    auto eng = engineFor(in);
    eng.setExpression(m);
    send(eng, noteOn(1, 60));
    render(eng, 16);
    CHECK(only(eng).cutoffHz && near(*only(eng).cutoffHz, 400));   // base_hz used as base
    send(eng, pressure(1, 60, 1.0f));
    render(eng, kRamp);
    CHECK(near(*only(eng).cutoffHz, 800, 0.01));

    // No filter in the sound and no base_hz: the mapping has no effect.
    m.press.baseHz.reset();
    auto eng2 = engineFor(in);
    eng2.setExpression(m);
    send(eng2, noteOn(1, 60));
    send(eng2, pressure(1, 60, 1.0f));
    render(eng2, kRamp);
    CHECK(!only(eng2).cutoffHz.has_value());

    // Clamp to 0.45 x sample rate.
    m.press = Mapping{Target::FilterCutoff, 10.0f, Curve::Linear, 10000.0f};
    auto eng3 = engineFor(in);
    eng3.setExpression(m);
    send(eng3, noteOn(1, 60));
    send(eng3, pressure(1, 60, 1.0f));
    render(eng3, kRamp);
    CHECK(near(*only(eng3).cutoffHz, 0.45 * kRate, 0.5));
}

static void testPressToGain() {
    auto in = instrument("<region> sample=a\n", {{"a", constant(0.5f, 48000)}});
    ExpressionMap m;
    m.press = Mapping{Target::AmpGain, -12.0f, Curve::Linear, std::nullopt};
    auto eng = engineFor(in);
    eng.setExpression(m);
    send(eng, noteOn(1, 60));
    send(eng, pressure(1, 60, 1.0f));
    render(eng, kRamp);
    CHECK(near(only(eng).gainDb, -12.0));
    auto out = render(eng, 4);
    CHECK(near(out.l[2], 0.5 * std::pow(10.0, -12.0 / 20.0)));
}

static void testSlideToResonance() {
    auto in = instrument("<region> sample=a cutoff=1000 resonance=3\n", {{"a", constant(0.5f, 48000)}});
    ExpressionMap m;
    m.slide = Mapping{Target::FilterResonance, 12.0f, Curve::Linear, std::nullopt};
    auto eng = engineFor(in);
    eng.setExpression(m);
    send(eng, noteOn(1, 60));
    NoteEvent t; t.kind = NoteKind::Update; t.id = 1; t.pitch = 60; t.timbre = 0.5f;
    send(eng, t);
    render(eng, kRamp);
    CHECK(near(only(eng).resonanceDb, 9.0));    // 3 + 12 * 0.5
    m.slide.amount = 100.0f;
    eng.setExpression(m);
    send(eng, t);
    render(eng, kRamp);
    CHECK(near(only(eng).resonanceDb, 40.0));   // clamped to 0..40 dB
}

static void testLiftToRelease() {
    auto in = instrument("<region> sample=a ampeg_release=0.1\n", {{"a", constant(0.5f, 48000)}});
    ExpressionMap m;
    m.lift = Mapping{Target::AmpRelease, 1.0f, Curve::Linear, std::nullopt};
    const float lifts[] = {0.0f, 0.5f, 1.0f};
    const double expect[] = {0.05, 0.1, 0.2};   // base * 2^(amount * (2x - 1))
    for (int i = 0; i < 3; ++i) {
        auto eng = engineFor(in);
        eng.setExpression(m);
        send(eng, noteOn(1, 60));
        send(eng, noteOff(1, 60, lifts[i]));
        CHECK(near(only(eng).releaseSeconds, expect[i], 1e-5));
    }
}


// --- capture acceptance (WP-11 done-criterion 2) -----------------------------------
// Replays a real LUMI capture through the core's InputAdapter into the engine and
// checks each voice against values computed straight from the raw MIDI bytes:
//   cutoff = 500 Hz * 2^(2 * D0value / 127)          (press -> filter.cutoff, amount 2)
//   pitch  = note + (bend14 - 8192) / 8192 * 48      (glide -> pitch; LUMI range 48 st,
//                                                      from the profile: no RPN is sent)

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

struct ReplayResult { int pressureChecks = 0, pressureFails = 0, bendChecks = 0, bendFails = 0, notes = 0; };

static ReplayResult replay(const std::string& file) {
    auto lines = readCapture(std::string(CAPTURES_DIR) + "/" + file);
    CHECK(!lines.empty());

    DeviceProfile lumi;   // as core/tools/replay.cpp --device lumi
    lumi.caps.press = Press::ChannelAt;
    lumi.caps.glide = Glide::PerNoteBend;
    lumi.caps.lift = Lift::NoteOffVelocity;
    lumi.caps.zones = Zones::MpeLower;
    lumi.bendRangeSemitones = 48.0f;
    InputAdapter input(lumi);

    sample::SampleData tone = constant(0.25f, 4800);
    auto in = instrument("<region> sample=a cutoff=500 loop_mode=loop_continuous loop_start=0 loop_end=4799\n",
                         {{"a", tone}});
    Engine eng;
    eng.prepare(kRate, 16);
    eng.setInstrument(&in);
    ExpressionMap m;
    m.press = Mapping{Target::FilterCutoff, 2.0f, Curve::Linear, std::nullopt};
    eng.setExpression(m);

    struct Chan { int id = -1; int note = 0; std::optional<int> press, bend14; };
    Chan ch[16];
    std::vector<float> l(48000), r(48000);
    ReplayResult res;

    auto check = [&]() {   // called once the 5 ms ramp has finished
        auto voices = eng.voices();
        for (const auto& c : ch) {
            if (c.id < 0) continue;
            for (const auto& v : voices) {
                if (v.noteId != c.id) continue;
                if (c.press) {
                    ++res.pressureChecks;
                    double want = 500.0 * std::pow(2.0, 2.0 * *c.press / 127.0);
                    if (!v.cutoffHz || std::fabs(*v.cutoffHz - want) > want * 1e-3) ++res.pressureFails;
                }
                if (c.bend14) {
                    ++res.bendChecks;
                    double want = c.note + (*c.bend14 - 8192) / 8192.0 * 48.0;
                    if (std::fabs(v.pitch - want) > 1e-3) ++res.bendFails;
                }
            }
        }
    };

    for (const auto& line : lines) {
        // Render the gap before this message; check state if the ramp had time to finish.
        int frames = static_cast<int>(std::lround(line.dt * kRate));
        bool settled = frames >= kRamp;
        while (frames > 0) {
            int n = std::min(frames, 48000);
            eng.render(l.data(), r.data(), n);
            frames -= n;
        }
        if (settled) check();

        const auto& b = line.bytes;
        if (b.size() < 2 || b.size() > 3 || b[0] < 0x80 || b[0] >= 0xF0) continue;
        const int type = b[0] & 0xF0, c = b[0] & 0x0F;
        const std::uint8_t d2 = b.size() == 3 ? b[2] : 0;   // D0 is 2 bytes
        input.feed({b[0], b[1], d2}, [&](const NoteEvent& e) {
            if (type == 0x90 && d2 > 0) { ch[c] = Chan{}; ch[c].id = e.id; ch[c].note = b[1]; ++res.notes; }
            eng.noteEvent(e);
        });
        if (type == 0xD0) ch[c].press = b[1];
        if (type == 0xE0) ch[c].bend14 = (b[2] << 7) | b[1];
        if (type == 0x80 || (type == 0x90 && d2 == 0)) ch[c].id = -1;
    }
    return res;
}

static void testCapturePressure002() {
    auto res = replay("002_slide_glide.jsonl");
    std::printf("  002: %d notes, %d pressure checks (%d failed), %d bend checks\n",
                res.notes, res.pressureChecks, res.pressureFails, res.bendChecks);
    CHECK(res.notes == 8);                 // 8 note-ons in the capture
    CHECK(res.pressureChecks > 100);
    CHECK(res.pressureFails == 0);
    CHECK(res.bendChecks == 0);            // glide was gated off for this capture (PROTOCOL.md)
}

static void testCaptureGlide005() {
    auto res = replay("005_studio_mode_bend_long.jsonl");
    std::printf("  005: %d notes, %d pressure checks (%d failed), %d bend checks (%d failed)\n",
                res.notes, res.pressureChecks, res.pressureFails, res.bendChecks, res.bendFails);
    CHECK(res.bendChecks > 10);
    CHECK(res.bendFails == 0);
    CHECK(res.pressureChecks > 100);
    CHECK(res.pressureFails == 0);
}

int main() {
    testRegionMatching();
    testNoteOffReleasesAndFrees();
    testOneShotIgnoresNoteOff();
    testVoiceStealing();
    testRoundRobin();
    testReleaseTrigger();
    testNoAllocationOnAudioThread();
    testOutputLevelAndVelocity();
    testPan();
    testPitchFollowsKey();
    testLoopAndEnd();
    testEnvelope();
    testLowpassFilter();
    testStereoSample();
    testGlideToPitch();
    testGlideWithNoMapping();
    testPressToCutoff();
    testCutoffBaseHz();
    testPressToGain();
    testSlideToResonance();
    testLiftToRelease();
    testCapturePressure002();
    testCaptureGlide005();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
