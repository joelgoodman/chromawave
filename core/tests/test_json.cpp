// Strict JSON reader over vendored jsmn (core/include/chromawave/json.hpp).
// Expected values are from RFC 8259: what it accepts and rejects.

#include <cstdio>
#include <string>

#include "chromawave/json.hpp"

using namespace chromawave;

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++checks;                                                            \
        if (!(cond)) {                                                       \
            ++failures;                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

static bool ok(const char* text) { return json::parse(text).value.has_value(); }

static void testRejects() {
    // jsmn alone accepts every one of these (probed on the pinned commit).
    const char* bad[] = {
        "[1,]", "[1 2]", "{\"a\":1,}", "[,1]", "{\"a\":1 \"b\":2}", "{\"a\":}", "{\"a\"}",
        "[1:2]", "[\"x\"\"y\"]", "[01]", "[1.]", "[-inf]", "[tru]", "[nul]", "[.5]",
        "[1e]", "[+1]", "[\"a\\x\"]", "{1:2}", "[1}", "1 2", "", "   ", "[\"tab\there\"]",
        "{\"a\":1,\"a\":2}",   // duplicate keys (ours)
        "[\"\\ud800\"]",       // lone surrogate
    };
    for (const char* t : bad) {
        auto r = json::parse(t);
        if (r.value) std::printf("  accepted: %s\n", t);
        CHECK(!r.value && !r.error.empty());
    }
    std::string deep(65, '[');
    deep += std::string(65, ']');
    CHECK(!ok(deep.c_str()));                    // depth limit 64 (ours)
}

static void testAccepts() {
    CHECK(ok("0"));
    CHECK(ok("-0.5e+3"));
    CHECK(ok("\"x\""));
    CHECK(ok(" [ ] "));
    CHECK(ok("{}"));
    CHECK(ok("[true,false,null]"));
    CHECK(ok("{ \"a\" : [ 1 , { \"b\" : null } ] }\n"));
}

static void testValues() {
    auto r = json::parse(R"({"n": -12.5e1, "s": "a\"b\\c\/d\n\u00e9\ud83c\udfb9", "b": true,
                             "z": null, "arr": [1, "two", [3]], "o": {"k": 0}})");
    CHECK(r.value.has_value());
    if (!r.value) return;
    const json::Value& v = *r.value;
    CHECK(v.isObject() && v.members.size() == 6);
    CHECK(v.members[0].first == "n" && v.members[5].first == "o");   // file order kept
    CHECK(v.get("n") && v.get("n")->isNumber() && v.get("n")->number == -125.0);
    CHECK(v.get("s") && v.get("s")->string == "a\"b\\c/d\n\xC3\xA9\xF0\x9F\x8E\xB9");
    CHECK(v.get("b") && v.get("b")->isBool() && v.get("b")->boolean);
    CHECK(v.get("z") && v.get("z")->isNull());
    CHECK(v.get("missing") == nullptr);
    const json::Value* arr = v.get("arr");
    CHECK(arr && arr->isArray() && arr->items.size() == 3);
    if (arr && arr->items.size() == 3) {
        CHECK(arr->items[0].number == 1.0);
        CHECK(arr->items[1].string == "two");
        CHECK(arr->items[2].isArray() && arr->items[2].items[0].number == 3.0);
    }
    CHECK(v.get("o") && v.get("o")->get("k") && v.get("o")->get("k")->number == 0.0);
}

static void testErrorPosition() {
    auto r = json::parse("{\n  \"a\": 1,\n  \"b\": tru\n}");
    CHECK(!r.value);
    CHECK(r.line == 3);
}

int main() {
    testRejects();
    testAccepts();
    testValues();
    testErrorPosition();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
