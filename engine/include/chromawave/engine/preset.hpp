#pragma once
// Preset reader, version 1: docs/PRESET-FORMAT.md, harmony block docs/HARMONY.md §6,
// character block docs/CHARACTER.md.
// Load-time only (allocates). Errors reject the preset; warnings report what was
// skipped or ignored while the rest still loads (PRESET-FORMAT §4.2).
//
// Choices (ours) beyond the docs:
//  * an unknown `fallback` value skips its mapping, like an unknown target or curve;
//  * a harmony value that is out of range turns that stage off with a warning, and the
//    preset still loads (sound and expression are unaffected);
//  * `quantize: true` without a `scale` is a warning (there is nothing to quantise to).

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "chromawave/engine/engine.hpp"
#include "chromawave/harmony.hpp"
#include "chromawave/json.hpp"

namespace chromawave::engine::preset {

enum class Fallback { None, ModWheel, Expression };

struct Meta {
    std::string name, license, author, description;
    std::vector<std::string> tags;
};

struct Fallbacks { Fallback press = Fallback::None, glide = Fallback::None,
                   slide = Fallback::None, lift = Fallback::None; };

struct Preset {
    Meta meta;
    std::string sfz;            // relative to the preset file, '/' separators
    ExpressionMap expression;   // strike is always amp.velocity (§5)
    Fallbacks fallbacks;        // applied by preset::resolve (fallback.hpp, §6)
    harmony::Settings harmony;  // every stage off unless the block turns it on
    Character character;        // clean unless the block says otherwise (CHARACTER.md)
};

struct Result {
    std::optional<Preset> preset;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;
};

namespace detail {

inline bool safeRelativePath(const std::string& p) {
    if (p.empty() || p[0] == '/' || p.find('\\') != std::string::npos) return false;
    if (p.find("://") != std::string::npos) return false;
    if (p.size() >= 2 && p[1] == ':') return false;   // drive letter
    return true;
}

inline bool integral(const json::Value* v) {
    return v && v->isNumber() && v->number == static_cast<double>(static_cast<long long>(v->number));
}

struct TargetInfo { std::string_view name; Target target; float defaultAmount; };
inline constexpr TargetInfo kTargets[] = {
    {"amp.gain", Target::AmpGain, -12.0f},     {"pitch", Target::Pitch, 1.0f},
    {"filter.cutoff", Target::FilterCutoff, 2.0f}, {"filter.resonance", Target::FilterResonance, 6.0f},
    {"amp.release", Target::AmpRelease, 1.0f},
    // Character targets (CHARACTER.md "Expression targets").
    {"osc.drift", Target::OscDrift, 10.0f},           {"osc.pulse_width", Target::OscPulseWidth, 0.4f},
    {"osc.unison_detune", Target::OscUnisonDetune, 20.0f}, {"osc.shape", Target::OscShape, 1.0f},
    {"osc.sync", Target::OscSync, 12.0f},             {"osc.drive", Target::OscDrive, 1.0f},
    {"osc.wave_position", Target::OscWavePosition, 1.0f},
};

// PRESET-FORMAT §5 "allowed sources".
inline bool allowed(std::string_view source, Target t) {
    switch (t) {
    case Target::Pitch: return source == "glide";
    case Target::AmpRelease: return source == "lift";
    case Target::AmpGain:
    case Target::FilterCutoff:
    case Target::FilterResonance: return source != "strike";
    // Character targets read a 0-1 value, except osc.sync, which glide may also drive (ours).
    case Target::OscSync: return source != "strike";
    case Target::OscDrift:
    case Target::OscPulseWidth:
    case Target::OscUnisonDetune:
    case Target::OscShape:
    case Target::OscDrive:
    case Target::OscWavePosition: return source != "strike" && source != "glide";
    case Target::None: return false;
    }
    return false;
}

inline std::optional<int> pitchClass(const std::string& s) {
    static constexpr std::pair<std::string_view, int> names[] = {
        {"C", 0}, {"C#", 1}, {"Db", 1}, {"D", 2}, {"D#", 3}, {"Eb", 3}, {"E", 4}, {"F", 5},
        {"F#", 6}, {"Gb", 6}, {"G", 7}, {"G#", 8}, {"Ab", 8}, {"A", 9}, {"A#", 10}, {"Bb", 10}, {"B", 11}};
    for (const auto& n : names)
        if (n.first == s) return n.second;
    return std::nullopt;
}

class Reader {
public:
    Result run(std::string_view text) {
        auto doc = json::parse(text);
        if (!doc.value) {
            err("JSON error on line " + std::to_string(doc.line) + ": " + doc.error);
            return std::move(r_);
        }
        const json::Value& root = *doc.value;
        if (!root.isObject()) { err("preset must be a JSON object"); return std::move(r_); }
        for (const auto& m : root.members)
            if (m.first != "format" && m.first != "version" && m.first != "meta" && m.first != "sound" &&
                m.first != "expression" && m.first != "harmony" && m.first != "character")
                warn("unknown key " + m.first + " (ignored)");

        const json::Value* f = root.get("format");
        if (!f || !f->isString() || f->string != "chromawave-preset") err("format: must be \"chromawave-preset\"");
        const json::Value* v = root.get("version");
        if (!integral(v)) err("version: required integer");
        else if (v->number != 1) err("version: " + std::to_string(static_cast<long long>(v->number)) +
                                     " is not supported by this reader (1)");

        meta(root.get("meta"));
        sound(root.get("sound"));
        if (const json::Value* e = root.get("expression")) expression(*e);
        if (const json::Value* h = root.get("harmony")) harmonyBlock(*h);
        if (const json::Value* c = root.get("character")) characterBlock(*c);

        if (r_.errors.empty()) r_.preset = std::move(p_);
        return std::move(r_);
    }

private:
    void err(std::string m) { r_.errors.push_back(std::move(m)); }
    void warn(std::string m) { r_.warnings.push_back(std::move(m)); }

    void meta(const json::Value* m) {
        if (!m || !m->isObject()) { err("meta: required object"); return; }
        auto str = [&](const char* key, std::string& out, bool required) {
            const json::Value* s = m->get(key);
            if (s && s->isString() && !s->string.empty()) out = s->string;
            else if (s || required) err(std::string("meta.") + key + (required ? ": required non-empty string" : ": must be a string"));
        };
        str("name", p_.meta.name, true);
        str("license", p_.meta.license, true);   // SPDX identifier; a preset without one is rejected
        str("author", p_.meta.author, false);
        str("description", p_.meta.description, false);
        if (const json::Value* t = m->get("tags")) {
            if (!t->isArray()) err("meta.tags: must be an array of strings");
            else for (const auto& i : t->items) {
                if (i.isString()) p_.meta.tags.push_back(i.string);
                else err("meta.tags: must be an array of strings");
            }
        }
    }

    void sound(const json::Value* s) {
        if (!s || !s->isObject()) { err("sound: required object"); return; }
        if (s->members.size() != 1) { err("sound: exactly one sound kind"); return; }
        const auto& [kind, value] = s->members[0];
        if (kind != "sfz") { err("sound: unknown kind \"" + kind + "\" (v1 has sfz)"); return; }
        if (!value.isString() || !safeRelativePath(value.string))
            err("sound.sfz: a relative path with '/' separators (no absolute paths or URLs)");
        else p_.sfz = value.string;
    }

    void expression(const json::Value& e) {
        if (!e.isObject()) { err("expression: must be an object"); return; }
        for (const auto& [source, m] : e.members) {
            if (source != "strike" && source != "press" && source != "glide" && source != "slide" && source != "lift") {
                warn("expression." + source + ": unknown source (skipped)");
                continue;
            }
            mapping(source, m);
        }
    }

    void mapping(const std::string& source, const json::Value& m) {
        const std::string at = "expression." + source;
        if (!m.isObject()) { warn(at + ": must be an object (skipped)"); return; }
        const json::Value* t = m.get("target");
        if (!t || !t->isString()) { warn(at + ": target required (skipped)"); return; }

        if (source == "strike") {
            if (t->string != "amp.velocity") warn(at + ": strike only drives amp.velocity (skipped)");
            else if (m.get("fallback")) warn(at + ": fallback is not allowed on strike (skipped)");
            return;   // amp.velocity is always in effect
        }
        if (t->string == "amp.velocity") { warn(at + ": amp.velocity is for strike only (skipped)"); return; }

        const TargetInfo* info = nullptr;
        for (const auto& ti : kTargets)
            if (ti.name == t->string) info = &ti;
        if (!info) { warn(at + ": unknown target \"" + t->string + "\" (skipped)"); return; }
        if (!allowed(source, info->target)) {
            warn(at + ": " + t->string + " cannot be driven by " + source + " (skipped)");
            return;
        }

        Mapping out;
        out.target = info->target;
        out.amount = info->defaultAmount;
        if (const json::Value* a = m.get("amount")) {
            if (!a->isNumber()) { warn(at + ".amount: must be a number (skipped)"); return; }
            out.amount = static_cast<float>(a->number);
        }
        if (const json::Value* c = m.get("curve")) {
            if (source == "glide") {
                warn(at + ".curve: not used for glide (ignored)");
            } else if (c->isString() && c->string == "linear") out.curve = Curve::Linear;
            else if (c->isString() && c->string == "square") out.curve = Curve::Square;
            else if (c->isString() && c->string == "sqrt") out.curve = Curve::Sqrt;
            else { warn(at + ".curve: unknown curve (skipped)"); return; }
        }
        Fallback fb = Fallback::None;
        if (const json::Value* fv = m.get("fallback")) {
            if (fv->isString() && fv->string == "none") fb = Fallback::None;
            else if (fv->isString() && fv->string == "mod_wheel") fb = Fallback::ModWheel;
            else if (fv->isString() && fv->string == "expression") fb = Fallback::Expression;
            else { warn(at + ".fallback: unknown fallback (skipped)"); return; }
        }
        if (const json::Value* b = m.get("base_hz")) {
            if (out.target != Target::FilterCutoff) {
                warn(at + ".base_hz: only used with filter.cutoff (ignored)");
            } else if (!b->isNumber() || b->number <= 0) {
                warn(at + ".base_hz: must be a positive number (skipped)");
                return;
            } else {
                out.baseHz = static_cast<float>(b->number);
            }
        }
        for (const auto& kv : m.members)
            if (kv.first != "target" && kv.first != "amount" && kv.first != "curve" &&
                kv.first != "fallback" && kv.first != "base_hz")
                warn(at + "." + kv.first + ": unknown key (ignored)");

        ExpressionMap& x = p_.expression;
        if (source == "press") { x.press = out; p_.fallbacks.press = fb; }
        else if (source == "glide") { x.glide = out; p_.fallbacks.glide = fb; }
        else if (source == "slide") { x.slide = out; p_.fallbacks.slide = fb; }
        else if (source == "lift") { x.lift = out; p_.fallbacks.lift = fb; }
    }

    void harmonyBlock(const json::Value& h) {
        if (!h.isObject()) { warn("harmony: must be an object (ignored)"); return; }
        harmony::Settings& s = p_.harmony;
        bool haveScale = false;

        if (const json::Value* sc = h.get("scale")) {
            std::optional<int> root;
            if (sc->isObject()) if (const json::Value* rv = sc->get("root"); rv && rv->isString()) root = pitchClass(rv->string);
            std::optional<harmony::Scale> scale;
            if (!root) {
                warn("harmony.scale.root: C, C#/Db … B (scale ignored)");
            } else if (const json::Value* n = sc->get("name"); n && n->isString()) {
                scale = harmony::Scale::named(n->string, *root);
                if (!scale) warn("harmony.scale.name: unknown scale \"" + n->string + "\" (ignored)");
            } else if (const json::Value* iv = sc->get("intervals"); iv && iv->isArray()) {
                std::vector<int> ints;
                for (const auto& i : iv->items) ints.push_back(integral(&i) ? static_cast<int>(i.number) : -1);
                scale = harmony::Scale::custom(ints, *root);
                if (!scale) warn("harmony.scale.intervals: 1-12 distinct values 0-11 including 0 (ignored)");
            } else {
                warn("harmony.scale: needs name or intervals (ignored)");
            }
            if (scale) { s.scale = *scale; haveScale = true; }
        }

        if (const json::Value* q = h.get("quantize")) {
            if (!q->isBool()) warn("harmony.quantize: must be true or false (ignored)");
            else if (q->boolean && !haveScale) warn("harmony.quantize: no scale to quantise to (off)");
            else s.quantize = q->boolean;
        }

        if (const json::Value* c = h.get("chord")) {
            const json::Value* kind = c->isObject() ? c->get("kind") : nullptr;
            if (kind && kind->isString() && kind->string == "fixed") {
                std::vector<int> ints;
                if (const json::Value* iv = c->get("intervals"); iv && iv->isArray())
                    for (const auto& i : iv->items) ints.push_back(integral(&i) ? static_cast<int>(i.number) : 1000);
                s.chord = harmony::Chord::fixed(std::span<const int>(ints));
                if (s.chord.kind == harmony::Chord::Kind::Off)
                    warn("harmony.chord.intervals: 1-8 integers in -48..48 including 0 (chord off)");
            } else if (kind && kind->isString() && kind->string == "diatonic") {
                int notes = 3, inversion = 0;
                bool spread = false, ok = true;
                if (const json::Value* n = c->get("notes")) { ok = ok && integral(n); if (ok) notes = static_cast<int>(n->number); }
                if (const json::Value* n = c->get("inversion")) { ok = ok && integral(n); if (ok) inversion = static_cast<int>(n->number); }
                if (const json::Value* n = c->get("spread")) { ok = ok && n->isBool(); if (ok) spread = n->boolean; }
                if (!haveScale) warn("harmony.chord: diatonic needs a scale (chord off)");
                else {
                    s.chord = ok ? harmony::Chord::diatonic(notes, inversion, spread) : harmony::Chord{};
                    if (s.chord.kind == harmony::Chord::Kind::Off)
                        warn("harmony.chord: notes 2-7, inversion 0..notes-1, spread boolean (chord off)");
                }
            } else {
                warn("harmony.chord.kind: fixed or diatonic (chord off)");
            }
        }

        if (const json::Value* a = h.get("arp")) arp(a);

        for (const auto& kv : h.members)
            if (kv.first != "scale" && kv.first != "quantize" && kv.first != "chord" && kv.first != "arp")
                warn("harmony." + kv.first + ": unknown key (ignored)");
    }

    // CHARACTER.md "Preset syntax". A value that is out of range or of the wrong type is
    // reported and that setting stays clean; the rest of the block still applies (ours).
    void characterBlock(const json::Value& c) {
        if (!c.isObject()) { warn("character: must be an object (ignored)"); return; }
        Character& ch = p_.character;
        auto number = [&](const json::Value* v, const std::string& at, double lo, double hi, float& out) {
            if (!v) return;
            if (!v->isNumber() || v->number < lo || v->number > hi) {
                warn("character." + at + ": a number " + range(lo, hi) + " (ignored)");
                return;
            }
            out = static_cast<float>(v->number);
        };
        auto group = [&](const char* name, std::initializer_list<const char*> keys) -> const json::Value* {
            const json::Value* g = c.get(name);
            if (!g) return nullptr;
            if (!g->isObject()) { warn(std::string("character.") + name + ": must be an object (ignored)"); return nullptr; }
            for (const auto& kv : g->members) {
                bool known = false;
                for (const char* k : keys) known = known || kv.first == k;
                if (!known) warn(std::string("character.") + name + "." + kv.first + ": unknown key (ignored)");
            }
            return g;
        };

        if (const json::Value* s = c.get("seed")) {
            if (integral(s) && s->number >= 0 && s->number <= 4294967295.0) ch.seed = static_cast<std::uint32_t>(s->number);
            else warn("character.seed: integer 0-4294967295 (ignored)");
        }
        if (const json::Value* g = group("start_phase", {"mode", "amount"})) {
            if (const json::Value* m = g->get("mode")) {
                if (m->isString() && m->string == "reset") ch.startPhase = StartPhase::Reset;
                else if (m->isString() && m->string == "free") ch.startPhase = StartPhase::Free;
                else if (m->isString() && m->string == "random") ch.startPhase = StartPhase::Random;
                else warn("character.start_phase.mode: reset, free or random (ignored)");
            }
            number(g->get("amount"), "start_phase.amount", 0, 1, ch.startPhaseAmount);
        }
        if (const json::Value* g = group("drift", {"amount", "offset", "rate"})) {
            number(g->get("amount"), "drift.amount", 0, 50, ch.driftCents);
            number(g->get("offset"), "drift.offset", 0, 50, ch.driftOffsetCents);
            number(g->get("rate"), "drift.rate", 0.01, 20, ch.driftRateHz);
        }
        number(c.get("pulse_width"), "pulse_width", 0.05, 0.95, ch.pulseWidth);
        if (const json::Value* g = group("unison", {"voices", "detune", "spread"})) {
            if (const json::Value* n = g->get("voices")) {
                if (integral(n) && n->number >= 1 && n->number <= kMaxUnison) ch.unisonVoices = static_cast<int>(n->number);
                else warn("character.unison.voices: integer 1-8 (ignored)");
            }
            number(g->get("detune"), "unison.detune", 0, 100, ch.unisonDetuneCents);
            number(g->get("spread"), "unison.spread", 0, 1, ch.unisonSpread);
        }
        number(c.get("shape"), "shape", 0, 1, ch.shape);
        number(c.get("sync"), "sync", 1, 16, ch.syncRatio);
        number(c.get("drive"), "drive", 0, 1, ch.drive);
        if (const json::Value* g = group("wavetable", {"table", "position"})) {
            const json::Value* t = g->get("table");
            if (t && t->isString() && t->string == "harmonic") ch.wavetable = Wavetable::Harmonic;
            else if (t && t->isString() && t->string == "odd") ch.wavetable = Wavetable::Odd;
            else warn("character.wavetable.table: harmonic or odd (wavetable off)");
            number(g->get("position"), "wavetable.position", 0, 1, ch.wavePosition);
        }
        for (const auto& kv : c.members) {
            static constexpr std::string_view known[] = {"seed", "start_phase", "drift", "pulse_width", "unison",
                                                         "shape", "sync", "drive", "wavetable"};
            bool ok = false;
            for (auto k : known) ok = ok || kv.first == k;
            if (!ok) warn("character." + kv.first + ": unknown key (ignored)");
        }
    }

    static std::string range(double lo, double hi) {
        auto f = [](double x) {
            std::string s = std::to_string(x);
            s.erase(s.find_last_not_of('0') + 1);
            if (!s.empty() && s.back() == '.') s.pop_back();
            return s;
        };
        return f(lo) + "-" + f(hi);
    }

    void arp(const json::Value* a) {
        if (!a->isObject()) { warn("harmony.arp: must be an object (arp off)"); return; }
        harmony::Arp arp;
        arp.on = true;
        auto off = [&](const std::string& m) { warn("harmony.arp." + m + " (arp off)"); arp.on = false; };

        if (const json::Value* p = a->get("pattern")) {
            static constexpr std::pair<std::string_view, harmony::Pattern> names[] = {
                {"up", harmony::Pattern::Up}, {"down", harmony::Pattern::Down},
                {"up_down", harmony::Pattern::UpDown}, {"as_played", harmony::Pattern::AsPlayed},
                {"random", harmony::Pattern::Random}};
            bool found = false;
            for (const auto& n : names)
                if (p->isString() && n.first == p->string) { arp.pattern = n.second; found = true; }
            if (!found) off("pattern: up, down, up_down, as_played or random");
        }
        if (const json::Value* r = a->get("rate")) {
            static constexpr std::pair<std::string_view, double> rates[] = {
                {"1/4", 1.0}, {"1/8", 0.5}, {"1/16", 0.25}, {"1/32", 0.125},
                {"1/8t", 1.0 / 3.0}, {"1/16t", 1.0 / 6.0}};
            bool found = false;
            for (const auto& n : rates)
                if (r->isString() && n.first == r->string) { arp.rate = n.second; found = true; }
            if (!found) off("rate: 1/4, 1/8, 1/16, 1/32, 1/8t or 1/16t");
        }
        if (const json::Value* o = a->get("octaves")) {
            if (integral(o) && o->number >= 1 && o->number <= 4) arp.octaves = static_cast<int>(o->number);
            else off("octaves: 1-4");
        }
        if (const json::Value* g = a->get("gate")) {
            if (g->isNumber() && g->number >= 0.05 && g->number <= 1.0) arp.gate = g->number;
            else off("gate: 0.05-1");
        }
        if (const json::Value* sd = a->get("seed")) {
            if (integral(sd) && sd->number >= 0 && sd->number <= 4294967295.0)
                arp.seed = static_cast<std::uint32_t>(sd->number);
            else off("seed: integer 0-4294967295");
        }
        p_.harmony.arp = arp;
    }

    Result r_;
    Preset p_;
};

} // namespace detail

inline Result parse(std::string_view text) { return detail::Reader{}.run(text); }

} // namespace chromawave::engine::preset
