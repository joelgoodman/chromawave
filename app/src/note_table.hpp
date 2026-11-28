// Per-note state for display (ADR 004 decision 3), and the lock-free hand-over from the
// audio thread to the UI thread. No plugin-format or GUI dependency, so it is tested
// without a WebView (app/tests/test_bridge.cpp).
//
// The audio thread feeds every NoteEvent it gives the engine into a NoteTable and, once
// per block, publishes table.snapshot() into a LatestValue. The UI thread reads the newest
// snapshot at display rate. Neither side waits for the other, and neither allocates.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

#include "chromawave/canonical.hpp"

namespace chromawave::app {

struct NoteView {
    int id = -1;
    double pitch = 0.0;                // MIDI note units, without bend
    std::optional<float> pressure;     // absent until the controller sends one (SPEC §5.1)
    std::optional<float> bendSemis;
    std::optional<float> timbre;
};

constexpr int kMaxShownNotes = 16;

struct NoteSnapshot {
    std::uint64_t seq = 0;             // increases with every published snapshot
    int count = 0;
    std::array<NoteView, kMaxShownNotes> notes{};
};

class NoteTable {
public:
    // Real-time safe: fixed storage, no allocation.
    void apply(const NoteEvent& e) {
        if (e.lift.has_value()) {                      // note-off
            for (auto& s : slots_) if (s.used && s.view.id == e.id) s.used = false;
            return;
        }
        if (e.pressure || e.bendSemis || e.timbre) {   // per-note update
            for (auto& s : slots_) {
                if (!s.used || s.view.id != e.id) continue;
                if (e.pressure) s.view.pressure = e.pressure;
                if (e.bendSemis) s.view.bendSemis = e.bendSemis;
                if (e.timbre) s.view.timbre = e.timbre;
            }
            return;
        }
        if (e.velocity <= 0.0f) return;                // same reading as the engine
        Slot* free = nullptr;
        for (auto& s : slots_) if (!s.used) { free = &s; break; }
        if (!free) return;                             // more notes than shown: drop
        free->used = true;
        free->view = NoteView{};
        free->view.id = e.id;
        free->view.pitch = e.pitch;
    }

    void clear() { for (auto& s : slots_) s.used = false; }

    int active() const {
        int n = 0;
        for (const auto& s : slots_) n += s.used ? 1 : 0;
        return n;
    }

    NoteSnapshot snapshot(std::uint64_t seq) const {
        NoteSnapshot out;
        out.seq = seq;
        for (const auto& s : slots_) {
            if (!s.used || out.count >= kMaxShownNotes) continue;
            out.notes[static_cast<std::size_t>(out.count++)] = s.view;
        }
        return out;
    }

private:
    struct Slot { bool used = false; NoteView view; };
    std::array<Slot, kMaxShownNotes> slots_{};
};

// Single-producer / single-consumer "latest value" (triple buffer). write() never blocks
// and always succeeds; read() returns true only when a newer value has been written since
// the last read. Lock-free when std::atomic<int> is, which static_assert checks.
template <class T>
class LatestValue {
public:
    static_assert(std::atomic<int>::is_always_lock_free);

    void write(const T& v) {                           // producer only
        buf_[static_cast<std::size_t>(back_)] = v;
        back_ = middle_.exchange(back_ | kDirty, std::memory_order_acq_rel) & kIndex;
    }

    bool read(T& out) {                                // consumer only
        if ((middle_.load(std::memory_order_acquire) & kDirty) == 0) return false;
        front_ = middle_.exchange(front_, std::memory_order_acq_rel) & kIndex;
        out = buf_[static_cast<std::size_t>(front_)];
        return true;
    }

private:
    static constexpr int kIndex = 3, kDirty = 4;
    std::array<T, 3> buf_{};
    std::atomic<int> middle_{1};
    int back_ = 0;
    int front_ = 2;
};

} // namespace chromawave::app
