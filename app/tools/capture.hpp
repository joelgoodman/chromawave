// Reads a capture (captures/*.jsonl, format in CLAUDE.md) into channel messages with
// their host timestamps. SysEx and system messages are skipped; channel pressure and
// program change are 2-byte messages (d2 = 0), the rest are 3 bytes.
#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "chromawave/json.hpp"

namespace chromawave::app {

struct CaptureMessage {
    double t = 0.0;          // t_host, seconds
    std::uint8_t bytes[3] = {0, 0, 0};
    int size = 0;            // 2 or 3
};

inline std::vector<CaptureMessage> readCapture(const std::string& path, std::string* error = nullptr) {
    std::vector<CaptureMessage> out;
    std::ifstream fh(path);
    if (!fh) { if (error) *error = "cannot open " + path; return out; }
    std::string line;
    while (std::getline(fh, line)) {
        if (line.empty()) continue;
        auto r = json::parse(line);
        if (!r.value || !r.value->isObject()) continue;
        const json::Value* b = r.value->get("bytes");
        const json::Value* t = r.value->get("t_host");
        if (!b || !b->isArray() || !t || !t->isNumber()) continue;   // header line
        if (b->items.size() < 2 || b->items.size() > 3) continue;
        const int status = static_cast<int>(b->items[0].number);
        if (status < 0x80 || status >= 0xF0) continue;               // SysEx / system
        CaptureMessage m;
        m.t = t->number;
        m.size = static_cast<int>(b->items.size());
        for (int i = 0; i < m.size; ++i)
            m.bytes[i] = static_cast<std::uint8_t>(b->items[static_cast<std::size_t>(i)].number);
        out.push_back(m);
    }
    return out;
}

} // namespace chromawave::app
