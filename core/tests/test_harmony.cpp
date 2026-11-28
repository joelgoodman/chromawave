// Harmony (WP-8): scales, chords, arpeggiator. Contract: docs/HARMONY.md.
// Expected values come from the spec's music theory and, in the replay tests, from
// raw capture bytes, never from the implementation.

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <string>
#include <vector>

#include "chromawave/harmony.hpp"
#include "chromawave/input.hpp"

using namespace chromawave;
using namespace chromawave::harmony;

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

// Allocation counter for the real-time check (HARMONY.md §5).
static bool countAllocs = false;
static int allocs = 0;
void* operator new(std::size_t n) {
    if (countAllocs) ++allocs;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

struct Out { NoteEvent e; double beat; };
struct Collect {
    std::vector<Out>* v;
    void operator()(const NoteEvent& e, double beat) const { v->push_back({e, beat}); }
};

static bool isOff(const NoteEvent& e) { return e.kind == NoteKind::Off; }        // ADR 005
static bool isUpdate(const NoteEvent& e) { return e.kind == NoteKind::Update; }
static bool isOn(const NoteEvent& e) { return e.kind == NoteKind::On; }

static NoteEvent on(int id, double pitch, float vel = 0.8f, PartRole role = PartRole::Performance) {
    NoteEvent e; e.id = id; e.pitch = pitch; e.velocity = vel; e.role = role; return e;
}
static NoteEvent press(int id, double pitch, float p) {
    NoteEvent e; e.kind = NoteKind::Update; e.id = id; e.pitch = pitch; e.pressure = p; return e;
}
static NoteEvent off(int id, double pitch, float lift) {
    NoteEvent e; e.kind = NoteKind::Off; e.id = id; e.pitch = pitch; e.lift = lift; return e;
}

static std::vector<int> pitchesOf(const std::vector<Out>& v, bool (*pred)(const NoteEvent&)) {
    std::vector<int> r;
    for (auto& o : v) if (pred(o.e)) r.push_back(static_cast<int>(std::lround(o.e.pitch)));
    return r;
}

// ---------------------------------------------------------------- scale (§2)

static void testScaleNames() {
    auto maj = Scale::named("major", 0);
    CHECK(maj.has_value());
    CHECK(maj->contains(60) && maj->contains(62) && maj->contains(71));
    CHECK(!maj->contains(61) && !maj->contains(70));
    CHECK(maj->size() == 7);

    auto dor = Scale::named("dorian", 2);  // D dorian = C major's notes
    CHECK(dor.has_value());
    for (int p = 0; p < 12; ++p) CHECK(dor->contains(p) == maj->contains(p));

    CHECK(Scale::named("blues", 0)->size() == 6);
    CHECK(Scale::named("chromatic", 0)->size() == 12);
    CHECK(!Scale::named("klingon", 0).has_value());
    CHECK(!Scale::named("major", 12).has_value());

    const int bad1[] = {2, 4, 7};          // no 0
    const int bad2[] = {0, 4, 4};          // duplicate
    const int bad3[] = {0, 12};            // out of range
    const int good[] = {0, 3, 7};
    CHECK(!Scale::custom(bad1, 0).has_value());
    CHECK(!Scale::custom(bad2, 0).has_value());
    CHECK(!Scale::custom(bad3, 0).has_value());
    auto c = Scale::custom(good, 5);       // F, Ab, C
    CHECK(c.has_value() && c->contains(65) && c->contains(68) && c->contains(72) && !c->contains(67));
}

static void testQuantize() {
    // A minor pentatonic: A C D E G.
    auto s = *Scale::named("minor_pentatonic", 9);
    CHECK(s.quantize(60) == 60);
    CHECK(s.quantize(61) == 60);   // C# : C and D equally near, lower wins
    CHECK(s.quantize(65) == 64);   // F  : E (1) beats G (2)
    CHECK(s.quantize(66) == 67);   // F# : G (1) beats E (2)
    CHECK(s.quantize(68) == 67);   // G# : G and A equally near, lower wins

    auto maj = *Scale::named("major", 0);
    CHECK(maj.quantize(61) == 60);
    CHECK(maj.quantize(70) == 69);

    // Range edges: C# minor pentatonic = C# E F# G# B.
    auto cs = *Scale::named("minor_pentatonic", 1);
    CHECK(cs.quantize(0) == 1);    // nothing below 0
    CHECK(cs.quantize(127) == 126);// G (127) out, F# (126) in, 128 not allowed
    CHECK(Scale::named("chromatic", 0)->quantize(61) == 61);
}

// ---------------------------------------------------------------- chords (§3)

static std::vector<int> chord(const Chord& c, const Scale& s, int pitch) {
    std::array<int, kMaxChordNotes> out{};
    int n = chordPitches(c, s, pitch, out);
    return std::vector<int>(out.begin(), out.begin() + n);
}

static void testFixedChords() {
    auto any = *Scale::named("chromatic", 0);
    CHECK((chord(Chord::fixed({0, 4, 7}), any, 60) == std::vector<int>{60, 64, 67}));
    CHECK((chord(Chord::fixed({0, 4, 7}), any, 125) == std::vector<int>{125}));  // 129, 132 dropped
    CHECK((chord(Chord::fixed({-12, 0}), any, 60) == std::vector<int>{48, 60}));
    CHECK((chord(Chord{}, any, 60) == std::vector<int>{60}));                     // off
    CHECK(Chord::fixed({4, 7}).kind == Chord::Kind::Off);                         // no 0
    CHECK(Chord::fixed({0, 49}).kind == Chord::Kind::Off);                        // > 48
    CHECK(Chord::fixed({0, 1, 2, 3, 4, 5, 6, 7, 8}).kind == Chord::Kind::Off);    // > 8 notes
}

static void testDiatonicChords() {
    auto cmaj = *Scale::named("major", 0);
    CHECK((chord(Chord::diatonic(3), cmaj, 62) == std::vector<int>{62, 65, 69}));      // D F A
    CHECK((chord(Chord::diatonic(4), cmaj, 67) == std::vector<int>{67, 71, 74, 77}));  // G B D F
    CHECK((chord(Chord::diatonic(3), cmaj, 71) == std::vector<int>{71, 74, 77}));      // B D F
    CHECK((chord(Chord::diatonic(3), cmaj, 61) == std::vector<int>{61, 65, 68}));      // C E G moved up 1

    auto apent = *Scale::named("minor_pentatonic", 9);                                 // A C D E G
    CHECK((chord(Chord::diatonic(3), apent, 69) == std::vector<int>{69, 74, 79}));     // A D G

    CHECK((chord(Chord::diatonic(3, 1), cmaj, 60) == std::vector<int>{64, 67, 72}));
    CHECK((chord(Chord::diatonic(3, 2), cmaj, 60) == std::vector<int>{67, 72, 76}));
    CHECK((chord(Chord::diatonic(3, 0, true), cmaj, 60) == std::vector<int>{60, 67, 76}));
    CHECK((chord(Chord::diatonic(3, 1, true), cmaj, 60) == std::vector<int>{64, 72, 79}));
    CHECK(Chord::diatonic(1).kind == Chord::Kind::Off);
    CHECK(Chord::diatonic(8).kind == Chord::Kind::Off);
    CHECK(Chord::diatonic(3, 3).kind == Chord::Kind::Off);
}

// ---------------------------------------------------------------- pipeline (§1)

static void testPassThrough() {
    Harmonizer h;
    std::vector<Out> v;
    h.process(on(7, 60.0), 0.0, Collect{&v});
    h.process(press(7, 60.0, 0.5f), 0.0, Collect{&v});
    h.process(off(7, 60.0, 0.25f), 0.0, Collect{&v});
    CHECK(v.size() == 3);
    CHECK(isOn(v[0].e) && v[0].e.pitch == 60.0 && v[0].e.velocity == 0.8f);
    CHECK(isUpdate(v[1].e) && v[1].e.pressure == 0.5f && !v[1].e.bendSemis && !v[1].e.timbre);
    CHECK(isOff(v[2].e) && v[2].e.lift == 0.25f);
    CHECK(v[0].e.id == v[1].e.id && v[1].e.id == v[2].e.id);
    CHECK(h.sounding() == 0);
}

static void testChordFanOut() {
    Harmonizer h;
    Settings s;
    s.chord = Chord::fixed({0, 4, 7});
    h.setSettings(s);
    std::vector<Out> v;
    h.process(on(1, 60.0, 0.6f), 0.0, Collect{&v});
    CHECK((pitchesOf(v, isOn) == std::vector<int>{60, 64, 67}));
    std::vector<int> ids;
    for (auto& o : v) { ids.push_back(o.e.id); CHECK(o.e.velocity == 0.6f); }
    CHECK(ids.size() == 3 && ids[0] != ids[1] && ids[1] != ids[2] && ids[0] != ids[2]);

    v.clear();
    NoteEvent b; b.kind = NoteKind::Update; b.id = 1; b.pitch = 60.0; b.bendSemis = 1.5f;
    h.process(b, 0.0, Collect{&v});
    CHECK(v.size() == 3);
    for (std::size_t i = 0; i < v.size() && i < ids.size(); ++i) {
        CHECK(isUpdate(v[i].e) && v[i].e.id == ids[i]);
        CHECK(v[i].e.bendSemis == 1.5f && !v[i].e.pressure);
    }
    CHECK((pitchesOf(v, isUpdate) == std::vector<int>{60, 64, 67}));

    v.clear();
    h.process(off(1, 60.0, 0.9f), 0.0, Collect{&v});
    CHECK((pitchesOf(v, isOff) == std::vector<int>{60, 64, 67}));
    for (auto& o : v) CHECK(o.e.lift == 0.9f);
    CHECK(h.sounding() == 0);

    // Unknown ids are ignored.
    v.clear();
    h.process(press(99, 60.0, 0.3f), 0.0, Collect{&v});
    h.process(off(99, 60.0, 0.0f), 0.0, Collect{&v});
    CHECK(v.empty());
}

static void testQuantizedChord() {
    Harmonizer h;
    Settings s;
    s.scale = *Scale::named("major", 0);
    s.quantize = true;
    s.chord = Chord::diatonic(3);
    h.setSettings(s);
    std::vector<Out> v;
    h.process(on(1, 63.0), 0.0, Collect{&v});            // D# -> D -> D F A
    CHECK((pitchesOf(v, isOn) == std::vector<int>{62, 65, 69}));
}

static void testDistinctIdsAcrossKeys() {
    Harmonizer h;
    Settings s;
    s.chord = Chord::fixed({0, 7});
    h.setSettings(s);
    std::vector<Out> v;
    h.process(on(0, 60.0), 0.0, Collect{&v});
    h.process(on(1, 67.0), 0.0, Collect{&v});
    CHECK(v.size() == 4);
    for (std::size_t i = 0; i < v.size(); ++i)
        for (std::size_t j = i + 1; j < v.size(); ++j) CHECK(v[i].e.id != v[j].e.id);
}

static void testHeldNotesKeepSettings() {
    Harmonizer h;
    Settings s;
    s.chord = Chord::fixed({0, 4, 7});
    h.setSettings(s);
    std::vector<Out> v;
    h.process(on(1, 60.0), 0.0, Collect{&v});
    h.setSettings(Settings{});
    v.clear();
    h.process(off(1, 60.0, 0.5f), 0.0, Collect{&v});
    CHECK((pitchesOf(v, isOff) == std::vector<int>{60, 64, 67}));
    v.clear();
    h.process(on(2, 60.0), 0.0, Collect{&v});
    CHECK((pitchesOf(v, isOn) == std::vector<int>{60}));
}

static void testOtherRolesPassThrough() {
    Harmonizer h;
    Settings s;
    s.scale = *Scale::named("major", 0);
    s.quantize = true;
    s.chord = Chord::fixed({0, 4, 7});
    s.arp.on = true;
    h.setSettings(s);
    std::vector<Out> v;
    h.process(on(1, 61.0, 0.5f, PartRole::Chord), 0.0, Collect{&v});
    CHECK(v.size() == 1 && isOn(v[0].e) && v[0].e.pitch == 61.0 && v[0].e.role == PartRole::Chord);
    h.advance(4.0, Collect{&v});
    CHECK(v.size() == 1);   // the arp ignores it
}

// ---------------------------------------------------------------- arpeggiator (§4)

static Settings arpSettings(Pattern p, std::initializer_list<int> chordIntervals, int octaves = 1,
                            double gate = 0.5) {
    Settings s;
    s.chord = Chord::fixed(chordIntervals);
    s.arp.on = true;
    s.arp.pattern = p;
    s.arp.rate = 0.25;
    s.arp.octaves = octaves;
    s.arp.gate = gate;
    return s;
}

static void testArpUp() {
    Harmonizer h;
    h.setSettings(arpSettings(Pattern::Up, {0, 4, 7}));
    std::vector<Out> v;
    h.process(on(1, 60.0, 0.7f), 0.1, Collect{&v});
    CHECK(v.empty());                                    // nothing until the grid
    h.advance(1.0, Collect{&v});
    CHECK((pitchesOf(v, isOn) == std::vector<int>{60, 64, 67, 60}));
    std::vector<double> onBeats, offBeats;
    for (auto& o : v) (isOn(o.e) ? onBeats : offBeats).push_back(o.beat);
    CHECK((onBeats == std::vector<double>{0.25, 0.5, 0.75, 1.0}));
    CHECK((offBeats == std::vector<double>{0.375, 0.625, 0.875}));   // 1.125 not yet
    for (auto& o : v) {
        if (isOn(o.e)) CHECK(o.e.velocity == 0.7f);
        if (isOff(o.e)) CHECK(!o.e.lift.has_value());    // §1.4: absent, not 0
    }
    // Every note-off matches the note-on before it.
    for (std::size_t i = 1; i < v.size(); i += 2) CHECK(v[i].e.id == v[i - 1].e.id);
}

static void testArpStartsOnGrid() {
    Harmonizer h;
    h.setSettings(arpSettings(Pattern::Up, {0}));
    std::vector<Out> v;
    h.process(on(1, 60.0), 2.0, Collect{&v});
    h.advance(2.0, Collect{&v});
    CHECK(v.size() == 1 && isOn(v[0].e) && v[0].beat == 2.0);
}

static std::vector<int> arpRun(Pattern p, std::initializer_list<int> intervals, int octaves,
                               int steps, std::initializer_list<int> keys = {60}) {
    Harmonizer h;
    h.setSettings(arpSettings(p, intervals, octaves));
    std::vector<Out> v;
    int id = 0;
    for (int k : keys) h.process(on(id++, k), 0.0, Collect{&v});
    h.advance(0.25 * (steps - 1), Collect{&v});
    return pitchesOf(v, isOn);
}

static void testArpPatterns() {
    CHECK((arpRun(Pattern::Down, {0, 4, 7}, 1, 4) == std::vector<int>{67, 64, 60, 67}));
    CHECK((arpRun(Pattern::UpDown, {0, 4, 7}, 1, 6) == std::vector<int>{60, 64, 67, 64, 60, 64}));
    CHECK((arpRun(Pattern::UpDown, {0}, 1, 3) == std::vector<int>{60, 60, 60}));
    CHECK((arpRun(Pattern::Up, {0, 4}, 2, 5) == std::vector<int>{60, 64, 72, 76, 60}));
    CHECK((arpRun(Pattern::AsPlayed, {0}, 1, 3, {67, 60}) == std::vector<int>{67, 60, 67}));
    CHECK((arpRun(Pattern::AsPlayed, {0}, 2, 4, {67, 60}) == std::vector<int>{67, 60, 79, 72}));
    CHECK((arpRun(Pattern::Up, {0, 7}, 1, 2, {64, 60}) == std::vector<int>{60, 64}));
    CHECK((arpRun(Pattern::Up, {0}, 2, 2, {120}) == std::vector<int>{120, 120}));   // 132 dropped

    auto r1 = arpRun(Pattern::Random, {0, 2, 4, 5, 7}, 1, 32);
    auto r2 = arpRun(Pattern::Random, {0, 2, 4, 5, 7}, 1, 32);
    CHECK(r1 == r2 && r1.size() == 32);
    bool allIn = true, varied = false;
    for (int p : r1) {
        allIn = allIn && (p == 60 || p == 62 || p == 64 || p == 65 || p == 67);
        varied = varied || p != r1[0];
    }
    CHECK(allIn && varied);
}

static void testArpStopsAndRestarts() {
    Harmonizer h;
    h.setSettings(arpSettings(Pattern::Up, {0, 4, 7}));
    std::vector<Out> v;
    h.process(on(1, 60.0), 0.0, Collect{&v});
    h.advance(0.25, Collect{&v});                         // 60 at 0, 64 at 0.25
    h.process(off(1, 60.0, 0.4f), 0.3, Collect{&v});
    h.advance(2.0, Collect{&v});
    CHECK((pitchesOf(v, isOn) == std::vector<int>{60, 64}));
    CHECK(v.back().beat == 0.375 && isOff(v.back().e));   // gate finishes
    CHECK(h.sounding() == 0);

    v.clear();
    h.process(on(2, 62.0), 2.1, Collect{&v});
    h.advance(2.5, Collect{&v});
    CHECK((pitchesOf(v, isOn) == std::vector<int>{62, 66}));   // restarts from the first note
    CHECK(!v.empty() && v.front().beat == 2.25);
}

static void testArpGateOne() {
    Harmonizer h;
    h.setSettings(arpSettings(Pattern::Up, {0, 4}, 1, 1.0));
    std::vector<Out> v;
    h.process(on(1, 60.0), 0.0, Collect{&v});
    h.advance(0.25, Collect{&v});
    CHECK(v.size() == 3);
    CHECK(isOn(v[0].e) && isOff(v[1].e) && isOn(v[2].e));
    CHECK(v[1].beat == 0.25 && v[2].beat == 0.25);
}

static void testArpExpression() {
    Harmonizer h;
    h.setSettings(arpSettings(Pattern::Up, {0, 4}));
    std::vector<Out> v;
    h.process(on(1, 60.0), 0.0, Collect{&v});
    h.advance(0.0, Collect{&v});
    h.process(press(1, 60.0, 0.6f), 0.05, Collect{&v});
    CHECK(v.size() == 2 && isUpdate(v[1].e) && v[1].e.id == v[0].e.id && v[1].e.pressure == 0.6f);
    CHECK(v[1].e.pitch == 60.0);
    // Next step: note-on, then the key's current expression at the same beat.
    h.advance(0.25, Collect{&v});
    CHECK(v.size() == 5);
    CHECK(isOff(v[2].e) && isOn(v[3].e) && isUpdate(v[4].e));
    CHECK(v[4].e.id == v[3].e.id && v[4].e.pressure == 0.6f && v[4].beat == 0.25 && v[4].e.pitch == 64.0);
}

static void testArpTurnedOff() {
    Harmonizer h;
    h.setSettings(arpSettings(Pattern::Up, {0, 4}));
    std::vector<Out> v;
    h.process(on(1, 60.0), 0.0, Collect{&v});
    h.advance(0.0, Collect{&v});
    Settings s; s.chord = Chord::fixed({0, 4});
    h.setSettings(s);
    h.advance(1.0, Collect{&v});
    CHECK((pitchesOf(v, isOn) == std::vector<int>{60}));
    CHECK(h.sounding() == 0);
}

static void testNoAllocation() {
    Harmonizer h;
    Settings s = arpSettings(Pattern::Random, {0, 4, 7}, 3);
    s.scale = *Scale::named("major", 0);
    s.quantize = true;
    h.setSettings(s);
    int count = 0;
    auto sink = [&count](const NoteEvent&, double) { ++count; };
    allocs = 0;
    countAllocs = true;
    for (int i = 0; i < 40; ++i) h.process(on(i, 40 + i), i * 0.1, sink);
    h.advance(8.0, sink);
    for (int i = 0; i < 40; ++i) h.process(press(i, 40 + i, 0.5f), 8.0, sink);
    for (int i = 0; i < 40; ++i) h.process(off(i, 40 + i, 0.5f), 8.0, sink);
    h.advance(16.0, sink);
    countAllocs = false;
    CHECK(allocs == 0);
    CHECK(count > 0);
    CHECK(h.dropped() > 0);       // 40 keys > 32 slots
    CHECK(h.sounding() == 0);
}

// ---------------------------------------------------------------- captures

static std::vector<std::vector<std::uint8_t>> readCapture(const std::string& file) {
    std::vector<std::vector<std::uint8_t>> out;
    std::ifstream fh(std::string(CAPTURES_DIR) + "/" + file);
    std::string line;
    while (std::getline(fh, line)) {
        auto key = line.find("\"bytes\"");
        if (key == std::string::npos) continue;
        std::vector<std::uint8_t> bytes;
        auto open = line.find('[', key), close = line.find(']', open);
        int value = -1;
        for (std::size_t i = open + 1; i < close; ++i) {
            char ch = line[i];
            if (ch >= '0' && ch <= '9') value = (value < 0 ? 0 : value * 10) + (ch - '0');
            else if (value >= 0) { bytes.push_back(static_cast<std::uint8_t>(value)); value = -1; }
        }
        if (value >= 0) bytes.push_back(static_cast<std::uint8_t>(value));
        out.push_back(bytes);
    }
    return out;
}

static void feed(InputAdapter& in, const std::vector<std::uint8_t>& b, std::vector<NoteEvent>& out) {
    if (b.empty() || b[0] == 0xF0 || b[0] >= 0xF8) return;
    const std::uint8_t t = b[0] & 0xF0;
    Midi3 m{b[0], b.size() > 1 ? b[1] : std::uint8_t(0), b.size() > 2 ? b[2] : std::uint8_t(0)};
    if ((t == 0xD0 || t == 0xC0) && b.size() >= 2) m.d2 = 0;
    in.feed(m, [&out](const NoteEvent& e) { out.push_back(e); });
}

// Orchid: the chord part (ch3) passes through untouched while the Performance part
// (ch1) is harmonised. Expected values come from the raw bytes.
static void testOrchidCapture() {
    auto lines = readCapture("034_orchid_bidir.jsonl");
    CHECK(!lines.empty());

    std::vector<int> ch3On, ch1On;
    int held1 = 0, held3 = 0;   // notes still down when the capture ends
    for (auto& b : lines) {
        if (b.size() < 3) continue;
        const bool noteOn = (b[0] & 0xF0) == 0x90 && b[2] > 0;
        const bool noteOff = (b[0] & 0xF0) == 0x80 || ((b[0] & 0xF0) == 0x90 && b[2] == 0);
        const int ch = b[0] & 0x0F;
        if (noteOn && ch == 2) { ch3On.push_back(b[1]); ++held3; }
        if (noteOn && ch == 0) { ch1On.push_back(b[1]); ++held1; }
        if (noteOff && ch == 2) --held3;
        if (noteOff && ch == 0) --held1;
    }
    CHECK(!ch3On.empty() && !ch1On.empty());

    DeviceProfile p;
    p.caps.zones = Zones::MultiPart;
    p.caps.harmony = chromawave::Harmony::OnDevice;
    std::vector<NoteEvent> inputs;
    InputAdapter in(p);
    in.setChannelRole(1, PartRole::Performance);
    in.setChannelRole(2, PartRole::Bass);
    in.setChannelRole(3, PartRole::Chord);
    in.setChannelRole(4, PartRole::Drums);

    Harmonizer h;
    Settings s;
    s.chord = Chord::fixed({0, 12});
    h.setSettings(s);
    std::vector<Out> v;
    for (auto& b : lines) {
        inputs.clear();
        feed(in, b, inputs);
        for (auto& e : inputs) h.process(e, 0.0, Collect{&v});
    }

    std::vector<int> chordOn, perfOn;
    for (auto& o : v) {
        if (!isOn(o.e)) continue;
        int pitch = static_cast<int>(o.e.pitch);
        if (o.e.role == PartRole::Chord) chordOn.push_back(pitch);
        if (o.e.role == PartRole::Performance) perfOn.push_back(pitch);
    }
    CHECK(chordOn == ch3On);
    std::vector<int> expectPerf;
    for (int k : ch1On) { expectPerf.push_back(k); if (k + 12 <= 127) expectPerf.push_back(k + 12); }
    CHECK(perfOn == expectPerf);
    CHECK(h.sounding() == held1 * 2 + held3);   // ch1 notes are doubled, ch3 notes are not
    std::printf("orchid 034: %zu ch3 notes passed through, %zu ch1 notes -> %zu\n",
                ch3On.size(), ch1On.size(), perfOn.size());
}

// LUMI: pressure and glide from one key reach every chord tone. Expected values from bytes:
//   pressure = D0 value / 127, bend = (bend14 - 8192) / 8192 * 48 (profile range, no RPN).
static void testLumiCapture() {
    auto lines = readCapture("005_studio_mode_bend_long.jsonl");
    CHECK(!lines.empty());

    DeviceProfile p;
    p.caps.press = Press::ChannelAt;
    p.caps.glide = Glide::PerNoteBend;
    p.caps.lift = Lift::NoteOffVelocity;
    p.caps.zones = Zones::MpeLower;
    p.bendRangeSemitones = 48.0f;
    std::vector<NoteEvent> inputs;
    InputAdapter in(p);

    Harmonizer h;
    Settings s;
    s.chord = Chord::fixed({0, 4, 7});
    h.setSettings(s);

    int pressureChecks = 0, pressureFails = 0, bendChecks = 0, bendFails = 0;
    for (auto& b : lines) {
        inputs.clear();
        feed(in, b, inputs);
        for (auto& e : inputs) {
            std::vector<Out> v;
            h.process(e, 0.0, Collect{&v});
            if (!isUpdate(e)) continue;
            const std::uint8_t t = b[0] & 0xF0;
            if (t == 0xD0) {
                const float expect = b[1] / 127.0f;
                for (auto& o : v) {
                    ++pressureChecks;
                    if (!o.e.pressure || std::fabs(*o.e.pressure - expect) > 1e-6f) ++pressureFails;
                }
                if (v.size() != 3) ++pressureFails;
            } else if (t == 0xE0) {
                const int bend14 = b[1] | (b[2] << 7);
                const float expect = (bend14 - 8192) / 8192.0f * 48.0f;
                for (auto& o : v) {
                    ++bendChecks;
                    if (!o.e.bendSemis || std::fabs(*o.e.bendSemis - expect) > 1e-3f) ++bendFails;
                }
                if (v.size() != 3) ++bendFails;
            }
        }
    }
    CHECK(pressureChecks > 0 && pressureFails == 0);
    CHECK(bendChecks > 0 && bendFails == 0);
    std::printf("lumi 005: %d pressure checks (%d fail), %d bend checks (%d fail)\n",
                pressureChecks, pressureFails, bendChecks, bendFails);
}

int main() {
    testScaleNames();
    testQuantize();
    testFixedChords();
    testDiatonicChords();
    testPassThrough();
    testChordFanOut();
    testQuantizedChord();
    testDistinctIdsAcrossKeys();
    testHeldNotesKeepSettings();
    testOtherRolesPassThrough();
    testArpUp();
    testArpStartsOnGrid();
    testArpPatterns();
    testArpStopsAndRestarts();
    testArpGateOne();
    testArpExpression();
    testArpTurnedOff();
    testNoAllocation();
    testOrchidCapture();
    testLumiCapture();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
