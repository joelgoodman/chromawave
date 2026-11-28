// ADR 003 gate row 4: plays a capture into CoreMIDI from a virtual source, so the
// standalone (which binds every MIDI input by default: clap-wrapper
// src/detail/standalone/standalone_settings.h, midiBindAllPorts{true}) receives it as it
// would a controller. No hardware is touched.
//
//   midi_send captures/002_slide_glide.jsonl [--wait 4]
// Creates the source "Chromawave capture replay", waits --wait seconds for the app to bind
// it, then sends each message at its capture time.

#include <CoreMIDI/CoreMIDI.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "capture.hpp"

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <capture.jsonl> [--wait seconds]\n", argv[0]); return 2; }
    double wait = 4.0;
    for (int i = 2; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--wait") wait = std::stod(argv[i + 1]);
    const auto msgs = chromawave::app::readCapture(argv[1]);
    if (msgs.empty()) { std::fprintf(stderr, "no messages\n"); return 2; }

    MIDIClientRef client = 0;
    MIDIEndpointRef source = 0;
    if (MIDIClientCreate(CFSTR("chromawave midi_send"), nullptr, nullptr, &client) != noErr ||
        MIDISourceCreate(client, CFSTR("Chromawave capture replay"), &source) != noErr) {
        std::fprintf(stderr, "cannot create a CoreMIDI source\n");
        return 1;
    }
    std::printf("source ready; waiting %.1f s\n", wait);
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::duration<double>(wait));

    const auto start = std::chrono::steady_clock::now();
    const double t0 = msgs.front().t;
    for (const auto& m : msgs) {
        std::this_thread::sleep_until(start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                  std::chrono::duration<double>(m.t - t0)));
        Byte buffer[64];
        auto* list = reinterpret_cast<MIDIPacketList*>(buffer);
        MIDIPacket* p = MIDIPacketListInit(list);
        p = MIDIPacketListAdd(list, sizeof buffer, p, 0, static_cast<ByteCount>(m.size), m.bytes);
        if (p) MIDIReceived(source, list);
    }
    std::printf("sent %zu messages over %.1f s\n", msgs.size(), msgs.back().t - t0);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    MIDIEndpointDispose(source);
    MIDIClientDispose(client);
    return 0;
}
