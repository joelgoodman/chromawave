// Profile registry (WP-1): device profiles as data (core/profiles/*.json).
// Expected values come from the docs the profiles cite and from capture bytes.

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "chromawave/arming.hpp"
#include "chromawave/input.hpp"
#include "chromawave/profile.hpp"

using namespace chromawave;

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++checks;                                                            \
        if (!(cond)) {                                                       \
            ++failures;                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

static std::string readFile(const std::string& path) {
    std::ifstream fh(path, std::ios::binary);
    std::stringstream ss;
    ss << fh.rdbuf();
    return ss.str();
}

static bool exists(const std::string& path) { return std::ifstream(path).good(); }

static profile::Loaded load(const char* name) {
    auto r = profile::parse(readFile(std::string(REPO_DIR) + "/core/profiles/" + name));
    for (auto& e : r.errors) std::printf("  %s: error: %s\n", name, e.c_str());
    for (auto& w : r.warnings) std::printf("  %s: warning: %s\n", name, w.c_str());
    CHECK(r.loaded.has_value() && r.errors.empty() && r.warnings.empty());
    return r.loaded ? *r.loaded : profile::Loaded{};
}

static std::vector<std::uint8_t> bytes(std::initializer_list<int> v) {
    std::vector<std::uint8_t> out;
    for (int b : v) out.push_back(static_cast<std::uint8_t>(b));
    return out;
}

// ---------------------------------------------------------------- the shipped profiles

static void testLumiProfile() {
    auto l = load("roli-lumi-keys.json");
    const auto& p = l.profile;
    CHECK(p.id == "roli-lumi-keys");
    CHECK(p.vid == 0x2AF4 && p.pid == 0x0E00);   // docs/PROTOCOL.md
    CHECK(p.nameContains == "LUMI Keys");
    CHECK(p.caps.press == Press::ChannelAt);
    CHECK(p.caps.glide == Glide::PerNoteBend);
    CHECK(p.caps.slide == Slide::None);
    CHECK(p.caps.lift == Lift::NoteOffVelocity);
    CHECK(p.caps.zones == Zones::MpeLower);
    CHECK(p.caps.lights == Lights::PerKeyWritable);
    CHECK(p.caps.harmony == Harmony::HostOnly);
    CHECK(p.caps.activation == Activation::SendKeepalive);
    CHECK(p.bendRangeSemitones == 48.0f);
    CHECK(p.keepalivePeriodMs == 200);
    // CLAUDE.md / SPEC §4.2: the arming packets, verified cold in capture 029.
    CHECK(l.keepalivePacket == bytes({0xF0, 0x00, 0x21, 0x10, 0x77, 0x7D, 0x01, 0x02, 0x00, 0x60, 0xF7}));
    CHECK(l.topologyPacket == bytes({0xF0, 0x00, 0x21, 0x10, 0x77, 0x00, 0x01, 0x01, 0x00, 0x5D, 0xF7}));
    for (const auto& r : l.channelRoles) CHECK(!r.has_value());
    for (const auto& e : l.evidence) CHECK(exists(std::string(REPO_DIR) + "/" + e));
    CHECK(l.evidence.size() == 4);
}

static void testOrchidProfile() {
    auto l = load("telepathic-orchid.json");
    const auto& p = l.profile;
    CHECK(p.vid == 0x37BE && p.pid == 0x0001);   // docs/devices/orchid.md
    CHECK(p.caps.press == Press::None && p.caps.glide == Glide::None);
    CHECK(p.caps.slide == Slide::None && p.caps.lift == Lift::None);
    CHECK(p.caps.zones == Zones::MultiPart);
    CHECK(p.caps.harmony == Harmony::OnDevice);
    CHECK(p.caps.activation == Activation::UserSelectMode);
    CHECK(l.keepalivePacket.empty() && l.topologyPacket.empty());
    CHECK(l.channelRoles[0] == PartRole::Performance);
    CHECK(l.channelRoles[1] == PartRole::Bass);
    CHECK(l.channelRoles[2] == PartRole::Chord);
    CHECK(l.channelRoles[3] == PartRole::Drums);
    CHECK(!l.channelRoles[4].has_value());
    for (const auto& e : l.evidence) CHECK(exists(std::string(REPO_DIR) + "/" + e));
}

// The keepalive the profile records is what Arming actually sends.
static void testProfileDrivesArming() {
    auto l = load("roli-lumi-keys.json");
    Arming a(l.profile, 0);
    CHECK(a.state() == ArmState::Arming);
    auto first = a.poll(0);
    CHECK(first.size() == 1 && first[0] == l.topologyPacket);
    auto early = a.poll(199'000);
    CHECK(early.empty());
    auto due = a.poll(200'000);
    CHECK(due.size() == 1 && due[0] == l.keepalivePacket);

    auto o = load("telepathic-orchid.json");
    Arming b(o.profile, 0);
    CHECK(b.poll(0).empty() && b.poll(1'000'000).empty());   // never sends anything
}

// needsUserAction() reports the "needs-user-action" activation state
// (docs/EXPRESSION-MODEL.md §0.4, §4): a USER_SELECT_MODE device stays silent until a
// person picks USB MIDI mode on it (docs/devices/orchid.md "Activation"), and the host
// can do nothing about it, so until the device proves itself awake with traffic the
// answer is yes. A keepalive device is armed by the host (SPEC §4.2), and a NONE
// device needs nothing (EXPRESSION-MODEL §4 table), so neither ever asks the user.
static void testNeedsUserAction() {
    auto o = load("telepathic-orchid.json");
    Arming orchid(o.profile, 0);
    CHECK(orchid.needsUserAction());
    CHECK(orchid.state() != ArmState::Ready);           // endpoint present != producing events
    orchid.poll(1'000'000);
    CHECK(orchid.needsUserAction());                     // polling cannot do the user's part

    // The first message of capture 034 (t_host 8.418 s) is the Orchid's own traffic:
    // the mode was selected.
    std::ifstream fh(std::string(REPO_DIR) + "/captures/034_orchid_bidir.jsonl");
    std::string first;
    std::getline(fh, first);
    const auto t = first.find("\"t_host\":");
    CHECK(t != std::string::npos);
    const double seconds = t == std::string::npos ? 0.0 : std::stod(first.substr(t + 9));
    orchid.notifyActivity(static_cast<std::uint64_t>(seconds * 1e6));
    CHECK(!orchid.needsUserAction());
    CHECK(orchid.state() == ArmState::Ready);

    auto l = load("roli-lumi-keys.json");
    Arming lumi(l.profile, 0);
    CHECK(!lumi.needsUserAction());

    auto plain = profile::parse(R"({
  "id": "x", "match": { "name_contains": "x" }, "activation": { "kind": "NONE" },
  "capabilities": { "press": "NONE", "glide": "NONE", "slide": "NONE", "lift": "NONE",
                    "zones": "SINGLE", "lights": "NONE", "harmony": "HOST_ONLY" },
  "evidence": ["docs/EXPRESSION-MODEL.md"] })");
    CHECK(plain.loaded.has_value());
    if (plain.loaded) {
        Arming none(plain.loaded->profile, 0);
        CHECK(!none.needsUserAction() && none.state() == ArmState::Ready);
    }
}

// ---------------------------------------------------------------- replay through loaded profiles

struct ReplayCount { std::size_t messages = 0, events = 0, withPress = 0, chordRole = 0; };

static ReplayCount replay(const profile::Loaded& l, const char* capture, int* ch3Raw = nullptr) {
    InputAdapter in(l.profile);
    profile::applyRoles(l, in);
    std::ifstream fh(std::string(REPO_DIR) + "/captures/" + capture);
    std::string line;
    ReplayCount c;
    while (std::getline(fh, line)) {
        auto key = line.find("\"bytes\"");
        if (key == std::string::npos) continue;
        std::vector<std::uint8_t> b;
        auto open = line.find('[', key), close = line.find(']', open);
        int value = -1;
        for (std::size_t i = open + 1; i < close; ++i) {
            char ch = line[i];
            if (ch >= '0' && ch <= '9') value = (value < 0 ? 0 : value * 10) + (ch - '0');
            else if (value >= 0) { b.push_back(static_cast<std::uint8_t>(value)); value = -1; }
        }
        if (value >= 0) b.push_back(static_cast<std::uint8_t>(value));
        if (b.size() < 2 || b.size() > 3 || (b[0] & 0x80) == 0) continue;
        ++c.messages;
        if (ch3Raw && (b[0] & 0x0F) == 2 && ((b[0] & 0xF0) == 0x90 || (b[0] & 0xF0) == 0x80)) ++*ch3Raw;
        in.feed({b[0], b[1], b.size() == 3 ? b[2] : std::uint8_t(0)}, [&](const NoteEvent& e) {
            ++c.events;
            if (e.pressure) ++c.withPress;
            if (e.role == PartRole::Chord) ++c.chordRole;
        });
    }
    return c;
}

static void testReplayBaselines() {
    auto lumi = load("roli-lumi-keys.json");
    auto r029 = replay(lumi, "029_cold_confirm.jsonl");
    CHECK(r029.messages == 112 && r029.events == 112);               // SPEC §7.3
    auto r002 = replay(lumi, "002_slide_glide.jsonl");
    CHECK(r002.messages == 578 && r002.events == 578 && r002.withPress == 562);

    auto orchid = load("telepathic-orchid.json");
    int ch3 = 0;
    auto r034 = replay(orchid, "034_orchid_bidir.jsonl", &ch3);
    CHECK(r034.events == 18);
    CHECK(ch3 > 0 && r034.chordRole == static_cast<std::size_t>(ch3));   // roles came from the file
    std::printf("replay: 029 %zu->%zu, 002 %zu press, 034 %zu chord-role of %d ch3 notes\n",
                r029.messages, r029.events, r002.withPress, r034.chordRole, ch3);
}

// ---------------------------------------------------------------- registry

static void testRegistry() {
    profile::Registry reg;
    reg.add(load("roli-lumi-keys.json"));
    reg.add(load("telepathic-orchid.json"));
    auto* a = reg.match(0x2AF4, 0x0E00, "");
    CHECK(a && a->profile.id == "roli-lumi-keys");
    auto* b = reg.match(0x37BE, 0x0001, "something else");      // VID/PID wins over the name
    CHECK(b && b->profile.id == "telepathic-orchid");
    auto* c = reg.match(0, 0, "LUMI Keys BLOCK");               // name only, as a MIDI port shows it
    CHECK(c && c->profile.id == "roli-lumi-keys");
    CHECK(reg.match(0x1234, 0x5678, "Some Keyboard") == nullptr);
    CHECK(reg.match(0x2AF4, 0x0001, "") == nullptr);            // VID alone is not enough
    CHECK(reg.size() == 2);
}

// ---------------------------------------------------------------- validation

static std::string minimal(const std::string& replaceFrom = "", const std::string& replaceTo = "") {
    std::string s = R"({
  "id": "x",
  "match": { "vid": "0x0001", "pid": "0x0002" },
  "activation": { "kind": "NONE" },
  "capabilities": { "press": "POLY_AT", "glide": "GLOBAL_WHEEL", "slide": "GLOBAL_CC",
                    "lift": "NONE", "zones": "SINGLE", "lights": "PASSIVE", "harmony": "HOST_ONLY" },
  "evidence": ["captures/030_orchid_idle.jsonl"]
})";
    if (!replaceFrom.empty()) {
        auto at = s.find(replaceFrom);
        if (at != std::string::npos) s.replace(at, replaceFrom.size(), replaceTo);
        else std::printf("  test bug: '%s' not in minimal profile\n", replaceFrom.c_str());
    }
    return s;
}

static bool rejected(const std::string& text) {
    auto r = profile::parse(text);
    return !r.loaded && !r.errors.empty();
}

static void testValidation() {
    auto good = profile::parse(minimal());
    CHECK(good.loaded.has_value() && good.errors.empty());
    if (good.loaded) {
        CHECK(good.loaded->profile.caps.press == Press::PolyAt);
        CHECK(good.loaded->profile.caps.slide == Slide::GlobalCc);
        CHECK(good.loaded->profile.caps.lights == Lights::Passive);
    }

    CHECK(rejected("{ not json"));
    CHECK(rejected(minimal("\"id\": \"x\",", "")));                                   // no id
    CHECK(rejected(minimal("\"POLY_AT\"", "\"SOMETIMES\"")));                        // bad enum
    CHECK(rejected(minimal("\"press\": \"POLY_AT\", ", "")));                         // capability missing
    CHECK(rejected(minimal("[\"captures/030_orchid_idle.jsonl\"]", "[]")));           // no evidence
    CHECK(rejected(minimal("\"vid\": \"0x0001\", \"pid\": \"0x0002\"", "")));        // nothing to match
    CHECK(rejected(minimal("\"0x0001\"", "\"0x10000\"")));                          // VID > 16 bits
    CHECK(rejected(minimal("\"0x0001\"", "\"12\"")));                               // not hex
    CHECK(rejected(minimal("{ \"kind\": \"NONE\" }", "{ \"kind\": \"SEND_KEEPALIVE\" }")));   // no packet
    CHECK(rejected(minimal("{ \"kind\": \"NONE\" }",                                   // bad checksum
                           "{ \"kind\": \"SEND_KEEPALIVE\", \"packet_hex\": \"F0002110777D01020061F7\", \"period_ms\": 200 }")));
    CHECK(rejected(minimal("\"zones\": \"SINGLE\"", "\"zones\": \"SINGLE\", \"glide\": \"NONE\"")));   // duplicate key
    CHECK(rejected(minimal("\"id\": \"x\",", "\"id\": \"x\", \"channel_roles\": { \"17\": \"BASS\" },")));
    CHECK(rejected(minimal("\"id\": \"x\",", "\"id\": \"x\", \"channel_roles\": { \"2\": \"LEAD\" },")));
    CHECK(rejected(minimal("\"id\": \"x\",", "\"id\": \"x\", \"bend_range_semitones\": 0,")));

    // Unknown keys load with a warning (forward compatibility).
    auto extra = profile::parse(minimal("\"id\": \"x\",", "\"id\": \"x\", \"colour\": \"blue\","));
    CHECK(extra.loaded.has_value() && extra.warnings.size() == 1);
}

int main() {
    testLumiProfile();
    testOrchidProfile();
    testProfileDrivesArming();
    testNeedsUserAction();
    testReplayBaselines();
    testRegistry();
    testValidation();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
