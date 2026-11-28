#pragma once
// Device profiles as data (WP-1, SPEC §6). One JSON file per device in core/profiles/,
// each citing the captures and docs that justify it. Load-time only (allocates).
//
// File shape (all enum values as in SPEC §5.2):
//   id                    string, required
//   match                 { vid, pid: "0xHHHH" (both or neither), name_contains }; required
//                         unless `fallback` is true, and forbidden when it is
//   fallback              bool, optional. A fallback profile matches no device by identity:
//                         Registry::match returns it only when no other profile matches
//   activation            { kind, packet_hex, topology_hex, period_ms }
//   capabilities          press, glide, slide, lift, zones, lights, harmony, config: all
//                         required, so a profile never relies on a default. `config` is
//                         EXPRESSION-MODEL §2 (HOST_WRITABLE | DEVICE_ONLY | UNKNOWN); it is
//                         not in canonical.hpp's Capabilities, so it is kept in Loaded::config
//   bend_range_semitones  required when glide is PER_NOTE_BEND (no device sends it reliably)
//   mpe                   { master, member_first, member_last } 1-based, optional
//   channel_roles         { "1".."16": PERFORMANCE|CHORD|BASS|DRUMS|OTHER }, optional
//   evidence              non-empty array of repo-relative paths (captures/, docs/)
//   transport, notes      strings, optional
// Unknown keys load with a warning.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "canonical.hpp"
#include "input.hpp"
#include "json.hpp"
#include "sysex.hpp"

namespace chromawave::profile {

/// EXPRESSION-MODEL §2 Config. DEVICE_ONLY: settings exist but the host cannot change
/// them; UNKNOWN: nothing is known about the device's settings.
enum class Config { HostWritable, DeviceOnly, Unknown };

struct Loaded {
    DeviceProfile profile;
    Config config = Config::Unknown;
    bool fallback = false;                        // used only when nothing else matches
    std::array<std::optional<PartRole>, 16> channelRoles{};
    std::vector<std::uint8_t> keepalivePacket;   // as recorded; Arming builds its own
    std::vector<std::uint8_t> topologyPacket;
    std::vector<std::string> evidence;
    std::string notes;
};

struct Result {
    std::optional<Loaded> loaded;
    std::vector<std::string> errors;     // any error rejects the file
    std::vector<std::string> warnings;
};

namespace detail {

template <class E>
struct Name { std::string_view name; E value; };

template <class E, std::size_t N>
bool lookup(const json::Value* v, const Name<E> (&table)[N], E& out) {
    if (!v || !v->isString()) return false;
    for (const auto& n : table)
        if (n.name == v->string) { out = n.value; return true; }
    return false;
}

inline constexpr Name<Press> kPress[] = {
    {"NONE", Press::None}, {"POLY_AT", Press::PolyAt}, {"CHANNEL_AT", Press::ChannelAt}, {"BOTH", Press::Both}};
inline constexpr Name<Glide> kGlide[] = {
    {"NONE", Glide::None}, {"GLOBAL_WHEEL", Glide::GlobalWheel}, {"PER_NOTE_BEND", Glide::PerNoteBend}};
inline constexpr Name<Slide> kSlide[] = {
    {"NONE", Slide::None}, {"GLOBAL_CC", Slide::GlobalCc}, {"PER_NOTE_TIMBRE", Slide::PerNoteTimbre}};
inline constexpr Name<Lift> kLift[] = {{"NONE", Lift::None}, {"NOTE_OFF_VELOCITY", Lift::NoteOffVelocity}};
inline constexpr Name<Zones> kZones[] = {
    {"SINGLE", Zones::Single}, {"MPE_LOWER", Zones::MpeLower}, {"MPE_UPPER", Zones::MpeUpper},
    {"MULTI_PART", Zones::MultiPart}};
inline constexpr Name<Lights> kLights[] = {
    {"NONE", Lights::None}, {"PASSIVE", Lights::Passive}, {"PER_KEY_WRITABLE", Lights::PerKeyWritable}};
inline constexpr Name<Config> kConfig[] = {
    {"HOST_WRITABLE", Config::HostWritable}, {"DEVICE_ONLY", Config::DeviceOnly}, {"UNKNOWN", Config::Unknown}};
inline constexpr Name<Harmony> kHarmony[] ={{"HOST_ONLY", Harmony::HostOnly}, {"ON_DEVICE", Harmony::OnDevice}};
inline constexpr Name<Activation> kActivation[] = {
    {"NONE", Activation::None_}, {"SEND_KEEPALIVE", Activation::SendKeepalive},
    {"USER_SELECT_MODE", Activation::UserSelectMode}, {"VENDOR_AGENT", Activation::VendorAgent}};
inline constexpr Name<PartRole> kRoles[] = {
    {"PERFORMANCE", PartRole::Performance}, {"CHORD", PartRole::Chord}, {"BASS", PartRole::Bass},
    {"DRUMS", PartRole::Drums}, {"OTHER", PartRole::Other}};

inline bool hexId(const json::Value* v, std::uint16_t& out) {
    if (!v || !v->isString()) return false;
    const std::string& s = v->string;
    if (s.size() < 3 || s.size() > 6 || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) return false;
    unsigned value = 0;
    for (std::size_t i = 2; i < s.size(); ++i) {
        const char c = s[i];
        value <<= 4;
        if (c >= '0' && c <= '9') value |= unsigned(c - '0');
        else if (c >= 'a' && c <= 'f') value |= unsigned(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') value |= unsigned(c - 'A' + 10);
        else return false;
    }
    out = static_cast<std::uint16_t>(value);
    return true;
}

inline bool hexBytes(const std::string& s, std::vector<std::uint8_t>& out) {
    if (s.empty() || s.size() % 2) return false;
    for (std::size_t i = 0; i < s.size(); i += 2) {
        std::uint16_t b = 0;
        json::Value tmp;
        tmp.type = json::Value::Type::String;
        tmp.string = "0x" + s.substr(i, 2);
        if (!hexId(&tmp, b)) return false;
        out.push_back(static_cast<std::uint8_t>(b));
    }
    return true;
}

inline bool integer(const json::Value* v, int lo, int hi, int& out) {
    if (!v || !v->isNumber() || v->number != static_cast<double>(static_cast<long long>(v->number))) return false;
    if (v->number < lo || v->number > hi) return false;
    out = static_cast<int>(v->number);
    return true;
}

inline void unknownKeys(const json::Value& obj, std::initializer_list<std::string_view> known,
                        const std::string& where, std::vector<std::string>& warnings) {
    for (const auto& m : obj.members) {
        bool ok = false;
        for (auto k : known) ok = ok || m.first == k;
        if (!ok) warnings.push_back("unknown key " + where + m.first + " (ignored)");
    }
}

} // namespace detail

inline Result parse(std::string_view text) {
    using namespace detail;
    Result r;
    auto doc = json::parse(text);
    if (!doc.value) {
        r.errors.push_back("JSON error on line " + std::to_string(doc.line) + ": " + doc.error);
        return r;
    }
    const json::Value& root = *doc.value;
    if (!root.isObject()) { r.errors.push_back("profile must be a JSON object"); return r; }
    auto err = [&](std::string m) { r.errors.push_back(std::move(m)); };

    Loaded l;
    DeviceProfile& p = l.profile;
    unknownKeys(root, {"id", "match", "fallback", "transport", "activation", "capabilities",
                       "bend_range_semitones", "mpe", "channel_roles", "evidence", "notes"}, "", r.warnings);

    if (auto* v = root.get("id"); v && v->isString() && !v->string.empty()) p.id = v->string;
    else err("id: required non-empty string");

    if (auto* f = root.get("fallback")) {
        if (f->isBool()) l.fallback = f->boolean;
        else err("fallback: must be true or false");
    }

    // match
    if (l.fallback) {
        if (root.get("match")) err("match: a fallback profile must not match by identity");
    } else if (auto* m = root.get("match"); m && m->isObject()) {
        unknownKeys(*m, {"vid", "pid", "name_contains"}, "match.", r.warnings);
        const json::Value* vid = m->get("vid");
        const json::Value* pid = m->get("pid");
        if (vid || pid) {
            if (!hexId(vid, p.vid) || !hexId(pid, p.pid))
                err("match.vid and match.pid: both required as \"0xHHHH\" (16-bit hex)");
        }
        if (auto* n = m->get("name_contains")) {
            if (n->isString()) p.nameContains = n->string;
            else err("match.name_contains: must be a string");
        }
        if (!vid && !pid && p.nameContains.empty()) err("match: needs vid+pid or name_contains");
    } else {
        err("match: required object");
    }

    // activation
    if (auto* a = root.get("activation"); a && a->isObject()) {
        unknownKeys(*a, {"kind", "packet_hex", "topology_hex", "period_ms", "timeout_ms"}, "activation.", r.warnings);
        if (!lookup(a->get("kind"), kActivation, p.caps.activation)) err("activation.kind: unknown or missing");
        auto packet = [&](const char* key, std::vector<std::uint8_t>& out) {
            const json::Value* v = a->get(key);
            if (!v) return;
            if (!v->isString() || !hexBytes(v->string, out)) {
                err(std::string("activation.") + key + ": must be hex bytes");
                out.clear();
            } else if (!sysex::verify(out)) {
                err(std::string("activation.") + key + ": not a valid ROLI SysEx message (checksum)");
            }
        };
        packet("packet_hex", l.keepalivePacket);
        packet("topology_hex", l.topologyPacket);
        if (auto* v = a->get("period_ms")) {
            int ms = 0;
            if (integer(v, 1, 10000, ms)) p.keepalivePeriodMs = static_cast<std::uint16_t>(ms);
            else err("activation.period_ms: integer 1-10000");
        }
        if (p.caps.activation == Activation::SendKeepalive &&
            (l.keepalivePacket.empty() || !a->get("period_ms")))
            err("activation: SEND_KEEPALIVE needs packet_hex and period_ms");
    } else {
        err("activation: required object");
    }

    // capabilities
    if (auto* c = root.get("capabilities"); c && c->isObject()) {
        unknownKeys(*c, {"press", "glide", "slide", "lift", "zones", "lights", "harmony", "config"},
                    "capabilities.", r.warnings);
        Capabilities& k = p.caps;
        if (!lookup(c->get("press"), kPress, k.press)) err("capabilities.press: unknown or missing");
        if (!lookup(c->get("glide"), kGlide, k.glide)) err("capabilities.glide: unknown or missing");
        if (!lookup(c->get("slide"), kSlide, k.slide)) err("capabilities.slide: unknown or missing");
        if (!lookup(c->get("lift"), kLift, k.lift)) err("capabilities.lift: unknown or missing");
        if (!lookup(c->get("zones"), kZones, k.zones)) err("capabilities.zones: unknown or missing");
        if (!lookup(c->get("lights"), kLights, k.lights)) err("capabilities.lights: unknown or missing");
        if (!lookup(c->get("harmony"), kHarmony, k.harmony)) err("capabilities.harmony: unknown or missing");
        if (!lookup(c->get("config"), kConfig, l.config)) err("capabilities.config: unknown or missing");
    } else {
        err("capabilities: required object");
    }

    if (auto* b = root.get("bend_range_semitones")) {
        if (b->isNumber() && b->number > 0 && b->number <= 96) p.bendRangeSemitones = static_cast<float>(b->number);
        else err("bend_range_semitones: number in (0, 96]");
    } else if (p.caps.glide == Glide::PerNoteBend) {
        err("bend_range_semitones: required when glide is PER_NOTE_BEND");
    }

    if (auto* m = root.get("mpe")) {
        int master = 0, first = 0, last = 0;
        if (m->isObject() && integer(m->get("master"), 1, 16, master) &&
            integer(m->get("member_first"), 1, 16, first) && integer(m->get("member_last"), 1, 16, last) &&
            first <= last) {
            p.mpeMasterChannel = static_cast<std::uint8_t>(master);
            p.mpeMemberFirst = static_cast<std::uint8_t>(first);
            p.mpeMemberLast = static_cast<std::uint8_t>(last);
        } else {
            err("mpe: { master, member_first, member_last } channels 1-16, first <= last");
        }
    }

    if (auto* roles = root.get("channel_roles")) {
        if (!roles->isObject()) err("channel_roles: must be an object");
        else for (const auto& m : roles->members) {
            int ch = 0;
            for (char c : m.first) ch = (c >= '0' && c <= '9' && ch < 100) ? ch * 10 + (c - '0') : 1000;
            PartRole role{};
            if (m.first.empty() || ch < 1 || ch > 16) err("channel_roles: key \"" + m.first + "\" is not a channel 1-16");
            else if (!lookup(&m.second, kRoles, role)) err("channel_roles." + m.first + ": unknown role");
            else l.channelRoles[static_cast<std::size_t>(ch - 1)] = role;
        }
    }

    if (auto* e = root.get("evidence"); e && e->isArray() && !e->items.empty()) {
        for (const auto& item : e->items) {
            if (item.isString() && !item.string.empty()) l.evidence.push_back(item.string);
            else err("evidence: entries must be non-empty strings");
        }
    } else {
        err("evidence: required non-empty array (CLAUDE.md: no invented claims)");
    }

    if (auto* n = root.get("notes"); n && n->isString()) l.notes = n->string;
    if (auto* t = root.get("transport"); t && !t->isString()) err("transport: must be a string");

    if (r.errors.empty()) r.loaded = std::move(l);
    return r;
}

/// Set the adapter's channel roles from the profile (channels it does not list keep theirs).
inline void applyRoles(const Loaded& l, InputAdapter& in) {
    for (std::size_t i = 0; i < l.channelRoles.size(); ++i)
        if (l.channelRoles[i]) in.setChannelRole(static_cast<std::uint8_t>(i + 1), *l.channelRoles[i]);
}

/// Matching: VID and PID together win; otherwise the first profile whose name_contains
/// appears in the port name (CoreMIDI shows names, not always USB ids); otherwise the
/// fallback profile, if one was added. A fallback has no vid/pid/name (parse forbids a
/// `match` on it), so it can never win either identity pass, whatever the add order.
class Registry {
public:
    /// False (and not added) for a second fallback: which one applies must not depend
    /// on load order.
    bool add(Loaded l) {
        if (l.fallback && fallback()) return false;
        all_.push_back(std::move(l));
        return true;
    }
    std::size_t size() const { return all_.size(); }

    const Loaded* fallback() const {
        for (const auto& l : all_)
            if (l.fallback) return &l;
        return nullptr;
    }

    const Loaded* match(std::uint16_t vid, std::uint16_t pid, std::string_view name) const {
        if (vid || pid)
            for (const auto& l : all_)
                if ((l.profile.vid || l.profile.pid) && l.profile.vid == vid && l.profile.pid == pid) return &l;
        if (!name.empty())
            for (const auto& l : all_)
                if (!l.profile.nameContains.empty() && name.find(l.profile.nameContains) != std::string_view::npos)
                    return &l;
        return fallback();
    }

private:
    std::vector<Loaded> all_;
};

} // namespace chromawave::profile
