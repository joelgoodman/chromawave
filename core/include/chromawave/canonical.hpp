#pragma once
// Canonical expression model. See docs/EXPRESSION-MODEL.md.
// Every dimension except pitch/velocity is optional; absent dimensions stay absent.

#include <cstdint>
#include <optional>
#include <string>

namespace chromawave {

enum class Dimension { Native, Emulated, Absent };

enum class Press { None, PolyAt, ChannelAt, Both };
enum class Glide { None, GlobalWheel, PerNoteBend };
enum class Slide { None, GlobalCc, PerNoteTimbre };
enum class Lift { None, NoteOffVelocity };
enum class Zones { Single, MpeLower, MpeUpper, MultiPart };
enum class Lights { None, Passive, PerKeyWritable };
enum class Harmony { HostOnly, OnDevice };
enum class Activation { None_, SendKeepalive, UserSelectMode, VendorAgent };

/// Part roles. A device may send the same notes on more than one part
/// (Orchid sends Performance on ch1 and the raw chord on ch3), so parts must
/// never be merged blindly.
enum class PartRole { Performance, Chord, Bass, Drums, Other };

/// A 3-byte channel message. Kept here so the input and output adapters share
/// one definition.
struct Midi3 {
    uint8_t status = 0;
    uint8_t d1 = 0;
    uint8_t d2 = 0;
};

/// What a NoteEvent is (ADR 005). Consumers switch on this; they never infer it from
/// which optional fields are set.
enum class NoteKind : uint8_t { On, Update, Off };

struct NoteEvent {
    NoteKind kind = NoteKind::On;    ///< ADR 005
    int id = -1;                     ///< stable per note instance
    double pitch = 0.0;              ///< includes bend, in MIDI note units
    float velocity = 0.0f;           ///< strike, 0..1
    std::optional<float> pressure;   ///< press, 0..1
    std::optional<float> bendSemis;  ///< per-note glide, semitones
    std::optional<float> timbre;     ///< slide, 0..1
    std::optional<float> lift;       ///< release velocity, 0..1; only on Off, and only when
                                     ///< the device declares NOTE_OFF_VELOCITY (ADR 005)
    uint8_t part = 0;
    PartRole role = PartRole::Performance;
};

struct Capabilities {
    Press press = Press::None;
    Glide glide = Glide::None;
    Slide slide = Slide::None;
    Lift lift = Lift::None;
    Zones zones = Zones::Single;
    Lights lights = Lights::None;
    Harmony harmony = Harmony::HostOnly;
    Activation activation = Activation::None_;
};

struct DeviceProfile {
    std::string id;
    uint16_t vid = 0;
    uint16_t pid = 0;
    std::string nameContains;
    Capabilities caps;
    uint8_t mpeMasterChannel = 1;    ///< 1-based, master of the lower zone
    uint8_t mpeMemberFirst = 2;
    uint8_t mpeMemberLast = 16;
    float bendRangeSemitones = 48.0f;
    uint16_t keepalivePeriodMs = 200;
};

inline bool hasPolyPressure(const Capabilities& c) {
    return c.press == Press::PolyAt || c.press == Press::Both;
}
inline bool hasChannelPressure(const Capabilities& c) {
    return c.press == Press::ChannelAt || c.press == Press::Both;
}
inline bool hasPerNoteBend(const Capabilities& c) {
    return c.glide == Glide::PerNoteBend;
}

} // namespace chromawave
