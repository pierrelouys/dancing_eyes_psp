# Dancing Eyes PSP

Native PSP engine for Namco's Dancing Eyes (System 11). The only target is the **Japan** version.

## ROM sets tried

| Set | Source | Zip as tried | Result |
|---|---|---|---|
| `danceyes` (Japan) | MAME 0.289 | 14 chips, stored uncompressed | used for development |
| `danceyesj` - DANCING EYES [JAPAN] (CLONE) | MAME 0.139u1 | 17 members, deflate-compressed | ran (renamed to danceyes.zip) with frequent audio stutter; the loader change for it is not yet retested |

Chips the game needs, identical in both sets:

| Chip | Size (bytes) | CRC-32 |
|---|---|---|
| dc1rom0l.ic5 | 2097152 | 8b5b4b13 |
| dc1rom0u.ic6 | 2097152 | 93ca9bd0 |
| dc1rom1l.ic3 | 2097152 | 380e0282 |
| dc1rom1u.ic8 | 2097152 | 47d966a7 |
| dc1rom2l.ic4 | 2097152 | 8f130220 |
| dc1rom2u.ic7 | 2097152 | 24514dc6 |
| dc1rom3l.ic1 | 2097152 | a76bcd4c |
| dc1rom3u.ic9 | 2097152 | 1405d123 |
| dc1sprog.6d | 262144 | 96cd7788 |
| dc1wave.8k | 4194304 | 8ba0f6a7 |
| dc1vera.2f | 1048576 | 25a2f06f |
| dc1vera.2j | 1048576 | 28e4cb3d |
| dc1vera.2k | 1048576 | bdd9484e |
| dc1vera.2l | 1048576 | b164ad67 |

The 0.139u1 zip also holds `c76.bin` (399faac7), `dc3verc.2j` (02fc2415) and `dc3verc.2l` (a7a00bc6); the game does not use them.

US / World program ROMs (`dc3*`) are not supported: the program patches are made from the Japan program.

## Installing

Copy `EBOOT.PBP` and your ROM zip(s) into one folder. Zip names do not matter; merged, split and non-merged sets work, as long as the
chips above are present. Compressed chips are unpacked to `romcache/` on the first start (needs up to 24 MB free). Zips with
stored (uncompressed) members are read in place and need no cache.

## High scores
The ranking table is saved to `hiscore.dat` next to the game, about a second after it changes and on HOME exit. Delete the file to get
the default table back.

## Sound
All sound runs on the Media Engine: sequencer, software mixer (32 voices) and audio output. One MIST task loops on the ME
(`src/me_audio_task.c`), its state, the sound program and a wave cache in eDRAM (512 KB, or 384 / 256 if that is not free), and it writes the
audio hardware itself. The main CPU only reads a wave from the ROM when the engine asks for it (a new wave starts slightly late).
If the ME cannot be started (PPSSPP, or a failed load) the same engine (`src/snd_engine.c`) runs on the main CPU and plays through sceAudio.
The log prints an `ALL AUDIO ON THE MEDIA ENGINE` banner, then a status line about every 10 s.

## Controls

| PSP | Game |
|---|---|
| d-pad / analog stick | lever |
| Cross, Circle, Square, Triangle | action button |
| Square / Cross (girl viewing) | zoom in / out, within the game's limits; holds when neither is pressed |
| Start | start; pause menu while a game is being played |
| Select | insert coin |

The pause menu (`src/pause.c`) offers Resume, Filter (bilinear, the default, or nearest; not saved between runs), History (scrolling text from `src/history.txt`, drawn with intraFont, CC BY-SA 3.0) and Exit game (back to the title screen; HOME leaves to the XMB). It opens only during a player's game, from stage load to stage clear;
on the title, attract, continue, between-stage picture, name entry and ending screens Start goes to the game.

## Logging build flags

Under PSPLINK logging is off by default and the build is profiled with psp-gprof (`PROF_PSPLINK=0` turns that off): press L+R to start a
capture and L+R again to write it; `run.sh` puts `gprof_<time>.txt` in the host0 folder.

Logging covers `de_log.txt` (crash reports included), the profiler, the memory sampler and the stall monitor. `1` = on, `0` = off; default on, except in `run.sh`.
Only the flag decides: the code never checks how or where it is running.

| Command | Flag |
|---|---|
| `./build.sh` | `LOG_NORMAL` |
| `tools/psplink/run.sh` | `LOG_PSPLINK` |
| `make` in `src/` | `LOG` |

```
LOG_NORMAL=0 ./build.sh
LOG_PSPLINK=1 tools/psplink/run.sh
make -C src -j$(nproc) LOG=0
```
The profiler writes a report once a second, which causes a visible stutter while logging is on.

## Performance

Source: hardware run of 2026-12-22 (`de_log_004544.txt`, logging on, about 8.5 minutes, 468 one-second gameplay samples).
Figures are from timed frames. Logging and preemption inflate them, so compare like with like.

### Frame rate
Median 26 fps with logging on.

| fps | samples |
|---|---|
| 29 or more | 12 |
| 25 to 29 | 347 |
| 20 to 25 | 64 |
| under 20 | 45 |

### Where the time goes (average timed frame 45.0 ms)

| Area | ms/frame |
|---|---|
| Game code + native routines | 27.3 |
| Graphics submission (CPU side) | 9.6 |
| Hardware register traps | 2.5 |
| Graphics command building | 2.5 |
| Profiler probes | 1.5 |
| GE sync, vsync wait | 0.9 |
| Logging | 0.3 |
| IRQ, BIOS, present | 0.3 |

The game thread was also preempted about 14.7 ms per frame. That time overlaps the rows above; its cause is not yet known.

### Native routines (part of the 27.3 ms; 17.4 ms in total)

| Routine (`gte_...`) | ms/frame | calls/frame | us/call |
|---|---|---|---|
| build_primitives_sorted | 8.5 | 28 | 307 |
| transform_vertex_triples | 2.4 | 33 | 71 |
| compose_matrix | 2.0 | 185 | 11 |
| box_outside_screen | 1.5 | 50 | 30 |
| project_fade_by_table | 1.2 | 7 | 158 |
| build_primitives_fixed_slot | 0.6 | 5 | 133 |
| light_colors | 0.4 | 6 | 72 |

### Game tasks (by handler address)

| Task | ms/frame | Note |
|---|---|---|
| 0x800163bc | 21.5 | unnamed; inferred to be model drawing |
| 0x800568a8 | 7.1 | unnamed |
| 0x8001c204 | 7.0 | unnamed |
| 0x80019d38 | 2.6 | unnamed |

### Slow frames
Samples under 22 fps against samples at 29 fps or more: game code 33 vs 17 ms, graphics submission 12 vs 9 ms,
preempted 25 vs 15 ms, about 2000 vs 1300 triangles.

Eight frames took 0.6 to 1.25 s (report frames not counted). The first frame after each profiler report has a median
of 114 ms against 34 ms for other frames: that stutter exists only with logging on.

Memory: available memory settles around 2.7 to 2.8 MB.

### To do, in order
1. `build_primitives_sorted`: move more transform, clip and culling work to the GE and VFPU.
2. Texture batching: nearly every draw binds a new texture. Find why graphics submission is 9.6 ms
   (it was 4.6 in an earlier run with different scenes).
3. `transform_vertex_triples`, `compose_matrix` (185 calls/frame: call overhead matters), `box_outside_screen`.
4. Find what preempts the game thread.
5. Time the loads behind the 0.6 to 1.25 s frames.
6. Name the hot tasks.
7. Measure again with logging off (`LOG_NORMAL=0` / `LOG_PSPLINK=0`), using an external frame count.
