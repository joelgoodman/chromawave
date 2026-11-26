#pragma once
// Canonical -> MIDI. Three output adapters, chosen by what the *synth* wants,
// not by what the controller is. This is what lets a poly-AT keyboard drive an
// MPE synth with real per-note pressure.

#include <array>
#include <cstdint>
#include <functional>

#include "canonical.hpp"

namespace chromawave {

using MidiOut = std::function<void(const Midi3&)>;

enum class OutMode { Mpe, PolyAt, Plain };

class NoteRouter {
public:
    NoteRouter(OutMode mode, const DeviceProfile& p, MidiOut out)
        : mode_(mode), p_(p), out_(std::move(out)) {}

    void noteOn(const NoteEvent& e) {
        const int vel = clamp7(e.velocity * 127.0f);
        switch (mode_) {
        case OutMode::Mpe: {
            const int ch = allocate(e.id);
            if (ch < 0) return;
            slot(ch).pitch = toMidi(e.pitch);
            slot(ch).id = e.id;
            send(0x90, ch, toMidi(e.pitch), vel);
            break;
        }
        case OutMode::PolyAt:
        case OutMode::Plain:
            slot(base()).pitch = toMidi(e.pitch);
            slot(base()).id = e.id;
            send(0x90, base(), toMidi(e.pitch), vel);
            break;
        }
    }

    void update(const NoteEvent& e) {
        switch (mode_) {
        case OutMode::Mpe: {
            const int ch = find(e.id);
            if (ch < 0) return;
            if (e.pressure) send(0xD0, ch, clamp7(*e.pressure * 127.0f), 0);
            if (e.bendSemis) {
                const float s = *e.bendSemis / p_.bendRangeSemitones;   // -1..1
                const int v = 8192 + static_cast<int>(s * 8191.0f);
                const int c = v < 0 ? 0 : (v > 16383 ? 16383 : v);
                send(0xE0, ch, c & 0x7F, (c >> 7) & 0x7F);
            }
            break;
        }
        case OutMode::PolyAt:
            if (e.pressure) send(0xA0, base(), toMidi(e.pitch), clamp7(*e.pressure * 127.0f));
            break;
        case OutMode::Plain:
            if (e.pressure) send(0xD0, base(), clamp7(*e.pressure * 127.0f), 0);
            break;
        }
    }

    void noteOff(const NoteEvent& e) {
        switch (mode_) {
        case OutMode::Mpe: {
            const int ch = find(e.id);
            if (ch < 0) return;
            send(0x80, ch, toMidi(e.pitch), clamp7((e.lift ? *e.lift : 0.0f) * 127.0f));
            slot(ch) = Slot{};
            break;
        }
        case OutMode::PolyAt:
        case OutMode::Plain:
            send(0x80, base(), toMidi(e.pitch), clamp7((e.lift ? *e.lift : 0.0f) * 127.0f));
            slot(base()) = Slot{};
            break;
        }
    }

private:
    struct Slot { int id = -1; int pitch = -1; };

    int memberFirst() const { return p_.mpeMemberFirst; }          // 1-based
    int memberCount() const { return p_.mpeMemberLast - p_.mpeMemberFirst + 1; }
    int base() const { return p_.mpeMasterChannel; }
    Slot& slot(int ch1) { return slots_[(ch1 - 1) & 15]; }

    int find(int id) const {
        for (int ch = memberFirst(); ch <= p_.mpeMemberLast; ++ch)
            if (slots_[(ch - 1) & 15].id == id) return ch;
        return -1;
    }

    int allocate(int id) {
        for (int ch = memberFirst(); ch <= p_.mpeMemberLast; ++ch) {
            if (slots_[(ch - 1) & 15].id < 0) return ch;
            if (slots_[(ch - 1) & 15].id == id) return ch;
        }
        // Steal the lowest channel (oldest allocation wins in practice).
        (void)memberCount();
        slot(memberFirst()) = Slot{};
        return memberFirst();
    }

    void send(uint8_t type, int ch1, int d1, int d2) {
        out_(Midi3{static_cast<uint8_t>(type | (ch1 - 1)),
                   static_cast<uint8_t>(d1 & 0x7F),
                   static_cast<uint8_t>(d2 & 0x7F)});
    }
    static int clamp7(float v) { return v < 0 ? 0 : (v > 127 ? 127 : static_cast<int>(v + 0.5f)); }
    static int toMidi(double p) { int v = static_cast<int>(p + 0.5); return v < 0 ? 0 : (v > 127 ? 127 : v); }

    OutMode mode_;
    DeviceProfile p_;
    MidiOut out_;
    std::array<Slot, 16> slots_{};
};

} // namespace chromawave
