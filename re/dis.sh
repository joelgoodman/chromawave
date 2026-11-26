#!/bin/bash
# dis.sh <start> [stop]  -- addresses in hex, 0x prefix optional
set -e
cd "$(dirname "$0")"
S="$1"; E="$2"
case "$S" in 0x*) ;; *) S="0x$S";; esac
if [ -n "$E" ]; then case "$E" in 0x*) ;; *) E="0x$E";; esac; fi
if [ -z "$E" ]; then
  E=$(nm -arch arm64 -n rhd.bin | awk -v s="$S" '
    { a=strtonum("0x"$1); if (a>strtonum(s)) { printf "0x%016x\n", a; exit } }')
fi
echo "### $S .. $E"
objdump --start-address=$S --stop-address=$E --no-show-raw-insn -d rhd.arm64 | tail -n +6
