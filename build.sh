#!/usr/bin/env bash
# build.sh - build the PSP game and assemble a ready-to-copy folder.
#   ./build.sh          build src/ (EBOOT.PBP) and assemble danceyes_YYYYMMDD/ at the project root (EBOOT.PBP + danceyes.zip)
#   ./build.sh clean    remove build products and danceyes_*/
# Env: PSPDEV=/path/to/pspdev (auto-detected if unset)  JOBS=N (default: nproc)  DE_ROM=/path/to/danceyes.zip
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 1)}"
ROM_ZIP="${DE_ROM:-$ROOT/rom/danceyes.zip}"
DIST="$ROOT/danceyes_$(date +%Y%m%d)"
die() { echo "build.sh: $*" >&2; exit 1; }

if [[ "${1:-}" == "clean" ]]; then
  make -C "$ROOT/src" clean 2>/dev/null || true
  rm -rf "$ROOT"/danceyes_[0-9]* "$ROOT/src/"*.o "$ROOT/src/"*.elf "$ROOT/src/"*.prx "$ROOT/src/"*.PBP "$ROOT/src/PARAM.SFO" 2>/dev/null || true
  echo "cleaned"; exit 0
fi

# 1. PSP toolchain
if [[ -z "${PSPDEV:-}" ]]; then
  for c in "$HOME/pspdev" /usr/local/pspdev /opt/pspdev; do [[ -d "$c/bin" ]] && { PSPDEV="$c"; break; }; done
fi
[[ -n "${PSPDEV:-}" ]] || die "PSPDEV not set and no pspdev found in ~/pspdev, /usr/local/pspdev or /opt/pspdev"
export PSPDEV; export PATH="$PSPDEV/bin:$PATH"
for t in make psp-gcc psp-config psp-pacman psp-prxgen psp-fixup-imports psp-build-exports xxd; do command -v "$t" >/dev/null || die "$t not found (PSPDEV=$PSPDEV)"; done

# 2. miniz (reads the ROM zip) - install from psp-packages if missing
if ! psp-pacman -Q miniz >/dev/null 2>&1; then
  echo "[build] miniz not installed: psp-pacman -Sy miniz"
  psp-pacman -Sy --noconfirm miniz || die "could not install miniz"
fi

# 3. build
echo "[build] make -j$JOBS"
make -C "$ROOT/src" -j"$JOBS"
[[ -s "$ROOT/src/EBOOT.PBP" ]] || die "src/EBOOT.PBP was not produced"

# 4. assemble the folder to copy to the PSP (ms0:/PSP/GAME/<any name>/)
[[ -s "$ROM_ZIP" ]] || die "ROM zip not found: $ROM_ZIP (set DE_ROM=...)"
mkdir -p "$DIST"
cp -f "$ROOT/src/EBOOT.PBP" "$DIST/EBOOT.PBP"
cmp -s "$ROM_ZIP" "$DIST/danceyes.zip" 2>/dev/null || cp -f "$ROM_ZIP" "$DIST/danceyes.zip"
echo "[build] done: $DIST"; ls -l "$DIST"
