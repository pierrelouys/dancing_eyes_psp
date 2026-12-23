#!/usr/bin/env bash
# Build Dancing Eyes (PSP) as a PSPLINK-loadable PRX, stage it with the ROM zip
# on host0:/, and launch it through PSPLINK.
#
#   tools/psplink/run.sh               build, stage, launch
#   tools/psplink/run.sh --build-only  build and stage only
# Env: PROF_PSPLINK=0|1 psp-gprof build (default 1): press L+R to start a capture, L+R again to write it; the report appears in host0:/
#      PROF_EXITS=0|1   with psp-gprof: track returns, so time goes to the running function and game code shows as prof_game_code (default 0)
#      LOG_PSPLINK=0|1  all logging in this build (default 0)
#   PSPDEV=/path/to/pspdev JOBS=4 PSPLINK_PORT=10000 USBHOSTFS_SUDO=auto
#
# The game reads danceyes.zip itself (src/rom.c) from the folder it was started from, which is host0:/ under PSPLINK.
# Nothing is converted on the host: the ROM zip is copied as-is (override the source with DE_ROM=/path/to/danceyes.zip).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd -P)"
MODE="${1:---push}"
PORT="${PSPLINK_PORT:-10000}"
JOBS="${JOBS:-$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)}"
HOST_DIR="${PSPLINK_HOST_DIR:-$ROOT/DE_PSPLINK_$(date +%Y%m%d)}"
TARGET="DancingEyes"   # src/Makefile TARGET
SRC_DIR="$ROOT/src"
ROM_ZIP="${DE_ROM:-$ROOT/rom/danceyes.zip}"
APP_PRX="$TARGET.prx"
APP_ELF="$TARGET.elf"
PROF="${PROF_PSPLINK:-1}"

say()  { printf '\033[1;34m[psplink]\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m[warn]\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31m[error]\033[0m %s\n' "$*" >&2; exit 1; }

# WSL2 USB/IP helper. Keep attach-psp-wsl.ps1 alongside this script.
# shellcheck source=tools/psplink/wsl-usb.sh
source "$SCRIPT_DIR/wsl-usb.sh"

case "$MODE" in
  --run|--push|--build-only) ;;
  *) die "Usage: $0 [--run|--push|--build-only]" ;;
esac
[[ "$PORT" =~ ^[0-9]{1,5}$ ]] && (( PORT >= 1 && PORT <= 65535 )) || die "Invalid PSPLINK_PORT: $PORT"
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || die "Invalid JOBS: $JOBS"

# Resolve PSPDEV without requiring a shell profile edit.
if [[ -z "${PSPDEV:-}" ]]; then
  for candidate in "${HOME:-}/pspdev" "/home/${USER:-}/pspdev" "/usr/local/pspdev" "/opt/pspdev"; do
    if [[ -n "$candidate" && -x "$candidate/bin/psp-gcc" ]]; then
      PSPDEV="$candidate"
      break
    fi
  done
fi
if [[ -z "${PSPDEV:-}" ]]; then
  PSP_TOOL="$(command -v psp-gcc || command -v psp-config || true)"
  if [[ -n "$PSP_TOOL" ]]; then
    PSPDEV="$(cd -- "$(dirname -- "$PSP_TOOL")/.." && pwd -P)"
  fi
fi
if [[ -n "${PSPDEV:-}" && -d "$PSPDEV" ]]; then
  PSPDEV="$(cd -- "$PSPDEV" && pwd -P)"
  export PSPDEV
  export PATH="$PSPDEV/bin:$PATH"
else
  die "Could not find PSPDEV. Set PSPDEV or install it under ~/pspdev, /usr/local/pspdev, or /opt/pspdev."
fi

for tool in make psp-gcc psp-config psp-prxgen psp-fixup-imports; do
  command -v "$tool" >/dev/null 2>&1 || die "$tool not found. Check PSPDEV=$PSPDEV and PATH."
done
[[ "$PROF" != 1 ]] || command -v psp-gprof >/dev/null 2>&1 || die "psp-gprof not found in PSPDEV/bin."

say "Building $TARGET as a PRX with make (BUILD_PRX=1 is set in the Makefile)"
make -C "$SRC_DIR" -j"$JOBS" BUILD_PRX=1 LOG="${LOG_PSPLINK:-0}" PROF="$PROF" PROF_EXITS="${PROF_EXITS:-0}" "$APP_PRX"
if [[ "$PROF" == 1 ]]; then
  CHECK="$(cd "$SRC_DIR" && sh "$ROOT/tools/check_fast_objs.sh")"
  if grep -q FAIL <<<"$CHECK"; then die "$CHECK"; fi
fi

BUILT_ELF=""
for candidate in "$SRC_DIR/$APP_ELF" "$SRC_DIR/$TARGET"; do
  [[ -s "$candidate" ]] && { BUILT_ELF="$candidate"; break; }
done
[[ -n "$BUILT_ELF" ]] || die "Game ELF was not produced in $SRC_DIR"
BUILT_PRX="$SRC_DIR/$APP_PRX"
if [[ ! -s "$BUILT_PRX" ]]; then
  warn "PRX was not produced by the build; running psp-prxgen manually."
  psp-prxgen "$BUILT_ELF" "$BUILT_PRX"
fi
[[ -s "$BUILT_PRX" ]] || die "PSPLINK PRX was not produced: $BUILT_PRX"

# ROM: the game opens danceyes.zip by relative name, so it lives at the top of host0:/ next to the PRX.
[[ -s "$ROM_ZIP" ]] || die "ROM zip not found: $ROM_ZIP (set DE_ROM=/path/to/danceyes.zip)"
mkdir -p "$HOST_DIR"
mv -f "$BUILT_PRX" "$HOST_DIR/$APP_PRX"
mv -f "$BUILT_ELF" "$HOST_DIR/$APP_ELF" # unstripped ELF for PSPLink/GDB symbols
if [[ ! -f "$HOST_DIR/danceyes.zip" ]] || ! cmp -s "$ROM_ZIP" "$HOST_DIR/danceyes.zip"; then cp "$ROM_ZIP" "$HOST_DIR/danceyes.zip"; fi

say "Staged host0:/ files in $HOST_DIR"
ls -lh "$HOST_DIR/$APP_PRX" "$HOST_DIR/$APP_ELF" "$HOST_DIR/danceyes.zip"
if [[ "$MODE" == "--build-only" ]]; then
  say "Build-only requested; staged output is $HOST_DIR"
  exit 0
fi

USBHOSTFS="$(command -v usbhostfs_pc || true)"
PSPSH="$(command -v pspsh || true)"
[[ -n "$USBHOSTFS" ]] || die "usbhostfs_pc not found in PSPDEV/bin or PATH."
[[ -n "$PSPSH" ]] || die "pspsh not found in PSPDEV/bin or PATH."
command -v timeout >/dev/null 2>&1 || die "timeout command not found."
command -v tail >/dev/null 2>&1 || die "tail command not found."

if is_wsl; then ensure_wsl_psp_attached; fi

# Resolve the PSP's USBFS node so sudo is requested only when the current
# user cannot open that exact device. This also works for usbipd's WSL device.
psp_usb_device_node() {
  local sysfs_root="${PSP_USB_SYSFS_ROOT:-/sys/bus/usb/devices}"
  local device_root="${PSP_USB_DEVICE_ROOT:-/dev/bus/usb}"
  local dev vendor product busnum devnum node
  [[ -d "$sysfs_root" ]] || return 1
  for dev in "$sysfs_root"/*; do
    [[ -r "$dev/idVendor" && -r "$dev/idProduct" ]] || continue
    vendor="$(tr '[:upper:]' '[:lower:]' < "$dev/idVendor" | tr -d '[:space:]')"
    product="$(tr '[:upper:]' '[:lower:]' < "$dev/idProduct" | tr -d '[:space:]')"
    [[ "$vendor:$product" == "054c:01c9" ]] || continue
    busnum="$(cat "$dev/busnum" 2>/dev/null || true)"
    devnum="$(cat "$dev/devnum" 2>/dev/null || true)"
    [[ "$busnum" =~ ^[0-9]+$ && "$devnum" =~ ^[0-9]+$ ]] || continue
    node="$(printf '%s/%03d/%03d' "$device_root" "$((10#$busnum))" "$((10#$devnum))")"
    [[ -e "$node" ]] && { printf '%s\n' "$node"; return 0; }
  done
  return 1
}

choose_usbhostfs_privilege() {
  local node=""
  USBHOSTFS_SUDO_ARGS=()

  if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
    say "Already running as root; usbhostfs_pc does not need sudo."
    return 0
  fi

  case "${USBHOSTFS_SUDO:-auto}" in
    auto)
      node="$(psp_usb_device_node || true)"
      [[ -n "$node" ]] || die "PSP USB device 054c:01c9 is not visible in Linux USBFS; cannot start usbhostfs_pc."
      if [[ -r "$node" && -w "$node" ]]; then
        say "PSP USB node $node is accessible; no sudo needed."
        return 0
      fi
      say "PSP USB node $node is not accessible to this user; requesting sudo for usbhostfs_pc."
      ;;
    1|yes|true)
      say "USBHOSTFS_SUDO forces sudo for usbhostfs_pc."
      ;;
    0|no|false)
      say "USBHOSTFS_SUDO disables sudo; using current USB permissions."
      return 0
      ;;
    *)
      die "USBHOSTFS_SUDO must be auto, 0, or 1."
      ;;
  esac

  command -v sudo >/dev/null 2>&1 || die "sudo is required for USB access. Install the udev rule with $SCRIPT_DIR/install-udev-rule.sh or run as root."
  sudo -v
  USBHOSTFS_SUDO_ARGS=(sudo)
}

psp_usb_device_node >/dev/null || die "PSP Type-B USB interface 054c:01c9 is not visible to Linux. On WSL, check usbipd attach; otherwise reconnect the PSP in PSPLINK USB mode."
choose_usbhostfs_privilege

HOSTFS_LOG="$HOST_DIR/usbhostfs.log"

say "Starting usbhostfs_pc on port $PORT (host0:/ = $HOST_DIR)"
( cd "$HOST_DIR" && exec "${USBHOSTFS_SUDO_ARGS[@]}" "$USBHOSTFS" -v -b "$PORT" ) >"$HOSTFS_LOG" 2>&1 &
HOSTFS_PID=$!
TAIL_PID=""
cleanup() {
  restore_tty 2>/dev/null || true
  if [[ -n "$TAIL_PID" ]]; then
    kill "$TAIL_PID" 2>/dev/null || true
    wait "$TAIL_PID" 2>/dev/null || true
  fi
  if [[ -n "${WATCH_PID:-}" ]]; then
    kill "$WATCH_PID" 2>/dev/null || true
    wait "$WATCH_PID" 2>/dev/null || true
  fi
  kill "$HOSTFS_PID" 2>/dev/null || true
  wait "$HOSTFS_PID" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

# one report per capture; the game renames gmon.out into place, so it is complete when visible
gprof_report() {
  [[ -f "$HOST_DIR/gmon.out" ]] || return 0
  local ts; ts="$(date +%H%M%S)"
  mv -f "$HOST_DIR/gmon.out" "$HOST_DIR/gmon_$ts.out" || return 0
  if psp-gprof -b "$HOST_DIR/$APP_ELF" "$HOST_DIR/gmon_$ts.out" > "$HOST_DIR/gprof_$ts.txt"; then
    say "gprof report: $HOST_DIR/gprof_$ts.txt"
    head -n 30 "$HOST_DIR/gprof_$ts.txt"
  else
    warn "psp-gprof failed on $HOST_DIR/gmon_$ts.out"
  fi
}
STTY_SAVED="$(stty -g 2>/dev/null || true)"
restore_tty() { [[ -n "${STTY_SAVED:-}" ]] && stty "$STTY_SAVED" 2>/dev/null || stty sane 2>/dev/null || true; }

say "Waiting for PSPLINK; start PSPLINK on the PSP and connect USB."
CONNECTED=0
for _ in $(seq 1 60); do
  if ! kill -0 "$HOSTFS_PID" 2>/dev/null; then
    cat "$HOSTFS_LOG" >&2 || true
    die "usbhostfs_pc exited before PSPLINK connected."
  fi
  if timeout 3 "$PSPSH" -p "$PORT" -e "modlist" >/dev/null 2>&1; then
    CONNECTED=1
    break
  fi
  sleep 1
done
[[ "$CONNECTED" == 1 ]] || {
  cat "$HOSTFS_LOG" >&2 || true
  die "PSPLINK did not answer on port $PORT. Check USB passthrough and the PSPLINK app."
}

# Relative fopen() paths (danceyes.zip, de_log.txt) resolve against the
# PSPLINK shell's working directory, so point it at host0:/ first.
"$PSPSH" -p "$PORT" -e "cd host0:/" >/dev/null 2>&1 || warn "Could not set the PSPLINK working directory to host0:/."

rm -f "$HOST_DIR/gmon.out" "$HOST_DIR/gmon.tmp"
say "Loading Dancing Eyes through PSPLINK: host0:/$APP_PRX"
LOAD_OUTPUT="$("$PSPSH" -p "$PORT" -e "ldstart host0:/$APP_PRX" 2>&1 || true)"
printf '%s\n' "$LOAD_OUTPUT"
if grep -qiE '(^|[^[:alpha:]])(error|fail(ed|ure)?)([^[:alpha:]]|$)' <<<"$LOAD_OUTPUT"; then
  "$PSPSH" -p "$PORT" -e "modlist" 2>&1 || true
  die "PSPLINK reported a module load failure. See the output above."
fi

say "Launched. Game log (host0:/de_log.txt) streams below; the PSPLINK shell is live under it."
say "Crash: psplink prints the exception here (EPC, registers). Resolve a module offset with tools/psplink/sym.sh <hexoffset>."
say "Useful: help | thlist | modlist | exprint | exit (quits and stops usbhostfs_pc)"
: > "$HOST_DIR/de_log.txt" 2>/dev/null || true
tail -n +1 -F "$HOST_DIR/de_log.txt" 2>/dev/null &
TAIL_PID=$!
if [[ "$PROF" == 1 ]]; then
  say "gprof: press L+R in gameplay to start a capture, L+R again to write it."
  ( while sleep 1; do gprof_report; done ) &
  WATCH_PID=$!
fi
"$PSPSH" -p "$PORT" || true
[[ "$PROF" != 1 ]] || gprof_report
