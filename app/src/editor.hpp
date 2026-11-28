// The plugin editor (ADR 004): the web UI in a choc WebView, talking to the plugin only
// through bridge.hpp messages. Main/UI thread only. The audio thread is reached solely
// through the Host callbacks, which the plugin implements with lock-free hand-overs.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "bridge.hpp"
#include "note_table.hpp"

namespace chromawave::app {

class Editor {
public:
    struct Host {
        virtual ~Host() = default;
        virtual std::string pluginName() const = 0;
        virtual std::vector<bridge::ParamInfo> params() const = 0;
        virtual bool setParam(const std::string& id, double value) = 0;   // false: unknown id
        virtual bool latestNotes(NoteSnapshot& out) = 0;                  // false: nothing new
    };

    static constexpr int kWidth = 560, kHeight = 360;
    static constexpr int kSnapshotIntervalMs = 33;   // ~30 per second (ADR 004: <= 60)

    explicit Editor(Host& host);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;

    bool ok() const;
    void* nativeView() const;                 // NSView* on macOS
    bool attachTo(void* parentNativeView);    // adds the view to a host window's view
    void detach();
    void setSize(int width, int height);

    // Handles one UI -> plugin message and returns the reply (also used by tests/tools).
    std::string handle(const std::string& json);

    // Runs JS in the page and calls back with its result as JSON text (tools only).
    void evaluate(const std::string& js, std::function<void(const std::string& error, const std::string& json)> done);

    std::uint64_t snapshotsSent() const { return sent_; }

private:
    void push(const std::string& json);
    bool tick();

    struct Impl;
    std::unique_ptr<Impl> impl_;
    Host& host_;
    std::uint64_t sent_ = 0;
};

} // namespace chromawave::app
