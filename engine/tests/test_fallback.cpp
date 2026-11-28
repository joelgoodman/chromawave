// Fallbacks (docs/PRESET-FORMAT.md §6): a preset's mappings resolved against a device's
// declared capabilities, and the engine reading global controls for absent dimensions.
// Expected values come from PRESET-FORMAT §5/§6 (and §1's example, read from the doc),
// the device profiles in core/profiles/, and the raw bytes of captures 002 and 034.

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <new>
#include <sstream>
#include <string>
#include <vector>

#include "chromawave/engine/fallback.hpp"
#include "chromawave/input.hpp"
#include "chromawave/profile.hpp"

// --- allocation counter: setGlobal() runs on the audio thread and must not allocate.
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
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

using namespace chromawave;
using namespace chromawave::engine;

static constexpr double kRate = 48000.0;

static bool near(double a, double b, double tol = 1e-4) { return std::fabs(a - b) <= tol; }

static std::string readFile(const std::string& path) {
    std::ifstream fh(path, std::ios::binary);
    std::stringstream ss;
    ss << fh.rdbuf();
    return ss.str();
}

// The first ```json block in a doc whose text contains `marker`.
static std::string docJson(const char* doc, const char* marker) {
    const std::string s = readFile(std::string(DOCS_DIR) + "/" + doc);
    std::size_t at = 0;
    while ((at = s.find("```json\n", at)) != std::string::npos) {
        const std::size_t start = at + 8;
        const std::size_t end = s.find("```", start);
        std::string block = s.substr(start, end - start);
        if (block.find(marker) != std::string::npos) return block;
        at = end;
    }
    return {};
}

static profile::Loaded loadProfile(const char* file) {
    auto r = profile::parse(readFile(std::string(PROFILES_DIR) + "/" + file));
    CHECK(r.loaded.has_value());
    return r.loaded ? *r.loaded : profile::Loaded{};
}

static preset::Preset loadPreset(const std::string& text) {
    auto r = preset::parse(text);
    for (auto& e : r.errors) std::printf("  error: %s\n", e.c_str());
    for (auto& w : r.warnings) std::printf("  warning: %s\n", w.c_str());
    CHECK(r.preset.has_value() && r.warnings.empty());
    return r.preset ? *r.preset : preset::Preset{};
}

static std::string presetWith(const std::string& expression) {
    return R"({"format": "chromawave-preset", "version": 1,
              "meta": {"name": "t", "license": "CC0-1.0"},
              "sound": {"sfz": "a.sfz"}, "expression": )" + expression + "}";
}

// A looping constant tone, so voices stay alive while the tests look at them.
static sfz::Instrument tone(const std::string& opcodes) {
    auto in = sfz::parse("<region> sample=a loop_mode=loop_continuous loop_start=0 loop_end=4799 " + opcodes + "\n");
    sample::SampleData s;
    s.sampleRate = 48000; s.channels = 1; s.frames = 4800;
    s.samples.assign(4800, 0.25f);
    in.samples.push_back(s);
    in.samplePaths.push_back("a");
    for (auto& r : in.regions) r.sampleIndex = 0;
    return in;
}

static NoteEvent noteOn(int id, double pitch) { NoteEvent e; e.id = id; e.pitch = pitch; e.velocity = 1.0f; return e; }
static NoteEvent noteOff(int id, double pitch, float lift) { NoteEvent e; e.kind = NoteKind::Off; e.id = id; e.pitch = pitch; e.lift = lift; return e; }
static NoteEvent pressure(int id, double pitch, float p) { NoteEvent e; e.kind = NoteKind::Update; e.id = id; e.pitch = pitch; e.pressure = p; return e; }
static NoteEvent bend(int id, double pitch, float s) { NoteEvent e; e.kind = NoteKind::Update; e.id = id; e.pitch = pitch; e.bendSemis = s; return e; }

// Renders past the 5 ms ramp (PRESET-FORMAT §7) so the voice state shows the target.
static void settle(Engine& eng) {
    std::vector<float> l(480), r(480);
    eng.render(l.data(), r.data(), 480);
}

static VoiceState voiceFor(const Engine& eng, int id) {
    for (const auto& v : eng.voices()) if (v.noteId == id) return v;
    CHECK(false);   // no voice for this note
    return {};
}

// ---------------------------------------------------------------- resolving (§6)

// §1's example resolved for the two profiles we have. Glass Pad: press -> filter.cutoff,
// fallback mod_wheel; glide default (fallback none); slide fallback none; lift fallback none.
static void testResolveDocExample() {
    const preset::Preset p = loadPreset(docJson("PRESET-FORMAT.md", "\"chromawave-preset\""));
    const auto lumi = loadProfile("roli-lumi-keys.json");     // press CHANNEL_AT, glide PER_NOTE_BEND,
    const auto orchid = loadProfile("telepathic-orchid.json");  // slide NONE, lift NOTE_OFF_VELOCITY; Orchid all NONE

    const ExpressionMap l = preset::resolve(p, lumi.profile.caps);
    CHECK(l.press.source == Source::PerNote);    // native: reads the per-note value
    CHECK(l.glide.source == Source::PerNote);
    CHECK(l.lift.source == Source::PerNote);
    CHECK(l.slide.source == Source::Off);        // absent + "none": stays at base
    // Resolving never changes what a mapping does, only where its value comes from.
    CHECK(l.press.target == Target::FilterCutoff && near(l.press.amount, 3.0) && l.press.baseHz && near(*l.press.baseHz, 400.0));

    const ExpressionMap o = preset::resolve(p, orchid.profile.caps);
    CHECK(o.press.source == Source::ModWheel);   // absent + "mod_wheel": CC1 for every note
    CHECK(o.glide.source == Source::Off);
    CHECK(o.slide.source == Source::Off);
    CHECK(o.lift.source == Source::Off);
    CHECK(o.press.target == Target::FilterCutoff && near(o.press.amount, 3.0));
}

// Global wheels and CCs are not per-note dimensions (EXPRESSION-MODEL §0.3: per-key glide
// cannot be manufactured from a global wheel), so the fallback applies (ours, §6).
static void testGlobalOnlyCountsAsAbsent() {
    const preset::Preset p = loadPreset(presetWith(
        R"({"glide": {"target": "pitch", "fallback": "expression"},
            "slide": {"target": "amp.gain", "fallback": "mod_wheel"},
            "press": {"target": "amp.gain", "fallback": "expression"},
            "lift":  {"target": "amp.release", "fallback": "mod_wheel"}})"));
    Capabilities c;
    c.glide = Glide::GlobalWheel;
    c.slide = Slide::GlobalCc;
    c.press = Press::PolyAt;
    c.lift = Lift::None;
    const ExpressionMap m = preset::resolve(p, c);
    CHECK(m.glide.source == Source::Expression);
    CHECK(m.slide.source == Source::ModWheel);
    CHECK(m.press.source == Source::PerNote);
    CHECK(m.lift.source == Source::ModWheel);
    c.glide = Glide::PerNoteBend; c.slide = Slide::PerNoteTimbre; c.press = Press::None; c.lift = Lift::NoteOffVelocity;
    const ExpressionMap n = preset::resolve(p, c);
    CHECK(n.glide.source == Source::PerNote && n.slide.source == Source::PerNote);
    CHECK(n.press.source == Source::Expression && n.lift.source == Source::PerNote);
}

// ---------------------------------------------------------------- engine (§6)

// Absent + mod_wheel: the mapping reads CC1 (0-1), the same value for every note.
// Values from §5: cutoff = base_hz * 2^(amount * x).
static void testModWheelFallback() {
    auto in = tone("");   // no filter of its own: base_hz is the base
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    ExpressionMap m;
    m.press = Mapping{Target::FilterCutoff, 3.0f, Curve::Linear, 400.0f, Source::ModWheel};
    eng.setExpression(m);

    eng.noteEvent(noteOn(1, 60));
    settle(eng);
    // No CC1 has arrived: nothing to read, so the target stays at its base (ours).
    CHECK(voiceFor(eng, 1).cutoffHz && near(*voiceFor(eng, 1).cutoffHz, 400.0, 1e-2));

    g_allocs = 0; g_countAllocs = true;
    eng.setGlobal(GlobalControl::ModWheel, 0.5f);
    g_countAllocs = false;
    CHECK(g_allocs == 0);
    eng.noteEvent(noteOn(2, 64));            // a note started after the CC reads it too
    settle(eng);
    const double want = 400.0 * std::pow(2.0, 3.0 * 0.5);
    CHECK(near(*voiceFor(eng, 1).cutoffHz, want, 1e-2));
    CHECK(near(*voiceFor(eng, 2).cutoffHz, want, 1e-2));

    // Per-note pressure is not read (the dimension is absent), and CC11 is another control.
    eng.noteEvent(pressure(1, 60, 1.0f));
    eng.setGlobal(GlobalControl::Expression, 1.0f);
    settle(eng);
    CHECK(near(*voiceFor(eng, 1).cutoffHz, want, 1e-2));

    eng.setGlobal(GlobalControl::ModWheel, 1.0f);
    settle(eng);
    CHECK(near(*voiceFor(eng, 1).cutoffHz, 400.0 * 8.0, 1e-1));
    CHECK(near(*voiceFor(eng, 2).cutoffHz, 400.0 * 8.0, 1e-1));
}

// Absent + none: the target stays at its base even if events carry a value.
static void testNoneFallbackStaysAtBase() {
    auto in = tone("cutoff=1000 ampeg_release=0.1");
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    ExpressionMap m;
    m.press = Mapping{Target::FilterCutoff, 2.0f, Curve::Linear, std::nullopt, Source::Off};
    m.glide = Mapping{Target::Pitch, 1.0f, Curve::Linear, std::nullopt, Source::Off};
    m.lift = Mapping{Target::AmpRelease, 1.0f, Curve::Linear, std::nullopt, Source::Off};
    eng.setExpression(m);
    eng.setGlobal(GlobalControl::ModWheel, 1.0f);
    eng.setGlobal(GlobalControl::Expression, 1.0f);
    eng.noteEvent(noteOn(1, 60));
    eng.noteEvent(pressure(1, 60, 1.0f));
    eng.noteEvent(bend(1, 60, 2.0f));
    settle(eng);
    CHECK(near(*voiceFor(eng, 1).cutoffHz, 1000.0, 1e-2));
    CHECK(near(voiceFor(eng, 1).pitch, 60.0));
    eng.noteEvent(noteOff(1, 60, 0.0f));     // lift 0 would halve the release if it were read
    CHECK(near(voiceFor(eng, 1).releaseSeconds, 0.1, 1e-6));
}

// Absent + expression on lift: CC11's value at the note-off, read once (ours), §5's
// release = base * 2^(amount * (2x - 1)). Glide falls back to pitch = note + amount * x (ours).
static void testExpressionFallbackLiftAndGlide() {
    auto in = tone("ampeg_release=0.1");
    Engine eng;
    eng.prepare(kRate, 8);
    eng.setInstrument(&in);
    ExpressionMap m;
    m.lift = Mapping{Target::AmpRelease, 1.0f, Curve::Linear, std::nullopt, Source::Expression};
    m.glide = Mapping{Target::Pitch, 2.0f, Curve::Linear, std::nullopt, Source::ModWheel};
    eng.setExpression(m);
    eng.setGlobal(GlobalControl::Expression, 1.0f);
    eng.setGlobal(GlobalControl::ModWheel, 0.25f);
    eng.noteEvent(noteOn(1, 60));
    settle(eng);
    CHECK(near(voiceFor(eng, 1).pitch, 60.0 + 2.0 * 0.25));
    eng.noteEvent(noteOff(1, 60, 0.0f));     // the per-note lift (0) is ignored
    CHECK(near(voiceFor(eng, 1).releaseSeconds, 0.2, 1e-6));
    eng.setGlobal(GlobalControl::Expression, 0.0f);   // after the note-off: no change
    CHECK(near(voiceFor(eng, 1).releaseSeconds, 0.2, 1e-6));
}

// The host hands CC1 / CC11 to the engine (§6: global controls are passed separately).
static void testControlChange() {
    auto in = tone("");
    Engine eng;
    eng.prepare(kRate, 4);
    eng.setInstrument(&in);
    ExpressionMap m;
    m.press = Mapping{Target::AmpGain, -12.0f, Curve::Linear, std::nullopt, Source::Expression};
    eng.setExpression(m);
    eng.noteEvent(noteOn(1, 60));
    CHECK(controlChange(eng, Midi3{0xB0, 11, 127}));
    CHECK(!controlChange(eng, Midi3{0xB0, 7, 0}));     // volume: not a fallback control
    CHECK(!controlChange(eng, Midi3{0x90, 11, 127}));  // not a CC
    settle(eng);
    CHECK(near(voiceFor(eng, 1).gainDb, -12.0, 1e-3));
    CHECK(controlChange(eng, Midi3{0xB0, 1, 127}));    // CC1 is the mod wheel, not read here
    CHECK(controlChange(eng, Midi3{0xB3, 11, 0}));     // any channel (ours)
    settle(eng);
    CHECK(near(voiceFor(eng, 1).gainDb, 0.0, 1e-3));
}

// ---------------------------------------------------------------- captures

struct CaptureLine { std::vector<std::uint8_t> bytes; };

static std::vector<CaptureLine> readCapture(const std::string& path) {
    std::vector<CaptureLine> out;
    std::ifstream fh(path);
    std::string line;
    while (std::getline(fh, line)) {
        auto key = line.find("\"bytes\"");
        if (key == std::string::npos) continue;
        CaptureLine c;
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

struct LiftReplay { int noteOffs = 0, perNote = 0, atBase = 0, ccs = 0; };

// Replays a capture through the core's InputAdapter (profile from core/profiles/) into an
// engine whose expression is the preset resolved for that profile. At each note-off the
// voice's release time is compared with values computed from the note-off's own bytes:
//   lift read:     0.1 s * 2^(2 * vel / 127 - 1)   (§5 amp.release, amount 1)
//   lift absent:   0.1 s                           (§6, fallback none)
static LiftReplay replayLift(const char* capture, const char* profileFile) {
    const auto loaded = loadProfile(profileFile);
    const preset::Preset p = loadPreset(presetWith(R"({"lift": {"target": "amp.release", "fallback": "none"}})"));
    auto in = tone("ampeg_release=0.1");
    Engine eng;
    eng.prepare(kRate, 64);
    eng.setInstrument(&in);
    eng.setExpression(preset::resolve(p, loaded.profile.caps));
    InputAdapter input(loaded.profile);
    profile::applyRoles(loaded, input);

    LiftReplay res;
    for (const auto& line : readCapture(std::string(CAPTURES_DIR) + "/" + capture)) {
        const auto& b = line.bytes;
        if (b.size() < 2 || b.size() > 3 || b[0] < 0x80 || b[0] >= 0xF0) continue;
        const Midi3 msg{b[0], b[1], static_cast<std::uint8_t>(b.size() == 3 ? b[2] : 0)};
        if (controlChange(eng, msg)) { ++res.ccs; continue; }
        const int type = b[0] & 0xF0;
        const bool off = type == 0x80 || (type == 0x90 && msg.d2 == 0);
        int offId = -1;
        input.feed(msg, [&](const NoteEvent& e) {
            eng.noteEvent(e);
            if (off) offId = e.id;
        });
        if (!off || offId < 0) continue;
        ++res.noteOffs;
        const double release = voiceFor(eng, offId).releaseSeconds;
        const double vel = type == 0x80 ? msg.d2 : 0;
        if (near(release, 0.1 * std::pow(2.0, 2.0 * vel / 127.0 - 1.0), 1e-6)) ++res.perNote;
        if (near(release, 0.1, 1e-6)) ++res.atBase;
    }
    return res;
}

static void testCaptureLiftLumi002() {
    // LUMI: lift NOTE_OFF_VELOCITY (profile) -> the note-off velocity is read. 002's eight
    // note-offs carry velocities 1, 1, 41, 1, 1, 1, 127, 127: none is 64, so none sits at base.
    auto r = replayLift("002_slide_glide.jsonl", "roli-lumi-keys.json");
    std::printf("  002 lumi: %d note-offs, %d per-note, %d at base\n", r.noteOffs, r.perNote, r.atBase);
    CHECK(r.noteOffs == 8);
    CHECK(r.perNote == 8);
    CHECK(r.atBase == 0);
    CHECK(r.ccs == 0);
}

static void testCaptureLiftOrchid034() {
    // Orchid: lift NONE (profile). 034's six note-offs are 0x80 with velocity 0, which the
    // InputAdapter still reports as lift 0 and which would halve the release if read.
    auto r = replayLift("034_orchid_bidir.jsonl", "telepathic-orchid.json");
    std::printf("  034 orchid: %d note-offs, %d per-note, %d at base\n", r.noteOffs, r.perNote, r.atBase);
    CHECK(r.noteOffs == 6);
    CHECK(r.atBase == 6);
    CHECK(r.perNote == 0);
    CHECK(r.ccs == 0);
}

int main() {
    testResolveDocExample();
    testGlobalOnlyCountsAsAbsent();
    testModWheelFallback();
    testNoneFallbackStaysAtBase();
    testExpressionFallbackLiftAndGlide();
    testControlChange();
    testCaptureLiftLumi002();
    testCaptureLiftOrchid034();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
