# Namco System 11 - Dancing Eyes hardware map (from MAME src/mame/namco/namcos11.cpp, read 2026-12-20; ref/ not shipped)
Board: COH-100/110 + SYSTEM11 MOTHER PCB + ROM8 PCB, keycus C431. Game: danceyes (DC2/VER.B), parent set uses dc2verb + dc1vera.
- Main CPU: PSX R3000A + GTE + PSX GPU (our verb.bin is mapped from 0x1fc00000; the 4MB program region = dc2verb (first 2MB) + dc1vera (+0x200000, 2nd 2MB)).
- Data ROMs dc1rom0-3 (16MB, "bankedroms"): 8 banks of 1MB at 0x1f000000..0x1f7fffff, bank select via writes at 0x1fa10020..0x1fa1002f (rom8_w): entry = ((data&0xc0)>>4)+(data&3) (bank 1) / (((data&0xc0)>>3)+(data&7))^offset (others).
- Shared RAM with sound CPU: 0x1fa04000..0x1fa0ffff (main CPU side); C76 sees it at 0x004000-0x00bfff. EEPROM AT28C16 at 0x1fa30000, KEYCUS at 0x1fa20000.
- Sound CPU C76 = Mitsubishi M37702 with 16KB internal BIOS (NOT in our dumps). C76 map: 0x002000 C352 regs, 0x001000-0x001006 inputs (P4, SWITCH, P1, P2), 0x004000-0x00bfff shared RAM, 0x080000-0x0fffff (and mirrors 0x200000, 0x280000) = dc1sprog.6d.
- C352 PCM: dc1wave.8k 4MB mirrored to 0x800000 in the sample space.
Not needed on PSP: keycus protection, EEPROM chip protocol (replace with file save), bank-switch hardware (flatten), coin/service switches (map to buttons/menus).

## Implemented board devices (src/devices.c, src/data_rom.c)
- Bank register value v -> 1 MiB ROM entry `((v&0xc0)>>4)+(v&3)` (not the XOR variant: the game's own writes 0,1,2,3,0x40..0x43 / 0x80..0xc3 only make sense this way). Window = guest 0x1f000000..0x1f7fffff, 8 MiB host memory, slot k reloaded when its entry changes. A switch of all 8 slots reads 8 MiB: compressed zip members are unpacked once to romcache/ (rom.c), so it is a plain file read.
- Key chip C431: parameters +0x00 (p1), +0x08 (p2), +0x18 (p3); reads give the decimal digits of 431 (first boot challenge) or, once p1 = 0x9e61, of p3 (second challenge and every on-screen clock).
- Shared RAM: plain memory; the C76 BIOS is absent, so the input mailbox (0x1fa0bd02..) idles at 0xffff. Mapping the PSP buttons into it is a later unit (find the readers at 0x8005c8cc, 0x80012138).
- GPU VRAM is 2 MB (1024x1024): texture page Y = bit4*256 + bit11*512 of the texpage word; GP0 A0/C0/80/02, CLUT Y, E3/E4 Y use 10 bits (src/gpu_*.c). Logo TIM sits at (0,512).

## GPU image store (replaces the VRAM mirror)
Every GP0 A0/DMA2 upload, outside-frame fill and VRAM copy becomes an image (rect + halfwords) in one 3.5 MiB pool (gpu_images.c).
A draw finds the newest image under its texture page; the GE samples 4/8-bit texels in place (pointer = page origin, aligned down
to 16 bytes, plus a texel offset in the vertex UVs). CLUTs are read in place; 15-bit pages are converted once in place in their image block. Fully covered images
are freed at the end of the frame. Vertex UVs are texel<<5 with TexScale 1024/size.
