# Native-exec plan (R3000 guest code on Allegrex)
Guest code = ROM 0x20038.. linked at RAM 0x80008000. Allegrex runs MIPS-I integer code natively.
Blockers (see tools/mipscompat.py): 
1. Absolute addresses: 8804 lui 0x80xx + j/jal 6341 -> static relocation pass (guest RAM off X -> host base+X); patch lui imm and data pointer tables; or load via stub that rewrites at load time.
2. COP2/GTE (~1200 sites): Allegrex has no GTE -> rewrite each site to a jal into a software-GTE (or VFPU) routine; same patch pass.
3. syscall/break (924): trap -> HLE (BIOS A0/B0/C0 calls, kernel ops).
4. Hardware regs 0x1F80xxxx (GPU GP0/GP1, DMA, IRQ, timers, SPU/C352) and ROM windows 0x1F000000 (data ROM), 0x1FC00000: redirect loads/stores via patch to HLE shims or mapped buffers.
5. Load delay slots: 0 hazards found -> no rewrite needed. COP0 only 2 uses.
Portable core: same patched image + HLE layer per host (PSP, plus any other MIPS target).

## Measured by tools/coverage.py (catalog/COVERAGE.md is regenerated; numbers below as of this session, 1023 routines / 99,062 instructions)
- 85.1% of instructions run unchanged on Allegrex; 13.7% need only the mechanical load-time relocation (lui of RAM, j/jal targets, scratchpad base; shim `reloc`); 1.3% (1,269 instructions) need a host shim:
  HW 502 (219 are `lui` bases; System 11 bank-select 1fa1002x, shared RAM / sound 1fa0xxxx, key/EEPROM 1fa2xxxx, program-ROM window 1fc2xxxx, debug port 1f802041), GTE 714 (regs 378 + mem 252 + 84 ops), COPX 23, BIOS 14 stubs (A0:13/15/17/19/1B/25/2B/2F/3F/49/72, B0:17/19, C0:0A), syscall 7, COP0 4, break 5 (the 858 compiler div-by-zero guards `break 6/7` stay native: same trap).
- 0 load-delay hazards; indirect jr/jalr (about 79 + jalr) run as-is but their pointer tables need the data-pointer relocation, so they require `reloc` too.
- Method: write the shim, tag it in src/ with `@shim NAME`; routines become addressable, then complete by cascade. `tools/coverage.py shims` ranks shims by routines blocked, `explain ADDR` lists a routine's sites.
- Rule of thumb for the engine: prefer a shim (a site patch / host function for ONE instruction) over `@host` (replacing a whole routine); `@host` code is not native and the report counts it separately.

## Coverage tool v2 (2026-12-20) - what changed and what it found
- `python3 tools/coverage.py todo` is the work list. It prints REMAINING n and exits 0 only when every unit is implemented and tested and nothing is undecided: that is "playable". Units = shim families, devices, platform services (catalog/services.cfg), decisions (catalog/decisions.cfg). Tags: `@shim`, `@service`, `@tested` (units ids from `todo --all`).
- The boot code runs in place from ROM (0xbfc20038) and calls/reads the game image through the ROM window (`jal 0x8fc20258`, `lui 0x1fc2`). These are now aliases of the loaded image (auto patch), not devices; the boot call tree is visible (1041 routines found, was 1023).
- Constants are tracked over the control-flow graph (joins keep a value only when all paths agree); load-delay hazards are checked across branch/jal delay slots (still 0 found); small `lui` (0x0001..) are constants unless proven addresses (25 reviewed in decisions.cfg).
- Blind spots, listed in catalog/blind.tsv: 27 device pointers escape through globals/arguments (e.g. routine 0x80069a10 stores hardware addresses into globals at 0x802b5890-0x802b58a8), so some device accesses are invisible to the scan; the GPU draw path is still unlocated (service `gpu`, research first).
