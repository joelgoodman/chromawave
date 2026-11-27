// Sample decoding for the engine (WP-11). Wraps the vendored dr_wav decoder behind
// SampleData so the decoder can be swapped without touching the loader or voices.
// Bytes are passed in by the caller: this file never opens files itself.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "dr_wav.h"

namespace chromawave::sample {

enum class LoopType { Forward, PingPong, Backward, Other };

struct Loop {
    std::uint64_t start = 0;   // first frame played in the loop
    std::uint64_t end = 0;     // last frame played in the loop (inclusive)
    LoopType type = LoopType::Forward;
};

struct SampleData {
    std::uint32_t sampleRate = 0;
    std::uint32_t channels = 0;
    std::uint64_t frames = 0;
    std::vector<float> samples;           // interleaved, -1..1
    std::vector<Loop> loops;              // from the smpl chunk, file order
    std::optional<int> rootKey;           // smpl.midiUnityNote, else inst.midiUnityNote
};

// Decodes a WAV file held in memory. nullopt if it is not a readable WAV.
inline std::optional<SampleData> decodeWav(const std::vector<std::uint8_t>& bytes) {
    if (bytes.empty()) return std::nullopt;
    drwav wav;
    if (!drwav_init_memory_with_metadata(&wav, bytes.data(), bytes.size(), 0, nullptr))
        return std::nullopt;

    SampleData out;
    out.sampleRate = wav.sampleRate;
    out.channels = wav.channels;
    out.samples.resize(static_cast<std::size_t>(wav.totalPCMFrameCount) * wav.channels);
    out.frames = drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, out.samples.data());
    out.samples.resize(static_cast<std::size_t>(out.frames) * wav.channels);

    std::optional<int> instRoot;
    for (drwav_uint32 i = 0; i < wav.metadataCount; ++i) {
        const drwav_metadata& m = wav.pMetadata[i];
        if (m.type == drwav_metadata_type_smpl) {
            const drwav_smpl& smpl = m.data.smpl;
            if (smpl.midiUnityNote <= 127) out.rootKey = static_cast<int>(smpl.midiUnityNote);
            for (drwav_uint32 l = 0; l < smpl.sampleLoopCount; ++l) {
                const drwav_smpl_loop& src = smpl.pLoops[l];
                Loop loop;
                loop.start = src.firstSampleOffset;
                loop.end = src.lastSampleOffset;   // dr_wav: "last sample to be played"
                loop.type = src.type == drwav_smpl_loop_type_forward  ? LoopType::Forward
                          : src.type == drwav_smpl_loop_type_pingpong ? LoopType::PingPong
                          : src.type == drwav_smpl_loop_type_backward ? LoopType::Backward
                                                                      : LoopType::Other;
                out.loops.push_back(loop);
            }
        } else if (m.type == drwav_metadata_type_inst) {
            int note = m.data.inst.midiUnityNote;
            if (note >= 0 && note <= 127) instRoot = note;
        }
    }
    if (!out.rootKey) out.rootKey = instRoot;   // smpl wins (SFZ-SUPPORT §4)

    drwav_uninit(&wav);
    return out;
}

}  // namespace chromawave::sample
