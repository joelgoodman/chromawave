// ADR 003 gate row 6 (AUv2): replays a capture into the installed AUv2 build through
// AudioToolbox, the way an AU host delivers live MIDI (MusicDeviceMIDIEvent with the raw
// bytes and a frame offset), and reports what reached the CLAP inside the wrapper.
//
//   au_replay captures/002_slide_glide.jsonl     (component aumu/CwSp/Chrw must be installed)
//
// The plugin's CHROMAWAVE_EVENT_LOG (plugin.cpp) records what it received; this tool sets
// it, runs the replay, and summarises the log. Single-threaded: render is called here.

#include <AudioToolbox/AudioToolbox.h>
#include <clap/clap.h>

#include <algorithm>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "capture.hpp"

using namespace chromawave;
using namespace chromawave::app;

namespace {
constexpr double kRate = 48000.0;
constexpr UInt32 kBlock = 256;

OSType fourcc(const char* s) {
    return (OSType(s[0]) << 24) | (OSType(s[1]) << 16) | (OSType(s[2]) << 8) | OSType(s[3]);
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <capture.jsonl>\n", argv[0]); return 2; }
    const std::string capturePath = argv[1];
    const auto msgs = readCapture(capturePath);
    if (msgs.empty()) { std::fprintf(stderr, "no messages in %s\n", capturePath.c_str()); return 2; }

    const std::string logPath = std::string(std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp") +
                                "/chromawave_au_replay.jsonl";
    std::remove(logPath.c_str());
    setenv("CHROMAWAVE_EVENT_LOG", logPath.c_str(), 1);

    AudioComponentDescription d{};
    d.componentType = kAudioUnitType_MusicDevice;
    d.componentSubType = fourcc("CwSp");
    d.componentManufacturer = fourcc("Chrw");
    AudioComponent comp = AudioComponentFindNext(nullptr, &d);
    if (!comp) { std::fprintf(stderr, "AU aumu CwSp Chrw not found (installed?)\n"); return 1; }
    AudioUnit unit = nullptr;
    if (AudioComponentInstanceNew(comp, &unit) != noErr) { std::fprintf(stderr, "instantiate failed\n"); return 1; }

    AudioStreamBasicDescription f{};
    f.mSampleRate = kRate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved;
    f.mBytesPerPacket = f.mBytesPerFrame = sizeof(float);
    f.mFramesPerPacket = 1;
    f.mChannelsPerFrame = 2;
    f.mBitsPerChannel = 32;
    OSStatus st = AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &f, sizeof f);
    UInt32 maxFrames = kBlock;
    st |= AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &maxFrames,
                               sizeof maxFrames);
    if (st != noErr || AudioUnitInitialize(unit) != noErr) { std::fprintf(stderr, "initialize failed\n"); return 1; }

    std::vector<float> l(kBlock), r(kBlock);
    struct { AudioBufferList list; AudioBuffer second; } buf{};
    const double t0 = msgs.front().t;
    const uint64_t total = static_cast<uint64_t>(std::llround((msgs.back().t - t0) * kRate)) + static_cast<uint64_t>(kRate);
    std::size_t next = 0;
    float peak = 0.0f;
    for (uint64_t pos = 0; pos < total; pos += kBlock) {
        while (next < msgs.size()) {
            const uint64_t frame = static_cast<uint64_t>(std::llround((msgs[next].t - t0) * kRate));
            if (frame >= pos + kBlock) break;
            const auto& m = msgs[next++];
            MusicDeviceMIDIEvent(unit, m.bytes[0], m.bytes[1], m.size == 3 ? m.bytes[2] : 0,
                                 static_cast<UInt32>(frame - std::min(frame, pos)));
        }
        buf.list.mNumberBuffers = 2;
        buf.list.mBuffers[0] = {1, kBlock * sizeof(float), l.data()};
        buf.second = {1, kBlock * sizeof(float), r.data()};
        AudioTimeStamp ts{};
        ts.mFlags = kAudioTimeStampSampleTimeValid;
        ts.mSampleTime = static_cast<Float64>(pos);
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender(unit, &flags, &ts, 0, kBlock, &buf.list) != noErr) {
            std::fprintf(stderr, "render failed at %llu\n", static_cast<unsigned long long>(pos));
            return 1;
        }
        for (UInt32 i = 0; i < kBlock; ++i) peak = std::max(peak, std::max(std::fabs(l[i]), std::fabs(r[i])));
    }
    AudioUnitUninitialize(unit);   // the wrapper deactivates the CLAP: log written
    AudioComponentInstanceDispose(unit);

    std::map<int, int> typeCount;
    int pressN = 0, bendN = 0, onN = 0, offN = 0, recs = 0;
    std::set<int> ids;
    std::ifstream fh(logPath);
    std::string line, session;
    std::map<std::string, int> midiKinds;
    while (std::getline(fh, line)) {
        auto v = json::parse(line);
        if (!v.value) continue;
        const json::Value* dir = v.value->get("dir");
        if (!dir) { if (session.empty()) session = line; continue; }
        if (dir->string == "peak") continue;
        if (dir->string == "in") {
            ++recs;
            const int type = static_cast<int>(v.value->get("type")->number);
            ++typeCount[type];
            if (type == CLAP_EVENT_MIDI) {
                const int status = static_cast<int>(v.value->get("midi")->items[0].number) & 0xF0;
                char k[8];
                std::snprintf(k, sizeof k, "%02X", status);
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
    std::printf("capture: %zu channel messages\n", msgs.size());
    std::printf("plugin session: %s\n", session.c_str());
    std::printf("received by the CLAP inside the AUv2: %d events (note-on %d, note-off %d, note-expression %d, midi %d)\n",
                recs, typeCount[CLAP_EVENT_NOTE_ON], typeCount[CLAP_EVENT_NOTE_OFF], typeCount[CLAP_EVENT_NOTE_EXPRESSION],
                typeCount[CLAP_EVENT_MIDI]);
    std::printf("  midi by status:");
    for (const auto& [k, n] : midiKinds) std::printf(" %s=%d", k.c_str(), n);
    std::printf("\ncanonical NoteEvents to the engine: on %d, off %d, pressure %d, bend %d, %zu distinct ids\n", onN, offN,
                pressN, bendN, ids.size());
    std::printf("audio peak %.3f\n", peak);
    const bool ok = recs == static_cast<int>(msgs.size()) && peak > 1e-3f;
    std::printf("%s\n", ok ? "RESULT: every message reached the plugin; audio rendered" : "RESULT: FAIL");
    return ok ? 0 : 1;
}
