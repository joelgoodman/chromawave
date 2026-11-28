// Replay a JSONL capture through the input adapter and print canonical events.
// This is how the core is checked against real hardware, not synthetic input.
//
//   chromawave_replay ../captures/029_cold_confirm.jsonl --device lumi
//   chromawave_replay ../captures/034_orchid_bidir.jsonl --device orchid
//   chromawave_replay ../captures/034_orchid_bidir.jsonl --device generic
//   chromawave_replay <capture> --device <profile id> [--profiles <dir>]
//
// Device profiles come from core/profiles/*.json (profile.hpp), the single source of
// truth; this tool builds none in code. The directory defaults to the compile-time
// CHROMAWAVE_PROFILES_DIR (set by CMake) and can be overridden with --profiles.
// `--device` takes a profile id, or a short alias for one (lumi, orchid, generic).
// `generic` is the fallback profile a host uses when no device profile matches.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "chromawave/input.hpp"
#include "chromawave/profile.hpp"

#ifndef CHROMAWAVE_PROFILES_DIR
#define CHROMAWAVE_PROFILES_DIR "profiles"
#endif

namespace {

// Short CLI names for shipped profile ids. A tool-level convenience: the core never
// sees these names.
struct Alias { std::string_view name, id; };
constexpr Alias kAliases[] = {
    {"lumi", "roli-lumi-keys"},
    {"orchid", "telepathic-orchid"},
    {"generic", "generic-midi"},
};

bool parseBytes(const std::string& line, std::vector<uint8_t>& out) {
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

// Load every *.json in dir. Any profile that fails to load is fatal: a broken profile
// in the directory is a defect, not something to skip silently.
bool loadProfiles(const std::string& dir, std::vector<chromawave::profile::Loaded>& out) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".json") files.push_back(it->path());
    if (ec) {
        std::fprintf(stderr, "cannot read profiles directory %s: %s\n", dir.c_str(), ec.message().c_str());
        return false;
    }
    std::sort(files.begin(), files.end());

    bool ok = true;
    for (const auto& f : files) {
        std::ifstream fh(f, std::ios::binary);
        std::stringstream ss;
        ss << fh.rdbuf();
        auto r = chromawave::profile::parse(ss.str());
        for (const auto& w : r.warnings) std::fprintf(stderr, "%s: warning: %s\n", f.string().c_str(), w.c_str());
        for (const auto& e : r.errors) std::fprintf(stderr, "%s: error: %s\n", f.string().c_str(), e.c_str());
        if (r.loaded) out.push_back(std::move(*r.loaded));
        else ok = false;
    }
    return ok;
}

void usage(const char* argv0) {
    std::fprintf(stderr,
                 "usage: %s <capture.jsonl> [--device lumi|orchid|generic|<profile id>] [--profiles <dir>]\n"
                 "  profiles default: %s\n",
                 argv0, CHROMAWAVE_PROFILES_DIR);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { usage(argv[0]); return 2; }
    std::string device = "lumi";
    std::string profilesDir = CHROMAWAVE_PROFILES_DIR;
    for (int i = 1; i < argc - 1; ++i) {
        if (std::string(argv[i]) == "--device") device = argv[i + 1];
        else if (std::string(argv[i]) == "--profiles") profilesDir = argv[i + 1];
    }

    if (device == "s49") {
        // There used to be an in-code S49 profile here. It cited no capture, and
        // CLAUDE.md: "there is no S49 profile until it is captured" (WP-6).
        std::fprintf(stderr,
                     "no S49 profile: the Kontrol S49 Mk3 has no captures or evidenced VID/PID yet "
                     "(WP-6), so core/profiles/ has no profile for it.\n"
                     "Add core/profiles/<id>.json with its evidence, then use --device <id>.\n");
        return 2;
    }

    std::vector<chromawave::profile::Loaded> profiles;
    if (!loadProfiles(profilesDir, profiles)) return 2;

    std::string id = device;
    for (const auto& a : kAliases)
        if (device == a.name) id = a.id;
    const chromawave::profile::Loaded* chosen = nullptr;
    for (const auto& l : profiles)
        if (l.profile.id == id) chosen = &l;
    if (!chosen) {
        std::fprintf(stderr, "unknown device '%s'. Profiles in %s:", device.c_str(), profilesDir.c_str());
        for (const auto& l : profiles) std::fprintf(stderr, " %s", l.profile.id.c_str());
        std::fprintf(stderr, "\naliases:");
        for (const auto& a : kAliases) std::fprintf(stderr, " %.*s", int(a.name.size()), a.name.data());
        std::fprintf(stderr, "\n");
        return 2;
    }

    chromawave::InputAdapter in(chosen->profile);
    chromawave::profile::applyRoles(*chosen, in);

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
            const char* kind = e.kind == chromawave::NoteKind::Off ? "off"
                             : e.kind == chromawave::NoteKind::Update ? "upd" : "on";   // ADR 005
            std::printf("%-3s id=%-3d pitch=%-6.2f vel=%.2f", kind, e.id, e.pitch, e.velocity);
            if (e.pressure) std::printf(" press=%.2f", *e.pressure);
            if (e.bendSemis) std::printf(" bend=%+.2f", *e.bendSemis);
            if (e.lift) std::printf(" lift=%.2f", *e.lift);
            std::printf(" role=%d\n", static_cast<int>(e.role));
        });
    }
    std::fprintf(stderr, "%zu midi messages -> %zu canonical events\n", events, notes);
    return 0;
}
