// ADR 004 gate row 6: the bridge message schema, tested without a WebView.
// Expected values for the replay checks are computed from the capture bytes here, not
// taken from the implementation: pressure = D0 data / 127 (docs/PROTOCOL.md §3, 562 D0
// in capture 002), bend = (14-bit value - 8192) / 8192 * 48 (PROTOCOL.md §3a, 81 E0 in
// capture 005, profile bend range 48).

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "bridge.hpp"
#include "chromawave/input.hpp"
#include "chromawave/profile.hpp"
#include "../tools/capture.hpp"

using namespace chromawave;
using namespace chromawave::app;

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

static bool near(double a, double b) { return std::fabs(a - b) < 1e-5; }

static void testDecode() {
    auto d = bridge::decode(R"({"v":1,"type":"hello"})");
    CHECK(d.error.empty() && d.message && d.message->kind == bridge::Kind::Hello);

    d = bridge::decode(R"({"v":1,"type":"param.get","id":"volume"})");
    CHECK(d.message && d.message->kind == bridge::Kind::ParamGet && d.message->param == "volume");

    d = bridge::decode(R"({"v":1,"type":"param.set","id":"volume","value":-12.5})");
    CHECK(d.message && d.message->kind == bridge::Kind::ParamSet && d.message->value == -12.5);

    // Rejections: each must give an error and no message.
    const char* bad[] = {
        "not json",
        "[1,2]",
        R"({"type":"hello"})",                               // no version
        R"({"v":2,"type":"hello"})",                         // future version
        R"({"v":"1","type":"hello"})",                       // version not a number
        R"({"v":1})",                                        // no type
        R"({"v":1,"type":"launch.missiles"})",               // unknown type
        R"({"v":1,"type":"param.get"})",                     // no id
        R"({"v":1,"type":"param.get","id":""})",             // empty id
        R"({"v":1,"type":"param.set","id":"volume"})",       // no value
        R"({"v":1,"type":"param.set","id":"volume","value":"loud"})",
        R"({"v":1,"type":"hello","type":"hello"})",          // duplicate key (core JSON rule)
    };
    for (const char* text : bad) {
        auto r = bridge::decode(text);
        CHECK(!r.message && !r.error.empty());
    }
}

static void testEncode() {
    // Every encoded message parses as strict JSON and carries v and type.
    auto hello = json::parse(bridge::encodeHello("chroma \"spike\"", {{"volume", "Volume", -60, 0, -6}}));
    CHECK(hello.value.has_value());
    if (hello.value) {
        CHECK(hello.value->get("v")->number == 1);
        CHECK(hello.value->get("type")->string == "hello");
        CHECK(hello.value->get("plugin")->string == "chroma \"spike\"");
        const json::Value* params = hello.value->get("params");
        CHECK(params && params->isArray() && params->items.size() == 1);
        if (params && params->items.size() == 1) {
            CHECK(params->items[0].get("id")->string == "volume");
            CHECK(params->items[0].get("value")->number == -6);
        }
    }
    auto param = json::parse(bridge::encodeParam("volume", -3.25));
    CHECK(param.value && param.value->get("type")->string == "param" &&
          param.value->get("value")->number == -3.25);
    auto err = json::parse(bridge::encodeError("bad\nthing\x01"));
    CHECK(err.value && err.value->get("error")->string == "bad\nthing\x01");

    // Absent dimensions are left out, never sent as 0.
    NoteSnapshot s;
    s.seq = 7;
    s.count = 2;
    s.notes[0].id = 3; s.notes[0].pitch = 60;
    s.notes[1].id = 4; s.notes[1].pitch = 64; s.notes[1].pressure = 0.0f; s.notes[1].bendSemis = -1.5f;
    auto notes = json::parse(bridge::encodeNotes(s));
    CHECK(notes.value.has_value());
    if (notes.value) {
        CHECK(notes.value->get("seq")->number == 7);
        const json::Value* arr = notes.value->get("notes");
        CHECK(arr && arr->items.size() == 2);
        if (arr && arr->items.size() == 2) {
            CHECK(arr->items[0].get("pressure") == nullptr);
            CHECK(arr->items[0].get("bend") == nullptr);
            CHECK(arr->items[0].get("timbre") == nullptr);
            CHECK(arr->items[1].get("pressure") && arr->items[1].get("pressure")->number == 0.0);
            CHECK(arr->items[1].get("bend") && arr->items[1].get("bend")->number == -1.5);
        }
    }
}

static void testLatestValue() {
    LatestValue<NoteSnapshot> lv;
    NoteSnapshot out;
    CHECK(!lv.read(out));                      // nothing written yet
    NoteSnapshot a; a.seq = 1;
    NoteSnapshot b; b.seq = 2;
    lv.write(a);
    lv.write(b);
    CHECK(lv.read(out) && out.seq == 2);       // reader gets the newest, skipping a
    CHECK(!lv.read(out));                      // and nothing new after that
    lv.write(a);
    CHECK(lv.read(out) && out.seq == 1);
}

// Replays a capture through the core's InputAdapter (LUMI profile from core/profiles) into
// a NoteTable and checks every per-note value the UI would be sent against the bytes.
struct ReplayResult { int pressureChecked = 0, pressureOk = 0, bendChecked = 0, bendOk = 0;
                      int absentAtNoteOn = 0, noteOns = 0, endActive = -1, jsonOk = 0; };

static ReplayResult replay(const char* name, const DeviceProfile& p) {
    ReplayResult r;
    auto msgs = readCapture(std::string(REPO_DIR) + "/captures/" + name);
    InputAdapter in(p);
    NoteTable table;
    int pitchOnChannel[16];
    for (int& x : pitchOnChannel) x = -1;
    std::uint64_t seq = 0;
    for (const auto& m : msgs) {
        const int type = m.bytes[0] & 0xF0, ch = m.bytes[0] & 0x0F;
        in.feed({m.bytes[0], m.bytes[1], m.size == 3 ? m.bytes[2] : std::uint8_t(0)},
                [&](const NoteEvent& e) { table.apply(e); });
        const NoteSnapshot snap = table.snapshot(++seq);
        auto find = [&](int pitch) -> const NoteView* {
            for (int i = 0; i < snap.count; ++i)
                if (snap.notes[static_cast<std::size_t>(i)].pitch == pitch) return &snap.notes[static_cast<std::size_t>(i)];
            return nullptr;
        };
        if (type == 0x90 && m.bytes[2] > 0) {
            pitchOnChannel[ch] = m.bytes[1];
            ++r.noteOns;
            const NoteView* n = find(m.bytes[1]);
            if (n && !n->pressure && !n->bendSemis && !n->timbre) ++r.absentAtNoteOn;
        } else if (type == 0x80 || (type == 0x90 && m.bytes[2] == 0)) {
            if (pitchOnChannel[ch] == m.bytes[1]) pitchOnChannel[ch] = -1;
        } else if (type == 0xD0 && pitchOnChannel[ch] >= 0) {
            ++r.pressureChecked;
            const NoteView* n = find(pitchOnChannel[ch]);
            if (n && n->pressure && near(*n->pressure, m.bytes[1] / 127.0)) ++r.pressureOk;
        } else if (type == 0xE0 && pitchOnChannel[ch] >= 0) {
            ++r.bendChecked;
            const double want = ((m.bytes[2] << 7 | m.bytes[1]) - 8192) / 8192.0 * p.bendRangeSemitones;
            const NoteView* n = find(pitchOnChannel[ch]);
            if (n && n->bendSemis && near(*n->bendSemis, want)) ++r.bendOk;
        }
        if (snap.count > 0 && json::parse(bridge::encodeNotes(snap)).value) ++r.jsonOk;
    }
    r.endActive = table.active();
    return r;
}

static void testReplay() {
    auto loaded = profile::parse(readFile(std::string(REPO_DIR) + "/core/profiles/roli-lumi-keys.json"));
    CHECK(loaded.loaded.has_value());
    if (!loaded.loaded) return;
    const DeviceProfile& p = loaded.loaded->profile;

    // 002: 8 notes, 562 channel-pressure messages, no bend (PROTOCOL.md §3).
    ReplayResult a = replay("002_slide_glide.jsonl", p);
    std::printf("002: %d note-ons, pressure %d/%d, bend %d/%d, end active %d\n",
                a.noteOns, a.pressureOk, a.pressureChecked, a.bendOk, a.bendChecked, a.endActive);
    CHECK(a.noteOns == 8);
    CHECK(a.pressureChecked == 562);
    CHECK(a.pressureOk == 562);
    CHECK(a.bendChecked == 0);
    CHECK(a.absentAtNoteOn == 8);   // a new note shows no pressure until the device sends one
    CHECK(a.endActive == 0);
    CHECK(a.jsonOk > 0);

    // 005: per-note bend through the profile's 48-semitone range (PROTOCOL.md §3a). Of its
    // 81 E0 messages, 64 arrive while a note is held on that channel; the other 17 come
    // after the channel's note-off (values 8085..8192, drifting back to centre) and belong
    // to no note, so the core drops them.
    ReplayResult b = replay("005_studio_mode_bend_long.jsonl", p);
    std::printf("005: %d note-ons, pressure %d/%d, bend %d/%d, end active %d\n",
                b.noteOns, b.pressureOk, b.pressureChecked, b.bendOk, b.bendChecked, b.endActive);
    CHECK(b.noteOns == 35);
    CHECK(b.bendChecked == 64);
    CHECK(b.bendOk == 64);
    CHECK(b.pressureOk == b.pressureChecked);
    CHECK(b.endActive == 0);
}

int main() {
    testDecode();
    testEncode();
    testLatestValue();
    testReplay();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
