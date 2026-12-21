# Sound (WIP)
- dc1sprog.6d (256KB) is NOT a big program: only ~38 instructions of real M7700 code, reachable from 0x080104 (init: CLM, LDM vectors -> RAM 0x012c.. etc, copies 0x177..0x210 to RAM 0xb900 as IRQ stubs that JSR into the internal BIOS, RTL back to BIOS). Full disassembly: disasm/sound_c76_080000.asm (tool: tools/m7700dis.py, tables from MAME m7700ds.cpp).
- Everything after ~0x20c is bytecode-like DATA (sequence/music scripts + voice tables) interpreted by the C76 internal BIOS driver, which we don't have. Header at 0x080002: bytes 04 00 40 00 (unknown).
- => The PSP port needs its own sound driver: decode these sequence scripts + the main-CPU->C76 command protocol (shared RAM 0x1fa04000, find writes in game code) and play samples from dc1wave.8k through a C352-like mixer (C352 sample encoding: 8-bit mu-law-like/linear; registers in MAME sound/c352.cpp).
- dc1wave.8k (4MB) = C352 PCM sample bank; sample table lives in sprog data (not yet decoded).
