// ADR 003 gate row 5: a minimal CLAP host that loads the built .clap, replays a capture
// into it, renders audio, and checks what the plugin received against the capture.
//
//   clap_replay "<build>/plugins/Chromawave Spike.clap" captures/002_slide_glide.jsonl --mode clap
//   clap_replay ... --mode midi
//
// --mode clap  The host does the MPE -> CLAP translation a CLAP host such as Bitwig does
//              (assumption about such hosts, not verified here): each note-on gets a host
//              note_id; channel pressure on the note's channel becomes a PRESSURE note
//              expression (value/127); pitch bend becomes a TUNING note expression in
//              semitones through the 48-semitone range the LUMI profile measures
//              (docs/PROTOCOL.md §3a). Messages on a channel with no held note are counted
//              and not sent (they target no note).
// --mode midi  The capture bytes go in unchanged as CLAP_EVENT_MIDI.
//
// The plugin writes what it received to CHROMAWAVE_EVENT_LOG (plugin.cpp), which this
// tool sets and reads back. Expected values are computed here from the capture bytes.
// Single-threaded host: every call is made from this thread.

#include <dlfcn.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <clap/clap.h>
#include "capture.hpp"

using namespace chromawave;
using namespace chromawave::app;

namespace {

constexpr double kRate = 48000.0;
constexpr uint32_t kBlock = 256;
constexpr double kBendRange = 48.0;

const void* hostExt(const clap_host_t*, const char*) { return nullptr; }
void hostNoop(const clap_host_t*) {}
const clap_host_t kHost = {CLAP_VERSION_INIT, nullptr, "chromawave clap_replay", "chromawave", "", "0.1",
                           hostExt, hostNoop, hostNoop, hostNoop};

union AnyEvent {
    clap_event_header_t header;
    clap_event_note_t note;
    clap_event_note_expression_t expr;
    clap_event_midi_t midi;
};
struct Timed { uint64_t frame; AnyEvent ev; };

struct EventList {
    const std::vector<AnyEvent>* events = nullptr;
    static uint32_t size(const clap_input_events_t* l) {
        return static_cast<uint32_t>(static_cast<const EventList*>(l->ctx)->events->size());
    }
    static const clap_event_header_t* get(const clap_input_events_t* l, uint32_t i) {
        return &(*static_cast<const EventList*>(l->ctx)->events)[i].header;
    }
};
bool outPush(const clap_output_events_t*, const clap_event_header_t*) { return true; }

// What the host sent, per kind, with the value it expected the plugin to see.
struct Sent { int32_t noteId; int expr; double value; };

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <plugin.clap> <capture.jsonl> [--mode clap|midi]\n", argv[0]);
        return 2;
    }
    const std::string bundle = argv[1], capturePath = argv[2];
    std::string mode = "clap";
    for (int i = 3; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--mode") mode = argv[i + 1];

    std::string err;
    const auto msgs = readCapture(capturePath, &err);
    if (msgs.empty()) { std::fprintf(stderr, "no messages: %s\n", err.c_str()); return 2; }

    const std::string logPath = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") +
                                "/chromawave_clap_replay.jsonl";
    std::remove(logPath.c_str());
    setenv("CHROMAWAVE_EVENT_LOG", logPath.c_str(), 1);

    // ---- load
    const std::string exe = bundle + "/Contents/MacOS/" +
                            bundle.substr(bundle.find_last_of('/') + 1, bundle.size() - bundle.find_last_of('/') - 6);
    void* lib = dlopen(exe.c_str(), RTLD_LOCAL | RTLD_NOW);
    if (!lib) { std::fprintf(stderr, "dlopen %s: %s\n", exe.c_str(), dlerror()); return 1; }
    auto* entry = static_cast<const clap_plugin_entry_t*>(dlsym(lib, "clap_entry"));
    if (!entry || !entry->init(bundle.c_str())) { std::fprintf(stderr, "no clap_entry / init failed\n"); return 1; }
    auto* factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    if (!factory || factory->get_plugin_count(factory) < 1) { std::fprintf(stderr, "no plugin\n"); return 1; }
    const clap_plugin_descriptor_t* desc = factory->get_plugin_descriptor(factory, 0);
    const clap_plugin_t* plugin = factory->create_plugin(factory, &kHost, desc->id);
    if (!plugin || !plugin->init(plugin)) { std::fprintf(stderr, "create/init failed\n"); return 1; }
    std::printf("loaded %s (%s) version %s\n", desc->name, desc->id, desc->version);

    auto* np = static_cast<const clap_plugin_note_ports_t*>(plugin->get_extension(plugin, CLAP_EXT_NOTE_PORTS));
    clap_note_port_info_t npi{};
    if (np && np->get(plugin, 0, true, &npi))
        std::printf("note port: supported dialects 0x%x, preferred 0x%x\n", npi.supported_dialects, npi.preferred_dialect);

    // ---- translate the capture into timed CLAP events
    std::vector<Timed> timeline;
    std::vector<Sent> sentPressure, sentTuning;
    int sentOn = 0, sentOff = 0, skippedNoNote = 0;
    struct Held { int key = -1; int32_t id = -1; };
    Held held[16];
    int32_t nextId = 1000;
    const double t0 = msgs.front().t;
    for (const auto& m : msgs) {
        Timed t{};
        t.frame = static_cast<uint64_t>(std::llround((m.t - t0) * kRate));
        const int type = m.bytes[0] & 0xF0, ch = m.bytes[0] & 0x0F;
        if (mode == "midi") {
            t.ev.midi.header = {sizeof(clap_event_midi_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
            t.ev.midi.port_index = 0;
            std::memcpy(t.ev.midi.data, m.bytes, 3);
            if (m.size == 2) t.ev.midi.data[2] = 0;
            timeline.push_back(t);
            continue;
        }
        const bool on = type == 0x90 && m.bytes[2] > 0, off = type == 0x80 || (type == 0x90 && m.bytes[2] == 0);
        if (on || off) {
            auto& n = t.ev.note;
            n.header = {sizeof(clap_event_note_t), 0, CLAP_CORE_EVENT_SPACE_ID,
                        static_cast<uint16_t>(on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF), 0};
            n.port_index = 0;
            n.channel = static_cast<int16_t>(ch);
            n.key = m.bytes[1];
            n.velocity = m.bytes[2] / 127.0;
            if (on) { held[ch] = {m.bytes[1], nextId++}; n.note_id = held[ch].id; ++sentOn; }
            else {
                n.note_id = held[ch].key == m.bytes[1] ? held[ch].id : -1;
                if (held[ch].key == m.bytes[1]) held[ch] = {};
                ++sentOff;
            }
            timeline.push_back(t);
        } else if (type == 0xD0 || type == 0xE0) {
            if (held[ch].key < 0) { ++skippedNoNote; continue; }
            auto& x = t.ev.expr;
            x.header = {sizeof(clap_event_note_expression_t), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0};
            x.note_id = held[ch].id;
            x.port_index = 0;
            x.channel = static_cast<int16_t>(ch);
            x.key = static_cast<int16_t>(held[ch].key);
            if (type == 0xD0) {
                x.expression_id = CLAP_NOTE_EXPRESSION_PRESSURE;
                x.value = m.bytes[1] / 127.0;
                sentPressure.push_back({x.note_id, x.expression_id, x.value});
            } else {
                x.expression_id = CLAP_NOTE_EXPRESSION_TUNING;
                x.value = ((m.bytes[2] << 7 | m.bytes[1]) - 8192) / 8192.0 * kBendRange;
                sentTuning.push_back({x.note_id, x.expression_id, x.value});
            }
            timeline.push_back(t);
        }
    }

    // ---- run
    if (!plugin->activate(plugin, kRate, 1, kBlock) || !plugin->start_processing(plugin)) {
        std::fprintf(stderr, "activate failed\n");
        return 1;
    }
    const uint64_t total = timeline.empty() ? 0 : timeline.back().frame + static_cast<uint64_t>(kRate);
    std::vector<float> l(kBlock), r(kBlock);
    float* chans[2] = {l.data(), r.data()};
    clap_audio_buffer_t out{};
    out.data32 = chans;
    out.channel_count = 2;
    std::vector<AnyEvent> blockEvents;
    EventList el{&blockEvents};
    clap_input_events_t in{&el, EventList::size, EventList::get};
    clap_output_events_t outEv{nullptr, outPush};
    std::size_t next = 0;
    double sumSq = 0.0;
    float peak = 0.0f;
    uint64_t loudBlocks = 0, blocks = 0;
    for (uint64_t pos = 0; pos < total; pos += kBlock) {
        blockEvents.clear();
        while (next < timeline.size() && timeline[next].frame < pos + kBlock) {
            AnyEvent e = timeline[next].ev;
            e.header.time = static_cast<uint32_t>(timeline[next].frame - std::min(timeline[next].frame, pos));
            blockEvents.push_back(e);
            ++next;
        }
        clap_process_t p{};
        p.steady_time = static_cast<int64_t>(pos);
        p.frames_count = kBlock;
        p.audio_outputs = &out;
        p.audio_outputs_count = 1;
        p.in_events = &in;
        p.out_events = &outEv;
        if (plugin->process(plugin, &p) == CLAP_PROCESS_ERROR) { std::fprintf(stderr, "process error\n"); return 1; }
        float bp = 0.0f;
        for (uint32_t i = 0; i < kBlock; ++i) {
            sumSq += l[i] * l[i] + r[i] * r[i];
            bp = std::max(bp, std::max(std::fabs(l[i]), std::fabs(r[i])));
        }
        peak = std::max(peak, bp);
        loudBlocks += bp > 1e-4f ? 1 : 0;
        ++blocks;
    }
    plugin->stop_processing(plugin);
    plugin->deactivate(plugin);   // the plugin writes its event log here
    plugin->destroy(plugin);
    entry->deinit();

    std::printf("rendered %.1f s: peak %.3f, rms %.4f, %llu/%llu blocks above -80 dBFS\n", total / kRate, peak,
                std::sqrt(sumSq / (2.0 * static_cast<double>(total))), static_cast<unsigned long long>(loudBlocks),
                static_cast<unsigned long long>(blocks));

    // ---- read back what the plugin received
    std::ifstream fh(logPath);
    std::string line;
    std::vector<json::Value> inRecs, noteRecs;
    while (std::getline(fh, line)) {
        auto v = json::parse(line);
        if (!v.value) continue;
        const json::Value* dir = v.value->get("dir");
        if (!dir) { std::printf("plugin session: %s\n", line.c_str()); continue; }
        if (dir->string == "peak") continue;
        (dir->string == "in" ? inRecs : noteRecs).push_back(*v.value);
    }
    auto num = [](const json::Value& v, const char* k) { const json::Value* x = v.get(k); return x ? x->number : -999.0; };

    int fails = 0;
    auto expect = [&](bool ok, const char* what) {
        std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
        fails += ok ? 0 : 1;
    };

    std::map<int, int> typeCount;
    for (const auto& r : inRecs) ++typeCount[static_cast<int>(num(r, "type"))];
    std::printf("received by the plugin: %zu events (note-on %d, note-off %d, note-expression %d, midi %d)\n",
                inRecs.size(), typeCount[CLAP_EVENT_NOTE_ON], typeCount[CLAP_EVENT_NOTE_OFF],
                typeCount[CLAP_EVENT_NOTE_EXPRESSION], typeCount[CLAP_EVENT_MIDI]);
    int pressN = 0, bendN = 0, onN = 0, offN = 0;
    std::set<int> ids;
    for (const auto& n : noteRecs) {
        ids.insert(static_cast<int>(num(n, "id")));
        const auto* k = n.get("kind");   // ADR 005
        const std::string kind = k ? k->string : "";
        if (kind == "off") ++offN;
        else if (kind == "on") ++onN;
        else if (n.get("pressure")) ++pressN;
        else if (n.get("bend")) ++bendN;
    }
    std::printf("canonical NoteEvents to the engine: %zu (on %d, off %d, pressure %d, bend %d), %zu distinct ids\n",
                noteRecs.size(), onN, offN, pressN, bendN, ids.size());

    if (mode == "clap") {
        std::printf("host sent: note-on %d, note-off %d, pressure %zu, tuning %zu; %d messages on channels with no held note not sent\n",
                    sentOn, sentOff, sentPressure.size(), sentTuning.size(), skippedNoNote);
        // Every expression the host sent arrives with its host note_id and value...
        std::vector<Sent> gotP, gotT;
        for (const auto& r : inRecs)
            if (num(r, "type") == CLAP_EVENT_NOTE_EXPRESSION) {
                Sent s{static_cast<int32_t>(num(r, "note_id")), static_cast<int>(num(r, "expr")), num(r, "value")};
                (s.expr == CLAP_NOTE_EXPRESSION_PRESSURE ? gotP : gotT).push_back(s);
            }
        auto same = [](const std::vector<Sent>& a, const std::vector<Sent>& b) {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i)
                if (a[i].noteId != b[i].noteId || std::fabs(a[i].value - b[i].value) > 1e-6) return false;
            return true;
        };
        expect(typeCount[CLAP_EVENT_NOTE_ON] == sentOn && typeCount[CLAP_EVENT_NOTE_OFF] == sentOff,
               "every note-on/off reached the plugin");
        expect(same(gotP, sentPressure), "per-note pressure: every value arrives with its note_id (value = D0/127)");
        expect(same(gotT, sentTuning), "per-note tuning: every value arrives with its note_id (semitones, range 48)");
        // ...and becomes a canonical event with one stable id per note instance.
        std::map<int, int> canonOfHost;   // host note_id -> canonical id, from the note-on order
        std::vector<int> onIds;
        for (const auto& n : noteRecs)
            if (const auto* k = n.get("kind"); k && k->string == "on") onIds.push_back(static_cast<int>(num(n, "id")));
        std::vector<int32_t> hostOnIds;
        for (const auto& t : timeline)
            if (t.ev.header.type == CLAP_EVENT_NOTE_ON) hostOnIds.push_back(t.ev.note.note_id);
        bool mapOk = onIds.size() == hostOnIds.size();
        for (std::size_t i = 0; mapOk && i < onIds.size(); ++i) canonOfHost[hostOnIds[i]] = onIds[i];
        expect(mapOk && static_cast<int>(ids.size()) == sentOn, "one distinct canonical id per note-on");
        std::size_t pi = 0, ti = 0;
        bool valOk = true;
        for (const auto& n : noteRecs) {
            const int id = static_cast<int>(num(n, "id"));
            if (n.get("pressure")) {
                valOk = valOk && pi < sentPressure.size() && canonOfHost[sentPressure[pi].noteId] == id &&
                        std::fabs(num(n, "pressure") - sentPressure[pi].value) < 1e-6;
                ++pi;
            } else if (n.get("bend")) {
                valOk = valOk && ti < sentTuning.size() && canonOfHost[sentTuning[ti].noteId] == id &&
                        std::fabs(num(n, "bend") - sentTuning[ti].value) < 1e-5;
                ++ti;
            }
        }
        expect(valOk && pi == sentPressure.size() && ti == sentTuning.size(),
               "engine got pressure/bend on the right note id with the capture's values");
    } else {
        expect(typeCount[CLAP_EVENT_MIDI] == static_cast<int>(msgs.size()), "every capture message reached the plugin as MIDI");
        std::printf("(compare: chromawave_replay %s --device lumi)\n", capturePath.c_str());
    }
    expect(peak > 1e-3f, "audio rendered (not silent)");
    expect(peak < 1.0f, "no clipping");
    std::printf("%s\n", fails ? "RESULT: FAIL" : "RESULT: PASS");
    return fails ? 1 : 0;
}
