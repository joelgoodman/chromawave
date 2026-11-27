// Test utility: writes WAV bytes by hand from the RIFF WAVE layout (fmt, data,
// smpl, inst chunks), so decoder tests have inputs whose contents we define
// independently of the decoder under test.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace wavtest {

struct SmplLoop { std::uint32_t type, start, end; };

struct Wav {
    std::uint16_t format = 1;          // 1 = PCM integer, 3 = IEEE float
    std::uint16_t channels = 1;
    std::uint32_t rate = 44100;
    std::uint16_t bits = 16;
    std::vector<std::uint8_t> data;    // raw sample bytes, little-endian
    bool smpl = false;
    std::uint32_t smplUnityNote = 60;
    std::vector<SmplLoop> loops;
    bool inst = false;
    std::int8_t instUnityNote = 60;
};

inline void u16(std::vector<std::uint8_t>& o, std::uint32_t v) { o.push_back(v & 0xFF); o.push_back((v >> 8) & 0xFF); }
inline void u32(std::vector<std::uint8_t>& o, std::uint32_t v) { u16(o, v & 0xFFFF); u16(o, v >> 16); }
inline void tag(std::vector<std::uint8_t>& o, const char* t) { o.insert(o.end(), t, t + 4); }

inline void chunk(std::vector<std::uint8_t>& o, const char* id, const std::vector<std::uint8_t>& body) {
    tag(o, id);
    u32(o, static_cast<std::uint32_t>(body.size()));
    o.insert(o.end(), body.begin(), body.end());
    if (body.size() % 2) o.push_back(0);   // RIFF chunks are word-aligned
}

inline std::vector<std::uint8_t> build(const Wav& w) {
    std::vector<std::uint8_t> body;
    tag(body, "WAVE");

    std::vector<std::uint8_t> fmt;
    std::uint16_t blockAlign = static_cast<std::uint16_t>(w.channels * (w.bits / 8));
    u16(fmt, w.format); u16(fmt, w.channels); u32(fmt, w.rate);
    u32(fmt, w.rate * blockAlign); u16(fmt, blockAlign); u16(fmt, w.bits);
    chunk(body, "fmt ", fmt);

    if (w.smpl) {
        std::vector<std::uint8_t> s;
        u32(s, 0); u32(s, 0);                          // manufacturer, product
        u32(s, 1000000000u / w.rate);                  // sample period (ns)
        u32(s, w.smplUnityNote); u32(s, 0);            // unity note, pitch fraction
        u32(s, 0); u32(s, 0);                          // SMPTE format, offset
        u32(s, static_cast<std::uint32_t>(w.loops.size()));
        u32(s, 0);                                     // sampler data size
        std::uint32_t id = 0;
        for (const auto& l : w.loops) {
            u32(s, id++); u32(s, l.type); u32(s, l.start); u32(s, l.end);
            u32(s, 0); u32(s, 0);                      // fraction, play count (0 = infinite)
        }
        chunk(body, "smpl", s);
    }
    if (w.inst) {
        std::vector<std::uint8_t> i{static_cast<std::uint8_t>(w.instUnityNote), 0, 0, 0, 127, 1, 127};
        chunk(body, "inst", i);
    }
    chunk(body, "data", w.data);

    std::vector<std::uint8_t> out;
    tag(out, "RIFF");
    u32(out, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

inline std::vector<std::uint8_t> pcm16(std::initializer_list<int> values) {
    std::vector<std::uint8_t> d;
    for (int v : values) u16(d, static_cast<std::uint16_t>(static_cast<std::int16_t>(v)));
    return d;
}

}  // namespace wavtest
