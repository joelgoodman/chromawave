// CLAP note events -> canonical NoteEvents (ADR 003 decision 4: the thin adapter).
//
// CLAP gives each note an optional host note_id plus (port, channel, key); any of those
// may be -1 in an event that targets notes (a wildcard, CLAP events.h). Each note-on gets
// a fresh canonical id here, so the engine sees one stable id per note instance whatever
// the host sends. Expression mapping (CLAP events.h, CLAP_NOTE_EXPRESSION_*):
//   PRESSURE   0..1        -> pressure
//   TUNING     semitones   -> bendSemis
//   BRIGHTNESS 0..1        -> timbre
// Volume, pan, vibrato and expression have no canonical dimension and are ignored.
//
// Real-time safe: fixed storage, no allocation, no locks.
#pragma once

#include <array>
#include <optional>
#include <clap/clap.h>

#include "chromawave/canonical.hpp"

namespace chromawave::app {

class ClapNotes {
public:
    // Canonical ids from this path start here, so they never collide with the ids the
    // core's InputAdapter hands out on the MIDI path (which start at 0).
    static constexpr int kFirstId = 1 << 24;

    template <class Sink>
    void handle(const clap_event_header_t* h, Sink&& sink) {
        switch (h->type) {
            case CLAP_EVENT_NOTE_ON: {
                const auto* e = reinterpret_cast<const clap_event_note_t*>(h);
                // A note-on for a key that is still held ends the old instance first.
                endMatching(e->note_id, e->port_index, e->channel, e->key, std::nullopt, sink, true);
                Slot* s = freeSlot();
                if (!s) return;   // more notes than slots: drop (the engine has fewer voices)
                *s = Slot{true, e->note_id, e->port_index, e->channel, e->key, next_++};
                NoteEvent n;
                n.id = s->canonical;
                n.pitch = e->key;
                // CLAP allows velocity 0 on a note-on; the engine reads 0 as "not a
                // note-on" (engine.hpp header), so keep it just above zero.
                n.velocity = e->velocity > 0.0 ? static_cast<float>(e->velocity) : 1.0f / 127.0f;
                sink(n);
                return;
            }
            case CLAP_EVENT_NOTE_OFF:
            case CLAP_EVENT_NOTE_CHOKE: {
                const auto* e = reinterpret_cast<const clap_event_note_t*>(h);
                // A choke has no release velocity: lift stays absent (ADR 005).
                const std::optional<float> lift =
                    h->type == CLAP_EVENT_NOTE_OFF ? std::optional<float>(static_cast<float>(e->velocity))
                                                   : std::nullopt;
                endMatching(e->note_id, e->port_index, e->channel, e->key, lift, sink, false);
                return;
            }
            case CLAP_EVENT_NOTE_EXPRESSION: {
                const auto* e = reinterpret_cast<const clap_event_note_expression_t*>(h);
                for (auto& s : slots_) {
                    if (!s.used || !matches(s, e->note_id, e->port_index, e->channel, e->key)) continue;
                    NoteEvent n;
                    n.kind = NoteKind::Update;
                    n.id = s.canonical;
                    n.pitch = s.key;
                    const float v = static_cast<float>(e->value);
                    switch (e->expression_id) {
                        case CLAP_NOTE_EXPRESSION_PRESSURE: n.pressure = v; break;
                        case CLAP_NOTE_EXPRESSION_TUNING: n.bendSemis = v; break;
                        case CLAP_NOTE_EXPRESSION_BRIGHTNESS: n.timbre = v; break;
                        default: continue;
                    }
                    sink(n);
                }
                return;
            }
            default:
                return;
        }
    }

    void clear() { for (auto& s : slots_) s.used = false; }

    // True if a note that arrived as a CLAP note event is held on this channel.
    bool hasChannel(int16_t channel) const {
        for (const auto& s : slots_) if (s.used && s.channel == channel) return true;
        return false;
    }

    int active() const {
        int n = 0;
        for (const auto& s : slots_) n += s.used ? 1 : 0;
        return n;
    }

private:
    struct Slot {
        bool used = false;
        int32_t noteId = -1;
        int16_t port = 0, channel = 0, key = 0;
        int canonical = -1;
    };

    // CLAP wildcard rule: a field of -1 in the event matches any value in the note. A
    // host note_id, when given, identifies the note on its own.
    static bool matches(const Slot& s, int32_t noteId, int16_t port, int16_t channel, int16_t key) {
        if (noteId >= 0 && s.noteId >= 0) return s.noteId == noteId;
        return (port < 0 || port == s.port) && (channel < 0 || channel == s.channel) &&
               (key < 0 || key == s.key);
    }

    template <class Sink>
    void endMatching(int32_t noteId, int16_t port, int16_t channel, int16_t key, std::optional<float> lift,
                     Sink&& sink, bool retrigger) {
        for (auto& s : slots_) {
            if (!s.used) continue;
            // A retrigger only ends the same key on the same port and channel.
            if (retrigger ? !(s.port == port && s.channel == channel && s.key == key)
                          : !matches(s, noteId, port, channel, key))
                continue;
            NoteEvent n;
            n.kind = NoteKind::Off;
            n.id = s.canonical;
            n.pitch = s.key;
            n.lift = lift;
            s.used = false;
            sink(n);
        }
    }

    Slot* freeSlot() {
        for (auto& s : slots_) if (!s.used) return &s;
        return nullptr;
    }

    std::array<Slot, 64> slots_{};
    int next_ = kFirstId;
};

} // namespace chromawave::app
