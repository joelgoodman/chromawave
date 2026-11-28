// Dependency-free engine tests. Expected values come from docs/SFZ-SUPPORT.md and
// the SFZ reference pages it cites (https://sfzformat.com), not from the code.

#include <cmath>
#include <cstdio>
#include <map>
#include <string>

#include "chromawave/engine/sample.hpp"
#include "chromawave/engine/sfz.hpp"
#include "wav_builder.hpp"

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

using namespace chromawave::sfz;

static const ReportEntry* find(const Instrument& in, ReportKind k, const std::string& opcode) {
    for (const auto& e : in.report)
        if (e.kind == k && e.opcode == opcode) return &e;
    return nullptr;
}

static bool near(float a, float b) { return std::fabs(a - b) < 1e-6f; }

// --- §1 syntax, §2 headers -------------------------------------------------

static void testRegionsAndDefaults() {
    auto in = parse("<region> sample=a.wav\n<region> sample=b.wav lokey=10 hikey=20\n");
    CHECK(in.ok);
    CHECK(in.regions.size() == 2);
    if (in.regions.size() != 2) return;
    const auto& a = in.regions[0];
    CHECK(a.sample == "a.wav");
    // Defaults per sfzformat.com opcode pages.
    CHECK(a.lokey == 0 && a.hikey == 127);
    CHECK(a.lovel == 1 && a.hivel == 127);
    CHECK(a.pitchKeycenter == 60);
    CHECK(a.pitchKeytrack == 100);
    CHECK(near(a.ampegRelease, 0.001f));
    CHECK(near(a.ampegSustain, 100.0f));
    CHECK(near(a.ampVeltrack, 100.0f));
    CHECK(!a.cutoff.has_value());
    CHECK(a.line == 1);
    CHECK(in.regions[1].lokey == 10 && in.regions[1].hikey == 20);
    CHECK(in.regions[1].line == 2);
    CHECK(in.report.empty());
}

static void testComments() {
    auto in = parse(
        "// line comment\n"
        "/* block\n comment */ <region> sample=a.wav // trailing\n"
        "<region> sample=b.wav/*inline*/lokey=5\n");
    CHECK(in.ok);
    CHECK(in.regions.size() == 2);
    if (in.regions.size() != 2) return;
    CHECK(in.regions[0].sample == "a.wav");
    CHECK(in.regions[1].sample == "b.wav");
    CHECK(in.regions[1].lokey == 5);
    CHECK(in.regions[0].line == 3);  // block comment spans lines 2-3
    CHECK(in.regions[1].line == 4);

    auto bad = parse("<region> sample=a.wav /* never closed\n");
    CHECK(!bad.ok);
    const auto* e = find(bad, ReportKind::ParseError, "/*");
    CHECK(e != nullptr);
    if (e) CHECK(e->line == 1);
}

static void testSampleWithSpaces() {
    auto in = parse("<region> sample=My Piano\\C4 soft.wav lokey=60 hikey=61\n");
    CHECK(in.regions.size() == 1);
    if (in.regions.empty()) return;
    CHECK(in.regions[0].sample == "My Piano/C4 soft.wav");  // '\' normalised to '/'
    CHECK(in.regions[0].lokey == 60 && in.regions[0].hikey == 61);
}

static void testInheritance() {
    // Region overrides group overrides master overrides global (/headers/).
    auto in = parse(
        "<global> volume=-6 pan=10 lovel=5\n"
        "<master> pan=20\n"
        "<group> pan=30 hivel=100\n"
        "<region> sample=a.wav pan=40\n"
        "<region> sample=b.wav\n"
        "<group> sample=g.wav\n"
        "<region>\n");
    CHECK(in.regions.size() == 3);
    if (in.regions.size() != 3) return;
    CHECK(near(in.regions[0].pan, 40));
    CHECK(near(in.regions[1].pan, 30));
    CHECK(near(in.regions[0].volume, -6));
    CHECK(in.regions[0].lovel == 5 && in.regions[0].hivel == 100);
    // A new <group> replaces the previous group's opcodes (pan=30, hivel=100 gone).
    CHECK(near(in.regions[2].pan, 20));
    CHECK(in.regions[2].hivel == 127);
    CHECK(in.regions[2].sample == "g.wav");
}

static void testControlDefaultPath() {
    auto in = parse("<control> default_path=Samples\\Piano\\\n<region> sample=c4.wav\n");
    CHECK(in.regions.size() == 1);
    if (!in.regions.empty()) CHECK(in.regions[0].sample == "Samples/Piano/c4.wav");
}

static void testUnsupportedHeader() {
    auto in = parse("<effect> type=reverb\n<region> sample=a.wav\n<curve> v000=0\n");
    CHECK(in.ok);
    CHECK(in.regions.size() == 1);
    const auto* e = find(in, ReportKind::UnsupportedHeader, "effect");
    CHECK(e != nullptr);
    if (e) CHECK(e->line == 1);
    CHECK(find(in, ReportKind::UnsupportedHeader, "curve") != nullptr);
    // Contents of skipped headers are not reported opcode by opcode.
    CHECK(find(in, ReportKind::UnsupportedOpcode, "type") == nullptr);
}


// --- #define / #include (/opcodes/define/, /opcodes/include/) ----------------

static FileReader files(std::map<std::string, std::string> m) {
    return [m](const std::string& p) -> std::optional<std::string> {
        auto it = m.find(p);
        if (it == m.end()) return std::nullopt;
        return it->second;
    };
}

static void testDefine() {
    auto in = parse("#define $LO 36\n#define $LOUD -3\n<region> sample=k.wav lokey=$LO hikey=$LO volume=$LOUD\n");
    CHECK(in.ok);
    CHECK(in.regions.size() == 1);
    if (in.regions.empty()) return;
    CHECK(in.regions[0].lokey == 36 && in.regions[0].hikey == 36);
    CHECK(near(in.regions[0].volume, -3));
}

static void testInclude() {
    // Paths resolve from the MAIN file's folder, also inside nested includes.
    auto in = load("lib/main.sfz", files({
        {"lib/main.sfz", "<control> default_path=s/\n#include \"parts/a.sfzh\"\n<region> sample=main.wav\n"},
        {"lib/parts/a.sfzh", "<region> sample=a.wav\n#include \"parts/b.sfz\"\n"},
        {"lib/parts/b.sfz", "<region> sample=b.wav\n"},
    }));
    CHECK(in.ok);
    CHECK(in.regions.size() == 3);
    if (in.regions.size() != 3) return;
    CHECK(in.regions[0].sample == "s/a.wav");
    CHECK(in.regions[0].file == "lib/parts/a.sfzh");
    CHECK(in.regions[0].line == 1);
    CHECK(in.regions[1].sample == "s/b.wav");
    CHECK(in.regions[1].file == "lib/parts/b.sfz");
    CHECK(in.regions[2].sample == "s/main.wav");
    CHECK(in.regions[2].line == 3);
}

static void testIncludeErrors() {
    auto missing = load("m.sfz", files({{"m.sfz", "#include \"nope.sfz\"\n"}}));
    CHECK(!missing.ok);
    CHECK(find(missing, ReportKind::MissingFile, "#include") != nullptr);

    auto cycle = load("m.sfz", files({
        {"m.sfz", "#include \"a.sfz\"\n"},
        {"a.sfz", "#include \"m.sfz\"\n"},
    }));
    CHECK(!cycle.ok);
    const auto* e = find(cycle, ReportKind::ParseError, "#include");
    CHECK(e != nullptr);
    if (e) CHECK(e->file == "a.sfz");
}


// --- §1 note names (/tutorials/basics/: C4 = 60, IPN) -------------------------

static void testNoteNames() {
    CHECK(noteNumber("c4") == 60);
    CHECK(noteNumber("C4") == 60);
    CHECK(noteNumber("a4") == 69);       // /opcodes/pitch_keycenter/ example pairs a4 with 69
    CHECK(noteNumber("c5") == 72);       // /opcodes/lokey/: lokey=c5 equals 72
    CHECK(noteNumber("c#4") == 61);
    CHECK(noteNumber("db4") == 61);
    CHECK(noteNumber("c-1") == 0);
    CHECK(noteNumber("g9") == 127);
    CHECK(!noteNumber("g#9").has_value());   // 128: out of range
    CHECK(!noteNumber("e#4").has_value());   // sharps only on c d f g a
    CHECK(!noteNumber("fb4").has_value());   // flats only on d e g a b
    CHECK(!noteNumber("h4").has_value());
    CHECK(!noteNumber("c").has_value());
    CHECK(!noteNumber("c##4").has_value());

    auto in = parse("<region> sample=a.wav lokey=c4 hikey=D#4 pitch_keycenter=c#2\n");
    CHECK(in.regions.size() == 1);
    if (in.regions.empty()) return;
    CHECK(in.regions[0].lokey == 60 && in.regions[0].hikey == 63);
    CHECK(in.regions[0].pitchKeycenter == 37);
}

// --- §3 mapping opcodes -----------------------------------------------------

static void testKey() {
    // key sets lokey, hikey and pitch_keycenter (/opcodes/key/), in file order.
    auto in = parse("<region> sample=a.wav key=48\n<region> sample=b.wav key=48 hikey=50\n<region> sample=c.wav key=-1\n");
    CHECK(in.regions.size() == 3);
    if (in.regions.size() != 3) return;
    CHECK(in.regions[0].lokey == 48 && in.regions[0].hikey == 48 && in.regions[0].pitchKeycenter == 48);
    CHECK(in.regions[1].hikey == 50);
    CHECK(!in.regions[2].keyTriggered);  // key=-1: no MIDI note trigger
}

static void testMappingOpcodes() {
    auto in = parse("<region> sample=a.wav pitch_keycenter=sample pitch_keytrack=0 tune=-25 "
                    "transpose=12 seq_length=4 seq_position=2 trigger=release\n");
    CHECK(in.regions.size() == 1);
    if (in.regions.empty()) return;
    const auto& r = in.regions[0];
    CHECK(r.keycenterFromSample);
    CHECK(r.pitchKeytrack == 0);
    CHECK(near(r.tune, -25));
    CHECK(r.transpose == 12);
    CHECK(r.seqLength == 4 && r.seqPosition == 2);
    CHECK(r.trigger == Trigger::Release);
    CHECK(in.report.empty());
}

static void testPlaybackOpcodes() {
    auto in = parse("<region> sample=a.wav offset=100 end=5000 loop_mode=loop_sustain "
                    "loop_start=200 loop_end=4000 volume=-12 pan=-50 amp_veltrack=0\n"
                    "<region> sample=b.wav loopmode=one_shot loopstart=1 loopend=2\n"
                    "<region> sample=c.wav end=-1\n");
    CHECK(in.regions.size() == 3);
    if (in.regions.size() != 3) return;
    const auto& r = in.regions[0];
    CHECK(r.offset == 100);
    CHECK(r.end == 5000u);
    CHECK(r.loopMode == LoopMode::LoopSustain);
    CHECK(r.loopStart == 200u && r.loopEnd == 4000u);
    CHECK(near(r.volume, -12) && near(r.pan, -50) && near(r.ampVeltrack, 0));
    // Aliases (/opcodes/loop_mode/, loop_start, loop_end).
    CHECK(in.regions[1].loopMode == LoopMode::OneShot);
    CHECK(in.regions[1].loopStart == 1u && in.regions[1].loopEnd == 2u);
    CHECK(!in.regions[2].plays);         // end=-1: region never plays
    CHECK(in.report.empty());
}

static void testEnvelopeAndFilter() {
    auto in = parse("<region> sample=a.wav ampeg_attack=0.01 ampeg_decay=1.5 ampeg_sustain=40 "
                    "ampeg_release=0.8 fil_type=hpf_1p cutoff=1200 resonance=6\n"
                    "<region> sample=b.wav filtype=bpf_2p cutoff=300\n");
    CHECK(in.regions.size() == 2);
    if (in.regions.size() != 2) return;
    const auto& r = in.regions[0];
    CHECK(near(r.ampegAttack, 0.01f) && near(r.ampegDecay, 1.5f));
    CHECK(near(r.ampegSustain, 40) && near(r.ampegRelease, 0.8f));
    CHECK(r.filType == FilterType::Hpf1p);
    CHECK(r.cutoff.has_value() && near(*r.cutoff, 1200));
    CHECK(near(r.resonance, 6));
    CHECK(in.regions[1].filType == FilterType::Bpf2p);
    CHECK(in.report.empty());
}

static void testSampleSources() {
    auto in = parse("<region> sample=*silence\n<region> sample=*sine\n<region> sample=/abs/a.wav\n"
                    "<region> sample=C:\\x\\a.wav\n");
    CHECK(in.regions.size() == 4);
    if (in.regions.size() != 4) return;
    CHECK(in.regions[0].sample == "*silence" && in.regions[0].plays);
    // Generators play through the oscillator source (§5); test_osc covers the sound.
    CHECK(in.regions[1].plays && in.regions[1].generator == Generator::Sine);
    CHECK(find(in, ReportKind::UnsupportedOpcode, "sample") == nullptr);
    CHECK(!in.regions[2].plays && !in.regions[3].plays);
    const auto* e = find(in, ReportKind::RejectedPath, "sample");
    CHECK(e != nullptr);
    if (e) CHECK(e->count == 2);
}


// --- §7 load report -----------------------------------------------------------

static void testUnsupportedOpcodesCounted() {
    auto in = parse("<group> sw_last=c1\n<region> sample=a.wav sw_last=c1\n<region> sample=b.wav\n");
    const auto* e = find(in, ReportKind::UnsupportedOpcode, "sw_last");
    CHECK(e != nullptr);
    if (!e) return;
    CHECK(e->line == 1);       // first occurrence
    CHECK(e->count == 3);      // group opcode applies to both regions, plus one direct use
    CHECK(in.regions.size() == 2);
}

static void testDeferredValues() {
    // trigger=first|legato|release_key and SFZ v2 / ARIA filter types are deferred (§6).
    auto in = parse("<region> sample=a.wav trigger=legato\n<region> sample=b.wav fil_type=lpf_4p\n"
                    "<region> sample=c.wav trigger=sideways\n");
    CHECK(in.regions.size() == 3);
    if (in.regions.size() != 3) return;
    CHECK(!in.regions[0].plays);
    CHECK(find(in, ReportKind::UnsupportedOpcode, "trigger") != nullptr);
    CHECK(in.regions[1].filType == FilterType::Lpf2p);
    const auto* f = find(in, ReportKind::UnsupportedOpcode, "fil_type");
    CHECK(f != nullptr);
    if (f) CHECK(f->used == "lpf_2p");
    CHECK(find(in, ReportKind::InvalidValue, "trigger") != nullptr);
    CHECK(in.regions[2].trigger == Trigger::Attack);
}

static void testOutOfRange() {
    auto in = parse("<region> sample=a.wav pan=150 lovel=0 ampeg_sustain=120 resonance=50 "
                    "amp_veltrack=-300 volume=-200 pitch_keytrack=5000 transpose=200 tune=3000\n");
    CHECK(in.regions.size() == 1);
    if (in.regions.empty()) return;
    const auto& r = in.regions[0];
    CHECK(near(r.pan, 100));
    CHECK(r.lovel == 1);
    CHECK(near(r.ampegSustain, 100));
    CHECK(near(r.resonance, 40));
    CHECK(near(r.ampVeltrack, -100));
    CHECK(near(r.volume, -144));
    CHECK(r.pitchKeytrack == 1200);
    CHECK(r.transpose == 127);
    CHECK(near(r.tune, 2400));
    const auto* e = find(in, ReportKind::OutOfRange, "pan");
    CHECK(e != nullptr);
    if (e) { CHECK(e->value == "150"); CHECK(e->used == "100"); }
    for (const char* op : {"lovel", "ampeg_sustain", "resonance", "amp_veltrack", "volume",
                           "pitch_keytrack", "transpose", "tune"})
        CHECK(find(in, ReportKind::OutOfRange, op) != nullptr);
}

static void testDivergentValues() {
    auto in = parse("<region> sample=a.wav end=0 seq_position=0 cutoff=0\n"
                    "<region> sample=b.wav seq_length=101\n");
    CHECK(in.regions.size() == 2);
    if (in.regions.size() != 2) return;
    CHECK(!in.regions[0].end.has_value());       // end=0 -> whole sample
    CHECK(in.regions[0].seqPosition == 1);
    CHECK(!in.regions[0].cutoff.has_value());    // cutoff=0 -> no filter
    CHECK(in.regions[1].seqLength == 1);         // outside 1-100 -> 1, as sfizz
    CHECK(find(in, ReportKind::DivergentValue, "end") != nullptr);
    CHECK(find(in, ReportKind::DivergentValue, "seq_position") != nullptr);
    CHECK(find(in, ReportKind::DivergentValue, "cutoff") != nullptr);
    CHECK(find(in, ReportKind::DivergentValue, "seq_length") != nullptr);
}

static void testExtensionValues() {
    // Accepted beyond the SFZ v1 range and reported (§3).
    auto in = parse("<region> sample=a.wav tune=-1200 volume=12\n<region> sample=b.wav tune=12.5\n");
    CHECK(in.regions.size() == 2);
    if (in.regions.size() != 2) return;
    CHECK(near(in.regions[0].tune, -1200) && near(in.regions[0].volume, 12));
    CHECK(near(in.regions[1].tune, 12.5f));
    const auto* t = find(in, ReportKind::ExtensionValue, "tune");
    CHECK(t != nullptr);
    if (t) CHECK(t->count == 2);
    CHECK(find(in, ReportKind::ExtensionValue, "volume") != nullptr);
    CHECK(find(in, ReportKind::OutOfRange, "volume") == nullptr);
}

static void testInvalidValues() {
    auto in = parse("<region> sample=a.wav key=e#4 lokey=c10 hivel=loud\n");
    CHECK(in.regions.size() == 1);
    if (in.regions.empty()) return;
    CHECK(in.regions[0].lokey == 0 && in.regions[0].hivel == 127);   // defaults kept
    CHECK(find(in, ReportKind::InvalidValue, "key") != nullptr);
    CHECK(find(in, ReportKind::InvalidValue, "lokey") != nullptr);   // c10 = 132 (c9 = 120 is valid)
    CHECK(find(in, ReportKind::InvalidValue, "hivel") != nullptr);
}

static void testControlOnlyOpcodes() {
    auto in = parse("<control> octave_offset=1\n<region> sample=a.wav default_path=x/\n");
    CHECK(find(in, ReportKind::UnsupportedOpcode, "octave_offset") != nullptr);
    CHECK(find(in, ReportKind::UnsupportedOpcode, "default_path") != nullptr);
    if (!in.regions.empty()) CHECK(in.regions[0].sample == "a.wav");
}


// --- WAV decoding (SFZ-SUPPORT §4) ---------------------------------------------
// Expected sample values follow from the PCM encodings: 16-bit full scale is 32768,
// 24-bit is 8388608; 8-bit is unsigned with 128 as zero.

using chromawave::sample::decodeWav;
using chromawave::sample::LoopType;

static void testDecodePcm16() {
    wavtest::Wav w;
    w.data = wavtest::pcm16({0, 16384, -32768, -16384});
    auto s = decodeWav(wavtest::build(w));
    CHECK(s.has_value());
    if (!s) return;
    CHECK(s->sampleRate == 44100 && s->channels == 1 && s->frames == 4);
    CHECK(s->samples.size() == 4);
    if (s->samples.size() != 4) return;
    CHECK(near(s->samples[0], 0.0f) && near(s->samples[1], 0.5f));
    CHECK(near(s->samples[2], -1.0f) && near(s->samples[3], -0.5f));
    CHECK(s->loops.empty() && !s->rootKey.has_value());
}

static void testDecodeOtherFormats() {
    wavtest::Wav w24;
    w24.bits = 24; w24.channels = 2; w24.rate = 48000;
    w24.data = {0x00, 0x00, 0x40,  0x00, 0x00, 0xC0};   // +0.5 left, -0.5 right
    auto a = decodeWav(wavtest::build(w24));
    CHECK(a.has_value());
    if (a) {
        CHECK(a->channels == 2 && a->frames == 1 && a->sampleRate == 48000);
        CHECK(a->samples.size() == 2 && near(a->samples[0], 0.5f) && near(a->samples[1], -0.5f));
    }

    wavtest::Wav wf;
    wf.format = 3; wf.bits = 32;
    float f = 0.25f;
    const auto* p = reinterpret_cast<const std::uint8_t*>(&f);
    wf.data.assign(p, p + 4);                             // test host is little-endian
    auto b = decodeWav(wavtest::build(wf));
    CHECK(b.has_value());
    if (b) CHECK(b->samples.size() == 1 && near(b->samples[0], 0.25f));

    wavtest::Wav w8;
    w8.bits = 8;
    w8.data = {128, 192, 0};
    auto c = decodeWav(wavtest::build(w8));
    CHECK(c.has_value());
    if (c) CHECK(c->samples.size() == 3 && near(c->samples[0], 0.0f) && near(c->samples[1], 0.5f) &&
                 near(c->samples[2], -1.0f));
}

static void testDecodeRejectsNonWav() {
    std::vector<std::uint8_t> junk{'O', 'g', 'g', 'S', 0, 0, 0, 0};
    CHECK(!decodeWav(junk).has_value());
    CHECK(!decodeWav({}).has_value());
}

static void testDecodeLoopsAndRootKey() {
    wavtest::Wav w;
    w.data.assign(400, 0);                                // 200 frames of silence
    w.smpl = true; w.smplUnityNote = 57;
    w.loops = {{0, 10, 99}, {1, 100, 149}};               // forward, then ping-pong
    w.inst = true; w.instUnityNote = 62;                  // smpl wins over inst
    auto s = decodeWav(wavtest::build(w));
    CHECK(s.has_value());
    if (!s) return;
    CHECK(s->frames == 200);
    CHECK(s->loops.size() == 2);
    if (s->loops.size() == 2) {
        CHECK(s->loops[0].start == 10 && s->loops[0].end == 99 && s->loops[0].type == LoopType::Forward);
        CHECK(s->loops[1].type == LoopType::PingPong);
    }
    CHECK(s->rootKey == 57);

    wavtest::Wav onlyInst;
    onlyInst.data.assign(4, 0);
    onlyInst.inst = true; onlyInst.instUnityNote = 62;
    auto t = decodeWav(wavtest::build(onlyInst));
    CHECK(t.has_value());
    if (t) CHECK(t->rootKey == 62);
}


// --- resolving samples into regions (SFZ-SUPPORT §4, §7) ----------------------

static BytesReader bytes(std::map<std::string, std::vector<std::uint8_t>> m) {
    return [m](const std::string& p) -> std::optional<std::vector<std::uint8_t>> {
        auto it = m.find(p);
        if (it == m.end()) return std::nullopt;
        return it->second;
    };
}

static std::vector<std::uint8_t> loopedWav(std::uint32_t type, int root) {
    wavtest::Wav w;
    w.data.assign(400, 0);                                // 200 frames
    w.smpl = true; w.smplUnityNote = static_cast<std::uint32_t>(root);
    w.loops = {{type, 10, 99}};
    return wavtest::build(w);
}

static void testResolveSharesAndLinks() {
    auto in = load("kit/main.sfz", files({{"kit/main.sfz",
        "<region> sample=s/a.wav\n<region> sample=s/a.wav lokey=1\n<region> sample=*silence\n"}}));
    wavtest::Wav plain; plain.data = wavtest::pcm16({1, 2, 3});
    resolveSamples(in, "kit/main.sfz", bytes({{"kit/s/a.wav", wavtest::build(plain)}}));
    CHECK(in.samples.size() == 1);                        // same file decoded once
    CHECK(in.regions.size() == 3);
    if (in.regions.size() != 3) return;
    CHECK(in.regions[0].sampleIndex == 0 && in.regions[1].sampleIndex == 0);
    CHECK(in.regions[2].sampleIndex == -1 && in.regions[2].plays);
    // No loop points in the file: loop_mode defaults to no_loop (/opcodes/loop_mode/).
    CHECK(in.regions[0].loopMode == LoopMode::NoLoop);
    CHECK(in.report.empty());
}

static void testResolveMissingAndBadFiles() {
    auto in = parse("<region> sample=gone.wav\n<region> sample=bad.wav\n<region> sample=gone.wav\n");
    resolveSamples(in, "memory.sfz", bytes({{"bad.wav", {'n', 'o', 'p', 'e'}}}));
    CHECK(in.regions.size() == 3);
    if (in.regions.size() != 3) return;
    CHECK(!in.regions[0].plays && !in.regions[1].plays && !in.regions[2].plays);
    const auto* m = find(in, ReportKind::MissingFile, "sample");
    CHECK(m != nullptr);
    if (m) { CHECK(m->value == "gone.wav"); CHECK(m->count == 2); CHECK(m->line == 1); }
    CHECK(find(in, ReportKind::InvalidValue, "sample") != nullptr);
}

static void testResolveFileLoopAndRoot() {
    auto in = parse("<region> sample=a.wav pitch_keycenter=sample\n"
                    "<region> sample=a.wav loop_mode=no_loop loop_start=20\n");
    resolveSamples(in, "memory.sfz", bytes({{"a.wav", loopedWav(0, 57)}}));
    CHECK(in.regions.size() == 2);
    if (in.regions.size() != 2) return;
    const auto& r = in.regions[0];
    // File has a loop: loop_mode defaults to loop_continuous, points from the file.
    CHECK(r.loopMode == LoopMode::LoopContinuous);
    CHECK(r.loopStart == 10u && r.loopEnd == 99u);
    CHECK(r.pitchKeycenter == 57);
    // Opcodes override file metadata.
    CHECK(in.regions[1].loopMode == LoopMode::NoLoop);
    CHECK(in.regions[1].loopStart == 20u && in.regions[1].loopEnd == 99u);
    CHECK(in.regions[1].pitchKeycenter == 60);
    CHECK(in.report.empty());
}

static void testResolveIgnoredMetadata() {
    auto in = parse("<region> sample=pp.wav\n<region> sample=plain.wav pitch_keycenter=sample\n");
    wavtest::Wav plain; plain.data = wavtest::pcm16({0});
    resolveSamples(in, "memory.sfz", bytes({{"pp.wav", loopedWav(1, 60)}, {"plain.wav", wavtest::build(plain)}}));
    CHECK(in.regions.size() == 2);
    if (in.regions.size() != 2) return;
    // Ping-pong loops are not supported: reported and ignored, so no loop.
    CHECK(in.regions[0].loopMode == LoopMode::NoLoop);
    CHECK(!in.regions[0].loopStart.has_value());
    CHECK(find(in, ReportKind::IgnoredMetadata, "smpl loop") != nullptr);
    // pitch_keycenter=sample with no root key in the file: 60, reported.
    CHECK(in.regions[1].pitchKeycenter == 60);
    const auto* d = find(in, ReportKind::DivergentValue, "pitch_keycenter");
    CHECK(d != nullptr);
    if (d) CHECK(d->used == "60");
}

static void testResolveClampsToSampleLength() {
    auto in = parse("<region> sample=a.wav offset=500 end=900 loop_end=950\n");
    wavtest::Wav w; w.data.assign(400, 0);                // 200 frames: last frame is 199
    resolveSamples(in, "memory.sfz", bytes({{"a.wav", wavtest::build(w)}}));
    CHECK(in.regions.size() == 1);
    if (in.regions.empty()) return;
    CHECK(in.regions[0].end == 199u);
    CHECK(in.regions[0].loopEnd == 199u);
    CHECK(in.regions[0].offset == 199u);
    for (const char* op : {"end", "loop_end", "offset"})
        CHECK(find(in, ReportKind::OutOfRange, op) != nullptr);
}

int main() {
    testRegionsAndDefaults();
    testComments();
    testSampleWithSpaces();
    testInheritance();
    testControlDefaultPath();
    testUnsupportedHeader();
    testDefine();
    testInclude();
    testIncludeErrors();
    testNoteNames();
    testKey();
    testMappingOpcodes();
    testPlaybackOpcodes();
    testEnvelopeAndFilter();
    testSampleSources();
    testUnsupportedOpcodesCounted();
    testDeferredValues();
    testOutOfRange();
    testDivergentValues();
    testExtensionValues();
    testInvalidValues();
    testControlOnlyOpcodes();
    testDecodePcm16();
    testDecodeOtherFormats();
    testDecodeRejectsNonWav();
    testDecodeLoopsAndRootKey();
    testResolveSharesAndLinks();
    testResolveMissingAndBadFiles();
    testResolveFileLoopAndRoot();
    testResolveIgnoredMetadata();
    testResolveClampsToSampleLength();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
