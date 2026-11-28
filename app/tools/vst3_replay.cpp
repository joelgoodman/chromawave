// ADR 003 gate row 6 (VST3): replays a capture into the VST3 build through the VST3 SDK's
// own hosting classes and reports what reached the CLAP inside clap-wrapper.
//
//   vst3_replay "<build>/plugins/Chromawave Spike.vst3" captures/002_slide_glide.jsonl --mode noteexp
//   vst3_replay ... --mode midi
//
// VST3 plugins never receive raw MIDI; the host converts it. Two host behaviours are
// emulated (which one a given DAW uses is not verified here):
//   noteexp  per-note: note-on/off with a noteId, channel pressure as kPolyPressureEvent
//            for that noteId, bend as a kTuningTypeID note expression (0.5 + semitones/240,
//            the inverse of clap-wrapper's conversion), range 48 (docs/PROTOCOL.md §3a)
//   midi     note-on/off with noteId -1; channel pressure and bend as parameter changes on
//            the IMidiMapping parameters the plugin assigns to kAfterTouch / kPitchBend
//            for that channel (how a host feeds a non-note-expression VST3)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstmidicontrollers.h"
#include "pluginterfaces/vst/ivstnoteexpression.h"

#include "capture.hpp"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {
constexpr double kRate = 48000.0;
constexpr int32 kBlock = 256;
constexpr double kBendRange = 48.0;
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <plugin.vst3> <capture.jsonl> [--mode noteexp|midi]\n", argv[0]);
        return 2;
    }
    const std::string path = argv[1], capturePath = argv[2];
    std::string mode = "noteexp";
    for (int i = 3; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--mode") mode = argv[i + 1];
    const auto msgs = chromawave::app::readCapture(capturePath);
    if (msgs.empty()) { std::fprintf(stderr, "no messages\n"); return 2; }

    const std::string logPath = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") +
                                "/chromawave_vst3_replay.jsonl";
    std::remove(logPath.c_str());
    setenv("CHROMAWAVE_EVENT_LOG", logPath.c_str(), 1);

    std::string err;
    auto module = VST3::Hosting::Module::create(path, err);
    if (!module) { std::fprintf(stderr, "load failed: %s\n", err.c_str()); return 1; }
    auto hostApp = owned(new HostApplication());
    PluginContextFactory::instance().setPluginContext(hostApp);
    const auto& factory = module->getFactory();
    IPtr<PlugProvider> provider;
    for (const auto& ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { provider = owned(new PlugProvider(factory, ci, true)); break; }
    if (!provider || !provider->initialize()) { std::fprintf(stderr, "no audio effect class / init failed\n"); return 1; }
    IPtr<IComponent> component = provider->getComponentPtr();
    IPtr<IEditController> controller = provider->getControllerPtr();
    FUnknownPtr<IAudioProcessor> processor(component);
    FUnknownPtr<IMidiMapping> midiMap(controller);
    if (!component || !processor) { std::fprintf(stderr, "no component/processor\n"); return 1; }

    ProcessSetup setup{kRealtime, kSample32, kBlock, kRate};
    processor->setupProcessing(setup);
    SpeakerArrangement stereo = SpeakerArr::kStereo;
    processor->setBusArrangements(nullptr, 0, &stereo, 1);
    component->activateBus(kAudio, kOutput, 0, true);
    component->activateBus(kEvent, kInput, 0, true);
    component->setActive(true);
    processor->setProcessing(true);

    HostProcessData data;
    data.prepare(*component, kBlock, kSample32);
    data.numSamples = kBlock;
    EventList events;
    ParameterChanges params(64);
    data.inputEvents = &events;
    data.inputParameterChanges = &params;

    int sentPressure = 0, sentBend = 0, skipped = 0, mappedMissing = 0;
    struct Held { int key = -1; int32 id = -1; };
    Held held[16];
    int32 nextId = 1000;
    const double t0 = msgs.front().t;
    const int64 total = std::llround((msgs.back().t - t0) * kRate) + static_cast<int64>(kRate);
    std::size_t next = 0;
    float peak = 0.0f;
    for (int64 pos = 0; pos < total; pos += kBlock) {
        events.clear();
        params.clearQueue();
        while (next < msgs.size()) {
            const int64 frame = std::llround((msgs[next].t - t0) * kRate);
            if (frame >= pos + kBlock) break;
            const auto& m = msgs[next++];
            const int32 off = static_cast<int32>(std::max<int64>(0, frame - pos));
            const int type = m.bytes[0] & 0xF0, ch = m.bytes[0] & 0x0F;
            Event e{};
            e.busIndex = 0;
            e.sampleOffset = off;
            e.flags = Event::kIsLive;
            if (type == 0x90 && m.bytes[2] > 0) {
                held[ch] = {m.bytes[1], mode == "noteexp" ? nextId++ : -1};
                e.type = Event::kNoteOnEvent;
                e.noteOn = {static_cast<int16>(ch), static_cast<int16>(m.bytes[1]), 0.0f, m.bytes[2] / 127.0f, 0, held[ch].id};
                events.addEvent(e);
            } else if (type == 0x80 || type == 0x90) {
                e.type = Event::kNoteOffEvent;
                e.noteOff = {static_cast<int16>(ch), static_cast<int16>(m.bytes[1]), m.bytes[2] / 127.0f,
                             held[ch].key == m.bytes[1] ? held[ch].id : -1, 0.0f};
                if (held[ch].key == m.bytes[1]) held[ch] = {};
                events.addEvent(e);
            } else if (type == 0xD0 || type == 0xE0) {
                const double bendSemis = ((m.bytes[2] << 7 | m.bytes[1]) - 8192) / 8192.0 * kBendRange;
                if (mode == "noteexp") {
                    if (held[ch].key < 0) { ++skipped; continue; }
                    if (type == 0xD0) {
                        e.type = Event::kPolyPressureEvent;
                        e.polyPressure = {static_cast<int16>(ch), static_cast<int16>(held[ch].key), m.bytes[1] / 127.0f,
                                          held[ch].id};
                        ++sentPressure;
                    } else {
                        e.type = Event::kNoteExpressionValueEvent;
                        e.noteExpressionValue = {kTuningTypeID, held[ch].id, 0.5 + bendSemis / 240.0};
                        ++sentBend;
                    }
                    events.addEvent(e);
                } else {
                    ParamID id = 0;
                    const CtrlNumber cn = type == 0xD0 ? CtrlNumber(kAfterTouch) : CtrlNumber(kPitchBend);
                    if (!midiMap || midiMap->getMidiControllerAssignment(0, static_cast<int16>(ch), cn, id) != kResultTrue) {
                        ++mappedMissing;
                        continue;
                    }
                    int32 qi = 0;
                    IParamValueQueue* q = params.addParameterData(id, qi);
                    const double v = type == 0xD0 ? m.bytes[1] / 127.0 : (m.bytes[2] << 7 | m.bytes[1]) / 16383.0;
                    int32 pi = 0;
                    if (q) q->addPoint(off, v, pi);
                    (type == 0xD0 ? sentPressure : sentBend)++;
                }
            }
        }
        if (processor->process(data) != kResultOk) { std::fprintf(stderr, "process failed\n"); return 1; }
        for (int32 c = 0; c < 2; ++c)
            for (int32 i = 0; i < kBlock; ++i)
                peak = std::max(peak, std::fabs(data.outputs[0].channelBuffers32[c][i]));
    }
    processor->setProcessing(false);
    component->setActive(false);   // clap-wrapper deactivates the CLAP: log written
    data.unprepare();
    controller = nullptr;
    component = nullptr;
    provider = nullptr;
    PluginContextFactory::instance().setPluginContext(nullptr);
    module.reset();

    std::map<int, int> typeCount;
    std::map<int, int> exprCount;
    std::map<std::string, int> midiKinds;
    int pressN = 0, bendN = 0, onN = 0, offN = 0, recs = 0;
    std::set<int> ids;
    std::ifstream fh(logPath);
    std::string line, session;
    while (std::getline(fh, line)) {
        auto v = chromawave::json::parse(line);
        if (!v.value) continue;
        const auto* dir = v.value->get("dir");
        if (!dir) { if (session.empty()) session = line; continue; }
        if (dir->string == "peak") continue;
        if (dir->string == "in") {
            ++recs;
            const int type = static_cast<int>(v.value->get("type")->number);
            ++typeCount[type];
            if (type == 4) ++exprCount[static_cast<int>(v.value->get("expr")->number)];
            if (type == 10) {   // CLAP_EVENT_MIDI
                char k[8];
                std::snprintf(k, sizeof k, "%02X", static_cast<int>(v.value->get("midi")->items[0].number) & 0xF0);
                ++midiKinds[k];
            }
        } else {
            ids.insert(static_cast<int>(v.value->get("id")->number));
            const auto* k = v.value->get("kind");   // ADR 005
            const std::string kind = k ? k->string : "";
            if (kind == "off") ++offN;
            else if (kind == "on") ++onN;
            else if (v.value->get("pressure")) ++pressN;
            else if (v.value->get("bend")) ++bendN;
        }
    }
    std::printf("mode %s: host sent pressure %d, bend %d; %d skipped (no held note), %d with no MIDI mapping\n", mode.c_str(),
                sentPressure, sentBend, skipped, mappedMissing);
    std::printf("plugin session: %s\n", session.c_str());
    std::printf("received by the CLAP inside the VST3: %d events (note-on %d, note-off %d, note-expression %d [pressure %d, tuning %d], midi %d [",
                recs, typeCount[0], typeCount[1], typeCount[4], exprCount[6], exprCount[2], typeCount[10]);
    for (const auto& [k, n] : midiKinds) std::printf(" %s=%d", k.c_str(), n);
    std::printf(" ])\ncanonical NoteEvents to the engine: on %d, off %d, pressure %d, bend %d, %zu distinct ids\n", onN, offN,
                pressN, bendN, ids.size());
    std::printf("audio peak %.3f\n", peak);
    return 0;
}
