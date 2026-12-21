#!/usr/bin/env bash
# Host check of the load-time relocation: the C code (src/reloc_apply.c) and the Python reference (tools/mkreloc.py ref)
# must produce byte-identical patched images, for two different base pairs.  Needs gcc, python3.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
python3 tools/mkreloc.py gen >/dev/null
gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -Isrc -o "$T/reloc_test" tools/host/reloc_test.c src/reloc_apply.c src/image_relocs.c
python3 - "$ROOT" "$T/image.bin" <<'P'
import sys; sys.path.insert(0, sys.argv[1] + '/tools'); import mkreloc
open(sys.argv[2], 'wb').write(mkreloc.load_image())
P
for bases in "08a00000 09100000 09500000 09600000 08804000" "0b230000 0b9a0000 0bd00000 0be00000 0880a1c0"; do
  set -- $bases
  "$T/reloc_test" "$T/image.bin" $1 $2 $3 $4 $5 "$T/c.bin"
  python3 tools/mkreloc.py ref "$T/py.bin" $1 $2 $3 $4 $5
  if cmp "$T/c.bin" "$T/py.bin"; then echo "[reloc_test] C == Python for RAM $1 WIN $2 DEV $3 ROM $4 ($(stat -c %s "$T/c.bin") bytes)"; else echo "[reloc_test] FAIL: C and Python differ"; exit 1; fi
done
echo "[reloc_test] PASS"
