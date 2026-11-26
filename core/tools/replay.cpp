// Replay a JSONL capture through the input adapter and print canonical events.
// This is how the core is checked against real hardware, not synthetic input.
//
//   chromawave_replay ../../captures/029_cold_confirm.jsonl --device lumi
//   chromawave_replay ../../captures/034_orchid_bidir.jsonl --device orchid

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "chromawave/input.hpp"

static bool parseBytes(const std::string& line, std::vector<uint8_t>& out) {
    const auto key = line.find("\"bytes\"");
    if (key == std::string::npos) return false;
    const auto open = line.find('[', key);
    const auto close = line.find(']', open);
    if (open == std::string::npos || close == std::string::npos) return false;

    out.clear();
    int value = -1;
    for (size_t i = open + 1; i < close; ++i) {
        const char c = line[i];
        if (c >= '0' && c <= '9') {
            value = (value < 0 ? 0 : value * 10) + (c - '0');
        } else if (c == ',' || c == ' ') {
            if (value >= 0) out.push_back(static_cast<uint8_t>(value));
            value = -1;
        }
    }
    if (value >= 0) out.push_back(static_cast<uint8_t>(value));
    return !out.empty();
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <capture.jsonl> [--device lumi|s49|orchid]\n", argv[0]);
        return 2;
    }
    std::string device = "lumi";
    for (int i = 1; i < argc - 1; ++i)
        if (std::string(argv[i]) == "--device") device = argv[i + 1];

    chromawave::DeviceProfile p;
    p.id = device;
    if (device == "lumi") {
        p.caps.press = chromawave::Press::ChannelAt;
        p.caps.glide = chromawave::Glide::PerNoteBend;
        p.caps.lift = chromawave::Lift::NoteOffVelocity;
        p.caps.zones = chromawave::Zones::MpeLower;
        p.bendRangeSemitones = 48.0f;
    } else if (device == "s49") {
        p.caps.press = chromawave::Press::PolyAt;
        p.caps.glide = chromawave::Glide::GlobalWheel;
    } else if (device == "orchid") {
        p.caps.zones = chromawave::Zones::MultiPart;
        p.caps.harmony = chromawave::Harmony::OnDevice;
    }

    chromawave::InputAdapter in(p);
    if (device == "orchid") {
        in.setChannelRole(1, chromawave::PartRole::Performance);
        in.setChannelRole(2, chromawave::PartRole::Bass);
        in.setChannelRole(3, chromawave::PartRole::Chord);
        in.setChannelRole(4, chromawave::PartRole::Drums);
    }

    std::ifstream fh(argv[1]);
    if (!fh) { std::fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }

    std::string line;
    size_t events = 0, notes = 0;
    while (std::getline(fh, line)) {
        std::vector<uint8_t> b;
        if (!parseBytes(line, b) || b.size() < 2 || b.size() > 3 || (b[0] & 0x80) == 0) continue;
        ++events;
        const uint8_t d2 = b.size() == 3 ? b[2] : 0;   // channel pressure is 2 bytes
        in.feed({b[0], b[1], d2}, [&](const chromawave::NoteEvent& e) {
            ++notes;
            std::printf("id=%-3d pitch=%-6.2f vel=%.2f", e.id, e.pitch, e.velocity);
            if (e.pressure) std::printf(" press=%.2f", *e.pressure);
            if (e.bendSemis) std::printf(" bend=%+.2f", *e.bendSemis);
            if (e.lift) std::printf(" lift=%.2f", *e.lift);
            std::printf(" role=%d\n", static_cast<int>(e.role));
        });
    }
    std::fprintf(stderr, "%zu midi messages -> %zu canonical events\n", events, notes);
    return 0;
}
