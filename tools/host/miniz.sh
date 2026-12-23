#!/usr/bin/env bash
# Prints the directory of the miniz source the host tests compile, fetching it once.  Kept outside the project.
# (The PSP build links the psp-packages miniz.)
set -euo pipefail
D="${MINIZ_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/danceyes-miniz-3.1.2}"
if [[ ! -f "$D/miniz.c" ]]; then
  echo "[host] fetching miniz 3.1.2 source" >&2
  T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
  curl -fsSL https://codeload.github.com/richgel999/miniz/tar.gz/refs/tags/3.1.2 | tar xz -C "$T"
  mkdir -p "$D"; cp "$T"/miniz-3.1.2/miniz*.[ch] "$D/"; echo '#define MINIZ_EXPORT' > "$D/miniz_export.h"
fi
echo "$D"
