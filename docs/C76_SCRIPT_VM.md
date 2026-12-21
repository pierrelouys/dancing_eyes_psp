# C76 sound driver: script VM (decoded from c76.bin, verified by reading disasm/sound_c76_bios_c000.asm)

Scope: what the C76 BIOS does with the scripts that dc1sprog.6d holds. Port target: native C (src/sound_*.c), no M7700 interpretation.

## Dispatch (BIOS d915 / d92e / d967; reached through the sprog RAM stub b928 = vector $010a)
- Per tick, per mailbox slot (track), with the track struct T at 0x4500+0x50*slot (DP $d8) and the channel block at 0x5000+0x100*slot (DP $d6, 8 channels x 0x20 bytes).
- `T+0x0a` bit15 = running. d915: if the tick counter `T+0x00` has not reached the global time `$da`, return. Otherwise `T+0x1a` = ticks still to wait; while it is non-zero it is decremented (entry d967) and the tick only runs the envelope/volume step (d96b..d9e5: `T+0x08/09/0b/0c/0d` = gain ramp, `T+0x04` = envelope byte stream with 0xff = loop to `T+0x02`).
- When the wait is 0, the interpreter loop at d92e fetches a byte through (T+0x12 bank : T+0x10 ptr, Y):
  - bit7 set: wait = byte & 0x7f ticks (`T+0x1a`), then the same envelope step.
  - bit7 clear: opcode = byte & 0x3f (the raw byte is kept in `$e2`; bit6 = "extra operand byte follows" for the group ops), handler = word table at DP 0x130 (BIOS image 0xeda2, word 0x18..0x48). Dispatch is `pea d930; pha; rts`; M7700 RTS pulls the exact address (no +1), so the table values are the handler addresses. After a handler returns, d930 loops (8-bit accumulator again).
- Time base `$da` advances by 0x40 per BIOS tick from the sprog's IRQ wrapper (b946: `$da += 0x40` when the interrupted PC is in d51d..f2b0).

## Opcode table (handler address, operands). Group ops use a channel mask byte (bit n = channel n, 0x20-byte stride from $d6)
| op | handler | meaning (verified from code) |
| 01,06,17,2f,30 | d9e6 | no-op (rts) |
| 02 | d9e7 | store byte: addr16, byte |
| 03 | d9f5 | store word: addr16, word16 |
| 04 | da03 | T-relative store: (T + (b0 & 0x7f)) = b1, or = variable[b1] (RAM 0x4100+2*b1) when b0 bit7 |
| 05 | da36 | group store: mask, field byte (bit7 = value from variable), value; writes channel field (off & 0x7f) on every masked channel |
| 07 | daa2 | clear `T+0x1b`, then as 04 |
| 08 | daa9 | `T+0x1e` = X+6, then as 04 |
| 09 | dab3 | group store variant, per-channel callback da96 -> daba (writes 0x7f into `ch+0x0b`) |
| 0a | dac0 | `T+0x1b` = 0xff, `T+0x1c` = &variable[b0] |
| 0b | dad3 | `T+0x1e` = &variable[b0] |
| 0c | daea | volume ramp setup: `T+0x09` = b0, `T+0x08`=0, `T+0x0c` = (b1 * 0xa4)>>8 style slope, `T+0x0d` = 0xff |
| 0d | db05 | loop-block start: `T+0x0d` = count byte, `T+0x02/04` = Y (envelope table pointer) |
| 0e | db36 | mailbox write: slot b0 <- (word & 0x7ff) | 0x4800 (starts another track), owner word = current slot |
| 0f | db19 | as 0e with the command taken from variable[b1] |
| 10 | db5c | group op, callback db63 (stores `ch+0x03` = channel address when `ch+0x00` is 0) |
| 11 | e146 | JUMP: lo16, bank (sets Y and `T+0x12`) |
| 12 | e039 | CALL: push {lo16, bank} on the call stack at T+0x22+3*depth (depth in `T+0x14`), then jump |
| 13 | e155 | counted loop #1: stack at T+0x34 (`T+0x15` = nest) |
| 14 | e1b4 | counted loop #2: stack at T+0x44 (`T+0x16` = nest) |
| 15 | e067 | RETURN (depth 0 -> track end, e06f) |
| 16 | e06f | END TRACK: clears the 8 channel blocks and the voice events it owns, drops bit15 of the slot word |
| 18 | e025 | copy bytes (until a byte with bit7 set) into the message buffer 0x4300, `0x43fa++` |
| 19 | db7e | register-block write at channel (b0-1)*0x20+$d6 : bitmask-driven word/byte fields |
| 1a | db90 | same at 0x9000 + 16*b0 (wave/register image of instrument b0) |
| 1b | dbc9 | group op, callback dbd0 (`ch+0x0b` = 0x7d) |
| 1c | dc47 | group op, callback dc61 (`ch+0x01` = value | 0x80) |
| 1d | dbd6 | group op, callback dc41 (`ch+0x01` = 0x80) |
| 1e | e211 | group op, callback e218 (calls vector $0128 with the channel byte) |
| 1f | dc79 | arithmetic on variables: operand kinds in the first byte, op = low nibble through the table at dceb |
| 20 | dd6b | conditional on variables (compare through the table at dd84) |
| 21..28 | de4d..de93 | channel NOTE ON family (`$c0` = voice class 0..3, `$e3` = 0/0xff select): mask, optional key byte (`$e2` bit6), per channel key/velocity -> df39 |
| 29 | e259 | group: callback e260 sets bit15 of the owner word (restart) |
| 2a,2b,2c | e272,e27f,e28c | group: `ch+0x0b` = 0x7e / 0x7c / 0x7b (channel mode flags) |
| 2d | e299 | `$012e` (vector) = e602 (operand 0) or e59a: selects the pan/volume law (e602 = linear, e656 = pan table at f038) |
| 2e | dae3 | `T+0x0c` = 0, then as 04 |

Not decoded yet: op 0x10/0x19/0x1a operand bitmask details, 0x1f/0x20 sub-operation tables (dceb, dd84), 0x21..0x28 differences.

## Note on (df39 -> dfd8)
- Looks up the instrument for the program number: pointer word at data bank 0x21 address word@0x21000c, 4 bytes per program, key-range pairs compared to the note (`cmpb $0001,Y` loop, 8 entries max, 0xff = default); the result is the 16-byte wave record at RAM 0x9000 + 16*n (`T+0x18` points at it).
- The note-on event is written to the voice event ring: 3 words per event at voice base + 0x80 + 6*(wr & 7) (voice struct 0x7000 + 0xc0*v: +0x34 read index, +0x35 write index, +0x36 current event pointer). Event words: {class|0x80 flags, `T+0x18`, track address or variable, ...}.
- e2af (per-tick voice processor, vector $0124/$010c callbacks) drains the ring and calls e328 (event handler): copies the event into the voice, e3e8 starts the voice (reads the wave record, writes the C352 registers: this is what the SAS port replaces).

## Port plan (slices)
1. src/c76_track.c: mailbox scan (d62b/d6d0) + track scheduler + this interpreter, all variables/channels in C structs, no M7700 code. Output: voice events.
2. src/c76_voice.c: e2af/e328/e3e8 voice engine (envelope tables, pitch, volume/pan e602/e656), output: SAS voice commands.
3. Wire to sound_sas.c; instrument records (0x9000 images) are built from sprog 0x11cb0.. at load.

## Addendum: details verified after the table above
- Clock/tick: C76 XIN 16.9344 MHz; sprog sets timer B1 ($52) = 0x089c, mode $5c = 0x80 (f64 = 264.6 kHz) -> 264600/2205 = exactly 120 Hz track tick; `$da` (global time) += 0x40 per tick.
- Track tick (d62b scan -> d915): the running track's word T+0a is refreshed from its owner slot word; if bit15 of that word is clear the track ends (e06f). It runs when T+00 <= $da (signed 16-bit). After the wait/envelope step T+00 += (gain T+09 * tempo T+07) (16-bit product), or += word at (T+1c) when T+1b != 0 (op 0a).
- Wait byte: T+1a = byte&0x7f, then the same tick does the gain/tempo step; while T+1a != 0 each tick only decrements it (d967) and does the step.
- Group ops (05,09,10,1b,1c,1d,1e,29..2c): mask byte (bit7 = channel 0, 0x20-byte channel stride from $d6), field byte (bit7 = value comes from variable), optional common value byte when raw opcode bit6 is set; per channel store at ch+field, then the callback in $f0 (callbacks run with 8-bit accumulator, X = field address).
- Op 1f (dc79): byte0 bit6 = destination is indirect, bits 5/4 select operand kind (literal8 / literal16 / variable / variable-indirect), low nibble = operation: 0 set, 1 add, 2 sub (C = borrow), 3 mul (C = high word non-zero), 4 div (c0 = 0 -> 0xffff), 5 mod, 6 random mod (LFSR $e8/$e9, 16 bit), 7 and, 8 or, 9 xor. Flags are saved in $c4 for op 20.
- Op 20 (dd6b): two operands (same kinds, de0e/de1a), compare nibble 0 ==, 1 !=, 2 <=, 3 >=, 4 <, 5 >, 6 C clear, 7 C set, 8 N clear, 9 N set (unsigned compares of operand1 vs operand2); two 3-byte targets {lo16, bank} follow: taken -> first, not taken -> second.
- Variables: word n at 0x4100+2n = the game's param words (param64 = sound id is variable 64).
- Mailbox start ops: 0e = {slot, cmd16} writes (cmd & 0x7ff)|0x4800 into slot word; 0f takes cmd from a variable.
