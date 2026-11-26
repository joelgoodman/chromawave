// Dependency-free tests. Expectations are taken from the captured corpus and
// from docs/PROTOCOL.md, not from what the code happens to print.

#include <cstdio>
#include <string>
#include <vector>

#include "chromawave/arming.hpp"
#include "chromawave/input.hpp"
#include "chromawave/router.hpp"
#include "chromawave/sysex.hpp"

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++checks;                                                            \
        if (!(cond)) {                                                       \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

static std::string hex(const std::vector<uint8_t>& v) {
    std::string s;
    char b[4];
    for (auto x : v) { std::snprintf(b, sizeof b, "%02X ", x); s += b; }
    if (!s.empty()) s.pop_back();
    return s;
}

static chromawave::DeviceProfile lumiProfile() {
    chromawave::DeviceProfile p;
    p.id = "roli-lumi-keys";
    p.caps.press = chromawave::Press::ChannelAt;
    p.caps.glide = chromawave::Glide::PerNoteBend;
    p.caps.lift = chromawave::Lift::NoteOffVelocity;
    p.caps.zones = chromawave::Zones::MpeLower;
    p.caps.activation = chromawave::Activation::SendKeepalive;
    p.bendRangeSemitones = 48.0f;
    return p;
}

static void testSysex() {
    using namespace chromawave;
    CHECK(hex(sysex::deviceCommand(sysex::HostCommand::EndApiMode)) ==
          "F0 00 21 10 77 7D 01 02 00 60 F7");
    CHECK(hex(sysex::deviceCommand(sysex::HostCommand::BeginApiMode)) ==
          "F0 00 21 10 77 7D 01 00 00 5A F7");
    CHECK(hex(sysex::deviceCommand(sysex::HostCommand::Ping)) ==
          "F0 00 21 10 77 7D 01 03 00 63 F7");
    CHECK(hex(sysex::deviceCommand(sysex::HostCommand::RequestTopology, 0x00)) ==
          "F0 00 21 10 77 00 01 01 00 5D F7");

    // Captured heartbeat (captures/000_idle.jsonl) must verify.
    const std::vector<uint8_t> hb{0xF0,0x00,0x21,0x10,0x77,0x7D,0x00,0x00,0x00,
                                  0x00,0x20,0x00,0x00,0x6D,0xF7};
    CHECK(sysex::verify(hb));

    auto bad = hb; bad[13] ^= 0x01;
    CHECK(!sysex::verify(bad));
}

static void testInputMpe() {
    auto p = lumiProfile();
    chromawave::InputAdapter in(p);
    std::vector<chromawave::NoteEvent> got;
    auto sink = [&](const chromawave::NoteEvent& e) { got.push_back(e); };

    // from captures/029: note_on ch5 note 50 vel 76
    in.feed({0x94, 50, 76}, sink);
    CHECK(got.size() == 1);
    CHECK(got[0].pitch == 50);
    CHECK(got[0].velocity > 0.55f && got[0].velocity < 0.65f);

    // channel pressure on the same channel (captures/002 behaviour)
    in.feed({0xD4, 100, 0}, sink);
    CHECK(got.size() == 2);
    CHECK(got[1].pressure && *got[1].pressure > 0.7f);
    CHECK(got[1].id == got[0].id);

    // pitch bend: +170 counts is one semitone at range 48 (captures/005)
    in.feed({0xE4, 0x2A, 0x41}, sink);   // 8192+170
    CHECK(got.size() == 3);
    CHECK(got[2].bendSemis && *got[2].bendSemis > 0.9f && *got[2].bendSemis < 1.1f);

    // note off with lift
    in.feed({0x84, 50, 64}, sink);
    CHECK(got.size() == 4);
    CHECK(got[3].lift && *got[3].lift > 0.4f);
}

static void testInputPolyAt() {
    chromawave::DeviceProfile s49;
    s49.caps.press = chromawave::Press::PolyAt;
    s49.caps.glide = chromawave::Glide::GlobalWheel;
    chromawave::InputAdapter in(s49);
    std::vector<chromawave::NoteEvent> got;
    auto sink = [&](const chromawave::NoteEvent& e) { got.push_back(e); };

    in.feed({0x90, 60, 100}, sink);
    in.feed({0xA0, 60, 90}, sink);
    CHECK(got.size() == 2);
    CHECK(got[1].pressure && *got[1].pressure > 0.6f);
    CHECK(!got[1].bendSemis);            // no per-note bend on this class of device

    // channel pressure must be ignored when only poly AT exists
    in.feed({0xD0, 50, 0}, sink);
    CHECK(got.size() == 2);
}

static void testInputPolyphonicSingleChannel() {
    // Orchid: three-note chord on one channel, then three note-offs.
    // Regression: a per-channel single-slot tracker lost two of the three ids.
    chromawave::DeviceProfile orchid;
    orchid.caps.zones = chromawave::Zones::MultiPart;
    chromawave::InputAdapter in(orchid);
    in.setChannelRole(1, chromawave::PartRole::Performance);
    std::vector<chromawave::NoteEvent> got;
    auto sink = [&](const chromawave::NoteEvent& e) { got.push_back(e); };

    in.feed({0x90, 61, 41}, sink);
    in.feed({0x90, 66, 41}, sink);
    in.feed({0x90, 56, 41}, sink);
    CHECK(in.activeNotes() == 3);

    in.feed({0x80, 61, 0}, sink);
    in.feed({0x80, 66, 0}, sink);
    in.feed({0x80, 56, 0}, sink);

    CHECK(got.size() == 6);
    for (size_t i = 3; i < 6; ++i) CHECK(got[i].id >= 0);   // every off is matched
    CHECK(in.activeNotes() == 0);
    CHECK(got[3].role == chromawave::PartRole::Performance);
}

static void testRouterMpe() {
    auto p = lumiProfile();
    std::vector<chromawave::Midi3> out;
    chromawave::NoteRouter r(chromawave::OutMode::Mpe, p, [&](const chromawave::Midi3& m) { out.push_back(m); });

    chromawave::NoteEvent a; a.id = 1; a.pitch = 60; a.velocity = 1.0f;
    chromawave::NoteEvent b; b.id = 2; b.pitch = 64; b.velocity = 1.0f;
    r.noteOn(a); r.noteOn(b);

    CHECK(out.size() == 2);
    CHECK((out[0].status & 0xF0) == 0x90);
    CHECK((out[0].status & 0x0F) == 1);   // member channel 2 (1-based)
    CHECK((out[1].status & 0x0F) == 2);   // next channel allocated

    chromawave::NoteEvent press; press.id = 1; press.pitch = 60; press.pressure = 0.5f;
    r.update(press);
    CHECK((out[2].status & 0xF0) == 0xD0);
    CHECK((out[2].status & 0x0F) == 1);   // same channel as note 1

    chromawave::NoteEvent off; off.id = 1; off.pitch = 60;
    r.noteOff(off);
    CHECK((out[3].status & 0xF0) == 0x80);
    CHECK((out[3].status & 0x0F) == 1);
}

static void testRouterPolyAt() {
    auto p = lumiProfile();
    std::vector<chromawave::Midi3> out;
    chromawave::NoteRouter r(chromawave::OutMode::PolyAt, p, [&](const chromawave::Midi3& m) { out.push_back(m); });

    chromawave::NoteEvent a; a.id = 1; a.pitch = 60; a.velocity = 0.8f;
    r.noteOn(a);
    chromawave::NoteEvent press; press.id = 1; press.pitch = 60; press.pressure = 0.5f;
    r.update(press);

    CHECK(out.size() == 2);
    CHECK((out[1].status & 0xF0) == 0xA0);   // poly pressure, not channel pressure
    CHECK(out[1].d1 == 60);
}

static void testArming() {
    auto p = lumiProfile();
    chromawave::Arming arm(p, 0);
    CHECK(arm.state() == chromawave::ArmState::Arming);

    auto first = arm.poll(0);
    CHECK(first.size() == 1);                      // topology request goes first
    CHECK(hex(first[0]) == "F0 00 21 10 77 00 01 01 00 5D F7");

    auto early = arm.poll(50'000);                 // 50 ms: nothing yet
    CHECK(early.empty());

    auto due = arm.poll(250'000);                  // 250 ms: keepalive
    CHECK(due.size() == 1);
    CHECK(hex(due[0]) == "F0 00 21 10 77 7D 01 02 00 60 F7");

    arm.notifyActivity(260'000);
    CHECK(arm.state() == chromawave::ArmState::Ready);
}

int main() {
    testSysex();
    testInputMpe();
    testInputPolyAt();
    testInputPolyphonicSingleChannel();
    testRouterMpe();
    testRouterPolyAt();
    testArming();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
