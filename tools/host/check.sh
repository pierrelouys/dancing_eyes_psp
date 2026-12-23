#!/usr/bin/env bash
# check.sh - every host-side check in one run (gcc + python3 on the PC, no PSP toolchain).
# usage: tools/host/check.sh   (from anywhere; needs numpy, and network once to fetch the miniz source)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
CC="gcc -O1 -g -fsanitize=address,undefined -Isrc"
MZ="$(bash tools/host/miniz.sh)"
run() { echo "== $1"; shift; "$@"; }

run reloc        bash tools/host/reloc_test.sh
run devwin       python3 tools/host/devwin_test.py
run plancheck    python3 tools/host/plancheck.py
$CC -o "$T/printf" tools/host/printf_test.c src/bios_printf.c
run printf       "$T/printf"
$CC -I"$MZ" -o "$T/progread" tools/host/progread_test.c src/rom.c src/rom_codec.c "$MZ"/miniz*.c
run progread     env ASAN_OPTIONS=detect_leaks=0 "$T/progread" rom/danceyes.zip
run vfpu_split   python3 tools/vfpu_split_check.py
echo "all host checks passed"
