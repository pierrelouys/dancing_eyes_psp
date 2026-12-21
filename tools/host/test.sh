#!/usr/bin/env bash
# Builds tools/host/romtest and checks the C loader's output against the Python reference packs, byte for byte.
# usage: tools/host/test.sh   (from anywhere; needs gcc, python3+numpy, and network once to fetch miniz source)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT"
TP="$ROOT/third_party/miniz"
if [[ ! -f "$TP/miniz.c" ]]; then
  echo "[test] fetching miniz 3.1.2 source (host test only; the PSP build uses the psp-packages miniz)"
  mkdir -p "$ROOT/third_party/miniz" && cd "$ROOT/third_party"
  curl -fsSL https://codeload.github.com/richgel999/miniz/tar.gz/refs/tags/3.1.2 | tar xz
  cp miniz-3.1.2/miniz*.[ch] miniz/ && echo '#define MINIZ_EXPORT' > miniz/miniz_export.h && rm -rf miniz-3.1.2
  cd "$ROOT"
fi
make -C tools/host -j"$(nproc)" romtest
OUT="$(mktemp -d)"; trap 'rm -rf "$OUT"' EXIT
mkdir -p "$OUT/c" "$OUT/py" "$OUT/rom"
echo "[test] C loader (reads rom/danceyes.zip directly)"
tools/host/romtest rom/danceyes.zip "$OUT/c"
echo "[test] Python reference (extract -> tools -> mkpak)"
unzip -q rom/danceyes.zip -d "$OUT/rom"
mkdir -p "$OUT/proj/tools" "$OUT/proj/rom" "$OUT/proj/out"
cp tools/*.py "$OUT/proj/tools/"; ln -s "$OUT/rom" "$OUT/proj/rom/raw"; cp rom/danceyes.zip "$OUT/proj/rom/"
( cd "$OUT/proj" && python3 tools/build_out.py . >/dev/null && python3 tools/mkpak.py "$OUT/py" >/dev/null )
for p in UI.DPK ITA.DPK; do
  if cmp -s "$OUT/c/$p" "$OUT/py/$p"; then echo "[test] $p: IDENTICAL ($(stat -c %s "$OUT/c/$p") bytes)"; else echo "[test] $p: DIFFERENT"; cmp "$OUT/c/$p" "$OUT/py/$p" | head -3; exit 1; fi
done
echo "[test] PASS"
