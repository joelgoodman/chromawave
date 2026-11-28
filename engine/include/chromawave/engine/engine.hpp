// Sound engine (WP-11, ADR 002): voices driven by canonical NoteEvents. A voice's
// source is a sample or an oscillator (SFZ built-in generators, SFZ-SUPPORT §5); both
// share the envelope, filter, pitch and expression code below. Oscillator voices can
// carry character (WP-12, docs/CHARACTER.md, settings in character.hpp); with clean
// settings they run the WP-11 oscillator unchanged.
//
// Threading: prepare(), setInstrument() and setCharacter() allocate and must not run on
// the audio thread. noteEvent() and render() never allocate or lock (checked by
// test_voices, test_osc and test_character).
//
// NoteEvent kinds. The frozen NoteEvent has no explicit kind field; the core's
// InputAdapter (core/include/chromawave/input.hpp) produces three shapes, read here as:
//   lift has a value                         -> note-off
//   pressure, bendSemis or timbre has value  -> per-note update
//   otherwise, velocity > 0                  -> note-on
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

#include "chromawave/canonical.hpp"
#include "chromawave/engine/character.hpp"
#include "chromawave/engine/sfz.hpp"

namespace chromawave::engine {

// docs/PRESET-FORMAT.md §5.
enum class Target {
    None, AmpGain, Pitch, FilterCutoff, FilterResonance, AmpRelease,
    // Character targets (docs/CHARACTER.md): oscillator voices only.
    OscDrift, OscPulseWidth, OscUnisonDetune, OscShape, OscSync, OscDrive, OscWavePosition
};
enum class Curve { Linear, Square, Sqrt };

// Where a mapping reads its value (PRESET-FORMAT §6). PerNote reads the NoteEvent field;
// Off is an absent dimension with fallback "none" (the target stays at its base);
// ModWheel / Expression read that global control (CC1 / CC11, 0-1) for every note.
// preset::resolve (fallback.hpp) picks one from the preset and the device's capabilities.
enum class Source { PerNote, Off, ModWheel, Expression };

// Global controls the host passes in separately (they are not part of NoteEvent, §6).
enum class GlobalControl { ModWheel, Expression };

struct Mapping {
    Target target = Target::None;
    float amount = 0.0f;
    Curve curve = Curve::Linear;
    std::optional<float> baseHz;    // filter.cutoff when the sound has no filter
    Source source = Source::PerNote;
};

// strike always uses the sound's own velocity tracking (amp.velocity).
struct ExpressionMap {
    Mapping press;
    Mapping glide{Target::Pitch, 1.0f, Curve::Linear, std::nullopt};
    Mapping slide;
    Mapping lift;
};

struct VoiceState {
    int noteId = -1;
    int region = -1;                // index into Instrument::regions
    bool releasing = false;
    double pitch = 0.0;             // played pitch in MIDI units, including glide
    std::optional<float> cutoffHz;  // current (smoothed) cutoff; unset = no filter
    float resonanceDb = 0.0f;
    float gainDb = 0.0f;            // expression gain on top of the region's volume
    float releaseSeconds = 0.0f;    // release time in use (after amp.release)
    // Character values in use (smoothed, after expression); CHARACTER.md.
    float driftCents = 0.0f, pulseWidth = 0.5f, unisonDetuneCents = 0.0f, shape = 0.0f,
          syncRatio = 1.0f, drive = 0.0f, wavePosition = 0.0f;
};

class Engine {
public:
    // Allocates all voice storage. Not for the audio thread.
    void prepare(double sampleRate, int maxVoices) {
        rate_ = sampleRate;
        clock_ = 0;
        voices_.assign(static_cast<std::size_t>(std::max(1, maxVoices)), Voice{});
        notes_.assign(kNoteSlots, NoteRecord{});
    }

    // Not for the audio thread. The instrument must outlive its use here.
    void setInstrument(const sfz::Instrument* in) {
        in_ = in;
        for (auto& v : voices_) v.active = false;
        seqCounters_.assign(in ? in->regions.size() : 0, 0);
    }

    // Character settings (docs/CHARACTER.md). Builds a wavetable when one is named, so
    // not for the audio thread; voices that are sounding stop, as for setInstrument.
    void setCharacter(const Character& c) {
        ch_ = c;
        ch_.unisonVoices = std::clamp(ch_.unisonVoices, 1, kMaxUnison);
        if (tables_.type() != c.wavetable) tables_.build(c.wavetable);
        for (auto& v : voices_) v.active = false;
    }

    void setExpression(const ExpressionMap& m) {
        map_ = m;
        for (auto& v : voices_) if (v.active) retarget(v, false);
    }

    // Latest value of a global control, 0-1. Never allocates (audio thread). Until the
    // host sets one, a mapping that falls back to it has no value: its target stays at
    // base (ours, PRESET-FORMAT §6).
    void setGlobal(GlobalControl c, float value) {
        (c == GlobalControl::ModWheel ? modWheel_ : expression_) = std::clamp(value, 0.0f, 1.0f);
        for (auto& v : voices_) if (v.active) retarget(v, false);
    }

    void noteEvent(const NoteEvent& e) {
        if (!in_) return;
        if (e.lift.has_value()) { noteOff(e); return; }
        if (e.pressure || e.bendSemis || e.timbre) { update(e); return; }
        if (e.velocity > 0.0f) noteOn(e);
    }

    void render(float* left, float* right, int frames) {
        for (int i = 0; i < frames; ++i) left[i] = right[i] = 0.0f;
        if (!in_) return;
        for (auto& v : voices_) {
            if (!v.active) continue;
            for (int i = 0; i < frames && v.active; ++i) {
                float l = 0.0f, r = 0.0f;
                step(v, l, r);
                left[i] += l;
                right[i] += r;
            }
        }
        clock_ += static_cast<std::uint64_t>(std::max(frames, 0));
    }

    int activeVoices() const {
        int n = 0;
        for (const auto& v : voices_) n += v.active ? 1 : 0;
        return n;
    }

    // Voices in allocation order (oldest first). Allocates: tests and UI only.
    std::vector<VoiceState> voices() const {
        std::vector<const Voice*> act;
        for (const auto& v : voices_) if (v.active) act.push_back(&v);
        std::sort(act.begin(), act.end(), [](auto* a, auto* b) { return a->serial < b->serial; });
        std::vector<VoiceState> out;
        for (const Voice* v : act) {
            VoiceState s;
            s.noteId = v->noteId;
            s.region = v->region;
            s.releasing = v->releasing;
            s.pitch = v->notePitch + v->glide.cur;
            s.gainDb = static_cast<float>(v->gainDb.cur);
            s.releaseSeconds = v->releaseSeconds;
            if (v->hasFilter) s.cutoffHz = static_cast<float>(v->cutoff.cur);
            s.resonanceDb = static_cast<float>(v->resonance.cur);
            s.driftCents = static_cast<float>(v->drift.cur);
            s.pulseWidth = static_cast<float>(v->pulseWidth.cur);
            s.unisonDetuneCents = static_cast<float>(v->detune.cur);
            s.shape = static_cast<float>(v->shape.cur);
            s.syncRatio = static_cast<float>(syncRatio(*v));
            s.drive = static_cast<float>(v->drive.cur);
            s.wavePosition = static_cast<float>(v->wavePos.cur);
            out.push_back(s);
        }
        return out;
    }

private:
    enum class Stage { Attack, Decay, Sustain, Release };

    // Linear ramp to a new value over a fixed number of frames (PRESET-FORMAT §7).
    struct Ramp {
        double cur = 0.0, target = 0.0, step = 0.0;
        int left = 0;
        void jump(double v) { cur = target = v; left = 0; }
        void to(double v, int frames) {
            if (v == target && left == 0) return;
            target = v;
            left = std::max(1, frames);
            step = (target - cur) / left;
        }
        bool advance() {
            if (left == 0) return false;
            cur = (--left == 0) ? target : cur + step;
            return true;
        }
    };
    static constexpr std::size_t kNoteSlots = 256;

    // One oscillator of a character voice; a voice has one per unison voice.
    struct Osc {
        double phase = 0.0;          // phase in cycles, [0, 1); the sync master
        double slave = 0.0;          // sync slave phase
        double post = 0.0;           // band-limiting residual owed to the next sample (sync)
        double offset = 0.0;         // unison position, -1..1
        double driftOffset = 0.0;    // fixed tuning offset, -1..1
        double driftFrom = 0.0, driftTo = 0.0, driftPos = 0.0;   // wander, -1..1
        double panL = 1.0, panR = 1.0;
        character::Rng rng;
    };

    struct Voice {
        bool active = false;
        bool releasing = false;
        std::uint64_t serial = 0;
        int noteId = -1;
        int region = -1;
        const sfz::Region* r = nullptr;
        const sample::SampleData* s = nullptr;   // null for a generator
        sfz::Generator gen = sfz::Generator::None;
        double phase = 0.0;         // oscillator phase in cycles, [0, 1)
        std::uint32_t noise = 1;    // xorshift32 state, never 0
        double notePitch = 0.0;     // key pitch from the note-on
        double pos = 0.0;           // frame position in the sample
        Stage stage = Stage::Attack;
        float level = 0.0f;         // envelope level 0..1
        float releaseStep = 0.0f;
        float releaseSeconds = 0.0f;
        float gain = 1.0f;          // velocity tracking x region volume
        float panL = 1.0f, panR = 1.0f;
        bool hasFilter = false;
        sfz::FilterType filType = sfz::FilterType::Lpf2p;
        float baseCutoff = 0.0f;    // Hz: region cutoff, or a mapping's base_hz
        std::optional<float> pressure, timbre, bendSemis, lift;   // latest per-note values
        Ramp glide;                 // semitones added to the note pitch
        Ramp cutoff;                // Hz
        Ramp resonance;             // dB
        Ramp gainDb;                // expression gain, dB
        float gainLin = 1.0f;
        float s1[2] = {0, 0}, s2[2] = {0, 0};   // filter state per channel
        // Character (CHARACTER.md): set at the note-on for generator voices.
        bool character = false;
        int oscCount = 1;
        Osc osc[kMaxUnison];
        Ramp drift;                 // wander amount, cents
        Ramp pulseWidth;            // duty, 0.05-0.95
        Ramp detune;                // unison detune, cents
        Ramp shape;                 // 0-1
        Ramp syncSemis;             // semitones added to the sync ratio
        Ramp drive;                 // 0-1
        Ramp wavePos;               // 0-1
        double driveIn[2] = {0.0, 0.0};   // last drive input per channel
    };

    struct NoteRecord { int id = -1; double pitch = 0.0; int velocity = 0; };

    static int velocity127(float v) {
        int i = static_cast<int>(std::lround(v * 127.0f));
        return std::clamp(i, 1, 127);
    }

    bool matches(std::size_t i, const sfz::Region& r, int key, int vel, sfz::Trigger trig) {
        if (!r.plays || !r.keyTriggered || r.trigger != trig) return false;
        // *silence and unresolved samples make no sound.
        if (r.sampleIndex < 0 && r.generator == sfz::Generator::None) return false;
        if (key < r.lokey || key > r.hikey || vel < r.lovel || vel > r.hivel) return false;
        if (r.seqLength > 1) {
            int n = seqCounters_[i]++;
            if (n % r.seqLength + 1 != r.seqPosition) return false;
        }
        return true;
    }

    void startVoices(int id, double pitch, int vel, sfz::Trigger trig) {
        const int key = static_cast<int>(std::lround(pitch));
        for (std::size_t i = 0; i < in_->regions.size(); ++i) {
            const auto& r = in_->regions[i];
            if (!matches(i, r, key, vel, trig)) continue;
            Voice& v = allocate();
            v = Voice{};
            v.active = true;
            v.serial = ++serial_;
            v.noteId = id;
            v.region = static_cast<int>(i);
            v.r = &r;
            v.gen = r.generator;
            if (v.gen == sfz::Generator::None)
                v.s = &in_->samples[static_cast<std::size_t>(r.sampleIndex)];
            // Each voice's noise starts from its own seed (ours): chords are not one signal.
            v.noise = static_cast<std::uint32_t>(serial_ * 2654435761u) | 1u;
            v.notePitch = pitch;
            v.pos = static_cast<double>(r.offset);
            v.releaseSeconds = r.ampegRelease;
            if (r.ampegAttack <= 0.0f) { v.level = 1.0f; v.stage = Stage::Decay; }
            v.gain = velocityGain(vel, r.ampVeltrack) *
                     static_cast<float>(std::pow(10.0, r.volume / 20.0));
            // Balance law (ours, SFZ-SUPPORT §3): centre leaves both channels at full level.
            v.panL = r.pan > 0.0f ? 1.0f - r.pan / 100.0f : 1.0f;
            v.panR = r.pan < 0.0f ? 1.0f + r.pan / 100.0f : 1.0f;
            v.filType = r.filType;
            retarget(v, true);
            if (v.gen != sfz::Generator::None && (ch_.active() || mapsCharacter())) startCharacter(v);
        }
    }

    bool mapsCharacter() const {
        auto osc = [](Target t) { return t >= Target::OscDrift; };
        return osc(map_.press.target) || osc(map_.glide.target) || osc(map_.slide.target) ||
               osc(map_.lift.target);
    }

    // Unison layout, start phases and drift for a new character voice (CHARACTER.md).
    void startCharacter(Voice& v) {
        v.character = true;
        v.oscCount = v.gen == sfz::Generator::Noise ? 1 : ch_.unisonVoices;
        const double base = v.r->pitchKeycenter - 69 + semitoneShift(v);
        for (int k = 0; k < v.oscCount; ++k) {
            Osc& o = v.osc[k];
            o = Osc{};
            o.rng = character::Rng::seeded(ch_.seed, v.serial, k);
            // Draw in a fixed order whatever is switched on, so one setting never moves
            // another's random values.
            const double phaseDraw = o.rng.unit();
            o.driftOffset = o.rng.signedUnit();
            o.driftFrom = o.rng.signedUnit();
            o.driftTo = o.rng.signedUnit();
            if (v.oscCount > 1) {
                o.offset = 2.0 * k / (v.oscCount - 1) - 1.0;
                const double p = ch_.unisonSpread * o.offset;   // balance law as for region pan
                o.panL = p > 0.0 ? 1.0 - p : 1.0;
                o.panR = p < 0.0 ? 1.0 + p : 1.0;
            }
            switch (ch_.startPhase) {
                case StartPhase::Reset: break;
                case StartPhase::Random:
                    o.phase = std::clamp(static_cast<double>(ch_.startPhaseAmount), 0.0, 1.0) * phaseDraw;
                    break;
                case StartPhase::Free: {   // as if it had run since the engine started
                    const double hz = 440.0 * std::pow(2.0, (base + oscCents(v, o) / 100.0) / 12.0);
                    o.phase = std::fmod(static_cast<double>(clock_) * hz / rate_, 1.0);
                    break;
                }
            }
            if (o.phase >= 1.0) o.phase = 0.0;
            o.slave = o.phase;   // a slave that has run in sync with its master
            const double ratio = syncRatio(v);
            if (ratio > 1.0) o.slave = std::fmod(o.phase * ratio, 1.0);
        }
    }

    Voice& allocate() {
        for (auto& v : voices_) if (!v.active) return v;
        Voice* pick = nullptr;
        for (auto& v : voices_)    // oldest releasing voice first
            if (v.releasing && (!pick || v.serial < pick->serial)) pick = &v;
        if (!pick)
            for (auto& v : voices_)
                if (!pick || v.serial < pick->serial) pick = &v;
        return *pick;
    }

    void noteOn(const NoteEvent& e) {
        const int vel = velocity127(e.velocity);
        NoteRecord& rec = notes_[static_cast<std::size_t>(noteCursor_++ % kNoteSlots)];
        rec = {e.id, e.pitch, vel};
        startVoices(e.id, e.pitch, vel, sfz::Trigger::Attack);
    }

    void noteOff(const NoteEvent& e) {
        if (e.id < 0) return;
        for (auto& v : voices_) {
            if (!v.active || v.noteId != e.id || v.releasing) continue;
            if (v.r->loopMode == sfz::LoopMode::OneShot) continue;   // never set on generators
            // Lift is read once, at the note-off, whatever its source (ours, §6).
            v.lift = read(map_.lift, e.lift);
            if (map_.lift.target == Target::AmpRelease && v.lift) {
                const float x = shape(map_.lift.curve, *v.lift);
                v.releaseSeconds = v.r->ampegRelease *
                                   static_cast<float>(std::pow(2.0, map_.lift.amount * (2.0f * x - 1.0f)));
            }
            retarget(v, false);
            beginRelease(v);
        }
        for (auto& rec : notes_) {
            if (rec.id != e.id) continue;
            startVoices(e.id, rec.pitch, rec.velocity, sfz::Trigger::Release);
            rec.id = -1;
            break;
        }
    }

    void update(const NoteEvent& e) {
        for (auto& v : voices_) {
            if (!v.active || v.noteId != e.id) continue;
            if (e.pressure) v.pressure = e.pressure;
            if (e.timbre) v.timbre = e.timbre;
            if (e.bendSemis) v.bendSemis = e.bendSemis;
            retarget(v, false);
        }
    }

    static float shape(Curve c, float x) {
        x = std::clamp(x, 0.0f, 1.0f);
        switch (c) {
            case Curve::Square: return x * x;
            case Curve::Sqrt: return std::sqrt(x);
            default: return x;
        }
    }

    // A mapping's value: the per-note one, a global control, or none (PRESET-FORMAT §6).
    std::optional<float> read(const Mapping& m, const std::optional<float>& perNote) const {
        switch (m.source) {
            case Source::PerNote: return perNote;
            case Source::ModWheel: return modWheel_;
            case Source::Expression: return expression_;
            case Source::Off: break;
        }
        return std::nullopt;
    }

    // Recomputes every modulated target from the voice's per-note values or the global
    // controls its mappings fall back to (PRESET-FORMAT §5, §6). A mapping without a
    // value contributes nothing: its target stays at base.
    void retarget(Voice& v, bool immediate) {
        const sfz::Region& r = *v.r;
        const int frames = static_cast<int>(std::lround(0.005 * rate_));
        double octaves = 0.0, gain = 0.0, res = r.resonance;
        double drift = ch_.driftCents, pw = ch_.pulseWidth, detune = ch_.unisonDetuneCents,
               edge = ch_.shape, syncSemis = 0.0, drive = ch_.drive, wavePos = ch_.wavePosition;
        std::optional<float> baseHz;
        auto apply = [&](const Mapping& m, const std::optional<float>& value) {
            if (m.target == Target::FilterCutoff && m.baseHz && !baseHz) baseHz = m.baseHz;
            if (!value) return;
            const float x = shape(m.curve, *value);
            switch (m.target) {
                case Target::FilterCutoff: octaves += m.amount * x; break;
                case Target::AmpGain: gain += m.amount * x; break;
                case Target::FilterResonance: res += m.amount * x; break;
                case Target::OscDrift: drift += m.amount * x; break;
                case Target::OscPulseWidth: pw += m.amount * x; break;
                case Target::OscUnisonDetune: detune += m.amount * x; break;
                case Target::OscShape: edge += m.amount * x; break;
                case Target::OscSync: syncSemis += m.amount * x; break;
                case Target::OscDrive: drive += m.amount * x; break;
                case Target::OscWavePosition: wavePos += m.amount * x; break;
                default: break;
            }
        };
        apply(map_.press, read(map_.press, v.pressure));
        apply(map_.slide, read(map_.slide, v.timbre));
        apply(map_.lift, v.lift);   // already read at the note-off

        v.hasFilter = r.cutoff.has_value() || baseHz.has_value();
        v.baseCutoff = r.cutoff ? *r.cutoff : baseHz.value_or(0.0f);
        const double cutoff =
            std::clamp(v.baseCutoff * std::pow(2.0, octaves), 10.0, 0.45 * rate_);
        // A global fallback's 0-1 value stands in for the bend in semitones (ours, §6).
        const std::optional<float> bendIn = read(map_.glide, v.bendSemis);
        const double glide = (map_.glide.target == Target::Pitch && bendIn)
                                 ? static_cast<double>(map_.glide.amount) * *bendIn
                                 : 0.0;
        // Glide can drive the sync ratio instead of the pitch: x is the bend (CHARACTER.md §6).
        if (map_.glide.target == Target::OscSync && bendIn)
            syncSemis += static_cast<double>(map_.glide.amount) * *bendIn;
        gain = std::min(gain, 24.0);
        res = std::clamp(res, 0.0, 40.0);
        drift = std::clamp(drift, 0.0, 50.0);
        pw = std::clamp(pw, 0.05, 0.95);
        detune = std::clamp(detune, 0.0, 100.0);
        edge = std::clamp(edge, 0.0, 1.0);
        syncSemis = std::clamp(syncSemis, -48.0, 48.0);
        drive = std::clamp(drive, 0.0, 1.0);
        wavePos = std::clamp(wavePos, 0.0, 1.0);
        Ramp* ramps[] = {&v.glide, &v.cutoff, &v.resonance, &v.gainDb, &v.drift, &v.pulseWidth,
                         &v.detune, &v.shape, &v.syncSemis, &v.drive, &v.wavePos};
        const double values[] = {glide, cutoff, res, gain, drift, pw, detune, edge, syncSemis, drive, wavePos};
        for (std::size_t i = 0; i < std::size(values); ++i) {
            if (immediate) ramps[i]->jump(values[i]);
            else ramps[i]->to(values[i], frames);
        }
        v.gainLin = static_cast<float>(std::pow(10.0, v.gainDb.cur / 20.0));
    }

    void beginRelease(Voice& v) {
        v.releasing = true;
        v.stage = Stage::Release;
        const double frames = std::max(1.0, static_cast<double>(v.releaseSeconds) * rate_);
        v.releaseStep = static_cast<float>(v.level / frames);
    }

    // SFZ-SUPPORT §3.1: c = (v/127)^2, t = amp_veltrack/100.
    static float velocityGain(int vel, float veltrack) {
        const float c = (vel / 127.0f) * (vel / 127.0f);
        const float t = veltrack / 100.0f;
        return t >= 0.0f ? 1.0f - t * (1.0f - c) : -t * (1.0f - c);
    }

    // Linear interpolation; positions past the last frame read the last frame.
    static float read(const sample::SampleData& s, double pos, std::uint32_t ch) {
        if (s.frames == 0) return 0.0f;
        const std::uint64_t last = s.frames - 1;
        const double p = std::clamp(pos, 0.0, static_cast<double>(last));
        const auto i0 = static_cast<std::uint64_t>(p);
        const auto i1 = std::min(i0 + 1, last);
        const float f = static_cast<float>(p - static_cast<double>(i0));
        const float a = s.samples[static_cast<std::size_t>(i0 * s.channels + ch)];
        const float b = s.samples[static_cast<std::size_t>(i1 * s.channels + ch)];
        return a + (b - a) * f;
    }

    // Zero-delay-feedback state-variable filter (2-pole) and one-pole, per channel.
    float filter(Voice& v, int ch, float x) const {
        const double fc = std::clamp(v.cutoff.cur, 10.0, 0.45 * rate_);
        const double g = std::tan(3.14159265358979323846 * fc / rate_);
        float& z1 = v.s1[ch];
        float& z2 = v.s2[ch];
        using F = sfz::FilterType;
        if (v.filType == F::Lpf1p || v.filType == F::Hpf1p) {
            const double gg = g / (1.0 + g);
            const double vv = (x - z1) * gg;
            const double lp = vv + z1;
            z1 = static_cast<float>(lp + vv);
            return static_cast<float>(v.filType == F::Lpf1p ? lp : x - lp);
        }
        // Resonance in dB sets Q; 0 dB is Butterworth (ours).
        const double q = std::max(0.7071, std::pow(10.0, v.resonance.cur / 20.0) * 0.7071);
        const double k = 1.0 / q;
        const double a1 = 1.0 / (1.0 + g * (g + k));
        const double a2 = g * a1;
        const double a3 = g * a2;
        const double v3 = x - z2;
        const double v1 = a1 * z1 + a2 * v3;
        const double v2 = z2 + a2 * z1 + a3 * v3;
        z1 = static_cast<float>(2.0 * v1 - z1);
        z2 = static_cast<float>(2.0 * v2 - z2);
        switch (v.filType) {
            case F::Hpf2p: return static_cast<float>(x - k * v1 - v2);
            case F::Bpf2p: return static_cast<float>(v1);
            case F::Brf2p: return static_cast<float>(x - k * v1);
            default: return static_cast<float>(v2);
        }
    }

    // Advances one voice by one output frame and returns its contribution.
    void step(Voice& v, float& outL, float& outR) {
        const sfz::Region& r = *v.r;
        // Envelope (linear segments, SFZ ampeg times in seconds).
        switch (v.stage) {
            case Stage::Attack:
                v.level += static_cast<float>(1.0 / (r.ampegAttack * rate_));
                if (v.level >= 1.0f) { v.level = 1.0f; v.stage = Stage::Decay; }
                break;
            case Stage::Decay: {
                const float sus = r.ampegSustain / 100.0f;
                if (r.ampegDecay <= 0.0f) v.level = sus;
                else v.level -= static_cast<float>((1.0 - sus) / (r.ampegDecay * rate_));
                if (v.level <= sus) { v.level = sus; v.stage = Stage::Sustain; }
                break;
            }
            case Stage::Sustain: break;
            case Stage::Release:
                v.level -= v.releaseStep;
                if (v.level <= 0.0f) { v.active = false; return; }
                break;
        }

        // Smoothed expression targets.
        v.glide.advance();
        v.cutoff.advance();
        v.resonance.advance();
        if (v.gainDb.advance()) v.gainLin = static_cast<float>(std::pow(10.0, v.gainDb.cur / 20.0));

        // Read the source, filter, apply gain and pan.
        float l = 0.0f, rr = 0.0f;
        if (v.character) {
            characterOscillator(v, l, rr);
        } else if (v.gen != sfz::Generator::None) {
            l = rr = oscillator(v);
        } else {
            l = read(*v.s, v.pos, 0);
            rr = v.s->channels > 1 ? read(*v.s, v.pos, 1) : l;
        }
        if (v.hasFilter) { l = filter(v, 0, l); rr = filter(v, 1, rr); }
        const float amp = v.level * v.gain * v.gainLin;
        outL = l * amp * v.panL;
        outR = rr * amp * v.panR;
        if (v.gen != sfz::Generator::None) return;   // runs until its release ends

        // Sample position.
        const double ratio = std::pow(2.0, semitoneShift(v) / 12.0) * v.s->sampleRate / rate_;
        v.pos += ratio;
        const auto mode = r.loopMode.value_or(sfz::LoopMode::NoLoop);
        const bool looping = r.loopStart && r.loopEnd && *r.loopEnd > *r.loopStart &&
                             (mode == sfz::LoopMode::LoopContinuous ||
                              (mode == sfz::LoopMode::LoopSustain && !v.releasing));
        if (looping) {
            const double len = static_cast<double>(*r.loopEnd - *r.loopStart + 1);
            while (v.pos > static_cast<double>(*r.loopEnd)) v.pos -= len;
        } else {
            const std::uint64_t last = r.end ? *r.end : (v.s->frames ? v.s->frames - 1 : 0);
            if (v.pos > static_cast<double>(last)) v.active = false;
        }
    }

    // PolyBLEP: the two-sample polynomial residual of a band-limited step of height 2
    // (-1 to +1), for a discontinuity at phase 0 (Välimäki & Huovilainen, "Antialiasing Oscillators in
    // Subtractive Synthesis", IEEE Signal Processing Magazine, 2007).
    static double polyBlep(double t, double dt) {
        if (t < dt) { const double x = t / dt; return x + x - x * x - 1.0; }
        if (t > 1.0 - dt) { const double x = (t - 1.0) / dt; return x * x + x + x + 1.0; }
        return 0.0;
    }
    // PolyBLAMP: its integral, the residual for a change in slope of 2 per sample at
    // phase 0: twice the unit-slope (1 - d)^3 / 6 of Esqueda, Välimäki & Bilbao,
    // "Rounding Corners with BLAMP", DAFx-16.
    static double polyBlamp(double t, double dt) {
        if (t < dt) { const double x = t / dt - 1.0; return -x * x * x / 3.0; }
        if (t > 1.0 - dt) { const double x = (t - 1.0) / dt + 1.0; return x * x * x / 3.0; }
        return 0.0;
    }

    // One sample of the voice's generator, peak level 1, then the phase advances.
    // At zero shift a generator sounds at its pitch_keycenter's equal-tempered
    // frequency, as a sample sounds at its root (SFZ-SUPPORT §5, ours).
    float oscillator(Voice& v) const {
        using G = sfz::Generator;
        if (v.gen == G::Noise) {   // white, uniform on [-1, 1)
            std::uint32_t x = v.noise;
            x ^= x << 13; x ^= x >> 17; x ^= x << 5;
            v.noise = x;
            return static_cast<float>(static_cast<double>(x) / 2147483648.0 - 1.0);
        }
        const double hz = 440.0 * std::pow(2.0, (v.r->pitchKeycenter - 69 + semitoneShift(v)) / 12.0);
        const double dt = std::min(hz / rate_, 0.5);
        const double t = v.phase;
        const double half = t < 0.5 ? t + 0.5 : t - 0.5;   // phase of the mid-cycle edge
        double y = 0.0;
        switch (v.gen) {
            case G::Sine: y = std::sin(2.0 * 3.14159265358979323846 * t); break;
            case G::Saw: y = 2.0 * t - 1.0 - polyBlep(t, dt); break;
            case G::Square: y = (t < 0.5 ? 1.0 : -1.0) + polyBlep(t, dt) - polyBlep(half, dt); break;
            case G::Triangle:   // slope changes by 8 per cycle (8*dt per sample) at both corners
                y = (t < 0.5 ? 4.0 * t - 1.0 : 3.0 - 4.0 * t) +
                    4.0 * dt * (polyBlamp(t, dt) - polyBlamp(half, dt));
                break;
            default: break;
        }
        v.phase += dt;
        if (v.phase >= 1.0) v.phase -= 1.0;
        return static_cast<float>(y);
    }

    // --- character oscillator (WP-12, docs/CHARACTER.md) -------------------------------

    // Sync ratio in use: the preset's ratio times 2^(semitones from expression / 12).
    double syncRatio(const Voice& v) const {
        return std::clamp(static_cast<double>(ch_.syncRatio) * std::pow(2.0, v.syncSemis.cur / 12.0), 1.0, 16.0);
    }

    // Cents this oscillator sits away from the note: unison detune, fixed drift offset,
    // and the wander (smoothstep between random points, CHARACTER.md §2).
    double oscCents(const Voice& v, const Osc& o) const {
        const double x = o.driftPos;
        const double w = o.driftFrom + (o.driftTo - o.driftFrom) * (x * x * (3.0 - 2.0 * x));
        return v.detune.cur * o.offset + static_cast<double>(ch_.driftOffsetCents) * o.driftOffset +
               v.drift.cur * w;
    }

    void advanceWander(Osc& o) const {
        o.driftPos += std::clamp(static_cast<double>(ch_.driftRateHz), 0.01, 20.0) / rate_;
        if (o.driftPos >= 1.0) {
            o.driftPos -= 1.0;
            o.driftFrom = o.driftTo;
            o.driftTo = o.rng.signedUnit();
        }
    }

    // Edge softening (CHARACTER.md §5): a saw's falling edge takes d = shape / 2 of a
    // cycle; each square edge takes d = shape * min(w, 1 - w), centred on the clean edge.
    static double sawEdge(double shape) { return 0.5 * shape; }
    static double squareEdge(double shape, double w) { return shape * std::min(w, 1.0 - w); }
    static double wrap(double t) { return t < 0.0 ? t + 1.0 : (t >= 1.0 ? t - 1.0 : t); }

    // Band-limited value at phase t (one oscillator, no sync). At width 0.5 and shape 0
    // these are the clean oscillator's expressions exactly.
    double waveAt(sfz::Generator g, double t, double dt, double w, double shape, double pos) const {
        using G = sfz::Generator;
        if (!tables_.empty()) return tables_.value(t, dt, pos);
        switch (g) {
            case G::Sine: return std::sin(2.0 * 3.14159265358979323846 * t);
            case G::Saw: {
                if (shape <= 0.0) return 2.0 * t - 1.0 - polyBlep(t, dt);
                const double d = sawEdge(shape), top = 1.0 - d;
                const double y = t < top ? -1.0 + 2.0 * t / top : 1.0 - 2.0 * (t - top) / d;
                // Corners at 0 (slope up by 2/(d(1-d)) per cycle) and at 1 - d (down by as much).
                return y + dt / (d * top) * (polyBlamp(t, dt) - polyBlamp(wrap(t - top), dt));
            }
            case G::Square: {
                if (shape <= 0.0) {
                    const double half = t < w ? t + (1.0 - w) : t - w;   // phase of the falling edge
                    return (t < w ? 1.0 : -1.0) + polyBlep(t, dt) - polyBlep(half, dt);
                }
                const double d = squareEdge(shape, w);
                const double u = wrap(t + 0.5 * d);   // u = 0 where the rising edge starts
                double y;
                if (u < d) y = -1.0 + 2.0 * u / d;
                else if (u < w) y = 1.0;
                else if (u < w + d) y = 1.0 - 2.0 * (u - w) / d;
                else y = -1.0;
                return y + dt / d * (polyBlamp(u, dt) - polyBlamp(wrap(u - d), dt) -
                                     polyBlamp(wrap(u - w), dt) + polyBlamp(wrap(u - w - d), dt));
            }
            case G::Triangle: {
                const double half = t < 0.5 ? t + 0.5 : t - 0.5;
                return (t < 0.5 ? 4.0 * t - 1.0 : 3.0 - 4.0 * t) +
                       4.0 * dt * (polyBlamp(t, dt) - polyBlamp(half, dt));
            }
            default: return 0.0;
        }
    }

    // Unfiltered value and slope (per cycle) at phase t, right-continuous: at an edge it
    // is the value after the edge. For the sync slave.
    double naiveAt(sfz::Generator g, double t, double dt, double w, double shape, double pos,
                   double& slope) const {
        using G = sfz::Generator;
        if (!tables_.empty()) return tables_.value(t, dt, pos, &slope);
        switch (g) {
            case G::Sine:
                slope = 2.0 * 3.14159265358979323846 * std::cos(2.0 * 3.14159265358979323846 * t);
                return std::sin(2.0 * 3.14159265358979323846 * t);
            case G::Saw: {
                if (shape <= 0.0) { slope = 2.0; return 2.0 * t - 1.0; }
                const double d = sawEdge(shape), top = 1.0 - d;
                if (t < top) { slope = 2.0 / top; return -1.0 + 2.0 * t / top; }
                slope = -2.0 / d;
                return 1.0 - 2.0 * (t - top) / d;
            }
            case G::Square: {
                slope = 0.0;
                if (shape <= 0.0) return t < w ? 1.0 : -1.0;
                const double d = squareEdge(shape, w);
                const double u = wrap(t + 0.5 * d);
                if (u < d) { slope = 2.0 / d; return -1.0 + 2.0 * u / d; }
                if (u < w) return 1.0;
                if (u < w + d) { slope = -2.0 / d; return 1.0 - 2.0 * (u - w) / d; }
                return -1.0;
            }
            case G::Triangle:
                slope = t < 0.5 ? 4.0 : -4.0;
                return t < 0.5 ? 4.0 * t - 1.0 : 3.0 - 4.0 * t;
            default: slope = 0.0; return 0.0;
        }
    }

    // A waveform's edges and corners: phase, jump in value, jump in slope per cycle.
    struct Feature { double at, jump, kink; };
    int featuresOf(sfz::Generator g, double w, double shape, Feature* f) const {
        using G = sfz::Generator;
        if (!tables_.empty()) return 0;
        switch (g) {
            case G::Saw: {
                if (shape <= 0.0) { f[0] = {0.0, -2.0, 0.0}; return 1; }
                const double d = sawEdge(shape), k = 2.0 / (d * (1.0 - d));
                f[0] = {0.0, 0.0, k}; f[1] = {1.0 - d, 0.0, -k};
                return 2;
            }
            case G::Square: {
                if (shape <= 0.0) { f[0] = {0.0, 2.0, 0.0}; f[1] = {w, -2.0, 0.0}; return 2; }
                const double d = squareEdge(shape, w), k = 2.0 / d;
                f[0] = {wrap(-0.5 * d), 0.0, k}; f[1] = {0.5 * d, 0.0, -k};
                f[2] = {w - 0.5 * d, 0.0, -k}; f[3] = {w + 0.5 * d, 0.0, k};
                return 4;
            }
            case G::Triangle: f[0] = {0.0, 0.0, 8.0}; f[1] = {0.5, 0.0, -8.0}; return 2;
            default: return 0;
        }
    }

    // One sample of a hard-synced slave (CHARACTER.md §6). Every discontinuity between
    // this sample and the next (the slave's own edges and the reset at the master's
    // wrap) gets the two-sample PolyBLEP / PolyBLAMP residual, split between this sample
    // and the next (o.post), at its exact fractional position.
    double syncSample(sfz::Generator g, Osc& o, double dtm, double ratio, double w, double shape,
                      double pos) const {
        const double dts = std::min(dtm * ratio, 0.5);
        double slope = 0.0;
        double y = naiveAt(g, o.slave, dts, w, shape, pos, slope) + o.post;
        o.post = 0.0;
        auto event = [&](double a, double jump, double kink) {   // a: fraction of the sample to the event
            const double b = 1.0 - a, s = kink * dts;
            y += 0.5 * jump * b * b + 0.5 * s * b * b * b / 3.0;
            o.post += -0.5 * jump * a * a + 0.5 * s * a * a * a / 3.0;
        };
        Feature f[4];
        const int nf = featuresOf(g, w, shape, f);
        // Features the slave crosses moving `span` cycles from phase s0, starting at fraction a0.
        auto cross = [&](double s0, double span, double a0) {
            for (int i = 0; i < nf; ++i) {
                double dist = f[i].at - s0;
                if (dist < 0.0) dist += 1.0;
                if (dist > 0.0 && dist <= span) event(a0 + dist / dts, f[i].jump, f[i].kink);
            }
        };
        const double toWrap = (1.0 - o.phase) / dtm;   // fraction of a sample until the master wraps
        if (toWrap <= 1.0) {
            cross(o.slave, toWrap * dts, 0.0);
            double before = o.slave + toWrap * dts;
            before -= std::floor(before);
            double sb = 0.0, s0 = 0.0;
            const double vb = naiveAt(g, before, dts, w, shape, pos, sb);
            const double v0 = naiveAt(g, 0.0, dts, w, shape, pos, s0);
            event(toWrap, v0 - vb, s0 - sb);
            const double after = (1.0 - toWrap) * dts;
            cross(0.0, after, toWrap);
            o.slave = after - std::floor(after);
            o.phase += dtm - 1.0;
            if (o.phase < 0.0) o.phase = 0.0;
        } else {
            cross(o.slave, dts, 0.0);
            o.slave += dts;
            o.slave -= std::floor(o.slave);
            o.phase += dtm;
        }
        return y;
    }

    // Drive (CHARACTER.md §7): f(x) = tanh(k x) / tanh(k), k = 10 * drive, with
    // first-order antiderivative anti-aliasing (Parker, Zavalishin & Le Bihan, "Reducing
    // the aliasing of nonlinear waveshaping using continuous-time convolution", DAFx-16):
    // the output is f averaged along the line from the previous input to this one,
    // (F(x1) - F(x0)) / (x1 - x0) with F(x) = log(cosh(k x)) / (k tanh(k)). That average
    // stays within +-1; it also delays by half a sample, as averaging does.
    static double logCosh(double z) {
        z = std::fabs(z);
        if (z < 1e-2) { const double z2 = z * z; return z2 * (0.5 + z2 * (-1.0 / 12.0 + z2 / 45.0)); }
        return z + std::log1p(std::exp(-2.0 * z)) - 0.6931471805599453;
    }
    static double driven(double k, double x1, double& x0) {
        const double n = 1.0 / std::tanh(k);
        const double dx = x1 - x0;
        const double y = std::fabs(dx) > 1e-6 ? (logCosh(k * x1) - logCosh(k * x0)) * n / (k * dx)
                                              : std::tanh(k * 0.5 * (x0 + x1)) * n;
        x0 = x1;
        return y;
    }

    // A character voice's source (CHARACTER.md): unison oscillators with drift, pulse
    // width, shape, sync or a wavetable, mixed at 1/sqrt(N) and spread, then driven.
    void characterOscillator(Voice& v, float& outL, float& outR) {
        Ramp* ramps[] = {&v.drift, &v.pulseWidth, &v.detune, &v.shape, &v.syncSemis, &v.drive, &v.wavePos};
        for (Ramp* r : ramps) r->advance();
        double l = 0.0, r = 0.0;
        if (v.gen == sfz::Generator::Noise) {
            l = r = oscillator(v);
        } else {
            const double base = v.r->pitchKeycenter - 69 + semitoneShift(v);
            const double w = v.pulseWidth.cur, shape = v.shape.cur, pos = v.wavePos.cur;
            const double ratio = syncRatio(v);
            for (int k = 0; k < v.oscCount; ++k) {
                Osc& o = v.osc[k];
                const double hz = 440.0 * std::pow(2.0, (base + oscCents(v, o) / 100.0) / 12.0);
                const double dt = std::min(hz / rate_, 0.5);
                double y;
                if (ratio > 1.0) {
                    y = syncSample(v.gen, o, dt, ratio, w, shape, pos);
                } else {
                    y = waveAt(v.gen, o.phase, dt, w, shape, pos);
                    if (o.post != 0.0) { y += o.post; o.post = 0.0; }   // left over from sync
                    o.phase += dt;
                    if (o.phase >= 1.0) o.phase -= 1.0;
                    o.slave = o.phase;
                }
                advanceWander(o);
                if (k == 0) { l = y * o.panL; r = y * o.panR; }
                else { l += y * o.panL; r += y * o.panR; }
            }
            if (v.oscCount > 1) {
                const double g = 1.0 / std::sqrt(static_cast<double>(v.oscCount));
                l *= g; r *= g;
            }
        }
        if (v.drive.cur > 0.0) {
            const double k = 10.0 * v.drive.cur;
            l = driven(k, l, v.driveIn[0]);
            r = driven(k, r, v.driveIn[1]);
        } else {
            v.driveIn[0] = l; v.driveIn[1] = r;
        }
        outL = static_cast<float>(l);
        outR = static_cast<float>(r);
    }

    // Pitch shift relative to the sample's root, in semitones (SFZ-SUPPORT §3).
    static double semitoneShift(const Voice& v) {
        const sfz::Region& r = *v.r;
        return (v.notePitch - r.pitchKeycenter) * r.pitchKeytrack / 100.0 + r.transpose +
               r.tune / 100.0 + v.glide.cur;
    }

    double rate_ = 48000.0;
    const sfz::Instrument* in_ = nullptr;
    ExpressionMap map_;
    std::optional<float> modWheel_, expression_;   // CC1, CC11; unset until the host sends one
    std::vector<Voice> voices_;
    std::vector<NoteRecord> notes_;
    std::vector<int> seqCounters_;
    std::uint64_t serial_ = 0;
    std::uint64_t noteCursor_ = 0;
    Character ch_;
    character::Tables tables_;
    std::uint64_t clock_ = 0;      // frames rendered since prepare(): free-running start phase
};

}  // namespace chromawave::engine
