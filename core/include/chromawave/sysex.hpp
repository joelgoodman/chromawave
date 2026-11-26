#pragma once
// ROLI BLOCKS-protocol packet construction.
//
// Framing:  F0 00 21 10 77 <deviceIndex> <payload> <checksum> F7
// Payload is a stream of 7-bit bytes, bits packed LSB-first.
// Checksum: c = len(payload); c = 3c + b for each payload byte; result & 0x7F.
// Both verified against 1,388 captured messages and ROLI's published builder
// (WeAreROLI/roli_blocks_basics, ISC licence).

#include <cstdint>
#include <vector>

namespace chromawave::sysex {

inline uint8_t checksum(const std::vector<uint8_t>& payload) {
    uint32_t c = static_cast<uint32_t>(payload.size()) & 0xFFu;
    for (uint8_t b : payload)
        c = (c + (c * 2u + b)) & 0xFFu;
    return static_cast<uint8_t>(c & 0x7Fu);
}

/// Packs (value,width) pairs LSB-first into 7-bit bytes, padding the final byte.
class BitWriter {
public:
    void push(uint32_t value, int width) {
        for (int i = 0; i < width; ++i) {
            if (bits_ == 0) bytes_.push_back(0);
            bytes_.back() |= static_cast<uint8_t>(((value >> i) & 1u) << bits_);
            if (++bits_ == 7) bits_ = 0;
        }
    }
    const std::vector<uint8_t>& bytes() const { return bytes_; }
private:
    std::vector<uint8_t> bytes_;
    int bits_ = 0;
};

enum class HostCommand : uint16_t {
    BeginApiMode = 0x00,
    RequestTopology = 0x01,
    EndApiMode = 0x02,
    Ping = 0x03,
};

/// deviceCommandMessage (type 0x01) + 9-bit command.
inline std::vector<uint8_t> deviceCommand(HostCommand cmd, uint8_t deviceIndex = 0x7D) {
    BitWriter w;
    w.push(0x01, 7);                                  // MessageFromHost::deviceCommandMessage
    w.push(static_cast<uint32_t>(cmd), 9);
    auto payload = w.bytes();
    std::vector<uint8_t> out{0xF0, 0x00, 0x21, 0x10, 0x77, deviceIndex};
    out.insert(out.end(), payload.begin(), payload.end());
    out.push_back(checksum(payload));
    out.push_back(0xF7);
    return out;
}

/// Verify a captured packet's checksum. Returns false if not a ROLI SysEx.
inline bool verify(const std::vector<uint8_t>& msg) {
    if (msg.size() < 9 || msg.front() != 0xF0 || msg.back() != 0xF7) return false;
    if (msg[1] != 0x00 || msg[2] != 0x21 || msg[3] != 0x10 || msg[4] != 0x77) return false;
    std::vector<uint8_t> payload(msg.begin() + 6, msg.end() - 2);
    return checksum(payload) == msg[msg.size() - 2];
}

} // namespace chromawave::sysex
