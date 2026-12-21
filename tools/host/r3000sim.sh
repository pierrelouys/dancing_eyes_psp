#!/usr/bin/env bash
# Builds and runs the host R3000 runner on the relocated game image (host tool only). usage: r3000sim.sh [Minstr]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT"
T="${TMPDIR:-/tmp}/r3000sim.$$"; mkdir -p "$T"; trap 'rm -rf "$T"' EXIT
python3 tools/mkreloc.py gen >/dev/null
gcc -O2 -g -Wall -Isrc -o "$T/sim" tools/host/r3000sim.c src/reloc_apply.c src/image_relocs.c
python3 - "$ROOT" "$T/image.bin" <<'P'
import sys; sys.path.insert(0, sys.argv[1] + '/tools'); import mkreloc
open(sys.argv[2], 'wb').write(mkreloc.load_image())
P
"$T/sim" "$T/image.bin" "${1:-300}"
