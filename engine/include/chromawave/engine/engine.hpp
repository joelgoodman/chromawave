// Sound engine (WP-11, ADR 002): voices driven by canonical NoteEvents. A voice's
// source is a sample or an oscillator (SFZ built-in generators, SFZ-SUPPORT §5); both
// share the envelope, filter, pitch and expression code below.
//
// Threading: prepare() and setInstrument() allocate and must not run on the audio
// thread. noteEvent() and render() never allocate or lock (checked by test_voices).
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
#include "chromawave/engine/sfz.hpp"

namespace chromawave::engine {

// docs/PRESET-FORMAT.md §5.
enum class Target { None, AmpGain, Pitch, FilterCutoff, FilterResonance, AmpRelease };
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
};

class Engine {
public:
    // Allocates all voice storage. Not for the audio thread.
    void prepare(double sampleRate, int maxVoices) {
        rate_ = sampleRate;
        voices_.assign(static_cast<std::size_t>(std::max(1, maxVoices)), Voice{});
        notes_.assign(kNoteSlots, NoteRecord{});
    }

    // Not for the audio thread. The instrument must outlive its use here.
    void setInstrument(const sfz::Instrument* in) {
        in_ = in;
        for (auto& v : voices_) v.active = false;
        seqCounters_.assign(in ? in->regions.size() : 0, 0);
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
        std::optional<float> baseHz;
        auto apply = [&](const Mapping& m, const std::optional<float>& value) {
            if (m.target == Target::FilterCutoff && m.baseHz && !baseHz) baseHz = m.baseHz;
            if (!value) return;
            const float x = shape(m.curve, *value);
            switch (m.target) {
                case Target::FilterCutoff: octaves += m.amount * x; break;
                case Target::AmpGain: gain += m.amount * x; break;
                case Target::FilterResonance: res += m.amount * x; break;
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
        gain = std::min(gain, 24.0);
        res = std::clamp(res, 0.0, 40.0);
        if (immediate) {
            v.glide.jump(glide); v.cutoff.jump(cutoff); v.resonance.jump(res); v.gainDb.jump(gain);
        } else {
            v.glide.to(glide, frames); v.cutoff.to(cutoff, frames);
            v.resonance.to(res, frames); v.gainDb.to(gain, frames);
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
        if (v.gen != sfz::Generator::None) {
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
};

}  // namespace chromawave::engine
