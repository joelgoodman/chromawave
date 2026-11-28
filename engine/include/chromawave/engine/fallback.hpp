#pragma once
// Fallbacks, docs/PRESET-FORMAT.md §6: turns a preset plus a device's declared
// capabilities into the ExpressionMap the engine plays, and hands the host's global
// controls (CC1, CC11) to the engine.
//
// Rules (ours, where §6 is silent):
//  * A dimension is present when the capability names a per-note source: press any of
//    POLY_AT / CHANNEL_AT / BOTH, glide PER_NOTE_BEND, slide PER_NOTE_TIMBRE, lift
//    NOTE_OFF_VELOCITY. GLOBAL_WHEEL and GLOBAL_CC are global controls, so the per-note
//    dimension counts as absent (EXPRESSION-MODEL §0.3). Capabilities has no "emulated"
//    state yet, so present means native.
//  * controlChange takes CC1 / CC11 from any channel.
// The decision follows from the capabilities only, never from a device name.

#include "chromawave/canonical.hpp"
#include "chromawave/engine/engine.hpp"
#include "chromawave/engine/preset.hpp"

namespace chromawave::engine {

struct Presence { bool press = false, glide = false, slide = false, lift = false; };

inline Presence presence(const Capabilities& c) {
    Presence p;
    p.press = c.press != Press::None;
    p.glide = c.glide == Glide::PerNoteBend;
    p.slide = c.slide == Slide::PerNoteTimbre;
    p.lift = c.lift == Lift::NoteOffVelocity;
    return p;
}

// CC1 -> mod wheel, CC11 -> expression, value / 127. Returns false for anything else,
// which the caller handles (or passes to the InputAdapter). Never allocates.
inline bool controlChange(Engine& eng, const Midi3& m) {
    if ((m.status & 0xF0u) != 0xB0u) return false;
    if (m.d1 == 1) eng.setGlobal(GlobalControl::ModWheel, m.d2 / 127.0f);
    else if (m.d1 == 11) eng.setGlobal(GlobalControl::Expression, m.d2 / 127.0f);
    else return false;
    return true;
}

namespace preset {

inline Source sourceFor(bool present, Fallback f) {
    if (present) return Source::PerNote;
    switch (f) {
        case Fallback::ModWheel: return Source::ModWheel;
        case Fallback::Expression: return Source::Expression;
        case Fallback::None: break;
    }
    return Source::Off;
}

// The preset's expression with each mapping's source set for this controller (§6).
// Targets, amounts and curves are unchanged.
inline ExpressionMap resolve(const Preset& p, const Capabilities& caps) {
    const Presence has = presence(caps);
    ExpressionMap m = p.expression;
    m.press.source = sourceFor(has.press, p.fallbacks.press);
    m.glide.source = sourceFor(has.glide, p.fallbacks.glide);
    m.slide.source = sourceFor(has.slide, p.fallbacks.slide);
    m.lift.source = sourceFor(has.lift, p.fallbacks.lift);
    return m;
}

} // namespace preset
} // namespace chromawave::engine
