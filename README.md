# Dancing Eyes PSP

Namco's arcade puzzle game *Dancing Eyes* (System 11, 1996), running on a PSP.

This is not an emulator in the usual sense. The game's original MIPS R3000 code is loaded from your ROM set, relocated, patched in memory
and executed directly by the PSP's CPU. The arcade hardware around that code (GPU, GTE, BIOS, sound board, protection chip) is replaced by C code
written for the PSP. No ROM data is in the program; you supply the ROM set. Only the **Japan** version is supported.

## Screenshots

| | |
|---|---|
| <img src="docs/img/20261225042831.png" width="400" alt="Military camouflage, shortly after first contact with a monkey."><br><em>Military camouflage, shortly after first contact with a monkey.</em> | <img src="docs/img/20261225051502.png" width="400" alt="Bespoke tailoring by primate. No refunds."><br><em>Bespoke tailoring by primate. No refunds.</em> |
| <img src="docs/img/20261225051551.png" width="400" alt="Grobal Air Line: every expense spared on the spellchecker."><br><em>Grobal Air Line: every expense spared on the spellchecker.</em> | <img src="docs/img/20261225052129.png" width="400" alt="The cow has seen the poster and has some notes."><br><em>The cow has seen the poster and has some notes.</em> |
| <img src="docs/img/20261225065011.png" width="400" alt="Two panels left. The monkey regrets nothing."><br><em>Two panels left. The monkey regrets nothing.</em> | <img src="docs/img/20261225065103.png" width="400" alt="Please remain seated while we investigate the cabin crew dress code."><br><em>Please remain seated while we investigate the cabin crew dress code.</em> |

## Status

Runs on PSP hardware. No run is recorded for the latest memory changes. PPSSPP is not verified.

## Performance

Most recent non-exit capture (`PROF_EXITS=0`), `gprof_045107`, 2026-12-23:

- 27.8 ms of sampled code per frame, excluding the bogus `serve_wave` entry
- 1924 frames
- no usable frame rate, and no per-routine breakdown recorded

It predates the Media Engine graphics queue.

## Requirements

- A PSP with custom firmware (the game loads a small kernel module) and a writable game folder. No extra memory is needed: it uses the standard 24 MB user partition, so a PSP-1000 is not excluded by design.
- The Japan ROM set (MAME `danceyes`, or `danceyesj` in older sets).

## ROMs

| Chip | Size (bytes) | CRC-32 | Used for |
|---|---|---|---|
| dc1vera.2l, dc1vera.2j | 1048576 each | b164ad67, 28e4cb3d | program (the code that runs) |
| dc1vera.2k, dc1vera.2f | 1048576 each | bdd9484e, 25a2f06f | image bank (fonts, logos, captions) |
| dc1rom0l.ic5, dc1rom0u.ic6 | 2097152 each | 8b5b4b13, 93ca9bd0 | stage data |
| dc1rom1l.ic3, dc1rom1u.ic8 | 2097152 each | 380e0282, 47d966a7 | stage data |
| dc1rom2l.ic4, dc1rom2u.ic7 | 2097152 each | 8f130220, 24514dc6 | stage data |
| dc1rom3l.ic1, dc1rom3u.ic9 | 2097152 each | a76bcd4c, 1405d123 | stage data |
| dc1sprog.6d | 262144 | 96cd7788 | sound scripts |
| dc1wave.8k | 4194304 | 8ba0f6a7 | sound samples |

- All 14 chips are needed. Zip names do not matter; merged, split and non-merged sets work.
- A chip with the right name and size but a different CRC is accepted and logged as untested.
- `c76.bin` (the sound CPU's BIOS) is **not** needed. The US and World program ROMs (`dc3*`) are not supported.
- A MAME 0.139u1 `danceyesj` set ran with frequent audio stutter; the loader change for it has not been retested.

## Install

1. Create `ms0:/PSP/GAME/DancingEyes/`.
2. Copy `EBOOT.PBP` into it.
3. Copy your ROM zip or zips into the same folder.
4. Start it from the XMB (Game, Memory Stick).

If a chip is missing, the game says which one on screen. On the first start, compressed chips are unpacked into `romcache/` (keep about 24 MB free).
Zips with stored (uncompressed) members are read in place.

The game writes these next to itself: `dekernel.prx` (the kernel module), `hiscore.dat` (delete it to reset the ranking), `romcache/`, and `de_log.txt` if logging is on.

## Controls

| PSP | In the game |
|---|---|
| D-pad or analog stick | move (8-way) |
| Cross, Circle, Square, Triangle | the action button (all four are the same) |
| Select | insert a coin |
| Start | start; during play, the pause menu |
| Square / Cross in the after-stage viewing scene | zoom in / out |
| HOME | quit to the XMB |

Player 1 only.

**Pause menu** (only while you are playing a stage): Resume, Filter (bilinear or nearest; not saved), History (a text page), Exit game (back to the title screen).
Up and Down move, Cross selects, Circle or Start goes back.

## How to play

Press **Select** for a coin, then **Start**, and pick a stage. You control a monkey that walks along the edges of the panels covering a 3D model.

1. **Hold the button and move** to draw a line.
2. Releasing the button before the line closes anything erases it.
3. **Draw around one or more panels, then release**: the enclosed panels disappear.
4. Enemies standing on a disappearing panel are destroyed.
5. **Remove all the panels** to clear the stage, within the time limit.

| Item | Effect |
|---|---|
| Monkey | extra life |
| A (Attack) | you grow, move faster and crush enemies by walking over them |
| D (Destroy) | removes many panels at once |
| E (Extend) | more time |
| P (Paralyze) | enemies touching your line are stunned |
| R (Reverse) | swaps cleared and uncleared panels |
| S (Speed up) | you move faster |
| T (Time stop) | enemies freeze for a while |
| W (Wide attack) | also clears panels next to the ones you clear |
| X / Y attack | clears extra panels sideways / up and down |

### Stages

| 1st | 2nd | 3rd |
|---|---|---|
| Sailor Blouse | Military Uniform | Stewardess |
| Heavy Metal | Kitten | Mushroom |
| Mermaid | Bunny Girl | Cow |
| Race Queen | Elevator Girl | Muscle Hero |
| Sleeping Beauty | Shower Room | Twins |
| Cheer Leader | Shrine Maiden | Pirates Daughter |
| S.F. Woman | Captive Princess | Dog |
| Tennis Player | Kendo | Arabian Dancer |
| Nurse | Kimono Girl | Football Hero |
| Myhouse Dominant | Waitress | Truck |
| Police Woman | Snail | Queen Bee |
| Angel | Woman Diver | Racing Car |
| Snowman | Space Adventure | E.T. Friend |

Space Fighter and Face are not part of these sets.

## How it was ported

The arcade board is close to a PlayStation: an R3000A CPU with the GTE geometry coprocessor and a PlayStation GPU, plus a separate sound CPU.
The PSP's CPU runs the same basic MIPS integer instructions, so the game code does not need to be interpreted or recompiled. What it does need:

1. **Read** the program from `dc1vera.2l/2j` (ROM offset 0x20000 onward, linked at `0x80008000`).
2. **Relocate** it to wherever the PSP gave it memory (16,907 words).
3. **Patch** the places that would touch hardware or system software.
4. **Jump** to the original startup code and let the game run.

All patching happens in RAM at load time. **Your ROM files are never modified.** Each patch site is checked first (the exact word, or at least the opcode), and the game
refuses to start if a required one does not match.

Guest RAM (4 MB) lives inside the game thread's stack, because the game keeps its own stacks in that RAM and the PSP hangs on a system call made with the stack pointer elsewhere.

### What is native, emulated or interpreted

| Part | How it runs |
|---|---|
| Game logic (MIPS R3000 code) | **native**, on the PSP CPU. There is no CPU interpreter and no dynamic recompiler |
| GTE (geometry coprocessor) | game routines that use it are **rewritten** in C/VFPU; plain register moves become VFPU instructions; anything left traps into a C model |
| GPU | library calls are **replaced**; the drawing packets the game builds are **decoded** at run time and turned into GE draws |
| BIOS calls | **reimplemented** in C (printf, string functions, memset, rand, and a few that do nothing here). An unknown one stops with an error |
| Key chip C431, bank switching, shared RAM, interrupt registers | **emulated**: accesses are trapped and served by small C models |
| Vblank interrupt | the game's own dispatcher runs natively, triggered from the PSP's vblank counter |
| Data ROM decompressor | **replaced** by C that reads straight from the zip |
| Sound CPU (C76, a Mitsubishi M37702) | **not emulated**. Its BIOS driver was rewritten in C |
| Sound scripts (`dc1sprog.6d`) | **interpreted**: they are bytecode, run by the rewritten driver (`c76_track.c`) |
| Sound chip (C352) | replaced by a 32-voice software mixer |

### PSP hardware used

| Hardware | Use |
|---|---|
| Main CPU (Allegrex) | game code, traps, BIOS, turning GPU packets into work |
| **VFPU** | holds the GTE registers; does the matrix and vector maths, split into two halves so results are bit-exact |
| **GE** | draws everything. Palettised 4/8-bit textures are sampled as they are, with their CLUTs; the four PlayStation blend modes map to GE blending; a 16-bit depth buffer stands in for the PlayStation's draw order; texture pages are assembled with GE block copies. Vertices are projected before they reach the GE, which only maps them to the screen |
| **Media Engine** (second CPU) | runs the sound driver and mixer and writes the audio hardware itself; between samples it also transforms models and builds vertices |
| Media Engine eDRAM | sound engine, scripts and wave cache (512 KB, or 384 / 256) |
| VRAM | two 16-bit (5551) frame buffers, depth buffer, frozen frame and font for the pause menu |
| Scratchpad | stands in for the arcade CPU's scratchpad and a few registers |
| RTC, system font | the History page |

The port does not change the CPU clock; it runs at whatever your firmware sets. Fitting a 640x240 picture to the 480x272 screen stretches the arcade's 4:3 image to widescreen. 2D elements are the exception: they keep their screen positions but are drawn at half width and full height (every row; each column pair blended with BILINEAR, one column of each pair with NEAREST).

### PSP and PPSSPP

| | PSP | PPSSPP |
|---|---|---|
| Sound | Media Engine | main CPU, through `sceAudio` |
| Graphics queue | Media Engine | main CPU |
| History page font | the console's own | a fallback if `flash0:` has no fonts |
| Speed and timing | the only meaningful measurement | says nothing about real performance |

The port detects PPSSPP and does not try to start the Media Engine there.

## What is patched

Addresses are guest addresses, matching `disasm/jp/game_80008000.asm`. In the program image (the interleaved `dc1vera.2l/2j`), ROM offset = address - 0x80008000 + 0x20000.

### Relocation

| Kind | Count |
|---|---|
| RAM address high halves (`lui`) | 8717 |
| Jumps and calls | 6303 |
| Data pointers and jump tables | 1574 |
| Device addresses (`lui`) | 248 |
| Scratchpad references | 28 |
| ROM-window references (`lui`) | 22 |
| BIOS call stubs | 15 |

The table is `src/image_relocs.c` (addresses and kinds only), generated by `tools/mkreloc.py`.

### Device and GTE sites

- 295 load/store sites reach board devices: 175 bank switching, 67 shared RAM, 27 pointer-held registers, 24 key chip, 2 ROM window (`src/image_hwsites.c`).
- 714 coprocessor instructions are listed in `src/image_gtesites.c`. Those inside routines rewritten below never execute.

### System calls and timing

| Address | Original | Now |
|---|---|---|
| `80075014`, `80075020` | read / write CPU status register | returns 0 / nothing |
| `8007dbb0`, `8007dbe0` | enter / leave critical section (syscall) | a flag holding off vblank |
| `8007cdf4` | VSync wait loop | native wait |
| `8007da8c`, `8007db28` | read / reset root counter | PSP system time |
| `80010174`, `800101c0` | frame-pacing busy loops | sleep until the target time |
| `8001961c` | data decompressor | C version reading from the zip |

### Graphics library

- Public calls: `80077f18` LoadImage, `80077f74` StoreImage, `80077e8c` ClearImage, `80077fd0` MoveImage, `800781f4` DrawOTag, `800782d8` PutDrawEnv's send.
- Driver routines: `80078fa8` GetGPUstat, `80078fc0` ClearOTag core, `80079790` GP1 write, `800797c4` GP0 word array, `80079810` start ordering table, `80079854` GetGPUinfo, `80079884` queue (no data), `800798a8` queue, `80079b0c` queue executor, `80079dac` reset, `80079f64` DrawSync, `800794f0` StoreImage body, `800792a0` LoadImage body.
- Packet linking (records draw order): `800674d4`, `8006752c`, `800675ac`, `8007b090`, `8007b0cc`, `80070a3c`, `80070dc0`.

### Changes in behaviour

These are the only patches that change what you see the game do.

| Address | Change |
|---|---|
| `800698a8` | the Japan-only warning screen at boot is skipped |
| `8001c204` | the game task reports itself, so Start can open the pause menu |
| `8005d4d0` | lets "Exit game" return to the title |
| found by code pattern | the viewing-scene zoom uses Square and Cross |

The port also writes game memory: controls and coins go into the shared-RAM mailbox, the saved ranking is copied over the table at `802b5350`, and "Exit game" resets a few game variables.

### Game routines rewritten natively (GTE users)

Each entry point jumps to C in `src/gte_native.c`.

| | |
|---|---|
| `80073af8` SetRotMatrix | `80073b28` SetLightMatrix |
| `80073b58` SetColorMatrix | `80073b88` SetTransMatrix |
| `80074e00` SetBackColor | `8007315c` MulRotMatrix |
| `80072ef0` CompMatrix | `80067800` TransformVertexTriples |
| `80067874` ProjectFadeByTable | `80067a98` LightColors |
| `80067ae0` LightColorsDepthFaded | `80067c1c` LightColorsKeyed |
| `80067ca4` LightColorTriples | `80067d14` LightColorsTinted |
| `800675c0` BoxOutsideScreen | `80067e2c` BuildModelPrimitivesSorted |
| `800688b4` BuildModelPrimitivesFixedSlot | `800679c4` TransformPackedVertices |
| `80074cf4` CrossProduct | `800748ac` ProjectThreeVertices |
| `80074880` ProjectVertex | `80073650` RotateVector |
| `80074900` RotateTranslateVector | `800749c4` DepthCueColor |
| `800749e0` DepthCueColorTriple | `80074d4c` CountLeadingSigns |
| `80074e20` SetFarColor | `80074eb4` SetGeometryOffset |
| `80074ecc` SetGeometryScreen | `8006791c` ProjectFadeRamp |
| `80067274` QuadFacingDepthKeys | `800755a0` SquareRootSeed |
| `80073240` MultiplyMatrixInPlace | `800736fc` RotateLongVector |
| `80076754` ProjectTriangleVisible2Hi3Lo3Hi | `80076870` ProjectTriangleVisible4Hi5Lo5Hi |
| `80076974` ProjectTriangleVisible2Hi3Hi4Hi | `80076a94` ProjectTriangleVisible4Hi5Hi6Hi |
| `80076bb4` BuildLitFlatTrianglePacket | `80077080` BuildDepthCuedFlatTrianglePacket |
| `80076cb0` BuildLitFlatTexturedTrianglePacket | `80077174` BuildDepthCuedFlatTexturedTrianglePacket |
| `80076dd0` BuildLitGouraudTrianglePacket | `80077294` BuildDepthCuedGouraudTrianglePacket |
| `80076f1c` BuildLitGouraudTexturedTrianglePacket | `800773d4` BuildDepthCuedGouraudTexturedTrianglePacket |
| `80073ba8` PushGeometryMatrix | `80073c48` PopGeometryMatrix |
| `80073d78` GetColorMatrixAndFarColor | `80075010` InitGeometryEngine |
| `80075488` SquareRoot | `80074c9c` OuterProduct12 |
| `80074b54` LightColorOfNormal | `80074b74` LightColorsOfNormals |

## Building

Needs PSPDEV with the `miniz`, `libintrafont` and `libmecore` packages (`build.sh` installs missing ones), plus `python3` and `xxd`.

```sh
./build.sh            # EBOOT.PBP and your ROM in danceyes_YYYYMMDD/  (logging on)
./build.sh release    # clean build for sharing: no logging, no profiling
tools/psplink/run.sh  # build, load over PSPLINK, follow the log
tools/host/check.sh   # checks that run on a PC, no PSP toolchain
```

Logging is controlled by `LOG_NORMAL`, `LOG_PSPLINK` or `make LOG=0` (1 = on). It costs speed, and the once-a-second profiler report causes a visible stutter.
Under PSPLINK the build is also profiled with gprof (`PROF_PSPLINK=0` turns that off; L+R starts and stops a capture).

## Repository

| Path | Contents |
|---|---|
| `src/` | the PSP program |
| `rom/`, `disasm/` | ROM dumps and disassembly |
| `catalog/` | tables the generators read |
| `tools/` | generators, ROM and log tools, PSPLINK scripts, host checks |
| `third_party/me-mist` | Media Engine helper (MIT) |


*Dancing Eyes* is © 1996 Namco. intraFont is licensed CC BY-SA 3.0.
