#pragma once
// MIDI -> canonical. One adapter, driven by capabilities: the same bytes mean
// different things on an MPE device, a poly-AT device and a plain controller.
//
// Note identity is tracked per (channel, pitch), not per channel: a polyphonic
// single-channel device (Orchid sends three-note chords on one channel) would
// otherwise lose note-offs. MPE happens to put one note per channel, which is a
// special case of the same table.

#include <array>
#include <cstdint>
#include <functional>
#include <optional>

#include "canonical.hpp"

namespace chromawave {

using NoteSink = std::function<void(const NoteEvent&)>;

class InputAdapter {
public:
    explicit InputAdapter(const DeviceProfile& p) : p_(p) {
        for (auto& ch : ids_)
            for (auto& id : ch) id = -1;
        for (auto& r : roles_) r = PartRole::Performance;
    }

    /// partRole maps a channel to a role, for multi-part devices.
    void setChannelRole(uint8_t channel1Based, PartRole role) {
        if (channel1Based >= 1 && channel1Based <= 16) roles_[channel1Based - 1] = role;
    }

    void feed(const Midi3& m, const NoteSink& sink) {
        const uint8_t type = m.status & 0xF0u;
        const uint8_t ch = (m.status & 0x0Fu) + 1;   // 1-based

        switch (type) {
        case 0x90:
            if (m.d2 > 0) noteOn(ch, m.d1, m.d2, sink);
            else noteOff(ch, m.d1, 0, sink);
            break;
        case 0x80: noteOff(ch, m.d1, m.d2, sink); break;
        case 0xA0: polyPressure(ch, m.d1, m.d2, sink); break;
        case 0xD0: channelPressure(ch, m.d1, sink); break;
        case 0xE0: bend(ch, static_cast<int>(m.d2) << 7 | m.d1, sink); break;
        default: break;   // CC / program / etc. handled by the app layer
        }
    }

    /// Number of notes currently sounding, for diagnostics and tests.
    int activeNotes() const {
        int n = 0;
        for (auto& ch : ids_)
            for (int id : ch) if (id >= 0) ++n;
        return n;
    }

private:
    PartRole roleFor(uint8_t ch) const { return roles_[ch - 1]; }
    int& idAt(uint8_t ch, int pitch) { return ids_[ch - 1][pitch & 0x7F]; }
    int idAt(uint8_t ch, int pitch) const { return ids_[ch - 1][pitch & 0x7F]; }

    void noteOn(uint8_t ch, int pitch, int vel, const NoteSink& sink) {
        const int id = nextId_++;
        idAt(ch, pitch) = id;
        NoteEvent e;
        e.kind = NoteKind::On;
        e.id = id;
        e.pitch = pitch;
        e.velocity = vel / 127.0f;
        e.role = roleFor(ch);
        sink(e);
    }

    void noteOff(uint8_t ch, int pitch, int vel, const NoteSink& sink) {
        NoteEvent e;
        e.kind = NoteKind::Off;
        e.id = idAt(ch, pitch);
        e.pitch = pitch;
        e.velocity = 0.0f;
        // Lift only where the device declares it (ADR 005): a release byte always exists
        // in MIDI, but on other devices it means nothing.
        if (p_.caps.lift == Lift::NoteOffVelocity) e.lift = vel / 127.0f;
        e.role = roleFor(ch);
        idAt(ch, pitch) = -1;
        sink(e);
    }

    void polyPressure(uint8_t ch, int pitch, int value, const NoteSink& sink) {
        if (!hasPolyPressure(p_.caps)) return;
        const int id = idAt(ch, pitch);
        if (id < 0) return;                 // pressure for a note we never saw
        NoteEvent e;
        e.kind = NoteKind::Update;
        e.id = id;
        e.pitch = pitch;
        e.pressure = value / 127.0f;
        e.role = roleFor(ch);
        sink(e);
    }

    /// Channel pressure applies to every note on that channel. On an MPE device
    /// that is exactly one note; on a single-channel device it is all of them.
    void channelPressure(uint8_t ch, int value, const NoteSink& sink) {
        if (!hasChannelPressure(p_.caps)) return;
        for (int pitch = 0; pitch < 128; ++pitch) {
            const int id = idAt(ch, pitch);
            if (id < 0) continue;
            NoteEvent e;
            e.kind = NoteKind::Update;
            e.id = id;
            e.pitch = pitch;
            e.pressure = value / 127.0f;
            e.role = roleFor(ch);
            sink(e);
        }
    }

    void bend(uint8_t ch, int value14, const NoteSink& sink) {
        if (!hasPerNoteBend(p_.caps)) return;
        for (int pitch = 0; pitch < 128; ++pitch) {
            const int id = idAt(ch, pitch);
            if (id < 0) continue;
            NoteEvent e;
            e.kind = NoteKind::Update;
            e.id = id;
            e.pitch = pitch;
            e.bendSemis = (value14 - 8192) / 8192.0f * p_.bendRangeSemitones;
            e.role = roleFor(ch);
            sink(e);
        }
    }

    DeviceProfile p_;
    std::array<std::array<int, 128>, 16> ids_{};
    std::array<PartRole, 16> roles_{};
    int nextId_ = 0;
};

} // namespace chromawave
