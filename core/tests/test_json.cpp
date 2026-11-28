// Strict JSON reader over vendored jsmn (core/include/chromawave/json.hpp).
// Expected values are from RFC 8259: what it accepts and rejects.

#include <clocale>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

// Bit pattern of a top-level number, or a sentinel when the parse fails.
static constexpr std::uint64_t kRejected = 0xDEADBEEFDEADBEEFull;
static std::uint64_t bits(const char* text) {
    auto r = json::parse(text);
    if (!r.value || !r.value->isNumber()) return kRejected;
    std::uint64_t b;
    std::memcpy(&b, &r.value->number, sizeof b);
    return b;
}

// Number conversion is exact round-to-nearest-even. Expected bit patterns are the
// IEEE 754 binary64 values whose correct rounding is published (0.1, 1e23, DBL_MIN,
// DBL_TRUE_MIN, DBL_MAX, 2^53 + 1, 1 + 2^-53), cross-checked against CPython's
// correctly rounded float(), not taken from this implementation.
static void testNumberRounding() {
    CHECK(bits("0.1") == 0x3FB999999999999Aull);
    CHECK(bits("0.3") == 0x3FD3333333333333ull);
    CHECK(bits("1e23") == 0x44B52D02C7E14AF6ull);                     // breaks naive digit loops
    CHECK(bits("-125.5e-1") == 0xC02919999999999Aull);
    CHECK(bits("2.2250738585072014e-308") == 0x0010000000000000ull);   // DBL_MIN
    CHECK(bits("2.2250738585072011e-308") == 0x000FFFFFFFFFFFFFull);   // largest subnormal
    CHECK(bits("4.9e-324") == 0x0000000000000001ull);                  // DBL_TRUE_MIN
    CHECK(bits("2.4703282292062328e-324") == 0x0000000000000001ull);   // just above half of it
    CHECK(bits("1e-320") == 0x00000000000007E8ull);                    // subnormal
    CHECK(bits("1.7976931348623157e308") == 0x7FEFFFFFFFFFFFFFull);    // DBL_MAX
    CHECK(bits("1.7976931348623158e308") == 0x7FEFFFFFFFFFFFFFull);    // rounds down to it
    // More than 19 significant digits (beyond any 64-bit accumulator).
    CHECK(bits("123456789012345678901234567890") == 0x45F8EE90FF6C373Eull);
    CHECK(bits("9007199254740993") == 0x4340000000000000ull);          // 2^53+1: tie, to even
    CHECK(bits("9007199254740993.0000000000000000001") == 0x4340000000000001ull);
    CHECK(bits("1.00000000000000011102230246251565404236316680908203125") ==
          0x3FF0000000000000ull);                                      // 1 + 2^-53: tie, to even
    CHECK(bits("1.000000000000000111022302462515654042363166809082031250000000000000000000001") ==
          0x3FF0000000000001ull);                                      // just above the tie
    // Exact ties among integers above 2^64 (20 digits, ulp 4096): to even, both ways.
    CHECK(bits("18446744073709553664") == 0x43F0000000000000ull);      // 2^64 + 2048: down
    CHECK(bits("18446744073709557760") == 0x43F0000000000002ull);      // 2^64 + 6144: up
    CHECK(bits("18446744073709553665") == 0x43F0000000000001ull);      // 2^64 + 2049: above tie
}

static void testNumberExponents() {
    CHECK(bits("-0") == 0x8000000000000000ull);                        // negative zero kept
    CHECK(bits("-0.0") == 0x8000000000000000ull);
    CHECK(bits("0e999999") == 0x0000000000000000ull);                  // zero, any exponent
    CHECK(bits("1e00000000000000000023") == 0x44B52D02C7E14AF6ull);   // leading-zero exponent
    CHECK(bits("1E+0023") == 0x44B52D02C7E14AF6ull);
    CHECK(bits("10E-0001") == 0x3FF0000000000000ull);
    // Out of range is an error ("number out of range"), as before: overflow to
    // infinity and a non-zero value that rounds to zero are both rejected.
    CHECK(bits("1.7976931348623159e308") == kRejected);
    CHECK(bits("1e400") == kRejected);
    CHECK(bits("-1e400") == kRejected);
    CHECK(bits("1e-400") == kRejected);
    CHECK(bits("2.4703282292062327e-324") == kRejected);               // just below half of DBL_TRUE_MIN
    auto r = json::parse("[1e999]");
    CHECK(!r.value && r.error == "number out of range");
}

static void testNumberLocale() {
    // Conversion must not follow LC_NUMERIC. Use a decimal-comma locale when the
    // system has one; if none is installed the checks still run in the "C" locale.
    const char* names[] = {"de_DE.UTF-8", "de_DE", "fr_FR.UTF-8", "de_DE.utf8", "fr_FR.utf8"};
    for (const char* n : names)
        if (std::setlocale(LC_NUMERIC, n)) break;
    CHECK(bits("1.5") == 0x3FF8000000000000ull);
    CHECK(bits("0.1") == 0x3FB999999999999Aull);
    std::setlocale(LC_NUMERIC, "C");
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
    testNumberRounding();
    testNumberExponents();
    testNumberLocale();
    testErrorPosition();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
