#pragma once
// Strict JSON (RFC 8259) reader for presets and device profiles. Load-time only: it
// allocates, so never call it on the audio thread.
//
// Tokenising is done by jsmn (core/third_party/jsmn, MIT, pinned in SOURCE.md). jsmn
// does not check separators or primitives (it accepts "[1,]", "[1 2]", "{\"a\":}",
// "01", "tru"), so this file checks the text between tokens and every primitive
// itself. Choices (ours): duplicate keys are an error; nesting is limited to 64.
//
// Numbers are converted by fast_float (core/third_party/fast_float, MIT, pinned in
// SOURCE.md): exact round-to-nearest-even, locale-independent, no allocation. It is
// used instead of std::from_chars(double), which Apple's libc++ only has from
// macOS 26.0. A number whose value overflows to infinity, or is non-zero but rounds
// to zero, is an error ("number out of range").

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define JSMN_STATIC
#define JSMN_STRICT
#include "../../third_party/jsmn/jsmn.h"
#undef JSMN_STATIC
#undef JSMN_STRICT

#include "../../third_party/fast_float/fast_float.h"

namespace chromawave::json {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Value> items;                                   // Array
    std::vector<std::pair<std::string, Value>> members;         // Object, in file order

    bool isNull() const { return type == Type::Null; }
    bool isBool() const { return type == Type::Bool; }
    bool isNumber() const { return type == Type::Number; }
    bool isString() const { return type == Type::String; }
    bool isArray() const { return type == Type::Array; }
    bool isObject() const { return type == Type::Object; }

    /// Member by key, or nullptr (also when this is not an object).
    const Value* get(std::string_view key) const {
        for (const auto& m : members)
            if (m.first == key) return &m.second;
        return nullptr;
    }
};

struct ParseResult {
    std::optional<Value> value;
    std::string error;   // empty on success
    int line = 0;        // 1-based line of the error
};

namespace detail {

constexpr int kMaxDepth = 64;

class Reader {
public:
    Reader(std::string_view js, const std::vector<jsmntok_t>& t) : js_(js), t_(t) {}

    bool document(Value& out) {
        if (t_.empty()) return fail(0, "empty document");
        if (!gap(0, rawStart(0), 0)) return false;
        const std::size_t end = rawEnd(0);
        if (!value(out, 0)) return false;
        if (!gap(end, js_.size(), 0)) return false;
        if (i_ != static_cast<int>(t_.size())) return fail(end, "trailing content");
        return true;
    }

    std::size_t errorAt = 0;
    std::string error;

private:
    bool fail(std::size_t at, const char* msg) {
        if (error.empty()) { errorAt = at; error = msg; }
        return false;
    }

    std::size_t rawStart(int k) const {
        return static_cast<std::size_t>(t_[k].type == JSMN_STRING ? t_[k].start - 1 : t_[k].start);
    }
    std::size_t rawEnd(int k) const {
        return static_cast<std::size_t>(t_[k].type == JSMN_STRING ? t_[k].end + 1 : t_[k].end);
    }

    static bool ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

    // js[a, b) must be whitespace, or whitespace + sep + whitespace when sep != 0.
    bool gap(std::size_t a, std::size_t b, char sep) {
        std::size_t p = a;
        while (p < b && ws(js_[p])) ++p;
        if (sep) {
            if (p >= b || js_[p] != sep) return fail(p, sep == ',' ? "expected ','" : "expected ':'");
            ++p;
            while (p < b && ws(js_[p])) ++p;
        }
        if (p != b) return fail(p, "unexpected character");
        return true;
    }

    bool value(Value& out, int depth) {
        if (depth >= kMaxDepth) return fail(rawStart(i_), "nesting deeper than 64");
        if (i_ >= static_cast<int>(t_.size())) return fail(js_.size(), "missing value");
        const int k = i_++;
        const jsmntok_t& tok = t_[k];
        switch (tok.type) {
        case JSMN_STRING:
            out.type = Value::Type::String;
            return unescape(static_cast<std::size_t>(tok.start), static_cast<std::size_t>(tok.end), out.string);
        case JSMN_PRIMITIVE:
            return primitive(k, out);
        case JSMN_ARRAY: {
            out.type = Value::Type::Array;
            std::size_t pos = rawStart(k) + 1;
            for (int n = 0; n < tok.size; ++n) {
                if (i_ >= static_cast<int>(t_.size())) return fail(rawEnd(k), "missing value");
                if (!gap(pos, rawStart(i_), n ? ',' : 0)) return false;
                const int item = i_;
                out.items.emplace_back();
                if (!value(out.items.back(), depth + 1)) return false;
                pos = rawEnd(item);
            }
            return gap(pos, rawEnd(k) - 1, 0);
        }
        case JSMN_OBJECT: {
            out.type = Value::Type::Object;
            std::size_t pos = rawStart(k) + 1;
            for (int n = 0; n < tok.size; ++n) {
                if (i_ >= static_cast<int>(t_.size())) return fail(rawEnd(k), "missing key");
                const int key = i_;
                if (t_[key].type != JSMN_STRING) return fail(rawStart(key), "key must be a string");
                if (t_[key].size != 1) return fail(rawEnd(key), "key without a value");
                if (!gap(pos, rawStart(key), n ? ',' : 0)) return false;
                std::string name;
                if (!unescape(static_cast<std::size_t>(t_[key].start),
                              static_cast<std::size_t>(t_[key].end), name)) return false;
                for (const auto& m : out.members)
                    if (m.first == name) return fail(rawStart(key), "duplicate key");
                ++i_;
                if (i_ >= static_cast<int>(t_.size())) return fail(rawEnd(key), "missing value");
                if (!gap(rawEnd(key), rawStart(i_), ':')) return false;
                const int val = i_;
                out.members.emplace_back(std::move(name), Value{});
                if (!value(out.members.back().second, depth + 1)) return false;
                pos = rawEnd(val);
            }
            return gap(pos, rawEnd(k) - 1, 0);
        }
        default:
            return fail(rawStart(k), "unknown token");
        }
    }

    bool primitive(int k, Value& out) {
        const std::size_t a = static_cast<std::size_t>(t_[k].start);
        const std::size_t b = static_cast<std::size_t>(t_[k].end);
        const std::string_view s = js_.substr(a, b - a);
        if (s == "true") { out.type = Value::Type::Bool; out.boolean = true; return true; }
        if (s == "false") { out.type = Value::Type::Bool; out.boolean = false; return true; }
        if (s == "null") { out.type = Value::Type::Null; return true; }
        if (!isNumber(s)) return fail(a, "invalid literal or number");
        out.type = Value::Type::Number;
        // isNumber() has checked the RFC 8259 grammar, so fast_float's wider
        // "general" format (it would also take "inf", "nan", ".5") is never reached.
        auto r = fast_float::from_chars(s.data(), s.data() + s.size(), out.number);
        if (r.ec != std::errc() || r.ptr != s.data() + s.size()) return fail(a, "number out of range");
        return true;
    }

    // RFC 8259 §6: -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
    static bool isNumber(std::string_view s) {
        std::size_t p = 0;
        auto digit = [&](std::size_t q) { return q < s.size() && s[q] >= '0' && s[q] <= '9'; };
        if (p < s.size() && s[p] == '-') ++p;
        if (!digit(p)) return false;
        if (s[p] == '0') ++p;
        else while (digit(p)) ++p;
        if (p < s.size() && s[p] == '.') {
            ++p;
            if (!digit(p)) return false;
            while (digit(p)) ++p;
        }
        if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
            ++p;
            if (p < s.size() && (s[p] == '+' || s[p] == '-')) ++p;
            if (!digit(p)) return false;
            while (digit(p)) ++p;
        }
        return p == s.size();
    }

    static int hex4(std::string_view s) {
        int v = 0;
        for (char c : s) {
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return -1;
        }
        return v;
    }

    static void utf8(std::uint32_t cp, std::string& out) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool unescape(std::size_t a, std::size_t b, std::string& out) {
        for (std::size_t p = a; p < b; ++p) {
            const unsigned char c = static_cast<unsigned char>(js_[p]);
            if (c < 0x20) return fail(p, "control character in string");
            if (c != '\\') { out += static_cast<char>(c); continue; }
            if (++p >= b) return fail(p, "bad escape");
            switch (js_[p]) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                if (p + 4 >= b) return fail(p, "bad \\u escape");
                int hi = hex4(js_.substr(p + 1, 4));
                if (hi < 0) return fail(p, "bad \\u escape");
                p += 4;
                std::uint32_t cp = static_cast<std::uint32_t>(hi);
                if (hi >= 0xD800 && hi <= 0xDBFF) {
                    if (p + 6 >= b || js_[p + 1] != '\\' || js_[p + 2] != 'u')
                        return fail(p, "lone surrogate");
                    int lo = hex4(js_.substr(p + 3, 4));
                    if (lo < 0xDC00 || lo > 0xDFFF) return fail(p, "lone surrogate");
                    cp = 0x10000 + ((static_cast<std::uint32_t>(hi) - 0xD800) << 10) +
                         (static_cast<std::uint32_t>(lo) - 0xDC00);
                    p += 6;
                } else if (hi >= 0xDC00 && hi <= 0xDFFF) {
                    return fail(p, "lone surrogate");
                }
                utf8(cp, out);
                break;
            }
            default: return fail(p, "bad escape");
            }
        }
        return true;
    }

    std::string_view js_;
    const std::vector<jsmntok_t>& t_;
    int i_ = 0;
};

inline int lineOf(std::string_view text, std::size_t at) {
    int line = 1;
    for (std::size_t p = 0; p < at && p < text.size(); ++p)
        if (text[p] == '\n') ++line;
    return line;
}

} // namespace detail

inline ParseResult parse(std::string_view input) {
    ParseResult r;
    // jsmn's strict mode rejects a primitive that ends the input ("1"), so parse a copy
    // ending in a space; the extra whitespace is valid JSON and changes no line number.
    std::string buffer(input);
    buffer += ' ';
    const std::string_view text = buffer;
    jsmn_parser p;
    jsmn_init(&p);
    const int count = jsmn_parse(&p, text.data(), text.size(), nullptr, 0);
    if (count <= 0) {
        r.error = count == 0 ? "empty document" : "malformed JSON";
        r.line = detail::lineOf(text, p.pos);
        return r;
    }
    std::vector<jsmntok_t> tokens(static_cast<std::size_t>(count));
    jsmn_init(&p);
    const int n = jsmn_parse(&p, text.data(), text.size(), tokens.data(),
                             static_cast<unsigned>(tokens.size()));
    if (n != count) {
        r.error = "malformed JSON";
        r.line = detail::lineOf(text, p.pos);
        return r;
    }
    detail::Reader reader(text, tokens);
    Value v;
    if (!reader.document(v)) {
        r.error = reader.error;
        r.line = detail::lineOf(text, reader.errorAt);
        return r;
    }
    r.value = std::move(v);
    return r;
}

} // namespace chromawave::json
