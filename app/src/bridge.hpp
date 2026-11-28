// UI <-> plugin message bridge, schema version 1 (ADR 004 decision 2). Plain data: it is
// the only link between the web UI and the plugin, and it is tested without a WebView.
// Runs on the UI/main thread only (it allocates); the audio thread never sees it.
//
// Every message is a JSON object with "v" (schema version) and "type".
//
// UI -> plugin
//   {"v":1,"type":"hello"}                            ask for plugin info and parameters
//   {"v":1,"type":"param.get","id":"<param>"}         ask for one parameter value
//   {"v":1,"type":"param.set","id":"<param>","value":<number>}
//
// plugin -> UI
//   {"v":1,"type":"hello","plugin":"...","schema":1,"params":[{"id","name","min","max","value"}]}
//   {"v":1,"type":"param","id":"...","value":<number>}
//   {"v":1,"type":"notes","seq":<n>,"notes":[{"id","pitch","pressure"?,"bend"?,"timbre"?}]}
//   {"v":1,"type":"error","error":"..."}
//
// In "notes", a dimension the controller has not sent is left out, never sent as 0
// (SPEC §5.1), so the UI can say "not available".
#pragma once

#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "chromawave/json.hpp"
#include "note_table.hpp"

namespace chromawave::app::bridge {

constexpr int kSchema = 1;

enum class Kind { Hello, ParamGet, ParamSet };

struct Inbound {
    Kind kind = Kind::Hello;
    std::string param;     // ParamGet, ParamSet
    double value = 0.0;    // ParamSet
};

struct Decoded {
    std::optional<Inbound> message;
    std::string error;     // empty on success
};

struct ParamInfo {
    std::string id, name;
    double min = 0.0, max = 1.0, value = 0.0;
};

inline Decoded decode(std::string_view text) {
    Decoded d;
    auto parsed = json::parse(text);
    if (!parsed.value) { d.error = "invalid JSON: " + parsed.error; return d; }
    const json::Value& v = *parsed.value;
    if (!v.isObject()) { d.error = "message is not an object"; return d; }
    const json::Value* ver = v.get("v");
    if (!ver || !ver->isNumber()) { d.error = "missing schema version \"v\""; return d; }
    if (ver->number != kSchema) { d.error = "unsupported schema version"; return d; }
    const json::Value* type = v.get("type");
    if (!type || !type->isString()) { d.error = "missing \"type\""; return d; }

    Inbound m;
    if (type->string == "hello") {
        m.kind = Kind::Hello;
    } else if (type->string == "param.get" || type->string == "param.set") {
        m.kind = type->string == "param.get" ? Kind::ParamGet : Kind::ParamSet;
        const json::Value* id = v.get("id");
        if (!id || !id->isString() || id->string.empty()) { d.error = "missing \"id\""; return d; }
        m.param = id->string;
        if (m.kind == Kind::ParamSet) {
            const json::Value* value = v.get("value");
            if (!value || !value->isNumber()) { d.error = "missing numeric \"value\""; return d; }
            m.value = value->number;
        }
    } else {
        d.error = "unknown type \"" + type->string + "\"";
        return d;
    }
    d.message = std::move(m);
    return d;
}

namespace detail {

inline void str(std::string& out, std::string_view s) {
    out += '"';
    for (const char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    out += '"';
}

inline void num(std::string& out, double x) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.9g", x);   // finite values only (callers clamp)
    out += buf;
}

inline std::string head(std::string_view type) {
    std::string out = "{\"v\":";
    num(out, kSchema);
    out += ",\"type\":";
    str(out, type);
    return out;
}

} // namespace detail

inline std::string encodeHello(std::string_view plugin, const std::vector<ParamInfo>& params) {
    std::string out = detail::head("hello");
    out += ",\"plugin\":";
    detail::str(out, plugin);
    out += ",\"schema\":";
    detail::num(out, kSchema);
    out += ",\"params\":[";
    for (std::size_t i = 0; i < params.size(); ++i) {
        const auto& p = params[i];
        if (i) out += ',';
        out += "{\"id\":"; detail::str(out, p.id);
        out += ",\"name\":"; detail::str(out, p.name);
        out += ",\"min\":"; detail::num(out, p.min);
        out += ",\"max\":"; detail::num(out, p.max);
        out += ",\"value\":"; detail::num(out, p.value);
        out += '}';
    }
    out += "]}";
    return out;
}

inline std::string encodeParam(std::string_view id, double value) {
    std::string out = detail::head("param");
    out += ",\"id\":"; detail::str(out, id);
    out += ",\"value\":"; detail::num(out, value);
    out += '}';
    return out;
}

inline std::string encodeError(std::string_view error) {
    std::string out = detail::head("error");
    out += ",\"error\":"; detail::str(out, error);
    out += '}';
    return out;
}

inline std::string encodeNotes(const NoteSnapshot& s) {
    std::string out = detail::head("notes");
    out += ",\"seq\":"; detail::num(out, static_cast<double>(s.seq));
    out += ",\"notes\":[";
    for (int i = 0; i < s.count; ++i) {
        const NoteView& n = s.notes[static_cast<std::size_t>(i)];
        if (i) out += ',';
        out += "{\"id\":"; detail::num(out, n.id);
        out += ",\"pitch\":"; detail::num(out, n.pitch);
        if (n.pressure) { out += ",\"pressure\":"; detail::num(out, *n.pressure); }
        if (n.bendSemis) { out += ",\"bend\":"; detail::num(out, *n.bendSemis); }
        if (n.timbre) { out += ",\"timbre\":"; detail::num(out, *n.timbre); }
        out += '}';
    }
    out += "]}";
    return out;
}

} // namespace chromawave::app::bridge
