#include "editor.hpp"

#include "choc/gui/choc_MessageLoop.h"
#include "choc/gui/choc_WebView.h"
#include "ui_assets.hpp"   // generated from app/ui/index.html by cmake/embed.cmake

// Native view parenting (editor_mac.mm on macOS).
extern "C" {
bool cw_view_attach(void* parent, void* child, int width, int height);
void cw_view_detach(void* child);
void cw_view_set_size(void* child, int width, int height);
}

namespace chromawave::app {

struct Editor::Impl {
    std::unique_ptr<choc::ui::WebView> web;
    choc::messageloop::Timer timer;
    bool attached = false;
};

Editor::Editor(Host& host) : impl_(std::make_unique<Impl>()), host_(host) {
    choc::ui::WebView::Options o;
    o.transparentBackground = true;
    o.acceptsFirstMouseClick = true;
    // ADR 004 decision 4: the page is served from memory and may not go anywhere else.
    o.fetchResource = [](const std::string& path) -> std::optional<choc::ui::WebView::Options::Resource> {
        if (path == "/" || path == "/index.html")
            return choc::ui::WebView::Options::Resource(ui_assets::kIndexHtml, "text/html");
        return std::nullopt;
    };
    o.shouldAllowRequest = [](const choc::ui::WebView::Options::Request&) { return false; };
    impl_->web = std::make_unique<choc::ui::WebView>(o);
    if (!impl_->web->loadedOK()) return;

    // The single UI -> plugin entry point: window.cw_post(jsonText) -> reply jsonText.
    impl_->web->bind("cw_post", [this](const choc::value::ValueView& args) -> choc::value::Value {
        if (!args.isArray() || args.size() < 1 || !args[0].isString())
            return choc::value::createString(bridge::encodeError("cw_post takes one JSON string"));
        return choc::value::createString(handle(std::string(args[0].getString())));
    });
    impl_->timer = choc::messageloop::Timer(kSnapshotIntervalMs, [this] { return tick(); });
}

Editor::~Editor() {
    impl_->timer.clear();
    detach();
    impl_->web.reset();
}

bool Editor::ok() const { return impl_->web && impl_->web->loadedOK(); }

void* Editor::nativeView() const { return impl_->web ? impl_->web->getViewHandle() : nullptr; }

bool Editor::attachTo(void* parent) {
    if (!ok() || !parent) return false;
    detach();
    impl_->attached = cw_view_attach(parent, nativeView(), kWidth, kHeight);
    return impl_->attached;
}

void Editor::detach() {
    if (impl_->attached) cw_view_detach(nativeView());
    impl_->attached = false;
}

void Editor::setSize(int w, int h) {
    if (ok()) cw_view_set_size(nativeView(), w, h);
}

std::string Editor::handle(const std::string& text) {
    const bridge::Decoded d = bridge::decode(text);
    if (!d.message) return bridge::encodeError(d.error);
    const bridge::Inbound& m = *d.message;
    switch (m.kind) {
        case bridge::Kind::Hello:
            return bridge::encodeHello(host_.pluginName(), host_.params());
        case bridge::Kind::ParamGet:
        case bridge::Kind::ParamSet: {
            if (m.kind == bridge::Kind::ParamSet && !host_.setParam(m.param, m.value))
                return bridge::encodeError("unknown parameter \"" + m.param + "\"");
            for (const auto& p : host_.params())
                if (p.id == m.param) return bridge::encodeParam(p.id, p.value);
            return bridge::encodeError("unknown parameter \"" + m.param + "\"");
        }
    }
    return bridge::encodeError("unhandled message");
}

void Editor::evaluate(const std::string& js, std::function<void(const std::string&, const std::string&)> done) {
    if (!ok()) { done("no webview", ""); return; }
    impl_->web->evaluateJavascript(js, [done](const std::string& error, const choc::value::ValueView& result) {
        done(error, choc::json::toString(result));
    });
}

void Editor::push(const std::string& json) {
    if (ok()) impl_->web->evaluateJavascript("window.cwReceive && window.cwReceive(" + json + ")");
}

bool Editor::tick() {
    NoteSnapshot s;
    if (host_.latestNotes(s)) {
        push(bridge::encodeNotes(s));
        ++sent_;
    }
    return true;
}

} // namespace chromawave::app
