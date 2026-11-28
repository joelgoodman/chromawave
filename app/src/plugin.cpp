// Chromawave spike: a minimal CLAP instrument (ADR 003 acceptance gate) that hosts the
// core and the WP-11 engine, plus the ADR 004 web editor. clap-wrapper turns this one
// CLAP into VST3, AUv2 and a standalone app (app/CMakeLists.txt).
//
// Input paths, both ending in canonical NoteEvents for the engine:
//   CLAP note events + note expressions -> ClapNotes (clap_notes.hpp)
//   raw MIDI / MPE (CLAP_EVENT_MIDI)      -> chromawave::InputAdapter (core)
//
// Preferred note dialect: CLAP everywhere except when clap-wrapper runs us as an AUv2 or
// a standalone. There the wrapper would turn MIDI pitch bend into a CLAP tuning
// expression with a fixed +/-2 semitone range (clap-wrapper src/detail/auv2/process.cpp,
// case 0xE), which is wrong for MPE's per-note bend, so we ask for raw MIDI and let the
// core's adapter apply the bend range.
//
// Spike diagnostics: if CHROMAWAVE_EVENT_LOG names a file, every event received and every
// NoteEvent given to the engine is recorded on the audio thread into preallocated memory
// and written to that file (JSON lines) on the main thread at deactivate. The gate
// harnesses in app/tools read it. It is also flushed every 500 ms from a main-thread
// timer, because a standalone killed from outside never deactivates.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <clap/clap.h>
#include "clapwrapper/vst3.h"
#include "clapwrapper/wrapper_host.h"

#include "chromawave/engine/engine.hpp"
#include "chromawave/input.hpp"
#include "clap_notes.hpp"
#include "choc/gui/choc_MessageLoop.h"
#include "editor.hpp"
#include "note_table.hpp"
#include "../../core/third_party/fast_float/fast_float.h"

namespace cw = chromawave;
using namespace chromawave::app;

namespace {

constexpr const char* kPluginId = "org.chromawave.spike";
constexpr const char* kPluginName = "Chromawave Spike";
constexpr clap_id kVolumeParam = 0;
constexpr double kVolumeMin = -60.0, kVolumeMax = 6.0, kVolumeDefault = -6.0;
constexpr int kMaxVoices = 16;

// The spike's one sound: the engine's oscillator source (SFZ-SUPPORT §5), no samples.
constexpr const char* kSfz = "<region> sample=*saw cutoff=900 ampeg_release=0.25";

// MIDI-path profile. Not a device: MPE lower zone with per-note bend and channel pressure.
// The 48-semitone range is the value the LUMI profile measures (docs/PROTOCOL.md §3a);
// choosing the range per connected controller is WP-4 follow-up work, not this spike.
cw::DeviceProfile mpeProfile() {
    cw::DeviceProfile p;
    p.id = "mpe-generic";
    p.caps.press = cw::Press::Both;
    p.caps.glide = cw::Glide::PerNoteBend;
    p.caps.lift = cw::Lift::NoteOffVelocity;
    p.caps.zones = cw::Zones::MpeLower;
    p.bendRangeSemitones = 48.0f;
    return p;
}

const char* const kFeatures[] = {CLAP_PLUGIN_FEATURE_INSTRUMENT, CLAP_PLUGIN_FEATURE_SYNTHESIZER,
                                 CLAP_PLUGIN_FEATURE_STEREO, nullptr};

const clap_plugin_descriptor_t kDescriptor = {
    CLAP_VERSION_INIT,
    kPluginId,
    kPluginName,
    "Chromawave",
    "https://github.com/",   // placeholder until the project has a public home
    "",
    "",
    "0.1.0",
    "WP-4 spike: CLAP instrument hosting chromawave core + engine",
    kFeatures,
};

struct LogRec {
    std::uint8_t dir = 0;          // 0 = event in, 1 = NoteEvent out to the engine, 2 = output peak
    std::uint16_t type = 0;        // CLAP event type (dir 0)
    std::uint32_t time = 0;
    std::int32_t noteId = -1;
    std::int16_t port = -1, channel = -1, key = -1;
    std::int32_t exprId = -1;
    double value = 0.0;            // velocity or expression value
    std::uint8_t midi[3] = {0, 0, 0};
    cw::NoteEvent ne;              // dir 1
    std::uint64_t block = 0;
};

struct Plugin final : Editor::Host {
    clap_plugin_t clap{};
    const clap_host_t* host = nullptr;
    const clap_host_params_t* hostParams = nullptr;

    cw::sfz::Instrument instrument;
    cw::engine::Engine engine;
    cw::engine::ExpressionMap expression;
    ClapNotes clapNotes;
    std::unique_ptr<cw::InputAdapter> midiIn;
    double midiBendRange = mpeProfile().bendRangeSemitones;
    NoteTable table;
    LatestValue<NoteSnapshot> latest;
    std::uint64_t seq = 0, block = 0;

    std::atomic<double> volume{kVolumeDefault};     // dB; written by main (state, UI) or audio
    std::atomic<bool> volumeFromUi{false};          // UI changed it: tell the host from process()
    float gainNow = 1.0f;
    float peak = 0.0f;               // diagnostics only
    uint32_t peakFrames = 0;
    bool preferMidi = false;
    std::string flavor = "clap";

    std::string logPath;
    std::vector<LogRec> log;
    std::atomic<std::size_t> logUsed{0};
    std::atomic<std::size_t> logDropped{0};
    std::size_t logWritten = 0;
    bool logHeaderWritten = false;
    choc::messageloop::Timer logTimer;   // flushes the log while running (standalone may never deactivate)

    std::unique_ptr<Editor> editor;

    // ---- Editor::Host (main thread) ----
    std::string pluginName() const override { return std::string(kPluginName) + " (" + flavor + ")"; }
    std::vector<bridge::ParamInfo> params() const override {
        return {{"volume", "Volume", kVolumeMin, kVolumeMax, volume.load()}};
    }
    bool setParam(const std::string& id, double v) override {
        if (id != "volume") return false;
        volume = std::clamp(v, kVolumeMin, kVolumeMax);
        volumeFromUi = true;
        if (hostParams) hostParams->request_flush(host);
        return true;
    }
    bool latestNotes(NoteSnapshot& out) override { return latest.read(out); }

    // ---- audio thread helpers ----
    void record(const LogRec& r) {
        if (log.empty()) return;
        const std::size_t i = logUsed.load(std::memory_order_relaxed);
        if (i >= log.size()) { ++logDropped; return; }
        log[i] = r;
        logUsed.store(i + 1, std::memory_order_release);
    }

    void toEngine(const cw::NoteEvent& e, std::uint32_t time) {
        engine.noteEvent(e);
        table.apply(e);
        if (!log.empty()) {
            LogRec r;
            r.dir = 1;
            r.time = time;
            r.ne = e;
            r.block = block;
            record(r);
        }
    }

    void handleEvent(const clap_event_header_t* h) {
        if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) return;
        if (!log.empty()) {
            LogRec r;
            r.type = h->type;
            r.time = h->time;
            r.block = block;
            switch (h->type) {
                case CLAP_EVENT_NOTE_ON: case CLAP_EVENT_NOTE_OFF: case CLAP_EVENT_NOTE_CHOKE: {
                    auto* e = reinterpret_cast<const clap_event_note_t*>(h);
                    r.noteId = e->note_id; r.port = e->port_index; r.channel = e->channel; r.key = e->key;
                    r.value = e->velocity;
                    break;
                }
                case CLAP_EVENT_NOTE_EXPRESSION: {
                    auto* e = reinterpret_cast<const clap_event_note_expression_t*>(h);
                    r.noteId = e->note_id; r.port = e->port_index; r.channel = e->channel; r.key = e->key;
                    r.exprId = e->expression_id; r.value = e->value;
                    break;
                }
                case CLAP_EVENT_MIDI: {
                    auto* e = reinterpret_cast<const clap_event_midi_t*>(h);
                    std::memcpy(r.midi, e->data, 3);
                    break;
                }
                case CLAP_EVENT_PARAM_VALUE: {
                    auto* e = reinterpret_cast<const clap_event_param_value_t*>(h);
                    r.exprId = static_cast<std::int32_t>(e->param_id); r.value = e->value;
                    break;
                }
                default: break;
            }
            record(r);
        }
        switch (h->type) {
            case CLAP_EVENT_NOTE_ON: case CLAP_EVENT_NOTE_OFF: case CLAP_EVENT_NOTE_CHOKE:
            case CLAP_EVENT_NOTE_EXPRESSION:
                clapNotes.handle(h, [&](const cw::NoteEvent& e) { toEngine(e, h->time); });
                break;
            case CLAP_EVENT_MIDI: {
                auto* e = reinterpret_cast<const clap_event_midi_t*>(h);
                // Mixed delivery: clap-wrapper's VST3 path sends notes as CLAP note events
                // but a host's channel pressure / bend as MIDI (its IMidiMapping parameters,
                // clap-wrapper src/detail/vst3/process.cpp). Those MIDI messages target the
                // CLAP notes on their channel, which the core's adapter never saw.
                const int status = e->data[0] & 0xF0;
                const auto ch = static_cast<int16_t>(e->data[0] & 0x0F);
                if ((status == 0xD0 || status == 0xE0 || status == 0xA0) && clapNotes.hasChannel(ch)) {
                    clap_event_note_expression_t x{};
                    x.header = {sizeof x, h->time, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0};
                    x.note_id = -1;
                    x.port_index = -1;
                    x.channel = ch;
                    x.key = status == 0xA0 ? static_cast<int16_t>(e->data[1]) : -1;
                    if (status == 0xE0) {
                        x.expression_id = CLAP_NOTE_EXPRESSION_TUNING;
                        x.value = ((e->data[2] << 7 | e->data[1]) - 8192) / 8192.0 * midiBendRange;
                    } else {
                        x.expression_id = CLAP_NOTE_EXPRESSION_PRESSURE;
                        x.value = (status == 0xA0 ? e->data[2] : e->data[1]) / 127.0;
                    }
                    clapNotes.handle(&x.header, [&](const cw::NoteEvent& n) { toEngine(n, h->time); });
                    break;
                }
                midiIn->feed({e->data[0], e->data[1], e->data[2]},
                             [&](const cw::NoteEvent& n) { toEngine(n, h->time); });
                break;
            }
            case CLAP_EVENT_PARAM_VALUE: {
                auto* e = reinterpret_cast<const clap_event_param_value_t*>(h);
                if (e->param_id == kVolumeParam) volume = std::clamp(e->value, kVolumeMin, kVolumeMax);
                break;
            }
            default: break;
        }
    }

    void tellHostVolume(const clap_output_events_t* out) {
        if (!volumeFromUi.exchange(false) || !out) return;
        clap_event_param_gesture_t g{};
        g.header = {sizeof g, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_GESTURE_BEGIN, 0};
        g.param_id = kVolumeParam;
        out->try_push(out, &g.header);
        clap_event_param_value_t v{};
        v.header = {sizeof v, 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
        v.param_id = kVolumeParam;
        v.note_id = -1; v.port_index = -1; v.channel = -1; v.key = -1;
        v.value = volume.load();
        out->try_push(out, &v.header);
        g.header.type = CLAP_EVENT_PARAM_GESTURE_END;
        out->try_push(out, &g.header);
    }

    // Main thread. Writes the records the audio thread has completed since the last call
    // (the audio thread only appends; logUsed is published with release). final: at
    // deactivate, when processing has stopped, so the buffer can be reused.
    void writeLog(bool final) {
        const std::size_t n = logUsed.load(std::memory_order_acquire);
        if (logPath.empty() || log.empty()) return;
        FILE* f = std::fopen(logPath.c_str(), "a");
        if (!f) return;
        if (!logHeaderWritten) {
            std::fprintf(f, "{\"kind\":\"session\",\"flavor\":\"%s\",\"prefer_midi\":%s}\n", flavor.c_str(),
                         preferMidi ? "true" : "false");
            logHeaderWritten = true;
        }
        for (std::size_t i = logWritten; i < n; ++i) {
            const LogRec& r = log[i];
            if (r.dir == 2) {
                std::fprintf(f, "{\"dir\":\"peak\",\"block\":%llu,\"value\":%.6g}\n",
                             static_cast<unsigned long long>(r.block), r.value);
            } else if (r.dir == 0) {
                std::fprintf(f, "{\"dir\":\"in\",\"block\":%llu,\"time\":%u,\"type\":%u,\"note_id\":%d,\"port\":%d,"
                                "\"channel\":%d,\"key\":%d,\"expr\":%d,\"value\":%.9g,\"midi\":[%u,%u,%u]}\n",
                             static_cast<unsigned long long>(r.block), r.time, r.type, r.noteId, r.port, r.channel,
                             r.key, r.exprId, r.value, r.midi[0], r.midi[1], r.midi[2]);
            } else {
                const char* kind = r.ne.kind == cw::NoteKind::Off ? "off"
                                 : r.ne.kind == cw::NoteKind::Update ? "upd" : "on";   // ADR 005
                std::fprintf(f, "{\"dir\":\"note\",\"kind\":\"%s\",\"block\":%llu,\"time\":%u,\"id\":%d,\"pitch\":%.9g,\"velocity\":%.9g",
                             kind, static_cast<unsigned long long>(r.block), r.time, r.ne.id, r.ne.pitch, r.ne.velocity);
                if (r.ne.pressure) std::fprintf(f, ",\"pressure\":%.9g", *r.ne.pressure);
                if (r.ne.bendSemis) std::fprintf(f, ",\"bend\":%.9g", *r.ne.bendSemis);
                if (r.ne.timbre) std::fprintf(f, ",\"timbre\":%.9g", *r.ne.timbre);
                if (r.ne.lift) std::fprintf(f, ",\"lift\":%.9g", *r.ne.lift);
                std::fprintf(f, "}\n");
            }
        }
        logWritten = n;
        if (final) {
            std::fprintf(f, "{\"kind\":\"end\",\"records\":%zu,\"dropped\":%zu}\n", n, logDropped.load());
            logUsed = 0;
            logWritten = 0;
            logDropped = 0;
            logHeaderWritten = false;
        }
        std::fclose(f);
    }
};

Plugin* self(const clap_plugin_t* p) { return static_cast<Plugin*>(p->plugin_data); }

// ---------------------------------------------------------------- plugin lifecycle
bool pInit(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->hostParams = static_cast<const clap_host_params_t*>(s->host->get_extension(s->host, CLAP_EXT_PARAMS));
    auto* wrapped = static_cast<const clap_wrapper_host_information_t*>(
        s->host->get_extension(s->host, CLAP_WRAPPER_HOST_INFORMATION));
    if (wrapped) {
        const char* f = wrapped->get_wrapper_flavor(s->host);
        s->flavor = f ? f : "wrapped";
        s->preferMidi = s->flavor == CLAP_WRAPPER_HOST_FLAVOR_AUV2 || s->flavor == CLAP_WRAPPER_HOST_FLAVOR_STANDALONE;
    }
    s->instrument = cw::sfz::parse(kSfz, "spike.sfz");
    s->expression.press = {cw::engine::Target::FilterCutoff, 3.0f, cw::engine::Curve::Linear, std::nullopt};
    s->midiIn = std::make_unique<cw::InputAdapter>(mpeProfile());
    if (const char* path = std::getenv("CHROMAWAVE_EVENT_LOG")) s->logPath = path;
    return !s->instrument.regions.empty();
}

void pDestroy(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->editor.reset();
    delete s;
}

bool pActivate(const clap_plugin_t* p, double rate, uint32_t, uint32_t) {
    Plugin* s = self(p);
    s->engine.prepare(rate, kMaxVoices);
    s->engine.setInstrument(&s->instrument);
    s->engine.setExpression(s->expression);
    s->clapNotes.clear();
    s->table.clear();
    s->midiIn = std::make_unique<cw::InputAdapter>(mpeProfile());
    s->gainNow = static_cast<float>(std::pow(10.0, s->volume.load() / 20.0));
    if (!s->logPath.empty() && s->log.empty()) s->log.resize(1u << 17);
    s->logUsed = 0;
    s->logWritten = 0;
    if (!s->logPath.empty())
        s->logTimer = choc::messageloop::Timer(500, [s] { s->writeLog(false); return true; });
    return true;
}

void pDeactivate(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->logTimer.clear();
    s->writeLog(true);
}
bool pStartProcessing(const clap_plugin_t*) { return true; }
void pStopProcessing(const clap_plugin_t*) {}

void pReset(const clap_plugin_t* p) {
    Plugin* s = self(p);
    s->engine.setInstrument(&s->instrument);   // stops every voice; same storage, no allocation
    s->clapNotes.clear();
    s->table.clear();
}

clap_process_status pProcess(const clap_plugin_t* p, const clap_process_t* pr) {
    Plugin* s = self(p);
    ++s->block;
    const uint32_t frames = pr->frames_count;
    if (pr->audio_outputs_count < 1 || pr->audio_outputs[0].channel_count < 2 || !pr->audio_outputs[0].data32)
        return CLAP_PROCESS_ERROR;
    float* left = pr->audio_outputs[0].data32[0];
    float* right = pr->audio_outputs[0].data32[1];

    s->tellHostVolume(pr->out_events);

    uint32_t cursor = 0;
    const uint32_t count = pr->in_events ? pr->in_events->size(pr->in_events) : 0;
    for (uint32_t i = 0; i < count; ++i) {
        const clap_event_header_t* h = pr->in_events->get(pr->in_events, i);
        const uint32_t t = std::min(h->time, frames);
        if (t > cursor) {   // sample-accurate: render up to the event, then apply it
            s->engine.render(left + cursor, right + cursor, static_cast<int>(t - cursor));
            cursor = t;
        }
        s->handleEvent(h);
    }
    if (cursor < frames) s->engine.render(left + cursor, right + cursor, static_cast<int>(frames - cursor));

    // Volume, ramped across the block to avoid zipper noise.
    const float target = static_cast<float>(std::pow(10.0, s->volume.load() / 20.0));
    const float step = frames ? (target - s->gainNow) / static_cast<float>(frames) : 0.0f;
    float g = s->gainNow;
    for (uint32_t i = 0; i < frames; ++i) {
        g += step;
        left[i] *= g;
        right[i] *= g;
    }
    s->gainNow = target;
    pr->audio_outputs[0].constant_mask = 0;

    if (!s->log.empty()) {   // diagnostics: output peak, one record per ~0.25 s
        for (uint32_t i = 0; i < frames; ++i) s->peak = std::max(s->peak, std::max(std::fabs(left[i]), std::fabs(right[i])));
        s->peakFrames += frames;
        if (s->peakFrames >= 12000) {
            LogRec r;
            r.dir = 2;
            r.value = s->peak;
            r.block = s->block;
            s->record(r);
            s->peak = 0.0f;
            s->peakFrames = 0;
        }
    }

    s->latest.write(s->table.snapshot(++s->seq));   // to the editor; never blocks
    return CLAP_PROCESS_CONTINUE;
}

// ---------------------------------------------------------------- audio ports
uint32_t apCount(const clap_plugin_t*, bool isInput) { return isInput ? 0 : 1; }
bool apGet(const clap_plugin_t*, uint32_t index, bool isInput, clap_audio_port_info_t* info) {
    if (isInput || index != 0) return false;
    info->id = 0;
    std::snprintf(info->name, sizeof info->name, "Output");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = CLAP_INVALID_ID;
    return true;
}
const clap_plugin_audio_ports_t kAudioPorts = {apCount, apGet};

// ---------------------------------------------------------------- note ports
uint32_t npCount(const clap_plugin_t*, bool isInput) { return isInput ? 1 : 0; }
bool npGet(const clap_plugin_t* p, uint32_t index, bool isInput, clap_note_port_info_t* info) {
    if (!isInput || index != 0) return false;
    info->id = 0;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI_MPE;
    info->preferred_dialect = self(p)->preferMidi ? CLAP_NOTE_DIALECT_MIDI : CLAP_NOTE_DIALECT_CLAP;
    std::snprintf(info->name, sizeof info->name, "Notes");
    return true;
}
const clap_plugin_note_ports_t kNotePorts = {npCount, npGet};

// ---------------------------------------------------------------- params
uint32_t prCount(const clap_plugin_t*) { return 1; }
bool prInfo(const clap_plugin_t*, uint32_t index, clap_param_info_t* info) {
    if (index != 0) return false;
    std::memset(info, 0, sizeof *info);
    info->id = kVolumeParam;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    std::snprintf(info->name, sizeof info->name, "Volume");
    std::snprintf(info->module, sizeof info->module, "");
    info->min_value = kVolumeMin;
    info->max_value = kVolumeMax;
    info->default_value = kVolumeDefault;
    return true;
}
bool prValue(const clap_plugin_t* p, clap_id id, double* v) {
    if (id != kVolumeParam) return false;
    *v = self(p)->volume.load();
    return true;
}
bool prToText(const clap_plugin_t*, clap_id id, double v, char* out, uint32_t size) {
    if (id != kVolumeParam) return false;
    std::snprintf(out, size, "%.1f dB", v);
    return true;
}
bool prFromText(const clap_plugin_t*, clap_id id, const char* text, double* v) {
    if (id != kVolumeParam || !text) return false;
    // fast_float, not strtod: host text uses '.' whatever the process's LC_NUMERIC says.
    const char* b = text;
    while (*b == ' ' || *b == '\t') ++b;
    if (*b == '+') ++b;
    double x = 0.0;
    const auto r = fast_float::from_chars(b, b + std::strlen(b), x);
    if (r.ec != std::errc() || r.ptr == b || !std::isfinite(x)) return false;
    *v = std::clamp(x, kVolumeMin, kVolumeMax);
    return true;
}
void prFlush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t* out) {
    Plugin* s = self(p);
    const uint32_t n = in ? in->size(in) : 0;
    for (uint32_t i = 0; i < n; ++i) {
        const clap_event_header_t* h = in->get(in, i);
        if (h->space_id == CLAP_CORE_EVENT_SPACE_ID && h->type == CLAP_EVENT_PARAM_VALUE) {
            auto* e = reinterpret_cast<const clap_event_param_value_t*>(h);
            if (e->param_id == kVolumeParam) s->volume = std::clamp(e->value, kVolumeMin, kVolumeMax);
        }
    }
    s->tellHostVolume(out);
}
const clap_plugin_params_t kParams = {prCount, prInfo, prValue, prToText, prFromText, prFlush};

// ---------------------------------------------------------------- state
// Text, one line: "chromawave-spike 1 volume=<dB>\n".
bool stSave(const clap_plugin_t* p, const clap_ostream_t* os) {
    char buf[96];
    const int n = std::snprintf(buf, sizeof buf, "chromawave-spike 1 volume=%.17g\n", self(p)->volume.load());
    int done = 0;
    while (done < n) {
        const int64_t w = os->write(os, buf + done, static_cast<uint64_t>(n - done));
        if (w <= 0) return false;
        done += static_cast<int>(w);
    }
    return true;
}
bool stLoad(const clap_plugin_t* p, const clap_istream_t* is) {
    char buf[128] = {};
    std::size_t got = 0;
    while (got < sizeof buf - 1) {
        const int64_t r = is->read(is, buf + got, sizeof buf - 1 - got);
        if (r < 0) return false;
        if (r == 0) break;
        got += static_cast<std::size_t>(r);
    }
    double v = 0.0;
    if (std::sscanf(buf, "chromawave-spike 1 volume=%lf", &v) != 1 || !std::isfinite(v)) return false;
    Plugin* s = self(p);
    s->volume = std::clamp(v, kVolumeMin, kVolumeMax);
    // The values changed outside the host's own events, so the host must re-read them
    // (CLAP params.h, "Loading a preset": call rescan() if anything changed; checked by
    // clap-validator's state-reproducibility-* tests). state.load runs on the main thread.
    if (s->hostParams) s->hostParams->rescan(s->host, CLAP_PARAM_RESCAN_VALUES);
    return true;
}
const clap_plugin_state_t kState = {stSave, stLoad};

// ---------------------------------------------------------------- gui (ADR 004)
bool guiSupported(const clap_plugin_t*, const char* api, bool floating) {
#if defined(__APPLE__)
    return !floating && std::strcmp(api, CLAP_WINDOW_API_COCOA) == 0;
#else
    (void)api; (void)floating;
    return false;   // spike: macOS only
#endif
}
bool guiPreferred(const clap_plugin_t*, const char** api, bool* floating) {
#if defined(__APPLE__)
    *api = CLAP_WINDOW_API_COCOA;
    *floating = false;
    return true;
#else
    (void)api; (void)floating;
    return false;
#endif
}
bool guiCreate(const clap_plugin_t* p, const char* api, bool floating) {
    if (!guiSupported(p, api, floating)) return false;
    Plugin* s = self(p);
    s->editor = std::make_unique<Editor>(*s);
    if (!s->editor->ok()) { s->editor.reset(); return false; }
    return true;
}
void guiDestroy(const clap_plugin_t* p) { self(p)->editor.reset(); }
bool guiSetScale(const clap_plugin_t*, double) { return false; }   // cocoa uses points
bool guiGetSize(const clap_plugin_t*, uint32_t* w, uint32_t* h) {
    *w = Editor::kWidth;
    *h = Editor::kHeight;
    return true;
}
bool guiCanResize(const clap_plugin_t*) { return true; }
bool guiHints(const clap_plugin_t*, clap_gui_resize_hints_t* hints) {
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically = true;
    hints->preserve_aspect_ratio = false;
    hints->aspect_ratio_width = 1;
    hints->aspect_ratio_height = 1;
    return true;
}
bool guiAdjust(const clap_plugin_t*, uint32_t* w, uint32_t* h) {
    *w = std::max<uint32_t>(*w, 320);
    *h = std::max<uint32_t>(*h, 200);
    return true;
}
bool guiSetSize(const clap_plugin_t* p, uint32_t w, uint32_t h) {
    Plugin* s = self(p);
    if (!s->editor) return false;
    s->editor->setSize(static_cast<int>(w), static_cast<int>(h));
    return true;
}
bool guiSetParent(const clap_plugin_t* p, const clap_window_t* window) {
    Plugin* s = self(p);
    return s->editor && window && s->editor->attachTo(window->cocoa);
}
bool guiSetTransient(const clap_plugin_t*, const clap_window_t*) { return false; }
void guiSuggestTitle(const clap_plugin_t*, const char*) {}
bool guiShow(const clap_plugin_t* p) { return self(p)->editor != nullptr; }
bool guiHide(const clap_plugin_t* p) { return self(p)->editor != nullptr; }
const clap_plugin_gui_t kGui = {guiSupported, guiPreferred, guiCreate, guiDestroy, guiSetScale,
                                guiGetSize, guiCanResize, guiHints, guiAdjust, guiSetSize,
                                guiSetParent, guiSetTransient, guiSuggestTitle, guiShow, guiHide};

// ---------------------------------------------------------------- clap-wrapper: VST3 info
uint32_t v3Channels(const clap_plugin_t*, uint32_t) { return 16; }
uint32_t v3Expressions(const clap_plugin_t*) {
    return AS_VST3_NOTE_EXPRESSION_PRESSURE | AS_VST3_NOTE_EXPRESSION_TUNING | AS_VST3_NOTE_EXPRESSION_BRIGHTNESS;
}
const clap_plugin_as_vst3_t kAsVst3 = {v3Channels, v3Expressions};

const void* pExtension(const clap_plugin_t*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kAudioPorts;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kNotePorts;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParams;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    if (!std::strcmp(id, CLAP_EXT_GUI)) return &kGui;
    if (!std::strcmp(id, CLAP_PLUGIN_AS_VST3)) return &kAsVst3;
    return nullptr;
}

void pOnMainThread(const clap_plugin_t*) {}

const clap_plugin_t* createPlugin(const clap_host_t* host) {
    auto* s = new Plugin();
    s->host = host;
    s->clap.desc = &kDescriptor;
    s->clap.plugin_data = s;
    s->clap.init = pInit;
    s->clap.destroy = pDestroy;
    s->clap.activate = pActivate;
    s->clap.deactivate = pDeactivate;
    s->clap.start_processing = pStartProcessing;
    s->clap.stop_processing = pStopProcessing;
    s->clap.reset = pReset;
    s->clap.process = pProcess;
    s->clap.get_extension = pExtension;
    s->clap.on_main_thread = pOnMainThread;
    return &s->clap;
}

// ---------------------------------------------------------------- factory
uint32_t fCount(const clap_plugin_factory_t*) { return 1; }
const clap_plugin_descriptor_t* fDescriptor(const clap_plugin_factory_t*, uint32_t index) {
    return index == 0 ? &kDescriptor : nullptr;
}
const clap_plugin_t* fCreate(const clap_plugin_factory_t*, const clap_host_t* host, const char* id) {
    if (!clap_version_is_compatible(host->clap_version) || std::strcmp(id, kPluginId) != 0) return nullptr;
    return createPlugin(host);
}
const clap_plugin_factory_t kFactory = {fCount, fDescriptor, fCreate};

} // namespace

bool cw_entry_init(const char*) { return true; }
void cw_entry_deinit() {}
const void* cw_entry_get_factory(const char* id) {
    return std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) == 0 ? &kFactory : nullptr;
}
