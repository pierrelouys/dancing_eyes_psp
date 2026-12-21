# Dancing Eyes PSPLink workflow
USB-host development loop adapted from the Yoshi's Island port: build a PRX, stage it plus the asset packs on `host0:/`, load it through PSPLINK, stream the game log.

## Requirements
- A PSP running PSPLINK, connected by USB Type-B.
- PSPDEV/PSPSDK (`psp-gcc`, `psp-prxgen`, `psp-fixup-imports`, `usbhostfs_pc`, `pspsh`), plus python3 + numpy + Pillow for the pack tools.
- WSL2: `usbipd-win` on Windows (`attach-psp-wsl.ps1` does the one-time bind and attach). Linux: `./tools/psplink/install-udev-rule.sh` once to avoid sudo.

## Run (from the repo root)
```sh
./tools/psplink/run.sh --build-only   # build src/ as DancingEyes.prx and stage
./tools/psplink/run.sh                # build, stage, ldstart through PSPLINK, tail de_log.txt, drop into pspsh
```
Staged in `DE_PSPLINK_YYYYMMDD/` (= `host0:/`): `DancingEyes.prx`, `DancingEyes.elf` (unstripped, for symbols), `danceyes.zip` (the ROM, copied as-is), `de_log.txt`.
Overrides: `PSPDEV= JOBS= PSPLINK_PORT=10000 USBHOSTFS_SUDO=auto DE_ROM=/path/to/danceyes.zip`. `make` runs with `-j$(nproc)`.

## Crashes
psplink prints the exception (EPC, registers). Resolve a module offset (EPC/RA minus the module base it prints) with `tools/psplink/sym.sh 0x1a2b3c`.
In code use `de_log("...")` / `DE_STEP("name")` (src/de_log.h): the line is flushed to `de_log.txt` immediately, so the last line names the step that died.
Handy pspsh commands: `help | thlist | modlist | exprint | exit`.
