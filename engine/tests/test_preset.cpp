// Preset reader: docs/PRESET-FORMAT.md (v1) and docs/HARMONY.md §6.
// The two worked examples are read straight out of the docs, so the docs and the
// reader cannot drift apart; expected values are the docs' own tables.

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "chromawave/engine/preset.hpp"

using namespace chromawave;
using namespace chromawave::engine;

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

static void report(const preset::Result& r) {
    for (auto& e : r.errors) std::printf("  error: %s\n", e.c_str());
    for (auto& w : r.warnings) std::printf("  warning: %s\n", w.c_str());
}

static bool near(float a, float b) { return std::fabs(a - b) < 1e-6f; }

// ---------------------------------------------------------------- PRESET-FORMAT §1

static void testFormatExample() {
    const std::string text = docJson("PRESET-FORMAT.md", "\"chromawave-preset\"");
    CHECK(!text.empty());
    auto r = preset::parse(text);
    report(r);
    CHECK(r.preset.has_value() && r.errors.empty() && r.warnings.empty());
    if (!r.preset) return;
    const auto& p = *r.preset;
    CHECK(p.meta.name == "Glass Pad");
    CHECK(p.meta.author == "example");
    CHECK(p.meta.license == "CC-BY-4.0");
    CHECK(p.meta.tags.size() == 1 && p.meta.tags[0] == "pad");
    CHECK(p.sfz == "sounds/glass-pad/glass-pad.sfz");

    const auto& e = p.expression;
    CHECK(e.press.target == Target::FilterCutoff && near(e.press.amount, 3.0f));
    CHECK(e.press.curve == Curve::Linear && e.press.baseHz && near(*e.press.baseHz, 400.0f));
    CHECK(p.fallbacks.press == preset::Fallback::ModWheel);
    CHECK(e.glide.target == Target::Pitch && near(e.glide.amount, 1.0f));
    CHECK(e.slide.target == Target::FilterResonance && near(e.slide.amount, 12.0f));
    CHECK(p.fallbacks.slide == preset::Fallback::None);
    CHECK(e.lift.target == Target::AmpRelease && near(e.lift.amount, 1.0f));

    // "harmony": {} -> every stage off.
    CHECK(!p.harmony.quantize && p.harmony.chord.kind == harmony::Chord::Kind::Off && !p.harmony.arp.on);
}

// ---------------------------------------------------------------- HARMONY §6

static std::string withBody(const std::string& body) {
    return R"({"format": "chromawave-preset", "version": 1,
              "meta": {"name": "t", "license": "CC0-1.0"},
              "sound": {"sfz": "a.sfz"})" + std::string(body.empty() ? "" : ", ") + body + "}";
}

static void testHarmonyExample() {
    std::string block = docJson("HARMONY.md", "\"harmony\"");
    CHECK(!block.empty());
    auto r = preset::parse(withBody(block));
    report(r);
    CHECK(r.preset.has_value() && r.errors.empty() && r.warnings.empty());
    if (!r.preset) return;
    const auto& h = r.preset->harmony;
    auto dorian = *harmony::Scale::named("dorian", 2);           // root D
    for (int pc = 0; pc < 12; ++pc) CHECK(h.scale.contains(pc) == dorian.contains(pc));
    CHECK(h.quantize);
    CHECK(h.chord.kind == harmony::Chord::Kind::Diatonic && h.chord.notes == 4);
    CHECK(h.chord.inversion == 0 && !h.chord.spread);
    CHECK(h.arp.on && h.arp.pattern == harmony::Pattern::UpDown);
    CHECK(h.arp.rate == 0.25 && h.arp.octaves == 2 && h.arp.gate == 0.5 && h.arp.seed == 1u);
}

static void testHarmonyValues() {
    auto h = [](const std::string& harmonyJson) {
        auto r = preset::parse(withBody("\"harmony\": " + harmonyJson));
        return r;
    };
    auto r1 = h(R"({"arp": {"rate": "1/8t"}})");
    CHECK(r1.preset && std::fabs(r1.preset->harmony.arp.rate - 1.0 / 3.0) < 1e-12);
    CHECK(r1.preset && r1.preset->harmony.arp.pattern == harmony::Pattern::Up);   // defaults
    CHECK(r1.preset && r1.preset->harmony.arp.octaves == 1 && r1.preset->harmony.arp.gate == 0.5);
    auto r2 = h(R"({"arp": {"rate": "1/32", "pattern": "as_played"}})");
    CHECK(r2.preset && r2.preset->harmony.arp.rate == 0.125);
    auto r3 = h(R"({"chord": {"kind": "fixed", "intervals": [0, 4, 7]}})");
    CHECK(r3.preset && r3.preset->harmony.chord.kind == harmony::Chord::Kind::Fixed && r3.preset->harmony.chord.count == 3);
    auto r4 = h(R"({"scale": {"root": "Bb", "intervals": [0, 2, 4]}})");
    CHECK(r4.preset && r4.preset->harmony.scale.contains(70) && r4.preset->harmony.scale.contains(72) &&
          !r4.preset->harmony.scale.contains(71));

    // Bad harmony values: the preset still loads, the stage is off, and it's reported.
    auto bad = [&](const std::string& j) {
        auto r = h(j);
        return r.preset.has_value() && r.errors.empty() && !r.warnings.empty();
    };
    CHECK(bad(R"({"arp": {"rate": "1/5"}})"));
    CHECK(bad(R"({"arp": {"pattern": "sideways"}})"));
    CHECK(bad(R"({"arp": {"octaves": 5}})"));
    CHECK(bad(R"({"arp": {"gate": 0}})"));
    CHECK(bad(R"({"chord": {"kind": "fixed", "intervals": [4, 7]}})"));
    CHECK(bad(R"({"chord": {"kind": "diatonic", "notes": 3}})"));          // no scale
    CHECK(bad(R"({"scale": {"root": "H", "name": "major"}})"));
    CHECK(bad(R"({"scale": {"root": "C", "name": "klingon"}})"));
    CHECK(bad(R"({"quantize": true})"));                                  // nothing to quantise to
    auto off = h(R"({"arp": {"rate": "1/5"}})");
    CHECK(off.preset && !off.preset->harmony.arp.on);
}

// ---------------------------------------------------------------- expression (§4, §5)

static preset::Result withExpression(const std::string& expr) {
    return preset::parse(withBody("\"expression\": " + expr));
}

static void testDefaults() {
    auto r = preset::parse(withBody(""));
    report(r);
    CHECK(r.preset && r.errors.empty() && r.warnings.empty());
    if (!r.preset) return;
    const auto& e = r.preset->expression;
    CHECK(e.glide.target == Target::Pitch && near(e.glide.amount, 1.0f));   // §4.3
    CHECK(e.press.target == Target::None && e.slide.target == Target::None && e.lift.target == Target::None);

    // §5 default amounts per target.
    auto d = withExpression(R"({"press": {"target": "amp.gain"}, "slide": {"target": "filter.cutoff"},
                                "lift": {"target": "amp.release"}, "glide": {"target": "pitch"}})");
    CHECK(d.preset.has_value());
    if (d.preset) {
        CHECK(near(d.preset->expression.press.amount, -12.0f));
        CHECK(near(d.preset->expression.slide.amount, 2.0f));
        CHECK(near(d.preset->expression.lift.amount, 1.0f));
        CHECK(near(d.preset->expression.glide.amount, 1.0f));
    }
    auto res = withExpression(R"({"press": {"target": "filter.resonance", "curve": "sqrt"}})");
    CHECK(res.preset && near(res.preset->expression.press.amount, 6.0f) && res.preset->expression.press.curve == Curve::Sqrt);
}

static void testSkippedMappings() {
    // Each is skipped and reported; the preset still loads (§4.2) and the source gets its default.
    auto skipped = [](const std::string& expr, Target expectPress, Target expectGlide) {
        auto r = withExpression(expr);
        return r.preset.has_value() && r.errors.empty() && r.warnings.size() == 1 &&
               r.preset->expression.press.target == expectPress && r.preset->expression.glide.target == expectGlide;
    };
    CHECK(skipped(R"({"press": {"target": "filter.wobble"}})", Target::None, Target::Pitch));
    CHECK(skipped(R"({"press": {"target": "amp.gain", "curve": "exp"}})", Target::None, Target::Pitch));
    CHECK(skipped(R"({"press": {"target": "pitch"}})", Target::None, Target::Pitch));         // pitch: glide only
    CHECK(skipped(R"({"press": {"target": "amp.release"}})", Target::None, Target::Pitch));   // lift only
    CHECK(skipped(R"({"press": {"target": "amp.velocity"}})", Target::None, Target::Pitch));  // strike only
    CHECK(skipped(R"({"glide": {"target": "amp.velocity"}})", Target::None, Target::Pitch));
    CHECK(skipped(R"({"press": {"target": "amp.gain", "fallback": "breath"}})", Target::None, Target::Pitch));
    CHECK(skipped(R"({"strike": {"target": "amp.gain"}})", Target::None, Target::Pitch));
    CHECK(skipped(R"({"strike": {"target": "amp.velocity", "fallback": "mod_wheel"}})", Target::None, Target::Pitch));
    CHECK(skipped(R"({"press": {"target": "filter.cutoff", "base_hz": -5}})", Target::None, Target::Pitch));
    CHECK(skipped(R"({"breath": {"target": "amp.gain"}})", Target::None, Target::Pitch));      // unknown source
    // Warnings that keep the mapping:
    auto kept = withExpression(R"({"press": {"target": "amp.gain", "base_hz": 300}})");      // base_hz ignored
    CHECK(kept.preset && kept.warnings.size() == 1 && kept.preset->expression.press.target == Target::AmpGain &&
          !kept.preset->expression.press.baseHz);
    auto glideCurve = withExpression(R"({"glide": {"target": "pitch", "curve": "square"}})");
    CHECK(glideCurve.preset && glideCurve.warnings.size() == 1);                              // curve unused on glide
}

// ---------------------------------------------------------------- character (CHARACTER.md)

static void testCharacterExamples() {
    // CHARACTER.md's fragment, inside a minimal preset.
    std::string block = docJson("CHARACTER.md", "\"character\"");
    CHECK(!block.empty());
    auto r = preset::parse(withBody(block));
    report(r);
    CHECK(r.preset.has_value() && r.errors.empty() && r.warnings.empty());
    if (r.preset) {
        const Character& c = r.preset->character;
        CHECK(c.seed == 7u && c.startPhase == StartPhase::Random && near(c.startPhaseAmount, 1.0f));
        CHECK(near(c.driftCents, 3.0f) && near(c.driftOffsetCents, 2.0f) && near(c.driftRateHz, 0.5f));
        CHECK(near(c.pulseWidth, 0.4f));
        CHECK(c.unisonVoices == 3 && near(c.unisonDetuneCents, 12.0f) && near(c.unisonSpread, 0.5f));
        CHECK(near(c.shape, 0.1f) && near(c.syncRatio, 1.0f) && near(c.drive, 0.2f));
        CHECK(c.wavetable == Wavetable::None);
    }
    // PRESET-FORMAT §10: a whole preset with character and a character expression target.
    std::string full = docJson("PRESET-FORMAT.md", "\"character\"");
    CHECK(!full.empty());
    auto f = preset::parse(full);
    report(f);
    CHECK(f.preset.has_value() && f.errors.empty() && f.warnings.empty());
    if (f.preset) {
        const Character& c = f.preset->character;
        CHECK(c.unisonVoices == 2 && near(c.unisonDetuneCents, 7.0f) && near(c.unisonSpread, 0.8f));
        CHECK(c.wavetable == Wavetable::Harmonic && near(c.wavePosition, 0.2f));
        CHECK(near(c.driftCents, 2.0f) && c.startPhase == StartPhase::Free);
        const auto& e = f.preset->expression;
        CHECK(e.press.target == Target::OscWavePosition && near(e.press.amount, 0.6f));
        CHECK(e.slide.target == Target::OscUnisonDetune && near(e.slide.amount, 20.0f));
        CHECK(f.preset->fallbacks.press == preset::Fallback::ModWheel);
    }
    // No character block: every setting clean.
    auto none = preset::parse(withBody(""));
    CHECK(none.preset && !none.preset->character.active());
}

static void testCharacterValues() {
    auto c = [](const std::string& j) { return preset::parse(withBody("\"character\": " + j)); };
    auto sync = c(R"({"sync": 2.5, "start_phase": {"mode": "free"}, "wavetable": {"table": "odd"}})");
    CHECK(sync.preset && sync.warnings.empty());
    if (sync.preset) {
        CHECK(near(sync.preset->character.syncRatio, 2.5f) && sync.preset->character.startPhase == StartPhase::Free);
        CHECK(sync.preset->character.wavetable == Wavetable::Odd && near(sync.preset->character.wavePosition, 0.0f));
    }
    // Defaults inside a block: drift rate 0.5 Hz, unison spread 0, random spread 1.
    auto d = c(R"({"drift": {"amount": 4}, "unison": {"voices": 2}, "start_phase": {"mode": "random"}})");
    CHECK(d.preset && near(d.preset->character.driftRateHz, 0.5f) && near(d.preset->character.unisonSpread, 0.0f) &&
          near(d.preset->character.startPhaseAmount, 1.0f) && near(d.preset->character.unisonDetuneCents, 0.0f));

    // Out of range, wrong type or unknown: one warning, that setting stays clean, the preset loads.
    auto bad = [&](const std::string& j) {
        auto r = c(j);
        return r.preset.has_value() && r.errors.empty() && r.warnings.size() == 1 && !r.preset->character.active();
    };
    CHECK(bad(R"({"pulse_width": 0.99})"));
    CHECK(bad(R"({"pulse_width": "wide"})"));
    CHECK(bad(R"({"unison": {"voices": 9}})"));
    CHECK(bad(R"({"unison": {"voices": 2.5}})"));
    CHECK(bad(R"({"drift": {"amount": 51}})"));
    CHECK(bad(R"({"drift": {"offset": -1}})"));
    CHECK(bad(R"({"shape": 1.5})"));
    CHECK(bad(R"({"sync": 0.5})"));
    CHECK(bad(R"({"drive": -0.1})"));
    CHECK(bad(R"({"start_phase": {"mode": "sideways"}})"));
    CHECK(bad(R"({"wavetable": {"table": "spiral"}})"));
    CHECK(bad(R"({"wobble": 1})"));
    CHECK(bad(R"("warm")"));
    // A bad value keeps the rest of its group.
    auto part = c(R"({"unison": {"voices": 4, "detune": 500}})");
    CHECK(part.preset && part.warnings.size() == 1 && part.preset->character.unisonVoices == 4 &&
          near(part.preset->character.unisonDetuneCents, 0.0f));

    // Character targets: default amounts, and which sources may drive them.
    auto t = withExpression(R"({"press": {"target": "osc.pulse_width"}, "slide": {"target": "osc.shape"},
                               "lift": {"target": "osc.drive"}, "glide": {"target": "osc.sync"}})");
    CHECK(t.preset && t.warnings.empty());
    if (t.preset) {
        CHECK(near(t.preset->expression.press.amount, 0.4f) && near(t.preset->expression.slide.amount, 1.0f));
        CHECK(near(t.preset->expression.lift.amount, 1.0f) && near(t.preset->expression.glide.amount, 12.0f));
        CHECK(t.preset->expression.glide.target == Target::OscSync);
    }
    struct D { const char* name; float amount; };
    for (const D x : {D{"osc.drift", 10.0f}, D{"osc.unison_detune", 20.0f}, D{"osc.sync", 12.0f},
                      D{"osc.wave_position", 1.0f}}) {
        auto r = withExpression(std::string(R"({"press": {"target": ")") + x.name + "\"}}");
        CHECK(r.preset && r.warnings.empty() && near(r.preset->expression.press.amount, x.amount));
    }
    auto skipped = [](const std::string& expr) {
        auto r = withExpression(expr);
        return r.preset && r.warnings.size() == 1 && r.preset->expression.glide.target == Target::Pitch &&
               r.preset->expression.press.target == Target::None;
    };
    CHECK(skipped(R"({"glide": {"target": "osc.pulse_width"}})"));   // glide drives pitch or osc.sync only
    CHECK(skipped(R"({"strike": {"target": "osc.drive"}})"));
}

// ---------------------------------------------------------------- rejection (§2, §3)

static void testRejected() {
    auto rejected = [](const std::string& text) {
        auto r = preset::parse(text);
        return !r.preset && !r.errors.empty();
    };
    const std::string good = withBody("");
    CHECK(!rejected(good));
    auto swap = [&](const std::string& from, const std::string& to) {
        std::string s = good;
        auto at = s.find(from);
        if (at == std::string::npos) { std::printf("  test bug: %s\n", from.c_str()); return s; }
        return s.replace(at, from.size(), to);
    };
    CHECK(rejected("[]"));
    CHECK(rejected("{\"format\": "));
    CHECK(rejected(swap("\"chromawave-preset\"", "\"roli-preset\"")));
    CHECK(rejected(swap("\"version\": 1", "\"version\": 2")));
    CHECK(rejected(swap("\"version\": 1", "\"version\": 1.5")));
    CHECK(rejected(swap(", \"license\": \"CC0-1.0\"", "")));
    CHECK(rejected(swap("\"name\": \"t\", ", "")));
    CHECK(rejected(swap("\"a.sfz\"", "\"/Users/me/a.sfz\"")));
    CHECK(rejected(swap("\"a.sfz\"", "\"C:/a.sfz\"")));
    CHECK(rejected(swap("\"a.sfz\"", "\"https://example.com/a.sfz\"")));
    CHECK(rejected(swap("\"a.sfz\"", "\"sounds\\\\a.sfz\"")));       // paths use '/'
    CHECK(rejected(swap("{\"sfz\": \"a.sfz\"}", "{}")));
    CHECK(rejected(swap("{\"sfz\": \"a.sfz\"}", "{\"sfz\": \"a.sfz\", \"synth\": {}}")));
    CHECK(rejected(swap("{\"sfz\": \"a.sfz\"}", "{\"synth\": {}}")));   // not a v1 kind yet
    // Unknown top-level keys are ignored with a warning (§2).
    auto extra = preset::parse(swap("\"version\": 1", "\"version\": 1, \"mood\": \"calm\""));
    CHECK(extra.preset && extra.warnings.size() == 1);
}

int main() {
    testFormatExample();
    testHarmonyExample();
    testHarmonyValues();
    testDefaults();
    testSkippedMappings();
    testRejected();
    testCharacterExamples();
    testCharacterValues();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
