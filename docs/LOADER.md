# Loader (src/loader.c, reloc_apply.c, image_relocs.c, guest_call.S)
Image = program ROM 0x20000.. (guest 0x80008000..). Bytes 0..0x8000 = Sony crt0 linked for the ROM window, run in place; it
clears RAM from 0x80010000 and copies ROM 0x28000.. there (3 MiB), then `jalr` into the game at 0x80010000.
- Host layout (one 64 KiB-aligned block): guest RAM 4 MiB | ROM-window mirror 0x310000 (image + zero fill).
- The mirror is relocated once, **before** the crt0 runs, so the crt0's own copy delivers an already relocated game.
- Patch rules (tools/mkreloc.py is the reference, `tools/host/reloc_test.sh` proves C == Python): lui hi16 of RAM / ROM window / scratchpad,
  j/jal targets (RAM or ROM window), data pointers + jump tables (1320), the crt0 copy table (3 words). The table = addresses + kinds only.
- Bases are 64 KiB multiples, so only the `lui` changes; the `addiu/lw/sw` low half is untouched.
- Entry: `guest_call(win+0x38, gp, 0)`; gp = guest 0xa0012ff0 (kernel value; the crt0 helpers use `-32752(gp)` globals). The crt0 sets its own sp.
- Not covered here: hardware windows (`lui 0x1f80/0x1fa0..`) = unit hw:base; BIOS stubs; GTE.
- Known gaps: 1 device pointer in data (0x800841a4 = 0x1fa30400, EEPROM) is left for the hw units. Status: PSP side not run.
