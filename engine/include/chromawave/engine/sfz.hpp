// SFZ import bridge (WP-11, ADR 002). Parses .sfz text and translates the subset
// documented in docs/SFZ-SUPPORT.md into the engine's own region model. Nothing
// outside that subset is silently dropped: every skip lands in the load report.
//
// File access is injected (FileReader) so the loader never touches the disk
// itself and tests run on in-memory files.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "chromawave/engine/sample.hpp"

namespace chromawave::sfz {

enum class Trigger { Attack, Release };
enum class LoopMode { NoLoop, OneShot, LoopContinuous, LoopSustain };
enum class FilterType { Lpf1p, Hpf1p, Lpf2p, Hpf2p, Bpf2p, Brf2p };
// Built-in generators played by the oscillator source (SFZ-SUPPORT §5). None means the
// region plays a sample file, or *silence.
enum class Generator { None, Sine, Saw, Square, Triangle, Noise };

struct Region {
    std::string sample;                 // default_path + sample, '/' separators
    bool plays = true;                  // false: key=-1, end=-1, rejected/unsupported source
    bool keyTriggered = true;           // false: lokey/hikey/key = -1
    int lokey = 0, hikey = 127;
    int lovel = 1, hivel = 127;
    int pitchKeycenter = 60;
    bool keycenterFromSample = false;   // pitch_keycenter=sample
    int pitchKeytrack = 100;
    float tune = 0.0f;
    int transpose = 0;
    int seqLength = 1, seqPosition = 1;
    Trigger trigger = Trigger::Attack;
    std::uint64_t offset = 0;
    std::optional<std::uint64_t> end;   // inclusive; unset = whole sample
    std::optional<LoopMode> loopMode;   // unset = decided by file metadata
    std::optional<std::uint64_t> loopStart, loopEnd;
    float volume = 0.0f, pan = 0.0f, ampVeltrack = 100.0f;
    float ampegAttack = 0.0f, ampegDecay = 0.0f, ampegSustain = 100.0f,
          ampegRelease = 0.001f;
    FilterType filType = FilterType::Lpf2p;
    std::optional<float> cutoff;        // unset = no filter
    float resonance = 0.0f;
    int sampleIndex = -1;               // into Instrument::samples, after resolveSamples
    Generator generator = Generator::None;
    std::string file;                   // where the <region> header is
    int line = 0;
};

enum class ReportKind {
    UnsupportedOpcode, UnsupportedHeader, OutOfRange, DivergentValue,
    ExtensionValue, InvalidValue, MissingFile, RejectedPath, IgnoredMetadata,
    ParseError,
};

struct ReportEntry {
    ReportKind kind;
    std::string opcode;     // or header name, or directive
    std::string value;      // first value seen
    std::string used;       // value used instead ("" if skipped)
    std::string file;       // first occurrence
    int line = 0;
    int count = 1;          // repeats with the same kind + opcode
};

struct Instrument {
    bool ok = false;        // false on a fatal parse error
    std::vector<Region> regions;
    std::vector<ReportEntry> report;
    std::vector<sample::SampleData> samples;   // filled by resolveSamples
    std::vector<std::string> samplePaths;      // parallel to samples
};

// Returns the file's text, or nullopt if it does not exist.
using FileReader = std::function<std::optional<std::string>(const std::string& path)>;

namespace detail {

struct Loc { std::string file; int line = 0; };
struct Op { std::string name, value; Loc loc; };

class Report {
public:
    void add(ReportKind k, const std::string& opcode, const std::string& value,
             const std::string& used, const Loc& loc) {
        for (auto& e : entries)
            if (e.kind == k && e.opcode == opcode) { ++e.count; return; }
        entries.push_back({k, opcode, value, used, loc.file, loc.line, 1});
    }
    std::vector<ReportEntry> entries;
};

inline bool isNameChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '$';
}

inline std::string trimRight(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.pop_back();
    return s;
}

inline std::string folderOf(const std::string& path) {
    auto p = path.find_last_of('/');
    return p == std::string::npos ? std::string() : path.substr(0, p + 1);
}

inline std::string normalisePath(std::string s) {
    for (auto& c : s) if (c == '\\') c = '/';
    return s;
}

// One source file being lexed. Includes push a new Source.
struct Source {
    std::string file, text;
    std::size_t pos = 0;
    int line = 1;
    bool atEnd() const { return pos >= text.size(); }
    char peek(std::size_t k = 0) const { return pos + k < text.size() ? text[pos + k] : '\0'; }
    void advance() { if (text[pos] == '\n') ++line; ++pos; }
};

}  // namespace detail

// Note name ("c4", "D#4", "eb3", "c-1") to MIDI number, C4 = 60 (IPN, per
// sfzformat.com/tutorials/basics/). One accidental; sharps on c d f g a, flats on
// d e g a b (same rule as sfizz readNoteValue). nullopt if invalid or outside 0-127.
inline std::optional<int> noteNumber(const std::string& s) {
    if (s.size() < 2) return std::nullopt;
    static constexpr int offsets[] = {9, 11, 0, 2, 4, 5, 7};  // a b c d e f g
    char letter = static_cast<char>(s[0] | 0x20);
    if (letter < 'a' || letter > 'g') return std::nullopt;
    int note = offsets[letter - 'a'];
    std::size_t i = 1;
    if (s[i] == '#') {
        if (std::string("cdfga").find(letter) == std::string::npos) return std::nullopt;
        ++note; ++i;
    } else if (s[i] == 'b') {
        if (std::string("degab").find(letter) == std::string::npos) return std::nullopt;
        --note; ++i;
    }
    std::string oct = s.substr(i);
    if (oct.empty()) return std::nullopt;
    std::size_t d = (oct[0] == '-') ? 1 : 0;
    if (d == oct.size()) return std::nullopt;
    for (std::size_t k = d; k < oct.size(); ++k)
        if (oct[k] < '0' || oct[k] > '9') return std::nullopt;
    if (oct.size() - d > 2) return std::nullopt;
    int octave = std::stoi(oct);
    int n = note + (octave + 1) * 12;
    if (n < 0 || n > 127) return std::nullopt;
    return n;
}

namespace detail {

inline std::optional<long long> toInt(const std::string& v) {
    if (v.empty()) return std::nullopt;
    std::size_t i = (v[0] == '-' || v[0] == '+') ? 1 : 0;
    if (i == v.size()) return std::nullopt;
    for (std::size_t k = i; k < v.size(); ++k)
        if (v[k] < '0' || v[k] > '9') return std::nullopt;
    if (v.size() - i > 18) return std::nullopt;
    return std::stoll(v);
}

inline std::optional<float> toFloat(const std::string& v) {
    if (v.empty()) return std::nullopt;
    std::size_t used = 0;
    try {
        float f = std::stof(v, &used);
        if (used != v.size()) return std::nullopt;
        return f;
    } catch (...) {
        return std::nullopt;
    }
}

}  // namespace detail

class Loader {
public:
    Loader(const std::string& mainPath, const FileReader& read)
        : mainPath_(mainPath), read_(read), base_(detail::folderOf(mainPath)) {}

    Instrument run() {
        Instrument out;
        auto text = read_(mainPath_);
        if (!text) {
            report_.add(ReportKind::MissingFile, mainPath_, "", "", {mainPath_, 0});
            out.report = report_.entries;
            return out;
        }
        ok_ = true;
        includeStack_.push_back(mainPath_);  // so a cycle back to the main file is caught
        lexFile(mainPath_, *text);
        closeRegion();
        out.ok = ok_;
        out.regions = std::move(regions_);
        out.report = report_.entries;
        return out;
    }

private:
    enum class Level { None, Control, Global, Master, Group, Region, Skipped };

    // --- lexing -------------------------------------------------------------

    void lexFile(const std::string& file, const std::string& text) {
        detail::Source src{file, text};
        while (ok_ && !src.atEnd()) {
            char c = src.peek();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') { src.advance(); continue; }
            if (c == '/' && (src.peek(1) == '/' || src.peek(1) == '*')) { skipComment(src); continue; }
            if (c == '<') { lexHeader(src); continue; }
            if (c == '#') { lexDirective(src); continue; }
            lexOpcode(src);
        }
    }

    void skipComment(detail::Source& src) {
        int startLine = src.line;
        if (src.peek(1) == '/') {
            while (!src.atEnd() && src.peek() != '\n') src.advance();
            return;
        }
        src.advance(); src.advance();
        while (!src.atEnd()) {
            if (src.peek() == '*' && src.peek(1) == '/') { src.advance(); src.advance(); return; }
            src.advance();
        }
        fatal("/*", "", {src.file, startLine});
    }

    void lexHeader(detail::Source& src) {
        detail::Loc loc{src.file, src.line};
        src.advance();  // '<'
        std::string name;
        while (!src.atEnd() && src.peek() != '>' && src.peek() != '\n') { name += src.peek(); src.advance(); }
        if (src.peek() != '>') { fatal("<" + name, "", loc); return; }
        src.advance();
        openHeader(name, loc);
    }

    // Reads to end of line, stopping at a comment start.
    static std::string restOfLine(detail::Source& src) {
        std::string v;
        while (!src.atEnd() && src.peek() != '\n' &&
               !(src.peek() == '/' && (src.peek(1) == '/' || src.peek(1) == '*'))) {
            v += src.peek(); src.advance();
        }
        return detail::trimRight(v);
    }

    void lexDirective(detail::Source& src) {
        detail::Loc loc{src.file, src.line};
        std::string word;
        while (!src.atEnd() && src.peek() != ' ' && src.peek() != '\t' && src.peek() != '\n') {
            word += src.peek(); src.advance();
        }
        while (src.peek() == ' ' || src.peek() == '\t') src.advance();
        std::string arg = restOfLine(src);
        if (word == "#define") {
            auto sp = arg.find_first_of(" \t");
            if (arg.empty() || arg[0] != '$' || sp == std::string::npos) {
                report_.add(ReportKind::ParseError, "#define", arg, "", loc);
                return;
            }
            std::string value = arg.substr(sp);
            value.erase(0, value.find_first_not_of(" \t"));
            defines_.push_back({arg.substr(0, sp), value});
        } else if (word == "#include") {
            include(arg, loc);
        } else {
            report_.add(ReportKind::ParseError, word, arg, "", loc);
        }
    }

    void include(const std::string& arg, const detail::Loc& loc) {
        if (arg.size() < 2 || arg.front() != '"' || arg.back() != '"') {
            report_.add(ReportKind::ParseError, "#include", arg, "", loc);
            return;
        }
        std::string rel = detail::normalisePath(arg.substr(1, arg.size() - 2));
        std::string path = base_ + rel;   // relative to the main file's folder
        for (const auto& f : includeStack_)
            if (f == path) { fatal("#include", rel, loc); return; }
        auto text = read_(path);
        if (!text) { fatal("#include", rel, loc, ReportKind::MissingFile); return; }
        includeStack_.push_back(path);
        lexFile(path, *text);
        includeStack_.pop_back();
    }

    void lexOpcode(detail::Source& src) {
        detail::Loc loc{src.file, src.line};
        std::string name;
        while (!src.atEnd() && detail::isNameChar(src.peek())) { name += src.peek(); src.advance(); }
        if (name.empty() || src.peek() != '=') {
            // Not an opcode: skip to the next whitespace and report once per file:line.
            std::string junk = name;
            while (!src.atEnd() && src.peek() != ' ' && src.peek() != '\t' && src.peek() != '\n') {
                junk += src.peek(); src.advance();
            }
            report_.add(ReportKind::ParseError, junk, "", "", loc);
            return;
        }
        src.advance();  // '='
        // Value runs until the next `name=` token, a header, a comment, or end of line.
        std::string v;
        while (!src.atEnd() && src.peek() != '\n') {
            char c = src.peek();
            if (c == '/' && (src.peek(1) == '/' || src.peek(1) == '*')) break;
            if ((c == ' ' || c == '\t') && nextIsTokenStart(src)) break;
            v += c; src.advance();
        }
        addOpcode({substitute(name), substitute(detail::trimRight(v)), loc});
    }

    // After whitespace at src.pos: does a header or `name=` follow?
    static bool nextIsTokenStart(const detail::Source& src) {
        std::size_t k = 0;
        while (src.peek(k) == ' ' || src.peek(k) == '\t') ++k;
        char c = src.peek(k);
        if (c == '<') return true;
        std::size_t n = k;
        while (detail::isNameChar(src.peek(n))) ++n;
        return n > k && src.peek(n) == '=';
    }

    std::string substitute(std::string s) const {
        // Longest names first so $AB is not clobbered by $A.
        auto defs = defines_;
        std::sort(defs.begin(), defs.end(),
                  [](auto& a, auto& b) { return a.first.size() > b.first.size(); });
        for (const auto& [k, v] : defs) {
            std::size_t p = 0;
            while ((p = s.find(k, p)) != std::string::npos) { s.replace(p, k.size(), v); p += v.size(); }
        }
        return s;
    }

    // --- headers and inheritance ---------------------------------------------

    void openHeader(const std::string& name, const detail::Loc& loc) {
        closeRegion();
        if (name == "control") { level_ = Level::Control; }
        else if (name == "global") { level_ = Level::Global; global_.clear(); master_.clear(); group_.clear(); }
        else if (name == "master") { level_ = Level::Master; master_.clear(); group_.clear(); }
        else if (name == "group") { level_ = Level::Group; group_.clear(); }
        else if (name == "region") { level_ = Level::Region; region_.clear(); regionLoc_ = loc; }
        else { level_ = Level::Skipped; report_.add(ReportKind::UnsupportedHeader, name, "", "", loc); }
    }

    void addOpcode(const detail::Op& op) {
        switch (level_) {
            case Level::Control:
                if (op.name == "default_path") defaultPath_ = detail::normalisePath(op.value);
                else report_.add(ReportKind::UnsupportedOpcode, op.name, op.value, "", op.loc);
                break;
            case Level::Global: global_.push_back(op); break;
            case Level::Master: master_.push_back(op); break;
            case Level::Group: group_.push_back(op); break;
            case Level::Region: region_.push_back(op); break;
            case Level::Skipped: break;
            case Level::None:
                report_.add(ReportKind::ParseError, op.name, op.value, "", op.loc);
                break;
        }
    }

    void closeRegion() {
        if (level_ != Level::Region) return;
        Region r;
        r.file = regionLoc_.file;
        r.line = regionLoc_.line;
        for (const auto* list : {&global_, &master_, &group_, &region_})
            for (const auto& op : *list) apply(r, op);
        if (r.generator != Generator::None) dropFrameOpcodes(r);
        regions_.push_back(std::move(r));
        level_ = Level::None;
    }

    // A generator has no frames: offset, end and loops do not apply (SFZ-SUPPORT §5,
    // ours). They are reported and reset; end=-1 still silences the region.
    void dropFrameOpcodes(Region& r) {
        for (const auto* list : {&global_, &master_, &group_, &region_})
            for (const auto& op : *list) {
                const auto& n = op.name;
                if (n == "end" && op.value == "-1") continue;
                const char* canon = n == "offset" ? "offset" : n == "end" ? "end"
                                  : (n == "loop_mode" || n == "loopmode") ? "loop_mode"
                                  : (n == "loop_start" || n == "loopstart") ? "loop_start"
                                  : (n == "loop_end" || n == "loopend") ? "loop_end" : nullptr;
                if (canon) report_.add(ReportKind::UnsupportedOpcode, canon, op.value, "", op.loc);
            }
        r.offset = 0;
        r.end.reset();
        r.loopMode.reset();
        r.loopStart.reset();
        r.loopEnd.reset();
    }

    // --- opcode translation --------------------------------------------------

    void apply(Region& r, const detail::Op& op) {
        const auto& n = op.name;
        if (n == "sample") return applySample(r, op);
        if (n == "key") {
            if (op.value == "-1") { r.keyTriggered = false; return; }
            if (auto k = key(op)) { r.lokey = r.hikey = r.pitchKeycenter = *k; }
            return;
        }
        if (n == "lokey" || n == "hikey") {
            if (op.value == "-1") { r.keyTriggered = false; return; }
            if (auto k = key(op)) (n == "lokey" ? r.lokey : r.hikey) = *k;
            return;
        }
        if (n == "pitch_keycenter") {
            if (op.value == "sample") { r.keycenterFromSample = true; return; }
            if (auto k = key(op)) r.pitchKeycenter = *k;
            return;
        }
        if (n == "lovel") { setInt(r.lovel, op, 1, 127); return; }
        if (n == "hivel") { setInt(r.hivel, op, 1, 127); return; }
        if (n == "pitch_keytrack") { setInt(r.pitchKeytrack, op, -1200, 1200); return; }
        if (n == "transpose") { setInt(r.transpose, op, -127, 127); return; }
        if (n == "seq_length" || n == "seq_position") {
            // Outside 1-100 falls back to 1, as sfizz does (SFZ-SUPPORT §3).
            int& out = (n == "seq_length") ? r.seqLength : r.seqPosition;
            auto i = detail::toInt(op.value);
            if (!i) { invalid(op); return; }
            if (*i < 1 || *i > 100) {
                out = 1;
                report_.add(ReportKind::DivergentValue, n, op.value, "1", op.loc);
                return;
            }
            out = static_cast<int>(*i);
            return;
        }
        if (n == "tune") {
            // SFZ v1: integer -100..100. ARIA: about +-2400 and floats (extension).
            float t = 0;
            if (!setFloat(t, op, -2400, 2400)) return;
            if (std::fabs(t) > 100 || t != std::floor(t))
                report_.add(ReportKind::ExtensionValue, n, op.value, "", op.loc);
            r.tune = t;
            return;
        }
        if (n == "trigger") {
            if (op.value == "attack") r.trigger = Trigger::Attack;
            else if (op.value == "release") r.trigger = Trigger::Release;
            else if (op.value == "first" || op.value == "legato" || op.value == "release_key") {
                r.plays = false;   // deferred (SFZ-SUPPORT §6): not played rather than mis-triggered
                report_.add(ReportKind::UnsupportedOpcode, n, op.value, "", op.loc);
            } else invalid(op);
            return;
        }
        if (n == "offset") { setU64(r.offset, op); return; }
        if (n == "end") {
            if (op.value == "-1") { r.plays = false; return; }
            if (op.value == "0") {   // undefined in the reference: whole sample
                r.end.reset();
                report_.add(ReportKind::DivergentValue, n, op.value, "whole sample", op.loc);
                return;
            }
            std::uint64_t e = 0;
            if (setU64(e, op)) r.end = e;
            return;
        }
        if (n == "loop_mode" || n == "loopmode") {
            const std::string& v = op.value;
            if (v == "no_loop") r.loopMode = LoopMode::NoLoop;
            else if (v == "one_shot") r.loopMode = LoopMode::OneShot;
            else if (v == "loop_continuous") r.loopMode = LoopMode::LoopContinuous;
            else if (v == "loop_sustain") r.loopMode = LoopMode::LoopSustain;
            else invalid(op);
            return;
        }
        if (n == "loop_start" || n == "loopstart") {
            std::uint64_t x = 0;
            if (setU64(x, op)) r.loopStart = x;
            return;
        }
        if (n == "loop_end" || n == "loopend") {
            std::uint64_t x = 0;
            if (setU64(x, op)) r.loopEnd = x;
            return;
        }
        if (n == "volume") {
            // Above +6 dB is accepted as an extension; below -144 is clamped.
            float v = 0;
            if (!setFloat(v, op, -144, 1e9f)) return;
            if (v > 6) report_.add(ReportKind::ExtensionValue, n, op.value, "", op.loc);
            r.volume = v;
            return;
        }
        if (n == "pan") { setFloat(r.pan, op, -100, 100); return; }
        if (n == "amp_veltrack") { setFloat(r.ampVeltrack, op, -100, 100); return; }
        if (n == "ampeg_attack") { setFloat(r.ampegAttack, op, 0, 100); return; }
        if (n == "ampeg_decay") { setFloat(r.ampegDecay, op, 0, 100); return; }
        if (n == "ampeg_sustain") { setFloat(r.ampegSustain, op, 0, 100); return; }
        if (n == "ampeg_release") { setFloat(r.ampegRelease, op, 0, 100); return; }
        if (n == "fil_type" || n == "filtype") {
            static const std::pair<const char*, FilterType> v1[] = {
                {"lpf_1p", FilterType::Lpf1p}, {"hpf_1p", FilterType::Hpf1p},
                {"lpf_2p", FilterType::Lpf2p}, {"hpf_2p", FilterType::Hpf2p},
                {"bpf_2p", FilterType::Bpf2p}, {"brf_2p", FilterType::Brf2p}};
            for (const auto& [name, t] : v1)
                if (op.value == name) { r.filType = t; return; }
            // SFZ v2 / ARIA types (/opcodes/fil_type/): deferred, fall back to lpf_2p.
            static const char* later[] = {"bpf_1p", "brf_1p", "apf_1p", "lpf_2p_sv", "hpf_2p_sv",
                                          "bpf_2p_sv", "brf_2p_sv", "pkf_2p", "lpf_4p", "hpf_4p",
                                          "lpf_6p", "hpf_6p", "comb", "pink", "lsh", "hsh", "peq"};
            for (const char* name : later)
                if (op.value == name) {
                    r.filType = FilterType::Lpf2p;
                    report_.add(ReportKind::UnsupportedOpcode, n, op.value, "lpf_2p", op.loc);
                    return;
                }
            invalid(op);
            return;
        }
        if (n == "cutoff") {
            float c = 0;
            if (!setFloat(c, op)) return;
            if (c < 0) { invalid(op); return; }
            if (c == 0) {   // players differ (/opcodes/cutoff/): treat as no filter
                r.cutoff.reset();
                report_.add(ReportKind::DivergentValue, n, op.value, "no filter", op.loc);
                return;
            }
            r.cutoff = c;
            return;
        }
        if (n == "resonance") { setFloat(r.resonance, op, 0, 40); return; }
        report_.add(ReportKind::UnsupportedOpcode, n, op.value, "", op.loc);
    }

    void applySample(Region& r, const detail::Op& op) {
        std::string v = detail::normalisePath(op.value);
        if (!v.empty() && v[0] == '*') {
            r.sample = v;
            r.generator = Generator::None;
            if (v == "*sine") r.generator = Generator::Sine;
            else if (v == "*saw") r.generator = Generator::Saw;
            else if (v == "*square") r.generator = Generator::Square;
            else if (v == "*triangle" || v == "*tri") r.generator = Generator::Triangle;
            else if (v == "*noise") r.generator = Generator::Noise;
            else if (v != "*silence") {
                r.plays = false;
                report_.add(ReportKind::UnsupportedOpcode, "sample", op.value, "", op.loc);
            }
            return;
        }
        r.generator = Generator::None;
        bool absolute = (!v.empty() && v[0] == '/') ||
                        (v.size() > 1 && v[1] == ':');  // drive letter, e.g. C:/
        if (absolute) {
            r.sample.clear();
            r.plays = false;
            report_.add(ReportKind::RejectedPath, "sample", op.value, "", op.loc);
            return;
        }
        r.sample = defaultPath_ + v;
    }

    std::optional<int> key(const detail::Op& op) {
        if (auto i = detail::toInt(op.value))
            return static_cast<int>(clampReport(*i, 0, 127, op));
        if (auto n = noteNumber(op.value)) return *n;
        invalid(op);
        return std::nullopt;
    }

    bool setInt(int& out, const detail::Op& op, long long lo, long long hi) {
        auto i = detail::toInt(op.value);
        if (!i) { invalid(op); return false; }
        out = static_cast<int>(clampReport(*i, lo, hi, op));
        return true;
    }

    long long clampReport(long long v, long long lo, long long hi, const detail::Op& op) {
        if (v >= lo && v <= hi) return v;
        long long c = v < lo ? lo : hi;
        report_.add(ReportKind::OutOfRange, op.name, op.value, std::to_string(c), op.loc);
        return c;
    }

    bool setU64(std::uint64_t& out, const detail::Op& op) {
        auto i = detail::toInt(op.value);
        if (!i || *i < 0) { invalid(op); return false; }
        out = static_cast<std::uint64_t>(*i);
        return true;
    }

    bool setFloat(float& out, const detail::Op& op,
                  float lo = -std::numeric_limits<float>::max(),
                  float hi = std::numeric_limits<float>::max()) {
        auto f = detail::toFloat(op.value);
        if (!f) { invalid(op); return false; }
        float v = *f;
        if (v < lo || v > hi) {
            v = v < lo ? lo : hi;
            char buf[32];
            std::snprintf(buf, sizeof buf, "%g", static_cast<double>(v));
            report_.add(ReportKind::OutOfRange, op.name, op.value, buf, op.loc);
        }
        out = v;
        return true;
    }

    void invalid(const detail::Op& op) {
        report_.add(ReportKind::InvalidValue, op.name, op.value, "", op.loc);
    }

    void fatal(const std::string& what, const std::string& value, const detail::Loc& loc,
               ReportKind kind = ReportKind::ParseError) {
        report_.add(kind, what, value, "", loc);
        ok_ = false;
    }

    std::string mainPath_;
    const FileReader& read_;
    std::string base_;
    bool ok_ = false;
    detail::Report report_;
    Level level_ = Level::None;
    std::vector<detail::Op> global_, master_, group_, region_;
    detail::Loc regionLoc_;
    std::string defaultPath_;
    std::vector<std::pair<std::string, std::string>> defines_;
    std::vector<std::string> includeStack_;
    std::vector<Region> regions_;
};

// mainPath is the .sfz file; #include paths resolve against its folder.
inline Instrument load(const std::string& mainPath, const FileReader& read) {
    return Loader(mainPath, read).run();
}

// Convenience for a single in-memory file with no includes.
inline Instrument parse(const std::string& text, const std::string& name = "memory.sfz") {
    return load(name, [&](const std::string& p) -> std::optional<std::string> {
        if (p == name) return text;
        return std::nullopt;
    });
}

// Returns a file's bytes, or nullopt if it does not exist.
using BytesReader = std::function<std::optional<std::vector<std::uint8_t>>(const std::string& path)>;

// Decodes each region's sample (paths relative to mainPath's folder) and applies
// file metadata: loops and root key (SFZ-SUPPORT §4). Adds report entries.
inline void resolveSamples(Instrument& in, const std::string& mainPath, const BytesReader& read) {
    detail::Report report;
    report.entries = std::move(in.report);
    const std::string base = detail::folderOf(mainPath);
    std::vector<std::pair<std::string, ReportKind>> failed;   // missing or undecodable paths

    for (auto& r : in.regions) {
        if (!r.plays || r.sample.empty() || r.sample[0] == '*') continue;
        const std::string path = base + r.sample;
        const detail::Loc loc{r.file, r.line};

        int index = -1;
        for (std::size_t i = 0; i < in.samplePaths.size(); ++i)
            if (in.samplePaths[i] == path) index = static_cast<int>(i);
        const ReportKind* knownBad = nullptr;
        for (const auto& f : failed)
            if (f.first == path) knownBad = &f.second;
        if (index < 0 && !knownBad) {
            auto data = read(path);
            if (!data) {
                report.add(ReportKind::MissingFile, "sample", r.sample, "", loc);
                failed.push_back({path, ReportKind::MissingFile});
                r.plays = false;
                continue;
            }
            auto decoded = sample::decodeWav(*data);
            if (!decoded) {
                report.add(ReportKind::InvalidValue, "sample", r.sample, "", loc);
                failed.push_back({path, ReportKind::InvalidValue});
                r.plays = false;
                continue;
            }
            in.samples.push_back(std::move(*decoded));
            in.samplePaths.push_back(path);
            index = static_cast<int>(in.samples.size() - 1);
        } else if (index < 0) {
            report.add(*knownBad, "sample", r.sample, "", loc);   // same failure, counted again
            r.plays = false;
            continue;
        }
        r.sampleIndex = index;
        const sample::SampleData& s = in.samples[static_cast<std::size_t>(index)];

        // Loops: the file's first loop, forward only (SFZ-SUPPORT §4).
        const sample::Loop* fileLoop = nullptr;
        if (!s.loops.empty()) {
            if (s.loops.front().type == sample::LoopType::Forward) fileLoop = &s.loops.front();
            else report.add(ReportKind::IgnoredMetadata, "smpl loop", r.sample, "", loc);
        }
        if (!r.loopMode) r.loopMode = fileLoop ? LoopMode::LoopContinuous : LoopMode::NoLoop;
        if (fileLoop && !r.loopStart) r.loopStart = fileLoop->start;
        if (fileLoop && !r.loopEnd) r.loopEnd = fileLoop->end;

        if (r.keycenterFromSample) {
            if (s.rootKey) r.pitchKeycenter = *s.rootKey;
            else {
                r.pitchKeycenter = 60;
                report.add(ReportKind::DivergentValue, "pitch_keycenter", "sample", "60", loc);
            }
        }

        // Frame positions must lie inside the sample.
        if (s.frames > 0) {
            const std::uint64_t last = s.frames - 1;
            auto clampFrame = [&](std::uint64_t& v, const char* opcode) {
                if (v <= last) return;
                report.add(ReportKind::OutOfRange, opcode, std::to_string(v), std::to_string(last), loc);
                v = last;
            };
            clampFrame(r.offset, "offset");
            if (r.end) clampFrame(*r.end, "end");
            if (r.loopStart) clampFrame(*r.loopStart, "loop_start");
            if (r.loopEnd) clampFrame(*r.loopEnd, "loop_end");
        }
    }
    in.report = std::move(report.entries);
}

}  // namespace chromawave::sfz
