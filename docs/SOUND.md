# Sound (WIP)
- dc1sprog.6d (256KB) is NOT a big program: only ~38 instructions of real M7700 code, reachable from 0x080104 (init: CLM, LDM vectors -> RAM 0x012c.. etc, copies 0x177..0x210 to RAM 0xb900 as IRQ stubs that JSR into the internal BIOS, RTL back to BIOS). Full disassembly: disasm/sound_c76_080000.asm (tool: tools/m7700dis.py, tables from MAME m7700ds.cpp).
- Everything after ~0x20c is bytecode-like DATA (sequence/music scripts + voice tables) interpreted by the C76 internal BIOS driver, which we don't have. Header at 0x080002: bytes 04 00 40 00 (unknown).
- => The PSP port needs its own sound driver: decode these sequence scripts + the main-CPU->C76 command protocol (shared RAM 0x1fa04000, find writes in game code) and play samples from dc1wave.8k through a C352-like mixer (C352 sample encoding: 8-bit mu-law-like/linear; registers in MAME sound/c352.cpp).
- dc1wave.8k (4MB) = C352 PCM sample bank; sample table lives in sprog data (not yet decoded).

## Native driver (current; replaces Slice 1; not yet built for PSP)
- c76_track.c: mailbox + script VM. c76_voice.c: envelope, pitch envelope, glide, vibrato, pan. c76_tables.h: tables from c76.bin (tools/c76_tables.py).
- sound_sas.c: one thread, 120 Hz ticks off the SAS grain clock, 32 PCM voices, decimated copies for pitch above 0x1000.
- Memory: dc1wave.8k in the 4 MiB volatile block; decoded PCM cache capped at 1.5 MiB of heap.
- Approximations: moving pan holds its first position; rear channels fold into stereo; reverse-playback wave flag is ignored.

## Observed in de_log_1 (203 s run, 50 distinct commands)
- 18 samples loaded; the mailbox ack kept the game running through boot, menus and a stage (no stalls in the sound handshakes).
- Play-sound command 0x041 (slot 4) carried ids 0xc0, 0xc2, 0xc7, 0xc9, 0xcb, 0xcc (decimal 192..204 is the id range; 451..464 is the alternate set in the code). They arrive at scene changes, ~1 per 10-60 s: music / jingle selection, not per-event effects.
- Other commands seen: 0x042 slot 8 (param65 0x1a), 0x045 slot 7 (param65 0x18), 0x182 slot 10 (param64 = last id), 0x007/0x008/0x009/0x00a/0x00c/0x003/0x005/0x00d/0x080/0x082/0x0d4 bare.
- No id-indexed table exists in dc1sprog.6d (searched 2..12-byte strides for 0xc0,0xc1,...): the id is resolved inside the C76 BIOS driver. The 18-sample table (~1-2 s each) cannot hold 13 songs: music = sequence script + instrument samples from the rest of dc1wave.8k.

## C76 BIOS (c76.bin, 16 KB at 0xc000, CRC 399faac7 - verified)
- `tools/m7700_c76_dis.py c76.bin dc1sprog.6d out.asm [entries]` -> `disasm/sound_c76_bios_c000.asm` (+ .funcs.txt): BIOS vectors + the sprog's RAM stubs (sprog 0x177..0x210 run from RAM 0xb900) + the BIOS default RAM vector table (copied c40e -> bee2 by sub c3b3: 100 service vectors bee2..bfa8; the sprog overrides befc/bf04/bf12/bf14/bf38/bf3e). `rom_extra/c76.bin` is the verified BIOS.
- Layout so far: reset c030 (clears RAM, checksums the sprog header, runs the sprog init 0x080104 via c3b3, then `jmp ($bef2)` = main loop c4d6); c4d6 pops event bytes from the queue at RAM 0xbea0 and dispatches `jmp ($bee2,X)`; cd3e (vector bf9e) is the shared-RAM test (fills 0x4000..0xbff8 with 0xffff/0x0000), NOT the mailbox reader - the command reader is not located yet; bf-table entries c6c9..cb9a are the BIOS API called through the sprog's stubs (jsr e656/e602/e59a).
- Script data: the `20 xx xx` / `0f nn` records at sprog 0x2eeb/0x9a85 are NOT M7700 code (targets such as $201f are not code), they are bytecode of the BIOS script interpreter.
- Next: find the command reader (writes to the queue at 0xbea0 / reads the 0x4000 mailbox), find the command -> script lookup, then the script opcode handlers; port each to src/sound_*.c driving SAS voices (no M7700 interpretation).

## Command -> script (decoded from the BIOS, routine d6d0 / scanner d62b)
- Scanner d62b (vector $0104, run every tick): walks the mailbox slots 0x4000+2*slot for `$4482` (= 0x20, written by the game at boot) slots; bit 14 set = new command -> d6d0 (vector $0106). A slot is one TRACK; track state lives at 0x4500 + 0x50*slot, a voice table at 0x7000 (stride 0xc0, `$4484` = 0x20 voices).
- d6d0: cmd = word & 0x7ff; script pointer = 3-byte entry {lo16, bank8} at data bank 0x21, address `word@0x210000 + 3*cmd` (sprog offset 0x10000 + 0xe + 3*cmd). Bank 0x20..0x23 -> sprog offset ((bank&3)<<16)|lo16. It stores lo16/bank in the track (+0x10/+0x12), sets bit 15 of the slot word (the ack the game polls) and clears the track state. 427 of the first 512 commands have a script: `docs/c76_command_scripts.tsv` (tool `tools/c76_command_table.py`).
- So the command number picks the script directly (0x041 -> sprog+13350, 0x182 -> sprog+32d90 ...); the sound id in param64 (0xc0..0xcc) is read by the scripts, not by a table.
- The scripts are opcode streams (e.g. `04 c0 11 12 13 5d c0 00 ff 07 06 ..`, `44 c0 02 00 ..`); the per-voice state machine uses RAM function pointers ($5a/$5c/$60 in the voice struct, defaults at BIOS 0xeda2 -> DP 0x100..0x12e: d73f d57d d62b d6d0 d814 d915 e6a4 d857 d7e5 d83e d87b d8c7 e3e8 ec77 ea71 e9c4 e97f e79d e328 e2af d8a0 e8f0 e656 e602). e2af is the per-tick voice processor (32 voices, event queue at voice+0x34..0x36), e328 the event handler, writes C352 registers (control 0x2404 etc).
- Next: decode the track opcode set (find where the byte at track+0x10 is fetched and dispatched), then port: track scheduler, voice allocator/event handler, envelope/pitch tables -> SAS voices.
