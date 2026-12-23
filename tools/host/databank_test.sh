#!/usr/bin/env bash
# Host check of the data-ROM bank loader (src/data_rom.c, rom.c rom_read_range): bank-register value -> 1 MiB window slot must equal
# the interleaved ROM bytes, from the original (deflated) zip and from a zip repacked with stored members.  Needs gcc, python3.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT"; T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
MZ="$(tools/host/miniz.sh)"
gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -Isrc -I"$MZ" -o "$T/t" tools/host/databank_test.c src/data_rom.c src/rom.c src/rom_codec.c "$MZ"/miniz*.c
python3 -I - "$ROOT/rom/danceyes.zip" "$T" <<'P'
import sys, zipfile
src, t = sys.argv[1:3]; z = zipfile.ZipFile(src)
with zipfile.ZipFile(t + '/stored.zip', 'w', zipfile.ZIP_STORED) as o:
    for n in z.namelist(): o.writestr(n, z.read(n))
names = {0: ('ic5', 'ic6'), 1: ('ic3', 'ic8'), 2: ('ic4', 'ic7'), 3: ('ic1', 'ic9')}
out = bytearray()
for v in (0x00, 0x03, 0x41, 0x42, 0x80, 0xc3):                        # slot values used below, in order
    e = ((v & 0xc0) >> 4) + (v & 3); p = e >> 2; off = (e & 3) * 0x80000
    l = z.read('dc1rom%dl.%s' % (p, names[p][0]))[off:off + 0x80000]; u = z.read('dc1rom%du.%s' % (p, names[p][1]))[off:off + 0x80000]
    b = bytearray(0x100000); b[0::2] = l; b[1::2] = u; out += b
open(t + '/ref.bin', 'wb').write(out)
P
for zip in "$ROOT/rom/danceyes.zip" "$T/stored.zip"; do
  "$T/t" "$zip" 0:00 1:03 2:41 3:42 4:80 5:c3 "$T/got.bin"
  cmp "$T/got.bin" "$T/ref.bin" && echo "[databank_test] OK ($(basename "$zip"))"
done
