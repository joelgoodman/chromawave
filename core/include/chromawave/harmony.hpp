#pragma once
// Harmony (WP-8): scale quantise, chords and arpeggiator on canonical NoteEvents.
// Contract: docs/HARMONY.md. Host-side and bypassable: with every stage off, notes
// pass through with new ids only.
//
// Threading: setSettings(), process() and advance() never allocate or lock
// (checked by core/tests/test_harmony.cpp). Capacity is fixed; notes beyond it are
// dropped and counted in dropped().

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>

#include "canonical.hpp"

namespace chromawave::harmony {

constexpr int kMaxChordNotes = 8;
constexpr int kMaxKeys = 32;
constexpr int kMaxOctaves = 4;

// ---------------------------------------------------------------- scale (§2)

class Scale {
public:
    /// A named scale (HARMONY.md §2) on a root pitch class 0 (C) … 11 (B).
    static std::optional<Scale> named(std::string_view name, int root) {
        static constexpr int chromaticIv[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
        static constexpr int major[] = {0, 2, 4, 5, 7, 9, 11};
        static constexpr int naturalMinor[] = {0, 2, 3, 5, 7, 8, 10};
        static constexpr int harmonicMinor[] = {0, 2, 3, 5, 7, 8, 11};
        static constexpr int melodicMinor[] = {0, 2, 3, 5, 7, 9, 11};
        static constexpr int dorian[] = {0, 2, 3, 5, 7, 9, 10};
        static constexpr int phrygian[] = {0, 1, 3, 5, 7, 8, 10};
        static constexpr int lydian[] = {0, 2, 4, 6, 7, 9, 11};
        static constexpr int mixolydian[] = {0, 2, 4, 5, 7, 9, 10};
        static constexpr int locrian[] = {0, 1, 3, 5, 6, 8, 10};
        static constexpr int majorPent[] = {0, 2, 4, 7, 9};
        static constexpr int minorPent[] = {0, 3, 5, 7, 10};
        static constexpr int blues[] = {0, 3, 5, 6, 7, 10};
        struct Entry { std::string_view name; std::span<const int> iv; };
        static constexpr Entry table[] = {
            {"chromatic", chromaticIv},       {"major", major},
            {"natural_minor", naturalMinor},  {"harmonic_minor", harmonicMinor},
            {"melodic_minor", melodicMinor},  {"dorian", dorian},
            {"phrygian", phrygian},           {"lydian", lydian},
            {"mixolydian", mixolydian},       {"locrian", locrian},
            {"major_pentatonic", majorPent},  {"minor_pentatonic", minorPent},
            {"blues", blues},
        };
        for (const auto& e : table)
            if (e.name == name) return custom(e.iv, root);
        return std::nullopt;
    }

    /// A custom scale: 1–12 distinct intervals in 0–11, including 0.
    static std::optional<Scale> custom(std::span<const int> intervals, int root) {
        if (root < 0 || root > 11 || intervals.empty() || intervals.size() > 12) return std::nullopt;
        Scale s;
        bool hasRoot = false;
        for (int iv : intervals) {
            if (iv < 0 || iv > 11) return std::nullopt;
            const int pc = (root + iv) % 12;
            if (s.pc_[pc]) return std::nullopt;
            s.pc_[pc] = true;
            hasRoot = hasRoot || iv == 0;
        }
        if (!hasRoot) return std::nullopt;
        s.size_ = static_cast<int>(intervals.size());
        return s;
    }

    static Scale chromatic() { return *named("chromatic", 0); }

    bool contains(int pitch) const { return pc_[((pitch % 12) + 12) % 12]; }
    int size() const { return size_; }

    /// Nearest in-scale pitch within 0–127; ties go to the lower pitch (ours).
    int quantize(int pitch) const {
        pitch = std::clamp(pitch, 0, 127);
        if (contains(pitch)) return pitch;
        for (int d = 1; d < 128; ++d) {
            if (pitch - d >= 0 && contains(pitch - d)) return pitch - d;
            if (pitch + d <= 127 && contains(pitch + d)) return pitch + d;
        }
        return pitch;
    }

    /// The scale pitch `degrees` steps above an in-scale pitch (no range limit).
    int above(int pitch, int degrees) const {
        for (int k = 0; k < degrees; ++k) {
            do { ++pitch; } while (!contains(pitch));
        }
        return pitch;
    }

private:
    std::array<bool, 12> pc_{};
    int size_ = 0;
};

// ---------------------------------------------------------------- chords (§3)

struct Chord {
    enum class Kind { Off, Fixed, Diatonic };
    Kind kind = Kind::Off;
    std::array<int, kMaxChordNotes> intervals{};   // Fixed, ascending
    int count = 0;                                 // Fixed
    int notes = 3;                                 // Diatonic
    int inversion = 0;                             // Diatonic
    bool spread = false;                           // Diatonic

    /// Same intervals on every key: 1–8 values in −48…+48, including 0. Else Off.
    static Chord fixed(std::initializer_list<int> iv) { return fixed(std::span<const int>(iv.begin(), iv.size())); }
    static Chord fixed(std::span<const int> iv) {
        Chord c;
        if (iv.empty() || iv.size() > static_cast<std::size_t>(kMaxChordNotes)) return c;
        bool hasRoot = false;
        for (int v : iv) {
            if (v < -48 || v > 48) return c;
            hasRoot = hasRoot || v == 0;
        }
        if (!hasRoot) return c;
        c.kind = Kind::Fixed;
        c.count = static_cast<int>(iv.size());
        std::copy(iv.begin(), iv.end(), c.intervals.begin());
        std::sort(c.intervals.begin(), c.intervals.begin() + c.count);
        return c;
    }

    /// Every other scale degree, `notes` of them (2–7); inversion 0 … notes − 1. Else Off.
    static Chord diatonic(int notes, int inversion = 0, bool spread = false) {
        Chord c;
        if (notes < 2 || notes > 7 || inversion < 0 || inversion >= notes) return c;
        c.kind = Kind::Diatonic;
        c.notes = notes;
        c.inversion = inversion;
        c.spread = spread;
        return c;
    }
};

/// Output pitches for one played pitch, ascending, out-of-range notes dropped.
inline int chordPitches(const Chord& c, const Scale& s, int pitch,
                        std::array<int, kMaxChordNotes>& out) {
    std::array<int, kMaxChordNotes> t{};
    int n = 0;
    switch (c.kind) {
    case Chord::Kind::Off:
        t[n++] = pitch;
        break;
    case Chord::Kind::Fixed:
        for (int i = 0; i < c.count; ++i) t[n++] = pitch + c.intervals[i];
        break;
    case Chord::Kind::Diatonic: {
        const int base = s.quantize(pitch);
        const int shift = pitch - base;          // §3.2: played key stays the root
        t[n++] = base;
        for (int k = 1; k < c.notes; ++k, ++n) t[n] = s.above(t[n - 1], 2);
        for (int k = 0; k < n; ++k) t[k] += shift;
        for (int k = 0; k < c.inversion; ++k) t[k] += 12;
        std::sort(t.begin(), t.begin() + n);
        if (c.spread && n >= 2) {
            t[1] += 12;
            std::sort(t.begin(), t.begin() + n);
        }
        break;
    }
    }
    int m = 0;
    for (int k = 0; k < n; ++k)
        if (t[k] >= 0 && t[k] <= 127) out[m++] = t[k];
    return m;
}

// ---------------------------------------------------------------- arp (§4)

enum class Pattern { Up, Down, UpDown, AsPlayed, Random };

struct Arp {
    bool on = false;
    Pattern pattern = Pattern::Up;
    double rate = 0.25;      // step length in beats (quarter notes)
    int octaves = 1;         // 1–4
    double gate = 0.5;       // 0.05–1, fraction of a step
    std::uint32_t seed = 1;  // Random only
};

struct Settings {
    Scale scale = Scale::chromatic();
    bool quantize = false;
    Chord chord;
    Arp arp;
};

// ---------------------------------------------------------------- pipeline (§1)

class Harmonizer {
public:
    void setSettings(const Settings& s) {
        s_ = s;
        s_.arp.rate = std::max(s_.arp.rate, 1.0 / 64.0);
        s_.arp.octaves = std::clamp(s_.arp.octaves, 1, kMaxOctaves);
        s_.arp.gate = std::clamp(s_.arp.gate, 0.05, 1.0);
    }
    const Settings& settings() const { return s_; }

    /// Feed one input event at a beat position. sink(const NoteEvent&, double beat).
    template <class Sink>
    void process(const NoteEvent& e, double beat, Sink&& sink) {
        switch (e.kind) {   // ADR 005
            case NoteKind::Off: release(e, beat, sink); return;
            case NoteKind::Update: update(e, beat, sink); return;
            case NoteKind::On: start(e, beat, sink); return;
        }
    }

    /// Emit arpeggiator events with beat positions up to and including toBeat.
    template <class Sink>
    void advance(double toBeat, Sink&& sink) {
        for (;;) {
            const bool haveOff = arpNote_.active && arpNote_.offBeat <= toBeat;
            const bool haveStep = arpRunning_ && nextStep_ <= toBeat;
            if (!haveOff && !haveStep) return;
            if (haveOff && (!haveStep || arpNote_.offBeat <= nextStep_)) {
                endArpNote(arpNote_.offBeat, sink);
                continue;
            }
            step(sink);
        }
    }

    /// Notes harmony has started and not yet ended.
    int sounding() const {
        int n = arpNote_.active ? 1 : 0;
        for (const auto& k : keys_)
            if (k.used && !k.viaArp) n += k.count;
        return n;
    }

    /// Input notes ignored because every key slot was in use.
    int dropped() const { return dropped_; }

private:
    struct Key {
        bool used = false;
        bool viaArp = false;
        int inId = -1;
        int order = 0;
        float velocity = 0.0f;
        std::uint8_t part = 0;
        PartRole role = PartRole::Performance;
        int count = 0;
        std::array<double, kMaxChordNotes> pitch{};
        std::array<int, kMaxChordNotes> id{};
        std::optional<float> pressure, bendSemis, timbre;   // latest, for new arp notes
    };

    struct ArpNote {
        bool active = false;
        int id = -1;
        double pitch = 0.0;
        int key = -1;        // slot of the source key, -1 once it is released
        double offBeat = 0.0;
        std::uint8_t part = 0;
        PartRole role = PartRole::Performance;
    };

    struct Entry { int pitch; int key; int order; int tone; };

    Key* find(int inId) {
        for (auto& k : keys_)
            if (k.used && k.inId == inId) return &k;
        return nullptr;
    }

    template <class Sink>
    void start(const NoteEvent& e, double beat, Sink& sink) {
        Key* slot = nullptr;
        for (auto& k : keys_)
            if (!k.used) { slot = &k; break; }
        if (!slot) { ++dropped_; return; }

        Key& k = *slot;
        k = Key{};
        k.used = true;
        k.inId = e.id;
        k.order = order_++;
        k.velocity = e.velocity;
        k.part = e.part;
        k.role = e.role;

        const bool perf = e.role == PartRole::Performance;
        if (!perf || (!s_.quantize && s_.chord.kind == Chord::Kind::Off)) {
            k.count = 1;
            k.pitch[0] = e.pitch;
        } else {
            int p = static_cast<int>(std::lround(e.pitch));
            if (s_.quantize) p = s_.scale.quantize(p);
            std::array<int, kMaxChordNotes> tones{};
            k.count = chordPitches(s_.chord, s_.scale, p, tones);
            for (int i = 0; i < k.count; ++i) k.pitch[i] = tones[i];
        }

        if (perf && s_.arp.on) {
            k.viaArp = true;
            if (!arpRunning_) {
                arpRunning_ = true;
                stepIndex_ = 0;
                rng_ = s_.arp.seed ? s_.arp.seed : 1u;
                nextStep_ = std::ceil(beat / s_.arp.rate - 1e-9) * s_.arp.rate;
            }
            return;
        }

        for (int i = 0; i < k.count; ++i) {
            k.id[i] = nextId_++;
            NoteEvent o = e;
            o.id = k.id[i];
            o.pitch = k.pitch[i];
            o.pressure.reset(); o.bendSemis.reset(); o.timbre.reset(); o.lift.reset();
            sink(o, beat);
        }
    }

    template <class Sink>
    void update(const NoteEvent& e, double beat, Sink& sink) {
        Key* k = find(e.id);
        if (!k) return;
        if (e.pressure) k->pressure = e.pressure;
        if (e.bendSemis) k->bendSemis = e.bendSemis;
        if (e.timbre) k->timbre = e.timbre;
        if (!k->viaArp) {
            for (int i = 0; i < k->count; ++i) {
                NoteEvent o = e;
                o.id = k->id[i];
                o.pitch = k->pitch[i];
                sink(o, beat);
            }
            return;
        }
        if (arpNote_.active && arpNote_.key == slotOf(k)) {
            NoteEvent o = e;
            o.id = arpNote_.id;
            o.pitch = arpNote_.pitch;
            o.part = arpNote_.part;
            o.role = arpNote_.role;
            sink(o, beat);
        }
    }

    template <class Sink>
    void release(const NoteEvent& e, double beat, Sink& sink) {
        Key* k = find(e.id);
        if (!k) return;
        if (!k->viaArp) {
            for (int i = 0; i < k->count; ++i) {
                NoteEvent o = e;
                o.id = k->id[i];
                o.pitch = k->pitch[i];
                sink(o, beat);
            }
        } else if (arpNote_.key == slotOf(k)) {
            arpNote_.key = -1;   // the step plays out its gate (§4.1)
        }
        k->used = false;
    }

    int slotOf(const Key* k) const { return static_cast<int>(k - keys_.data()); }

    template <class Sink>
    void endArpNote(double beat, Sink& sink) {
        NoteEvent o;
        o.kind = NoteKind::Off;  // no lift: nobody released a key (§1.4, ADR 005)
        o.id = arpNote_.id;
        o.pitch = arpNote_.pitch;
        o.part = arpNote_.part;
        o.role = arpNote_.role;
        sink(o, beat);
        arpNote_.active = false;
    }

    template <class Sink>
    void step(Sink& sink) {
        const double beat = nextStep_;
        if (!s_.arp.on) { arpRunning_ = false; return; }

        // Note list (§4.2): held tones, then octave copies.
        int n = 0;
        for (int ki = 0; ki < kMaxKeys; ++ki) {
            const Key& k = keys_[ki];
            if (!k.used || !k.viaArp) continue;
            for (int t = 0; t < k.count; ++t)
                list_[n++] = Entry{static_cast<int>(k.pitch[t]), ki, k.order, t};
        }
        if (n == 0) { arpRunning_ = false; return; }

        auto byPlayed = [](const Entry& a, const Entry& b) {
            return a.order != b.order ? a.order < b.order : a.tone < b.tone;
        };
        std::sort(list_.begin(), list_.begin() + n, byPlayed);
        const int base = n;
        for (int o = 1; o < s_.arp.octaves; ++o)
            for (int i = 0; i < base; ++i) {
                Entry e = list_[i];
                e.pitch += 12 * o;
                if (e.pitch <= 127) list_[n++] = e;
            }
        const Pattern pat = s_.arp.pattern;
        if (pat == Pattern::Up || pat == Pattern::Down || pat == Pattern::UpDown) {
            // Total order, so no stable_sort (it may allocate).
            std::sort(list_.begin(), list_.begin() + n, [&](const Entry& a, const Entry& b) {
                return a.pitch != b.pitch ? a.pitch < b.pitch : byPlayed(a, b);
            });
        }

        int idx = 0;
        const int k = stepIndex_;
        switch (pat) {
        case Pattern::Up:
        case Pattern::AsPlayed: idx = k % n; break;
        case Pattern::Down: idx = n - 1 - k % n; break;
        case Pattern::UpDown: {
            const int cycle = n <= 1 ? 1 : 2 * n - 2;
            const int c = k % cycle;
            idx = c < n ? c : cycle - c;
            break;
        }
        case Pattern::Random:
            rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5;
            idx = static_cast<int>(rng_ % static_cast<std::uint32_t>(n));
            break;
        }

        if (arpNote_.active) endArpNote(beat, sink);

        const Entry& pick = list_[idx];
        const Key& src = keys_[pick.key];
        NoteEvent o;
        o.id = nextId_++;
        o.pitch = pick.pitch;
        o.velocity = src.velocity;
        o.part = src.part;
        o.role = src.role;
        sink(o, beat);
        if (src.pressure || src.bendSemis || src.timbre) {   // §4.3: expression follows the key
            NoteEvent u = o;
            u.kind = NoteKind::Update;
            u.pressure = src.pressure;
            u.bendSemis = src.bendSemis;
            u.timbre = src.timbre;
            sink(u, beat);
        }

        arpNote_ = ArpNote{true, o.id, o.pitch, pick.key, beat + s_.arp.gate * s_.arp.rate,
                           src.part, src.role};
        ++stepIndex_;
        nextStep_ = beat + s_.arp.rate;
    }

    Settings s_;
    std::array<Key, kMaxKeys> keys_{};
    std::array<Entry, kMaxKeys * kMaxChordNotes * kMaxOctaves> list_{};
    ArpNote arpNote_;
    bool arpRunning_ = false;
    double nextStep_ = 0.0;
    int stepIndex_ = 0;
    std::uint32_t rng_ = 1;
    int nextId_ = 0;
    int order_ = 0;
    int dropped_ = 0;
};

} // namespace chromawave::harmony
