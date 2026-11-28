#!/usr/bin/env bash
# WP-9: build core + engine, run every test binary, and enforce the baselines.
#
# The baselines below are the "Definition of done" table in CLAUDE.md. A count
# that changes (up or down) fails the check: adding checks is fine, but the
# table here and in CLAUDE.md must be updated in the same change, so a silently
# dropped test cannot hide behind "0 failures".
#
# Usage: tools/check.sh            (build dirs: core/build, engine/build)
#        BUILD_DIR=ci tools/check.sh   (use core/ci, engine/ci instead)
# Exit status: 0 if everything matches, 1 otherwise.
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-build}"
BUILD_TYPE="${BUILD_TYPE:-Release}"
JOBS="${JOBS:-$( (sysctl -n hw.ncpu || nproc) 2>/dev/null || echo 2)}"

# binary-dir  binary  expected-checks   (failures must always be 0)
BASELINES="
core   test_core     45
core   test_harmony  143
core   test_json     82
core   test_profile  222
engine test_engine   231
engine test_voices   84
engine test_preset   133
engine test_osc      82
engine test_fallback 52
engine test_character 107
app    test_bridge   49
"

failed=0
pass() { printf '  ok    %s\n' "$1"; }
fail() { printf '  FAIL  %s\n' "$1"; failed=1; }

build() {
    local name="$1" dir="$ROOT/$1"; shift
    local out="$dir/$BUILD_DIR"
    [ "$name" = app ] && out="$dir/$BUILD_DIR-tests"   # app/build is the full plugin build
    echo "== build $name ($BUILD_TYPE)"
    if ! cmake -S "$dir" -B "$out" -DCMAKE_BUILD_TYPE="$BUILD_TYPE" "$@" >/dev/null; then
        fail "configure $name"; return 1
    fi
    if ! cmake --build "$out" -j "$JOBS" >/dev/null; then
        # Re-run serially so the error is readable.
        cmake --build "$out" -j 1
        fail "build $name"; return 1
    fi
    pass "build $name"
}

build core || true
build engine || true
# The app's bridge tests only: the full plugin build downloads SDKs (CLAUDE.md).
build app -DCHROMAWAVE_APP_TESTS_ONLY=ON || true

echo "== tests"
while read -r dir bin expected; do
    [ -z "$dir" ] && continue
    exe="$ROOT/$dir/$BUILD_DIR/$bin"
    [ "$dir" = app ] && exe="$ROOT/app/$BUILD_DIR-tests/$bin"
    if [ ! -x "$exe" ]; then fail "$bin: not built"; continue; fi
    out="$(cd "$ROOT/$dir" && "$exe" 2>&1)"; status=$?
    summary="$(printf '%s\n' "$out" | grep -E '^[0-9]+ checks, [0-9]+ failures$' | tail -1)"
    want="$expected checks, 0 failures"
    if [ "$status" -ne 0 ] || [ "$summary" != "$want" ]; then
        printf '%s\n' "$out" | grep -E 'FAIL|fail' | head -20
        fail "$bin: got '${summary:-no summary}' (exit $status), want '$want'"
    else
        pass "$bin: $summary"
    fi
done <<EOF
$BASELINES
EOF

echo "== replay baselines"
REPLAY="$ROOT/core/$BUILD_DIR/chromawave_replay"
# The summary line goes to stderr and the per-event lines to stdout; read them
# separately so the two streams cannot interleave.
replay() { (cd "$ROOT/core" && "$REPLAY" "../captures/$1" --device "$2" 2>/dev/null); }
summary() { (cd "$ROOT/core" && "$REPLAY" "../captures/$1" --device "$2" 2>&1 >/dev/null); }

if [ ! -x "$REPLAY" ]; then
    fail "chromawave_replay: not built"
else
    events="$(summary 029_cold_confirm.jsonl lumi)"
    if [ "$events" = '112 midi messages -> 112 canonical events' ]; then
        pass "029 lumi: 112 messages -> 112 events"
    else
        fail "029 lumi: want 112 -> 112, got '$events'"
    fi

    out="$(replay 002_slide_glide.jsonl lumi)"
    events="$(summary 002_slide_glide.jsonl lumi)"
    press="$(printf '%s\n' "$out" | grep -c 'press=')"
    if [ "$events" = '578 midi messages -> 578 canonical events' ] && [ "$press" -eq 562 ]; then
        pass "002 lumi: 578 events, 562 with press="
    else
        fail "002 lumi: want 578 events / 562 press=, got '$events' / $press press="
    fi

    out="$(replay 034_orchid_bidir.jsonl orchid)"
    events="$(summary 034_orchid_bidir.jsonl orchid)"
    offs="$(printf '%s\n' "$out" | grep -c '^off ')"
    bad_offs="$(printf '%s\n' "$out" | grep '^off ' | grep -c 'id=-')"
    lifts="$(printf '%s\n' "$out" | grep -c 'lift=')"
    # 6 note-offs in 034 (all 8n nn 00): without them "every note-off id >= 0" would pass
    # vacuously. The Orchid declares lift NONE, so no event may carry lift (ADR 005).
    if [ "$events" = '18 midi messages -> 18 canonical events' ] && [ "$offs" -eq 6 ] && [ "$bad_offs" -eq 0 ] && [ "$lifts" -eq 0 ]; then
        pass "034 orchid: 18 events, all 6 note-offs have id >= 0, none with lift"
    else
        fail "034 orchid: want 18 events / 6 note-offs / 0 negative ids / 0 lift, got '$events' / $offs / $bad_offs / $lifts"
    fi
fi

echo "== no identifying information (CLAUDE.md)"
# Absolute home paths and email addresses in tracked files. Vendored third-party
# headers keep their authors' addresses; "/Users/me/" is a test fixture.
cd "$ROOT"
paths="$(git grep -n -I -E '/(Users|home)/[A-Za-z0-9._-]+' -- ':!*/third_party/*' | grep -v '/Users/me/')"
emails="$(git grep -n -I -E '[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}' \
          -- ':!*/third_party/*' ':!archive/SHA256SUMS.txt' | grep -v -E '@[0-9]+x\.')"
if [ -n "$paths$emails" ]; then
    printf '%s\n' "$paths" "$emails" | sed '/^$/d' | head -20
    fail "identifying information in tracked files"
else
    pass "no home paths or email addresses in tracked files"
fi

echo
if [ "$failed" -ne 0 ]; then
    echo "check: FAILED"
    exit 1
fi
echo "check: all baselines match"
