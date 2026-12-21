# src/ - PSP engine
Data comes **only** from the original ROM set `danceyes.zip` (MAME layout), placed in the same folder as the EBOOT/PRX.
The PSPSDK start-up code sets the working directory to that folder, so the game opens `danceyes.zip` and `de_log.txt`
by relative name: no device names or install paths are hard-coded (works from ms0:, PSPLINK host0:, ...).

- main.c      state machine (TITLE <-> RANKING attract, stage-select portrait viewer); readable on-screen error if the ROM is missing/bad.
- assets.c/h  builds the image packs (UI = 49 dc1vera TIMs, ITA = 13 portraits) from the ROM at start-up.
- rom.c/h     ROM zip access (miniz: CRC-checked member extraction) + even/odd chip interleave.
- rom_codec.c/h  pure C: interleave, game LZ decompressor, TIM parser (no platform deps; tested on the host).
- dpk.c/h     in-memory 16-byte-aligned texture pack (8bpp + 5551 CLUT) the GU draws from.
- gfx.c/h     GU 2D layer on a 640x240 logical canvas.  text.c/h  arcade text engine.  attract.c/h  RANKING screen.
- de_log.c/h  crash-safe log (de_log.txt next to the EBOOT; host0:/ under PSPLINK).

Libraries: miniz (psp-packages, group psp-libraries) - `psp-pacman -Q miniz`; `psp-pkg-config --cflags --libs miniz`.
Build: `make -j$(nproc)` here, or `tools/psplink/run.sh`. Run: copy `danceyes.zip` next to EBOOT.PBP.
Host-side checks (no PSP toolchain needed): `tools/host/test.sh` (loader vs Python reference, ASan/UBSan) and
`tools/host/syntaxcheck.sh <pspsdk/src>` (declaration check against the real SDK headers).
STATUS: PSP side written, NOT compiled/run (no psp-gcc here). The shared ROM code IS compiled and tested on the host.
