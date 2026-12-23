#!/usr/bin/env bash
# Syntax/declaration check of the PSP-facing sources (src/*.c) with the HOST gcc, -fsyntax-only (nothing is built or
# linked), against the REAL PSPSDK headers. Catches implicit declarations, wrong prototypes, missing includes.
# usage: tools/host/syntaxcheck.sh /path/to/pspsdk/src [extra include dirs: intraFont, me-core-mapper, ...]
#        (the 'src' dir of the pspsdk tree, e.g. from hb_stuff/pspsdk.zip,
#        or $(psp-config --pspsdk-path)/include if you only have the installed SDK)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; SDK="${1:?usage: syntaxcheck.sh PSPSDK_SRC_OR_INCLUDE_DIR}"
INC=$(find "$SDK" -name '*.h' -printf '%h\n' | sort -u | sed 's/^/-I/' | tr '\n' ' ')
for d in "${@:2}"; do INC+=" -I$d"; done
rc=0
for f in "$ROOT"/src/*.c; do
  out=$(gcc -fsyntax-only -Wall -Wextra -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast -Werror=implicit-function-declaration \
        -D__PSP__ -DLOG=1 -I"$ROOT/src" -I"$ROOT/third_party/me-mist" $INC -I"$("$ROOT/tools/host/miniz.sh")" "$f" 2>&1) || rc=1
  [[ -n "$out" ]] && { echo "== $(basename "$f")"; echo "$out"; }
done
[[ $rc -eq 0 ]] && echo "[syntaxcheck] OK: all src/*.c parse cleanly against the SDK headers"
exit $rc
