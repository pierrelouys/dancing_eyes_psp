#!/usr/bin/env bash
# build.sh - build the PSP game and assemble a ready-to-copy folder.
#   ./build.sh          build src/ (EBOOT.PBP) and assemble danceyes_YYYYMMDD/ at the project root (EBOOT.PBP + danceyes.zip)
#   ./build.sh release  clean rebuild for sharing: no logging, no profiling (ignores LOG_*/PROF*), assembles danceyes_release_YYYYMMDD/
#                       with EBOOT.PBP, danceyes.zip and README.md
#   ./build.sh clean    remove build products and danceyes_*/
# Env: PSPDEV=/path/to/pspdev (auto-detected if unset)  JOBS=N (default: nproc)  DE_ROM=/path/to/danceyes.zip
#      LOG_NORMAL=0|1  all logging in this build (default 1)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 1)}"
ROM_ZIP="${DE_ROM:-$ROOT/rom/danceyes.zip}"
DIST="$ROOT/danceyes_$(date +%Y%m%d)"
die() { echo "build.sh: $*" >&2; exit 1; }

RELEASE=0
case "${1:-}" in
  ""|clean) ;;
  release) RELEASE=1; DIST="$ROOT/danceyes_release_$(date +%Y%m%d)" ;;
  *) die "usage: $0 [release|clean]" ;;      # a mistyped "release" must not produce a logging build
esac

if [[ "${1:-}" == "clean" ]]; then
  make -C "$ROOT/src" clean 2>/dev/null || true
  rm -rf "$ROOT"/danceyes_[0-9]* "$ROOT"/danceyes_release_* "$ROOT/src/"*.o "$ROOT/src/"*.elf "$ROOT/src/"*.prx "$ROOT/src/"*.PBP "$ROOT/src/PARAM.SFO" 2>/dev/null || true
  echo "cleaned"; exit 0
fi

# 1. PSP toolchain
if [[ -z "${PSPDEV:-}" ]]; then
  for c in "$HOME/pspdev" /usr/local/pspdev /opt/pspdev; do [[ -d "$c/bin" ]] && { PSPDEV="$c"; break; }; done
fi
[[ -n "${PSPDEV:-}" ]] || die "PSPDEV not set and no pspdev found in ~/pspdev, /usr/local/pspdev or /opt/pspdev"
export PSPDEV; export PATH="$PSPDEV/bin:$PATH"
for t in make psp-gcc psp-config psp-pacman psp-prxgen psp-fixup-imports psp-build-exports xxd python3; do command -v "$t" >/dev/null || die "$t not found (PSPDEV=$PSPDEV)"; done

# 2. miniz (reads the ROM zip), intraFont (HISTORY page) and the ME core tables (sound) - install from psp-packages if missing
for p in miniz libintrafont libmecore; do
  if ! psp-pacman -Q "$p" >/dev/null 2>&1; then
    echo "[build] $p not installed: psp-pacman -Sy $p"
    psp-pacman -Sy --noconfirm "$p" || die "could not install $p"
  fi
done

# 3. build
FLAGS=(LOG="${LOG_NORMAL:-1}")
if (( RELEASE )); then
  FLAGS=(LOG=0 PROF=0 PROF_EXITS=0)
  make -C "$ROOT/src" clean                      # nothing left over from a logging or profiling build
fi
echo "[build] make -j$JOBS ${FLAGS[*]}"
make -C "$ROOT/src" -j"$JOBS" "${FLAGS[@]}"
[[ -s "$ROOT/src/EBOOT.PBP" ]] || die "src/EBOOT.PBP was not produced"

# 4. assemble the folder to copy to the PSP (ms0:/PSP/GAME/<any name>/)
if (( RELEASE )); then
  rm -rf "$DIST"; mkdir -p "$DIST"               # start empty: no logs, caches or ROMs from earlier test runs
  [[ -s "$ROM_ZIP" ]] || die "ROM zip not found: $ROM_ZIP (set DE_ROM=...)"
  cp "$ROOT/src/EBOOT.PBP" "$DIST/EBOOT.PBP"
  cp "$ROM_ZIP" "$DIST/danceyes.zip"
  cp "$ROOT/README.md" "$DIST/README.md"
  echo "[build] release done: $DIST"; ls -l "$DIST"
  exit 0
fi
[[ -s "$ROM_ZIP" ]] || die "ROM zip not found: $ROM_ZIP (set DE_ROM=...)"
mkdir -p "$DIST"
cp -f "$ROOT/src/EBOOT.PBP" "$DIST/EBOOT.PBP"
cmp -s "$ROM_ZIP" "$DIST/danceyes.zip" 2>/dev/null || cp -f "$ROM_ZIP" "$DIST/danceyes.zip"
echo "[build] done: $DIST"; ls -l "$DIST"
