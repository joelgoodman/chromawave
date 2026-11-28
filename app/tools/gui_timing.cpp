// ADR 004 gate row 4: a capture replay drives the live per-note pressure display while the
// audio callback stays within budget, and the audio thread does no UI work.
//
//   gui_timing captures/002_slide_glide.jsonl
//
// Opens the real editor (choc WebView, app/ui/index.html) in a desktop window. An audio
// thread, paced like a 48 kHz / 256-frame device callback (5.33 ms), feeds the capture
// through the core's InputAdapter (LUMI profile, core/profiles) into the engine and a
// NoteTable, and publishes one snapshot per block into a LatestValue. That is all the
// audio thread touches: it holds no reference to the editor or the WebView. The UI thread
// pushes snapshots to the page at most every 33 ms. At the end the tool reads the page's
// own counters (window.cwStats) back and prints the callback timing.
//
// This is a paced thread with the real-time policy, not a CoreAudio device callback: it measures the work done per
// block against the block period and the thread's wake-up lateness. A device-level xrun
// count needs the plugin in a host (gate row 3).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#endif

#include "capture.hpp"
#include "chromawave/engine/engine.hpp"
#include "chromawave/input.hpp"
#include "chromawave/profile.hpp"
#include "choc/gui/choc_DesktopWindow.h"
#include "choc/gui/choc_MessageLoop.h"
#include "editor.hpp"
#include "note_table.hpp"

using namespace chromawave;
using namespace chromawave::app;
using Clock = std::chrono::steady_clock;

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

struct Host final : Editor::Host {
    LatestValue<NoteSnapshot>* latest = nullptr;
    double volume = -6.0;
    std::string pluginName() const override { return "Chromawave gui_timing"; }
    std::vector<bridge::ParamInfo> params() const override { return {{"volume", "Volume", -60, 6, volume}}; }
    bool setParam(const std::string& id, double v) override {
        if (id != "volume") return false;
        volume = v;
        return true;
    }
    bool latestNotes(NoteSnapshot& out) override { return latest->read(out); }
};

struct Timing {
    std::vector<double> workMs;     // per block: time spent in the block's work
    double maxLateMs = 0.0;         // worst wake-up after the block's due time
    int overBudget = 0;             // blocks whose work took longer than one period
    int lateBlocks = 0;             // blocks that started more than one period late
    int blocks = 0;
};

// Give the thread the time-constraint (real-time) policy CoreAudio's I/O threads use, so
// the pacing is not at the mercy of an ordinary thread's scheduling.
bool makeRealtime(double periodSeconds) {
#if defined(__APPLE__)
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    const double ticksPerSecond = 1e9 * tb.denom / tb.numer;
    thread_time_constraint_policy_data_t pol;
    pol.period = static_cast<uint32_t>(periodSeconds * ticksPerSecond);
    pol.computation = static_cast<uint32_t>(periodSeconds * 0.5 * ticksPerSecond);
    pol.constraint = static_cast<uint32_t>(periodSeconds * ticksPerSecond);
    pol.preemptible = 1;
    return thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY,
                             reinterpret_cast<thread_policy_t>(&pol), THREAD_TIME_CONSTRAINT_POLICY_COUNT) == KERN_SUCCESS;
#else
    (void)periodSeconds;
    return false;
#endif
}

std::string readFile(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace

int main(int argc, char** argv) {
    const std::string capturePath = argc > 1 ? argv[1] : std::string(REPO_DIR) + "/captures/002_slide_glide.jsonl";
    const auto msgs = readCapture(capturePath);
    auto prof = profile::parse(readFile(std::string(REPO_DIR) + "/core/profiles/roli-lumi-keys.json"));
    if (msgs.empty() || !prof.loaded) { std::fprintf(stderr, "capture or profile missing\n"); return 2; }

    // The most notes held at once in the capture, from its bytes (an upper bound for the UI).
    int held = 0, maxHeld = 0, pressureMsgs = 0;
    for (const auto& m : msgs) {
        const int t = m.bytes[0] & 0xF0;
        if (t == 0x90 && m.bytes[2] > 0) maxHeld = std::max(maxHeld, ++held);
        else if (t == 0x80 || t == 0x90) held = std::max(0, held - 1);
        else if (t == 0xD0) ++pressureMsgs;
    }

    choc::messageloop::initialise();
    LatestValue<NoteSnapshot> latest;
    Host host;
    host.latest = &latest;
    Editor editor(host);
    if (!editor.ok()) { std::fprintf(stderr, "WebView did not load\n"); return 1; }
    choc::ui::DesktopWindow window({120, 120, Editor::kWidth, Editor::kHeight});
    window.setWindowTitle("Chromawave gui_timing (ADR 004 row 4)");
    window.setContent(editor.nativeView());
    window.toFront();

    // ---- the audio thread
    auto sfzInstrument = sfz::parse("<region> sample=*saw cutoff=900 ampeg_release=0.25", "spike.sfz");
    engine::Engine eng;
    eng.prepare(kRate, 16);
    eng.setInstrument(&sfzInstrument);
    engine::ExpressionMap map;
    map.press = {engine::Target::FilterCutoff, 3.0f, engine::Curve::Linear, std::nullopt};
    eng.setExpression(map);
    Timing timing;
    timing.workMs.reserve(8192);
    std::atomic<bool> audioDone{false};
    float peak = 0.0f;
    std::atomic<bool> realtime{false};
    std::thread audio([&] {
        realtime = makeRealtime(kBlock / kRate);
        InputAdapter in(prof.loaded->profile);
        NoteTable table;
        std::vector<float> l(kBlock), r(kBlock);
        const double t0 = msgs.front().t;
        const auto total = static_cast<long long>((msgs.back().t - t0) * kRate) + static_cast<long long>(kRate);
        const auto period = std::chrono::duration<double>(kBlock / kRate);
        const auto start = Clock::now() + std::chrono::milliseconds(1500);   // let the page load first
        std::size_t next = 0;
        std::uint64_t seq = 0;
        for (long long pos = 0, k = 0; pos < total; pos += kBlock, ++k) {
            const auto due = start + std::chrono::duration_cast<Clock::duration>(period * static_cast<double>(k));
            std::this_thread::sleep_until(due);
            const auto begin = Clock::now();
            const double lateMs = std::chrono::duration<double, std::milli>(begin - due).count();
            while (next < msgs.size() && (msgs[next].t - t0) * kRate < static_cast<double>(pos + kBlock)) {
                const auto& m = msgs[next++];
                in.feed({m.bytes[0], m.bytes[1], m.size == 3 ? m.bytes[2] : std::uint8_t(0)},
                        [&](const NoteEvent& e) { eng.noteEvent(e); table.apply(e); });
            }
            eng.render(l.data(), r.data(), kBlock);
            for (int i = 0; i < kBlock; ++i) peak = std::max(peak, std::fabs(l[static_cast<std::size_t>(i)]));
            latest.write(table.snapshot(++seq));
            const double workMs = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
            timing.workMs.push_back(workMs);
            timing.maxLateMs = std::max(timing.maxLateMs, lateMs);
            timing.overBudget += workMs > period.count() * 1000.0 ? 1 : 0;
            timing.lateBlocks += lateMs > period.count() * 1000.0 ? 1 : 0;
            ++timing.blocks;
        }
        audioDone = true;
    });

    int exitCode = 1;
    choc::messageloop::Timer finish(200, [&] {
        if (!audioDone) return true;
        editor.evaluate("window.cwStats", [&](const std::string& error, const std::string& stats) {
            audio.join();
            auto w = timing.workMs;
            std::sort(w.begin(), w.end());
            const double period = kBlock / kRate * 1000.0;
            const double mean = w.empty() ? 0 : [&] { double s = 0; for (double x : w) s += x; return s / w.size(); }();
            std::printf("capture %s: %zu messages, %d pressure, at most %d notes held\n", capturePath.c_str(), msgs.size(),
                        pressureMsgs, maxHeld);
            std::printf("audio thread: %d blocks of %d frames, period %.3f ms, time-constraint policy %s\n", timing.blocks,
                        kBlock, period, realtime ? "set" : "NOT set");
            std::printf("  work per block: mean %.4f ms, p99 %.4f ms, max %.4f ms (%.1f%% of period at max)\n", mean,
                        w.empty() ? 0 : w[w.size() * 99 / 100], w.empty() ? 0 : w.back(),
                        w.empty() ? 0 : 100.0 * w.back() / period);
            std::printf("  blocks over budget: %d; blocks woken more than one period late: %d (worst %.3f ms)\n",
                        timing.overBudget, timing.lateBlocks, timing.maxLateMs);
            std::printf("  audio peak %.3f\n", peak);
            std::printf("UI thread: %llu snapshots pushed to the page\n",
                        static_cast<unsigned long long>(editor.snapshotsSent()));
            std::printf("page (window.cwStats): %s%s\n", stats.c_str(), error.empty() ? "" : (" error: " + error).c_str());
            auto parsed = json::parse(stats);
            bool ok = error.empty() && parsed.value && timing.overBudget == 0 && timing.lateBlocks == 0;
            if (parsed.value) {
                const auto get = [&](const char* k) { const auto* v = parsed.value->get(k); return v ? v->number : -1.0; };
                ok = ok && get("received") > 0 && get("maxNotes") >= 1 && get("maxNotes") <= maxHeld &&
                     get("withPressure") > 0 && get("withoutPressure") > 0;
            }
            std::printf("%s\n", ok ? "RESULT: PASS" : "RESULT: FAIL");
            exitCode = ok ? 0 : 1;
            choc::messageloop::stop();
        });
        return false;
    });
    choc::messageloop::run();
    return exitCode;
}
