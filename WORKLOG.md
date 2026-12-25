# danceyes PSP port - worklog (one line per new repo / build)
- repo: danceyes - new project skeleton (disasm/ tools/ src/ docs/ out/)
- tool: tools/romview.py - raw ROM -> PNG triage viewer (python, no compile)
- note: inputs are Namco arcade ROM dumps (dc1rom0-3 u/l 16MB, dc1wave, dc1vera x2, dc2verb x2, dc1sprog); no main-CPU program ROM present yet
- no builds yet (per instructions: compile tools only)
- tool: tools/s12rom.py - interleave 2l/2j (verb) and 2k/2f (vera) byte-pairs into 2MB images
- tool: tools/mipsdis.py - R3000A + COP0 + GTE disassembler (python)
- finding: dc2verb = MIPS R3000 boot/program at 0xBFC00000 (BIU write to 0x1F801010) => PSX-class arcade hardware
- finding: verb.bin = System12 BIOS (COH-OS.2.0 kernel) in first 0x20000; game program header at verb+0x20000 (entry ptr 0x1fc20038, "Lisenced by Sony" sig); game code runs ~0x20038..~0x1c0000
- finding: strings say SYSTEM11 SELF-TEST => Namco System 11 (not 12). Game = Dancing Eyes (1996 NAMCO), Sony libgs/libgpu in program, models as .rsf files (chr_MY_A_01.rsf ...) stored in program ROM from ~0x100000, TMD/TIM handling, 'modelLoad form Rom/Flash Rom'
- tool: tools/lz.py - resource LZSS decompressor ported from game code (ROM 0x319cc); verified: output consumes whole input, 206093->553484 etc.
- finding: verb+0x100000 = resource directory, 16 entries (size,start) pairs; files at +0x84.. each LZ-compressed; decompressed header has total size at +0x28
- tool: tools/dataextract.py - parse data-ROM (0x1F000000) directory and decompress all 41 files (one per stage: matches 41 stage names in game); all consume exactly their packed size
- tool: tools/rsfdump.py - split program-ROM archives 0/14 into 199 named .rsf sub-files (chr_*, SC31_*, ITA_*)
- finding: data ROM = dc1rom0..3 pairs concatenated (u=odd bytes, l=even bytes); directory at start: (size,start) pairs; same LZ + same container header as program ROM files
- tool: tools/mipscompat.py - native-exec compatibility scan of game code (ROM 0x20038-0x96000): 0 load-delay hazards; ~1200 GTE/COP2 sites (144 cmds, 637 mfc2/mtc2/cfc2/ctc2, 423 lwc2/swc2); 924 syscall/break; 8804 lui 0x8xxx absolute refs; 289 lui 0x1fxx (ROM/IO)
- DIRECTION CHANGE (user): goal = run original R3000 MIPS code natively on PSP (Allegrex) + a second MIPS platform; HLE hardware/BIOS at edges, not a rewrite
- session resume: unpacked previous zip + ROMs into rom/; regenerated out/ (verb.bin, vera.bin, data.bin, 41 stage files, 199 prog sub-files) with existing tools; machine has nproc=1
- DIRECTION (latest user msg): faithful game ENGINE for PSP (not emulator, not line-by-line, not native-exec); docs/NATIVE_PLAN.md kept only as reference. Order: assets -> display -> disasm as reference -> start screen -> intro
- tool: tools/rsfmodel.py - .rsf model parser; verified on all 147 prog-ROM models: prim area ends exactly at vertex block, 0 out-of-range indices
- tool: tools/vramview.py - stage texel/CLUT block viewer; finding: stage file = [0x30 node table][0x1ae4 model archive][CLUT 256x16bit x44][texels 8bpp 256 wide x1792 rows]
- tool: tools/rsfpack.py - generic container parser (stage files + 16 program archives share header: nodes/models/CLUT/texels); tools/rsfrender.py - flat-shaded model preview; tools/export_ita.py - exports 13 stage-select portraits (ITA_*, 144x192, 8bpp+CLUT) to PNG
- finding: rsf prim colours at +0x14, UV = u[4] @+12, v[4] @+16 (small units); models verified visually (player, enemy, spider, fish)
- finding: archives 0/14/15 (chr/SC31/MAP) texel blocks start with a descriptor header (arc0: 0x52 entries, type 1, ...); each texture region needs its own CLUT, so a CLUT0-only render is wrong; prim +0x24 word is NOT the texture id (mostly 0). Next: decode the texel-block descriptors + model u16 @0x2c to bind textures/CLUTs to prims
- packaging: zips ship rom/ + disasm/ + tools/docs only (<30MB); out/ dropped, regenerate with tools/build_out.py; see KEEP.md
- tool: tools/build_out.py - one-shot regeneration of out/ from rom/danceyes.zip
- tool: tools/m7700dis.py + m7700_tables.py - Mitsubishi 7700 (C76 sound CPU) flow disassembler (opcode tables from MAME m7700ds.cpp); disasm/sound_c76_080000.asm: sprog code = tiny init + RAM stubs, rest is sequence DATA for the undumped internal BIOS (docs/SOUND.md)
- finding (MAME namcos11.cpp): memory/bank map + C76 map recorded in docs/HARDWARE.md; dc1vera = 2nd 2MB of main program region, 50-entry u32 offset table, nibble-gradient-looking data (graphics/video?) - NOT decoded yet
- session resume (5): unpacked zip + PSP SDK archives; regenerated out/ with build_out.py (1.5s)
- tool: tools/chrtex.py - exports arc00 texture page (4bpp low-nibble-first, 512 wide, 82 x 16-colour palettes); finding: chr page = HUD/effect sprites, not model skins
- finding: texel block header decoded (N, M, N x {tpage,u0,v0}, pages) - verified by exact length match on 5 files; binding is per object instance (+0xa0 texture idx), from disasm 0x80012fe0/0x80013888
- tool: tools/stagetex.py - exports each texture entry (page + its CLUT) of a stage/archive as coloured PNG; stage 00 exports show real skin/eye/hair/cloth/scenery textures
- tool: tools/uvprobe.py - UV-scale/texture-entry probe (inconclusive; per-instance binding means the stage script, not the model, picks the entry); finding: SC01 *_env models are type 3/7 (env-mapped/lit, no UVs), type 2/6 textured, UV bytes 0..31 (BED up to 63), 4bpp page entries are body/face atlases
- tool: tools/mkpak.py - builds out/psp/ITA.DPK (13 portraits 256x256 8bpp + 5551 CLUT) for the PSP; verified by host-side decode (ita_portraits.png)
- src: PSP engine v0 (main.c, dpk.c/h, Makefile): portrait viewer via GU T8+CLUT sprites. WRITTEN ONLY - not compiled (no psp-gcc here; instructions: compile tools only)
- session resume (6): unpacked zip + SDK; zip had lost the title work, rebuilt it. tool: tools/tim.py (PSX TIM parser); dc1vera = 49 TIM images (VRAM x,y kept). tools/mkpak.py -> DPK2 (ITA.DPK + UI.DPK, header 16-aligned); tools/dpkview.py (host preview of the PSP draw, incl. title composite + contact sheet)
- src: gfx.c/h (GU T8+CLUT sprite layer), main.c title (logo 36, PUSH START 13, namco 35) -> portrait viewer. WRITTEN ONLY, not compiled
- tool: tools/xrefs.py (lui+addiu/ori/load address xrefs in game asm), tools/tasks.py (lists all 43 task creations: name + entry fn) -> docs/TASKS.md; finding: no FMV intro, intro = attract loop driven by SEQUENCE (6-state) + DEMO_PLAY (11-way) + RANKING/staff/ENDING tasks
- tools/psplink/ (run.sh, sym.sh, wsl-usb.sh, attach-psp-wsl.ps1, udev rule, README) adapted from the Yoshi port: builds src/ as DancingEyes.prx (Makefile BUILD_PRX=1), stages UI.DPK/ITA.DPK on host0:/, ldstart, tails de_log.txt; src/log.c/h crash-safe de_log()/DE_STEP; main.c logs steps. NOT run (needs a PSP)
- tool: tools/coverage.py - native-execution port coverage: classifies every instruction of the 1023 game routines as native / auto-relocation / needs-shim (GTE, HW, BIOS, COP0, break, hazard), builds the call + address-taken graph, cascades 'complete' from `@shim/@host/@skip/@ran` tags in src/; commands: (none) | shims | next | explain ADDR | check; writes catalog/{routines,sites,shims}.tsv + COVERAGE.md; milestones in catalog/milestones.cfg. Result: 85.1% native as-is, 13.7% relocation, 1.3% needs a shim. Extended game code range to 0x8007f000 (BIOS stubs at 0x8007dd00+)
- session resume (7): unpacked danceyes zip + hb_stuff SDK archives; nproc=1
- tool: tools/verasheet.py - renders all 49 dc1vera TIMs + labelled contact sheet; finding: 19-25 JP tutorial captions, 37-43 EN captions, 44 = overseas logo (no katakana), full id table in docs/TASKS.md
- tool: tools/textui.py - host re-implementation of the game text engine (control codes, 2 fonts) + RANKING screen render (out/png/ranking.png, matches arcade layout); decoded default ranking table + stage names; docs/TASKS.md updated
- src: logical 640x240 canvas (gfx_quad), text.c/h text engine, attract.c RANKING screen, main.c TITLE<->RANKING loop; log.c/h moved into src/. WRITTEN ONLY, not compiled
- fix: renamed src/log.[ch] -> src/de_log.[ch] (user build: "log.h" resolved to another header => implicit de_log/DE_STEP); Makefile INCDIR=. ; title composition (title_draw in main.c exact coords) + tools/verasheet_lib.py + textui title render included
- fix: red screen = packs not found (out/ not shipped); out/psp/{UI,ITA}.DPK (1.8MB) now shipped in zip; dpk.c searches cwd/argv0 dir/ms0:/PSP/GAME/DancingEyes/host0:; fail screen red=UI magenta=ITA
- fix(setup): removed every hard-coded device/path (ms0:/PSP/GAME/DancingEyes, host0:, argv[0] search): SDK libcglue sets cwd to the EBOOT folder, so relative names work everywhere
- src: game now reads danceyes.zip (same folder as EBOOT) via miniz (psp-packages) - new rom.c/h, rom_codec.c/h (interleave, LZ, TIM in C), assets.c/h; pre-built UI/ITA .DPK files and dpk file loader removed
- tool: tools/host/test.sh + romtest.c - host build (gcc, ASan/UBSan) of the shared loader code; output byte-identical to tools/mkpak.py on UI.DPK (49 images) and ITA.DPK (13)
- tool: tools/host/syntaxcheck.sh - -fsyntax-only of src/*.c against the real PSPSDK headers from hb_stuff (catches implicit declarations like the earlier de_log error)
- tools/psplink/run.sh: stages danceyes.zip on host0:/ instead of DPK packs; tools/mkpak.py kept only as the test oracle (now 16-byte aligns textures); zipup.sh drops out/
- build.sh at repo root: checks PSPDEV/toolchain, installs miniz via psp-pacman if missing, make -j$(nproc) in src/, assembles dist/DancingEyes/{EBOOT.PBP,danceyes.zip}; './build.sh clean' removes products (not run here: no psp-gcc)
- tool: tools/coverage.py v2 - todo/PLAN with units + exit status 0 = playable, ROM-window alias, CFG constant flow, delay-slot hazards, blind-spot list (catalog/blind.tsv), selftest; catalog/services.cfg + decisions.cfg added
- fix: tools/coverage.py - only kuseg/kseg0/kseg1 values are addresses (7 `lui 0x2000` GPU/bit-flag constants were counted as RAM relocations); string bytes that decode as j/jal (2 sites in the boot region) are no longer flagged
- tool: tools/mkreloc.py - generates src/image_relocs.c (14912 patch sites: addresses+kinds only, validated against the ROM) and holds the Python reference of the relocation rules
- src: reloc_apply.c/h (pure-C relocation pass: lui/j/jal/data-pointer/ROM-window alias/scratchpad) + generated image_relocs.c; tools/host/reloc_test.sh: C == Python byte-identical for 2 base pairs + negative tests (ASan/UBSan). WRITTEN, host-tested, PSP side not compiled
- src: loader.c/h + guest_call.S - allocates guest RAM + ROM-window mirror, relocates the mirror, enters the crt0 natively (gp = kernel value); syntaxcheck OK; unit `loader` done (47 remaining); docs/LOADER.md
- src/tool: hw:base done - RK_LUI_DEV relocation kind (204 device-window lui sites -> host windows: scratchpad / 4x64K device block / data-ROM pages); loader allocates them; reloc_test C==Python
- src/tool: bios:A0:3F done - bios_trampoline (guest_call.S) + bios_calls.c dispatch + bios_printf.c formatter; RK_BIOS_STUB patches all 15 BIOS stub tails (jr t2 -> j trampoline), kind field widened to 4 bits; printf_test + reloc_test pass on host
- src/tool: hw:postport + hw:memctrl done - devices.c/h (write-only registers: the guest's own store into the scratchpad-backed window is the device; readback for the log); tools/host/devwin_test.py checks all 282 device accesses land in their windows
- tool: tools/ptrslots.py + catalog/hw_ptr_sites.tsv - found the GPU interface: the PsyQ libgpu driver reaches GP0/GP1/DMA2/DMA6/DPCR through device pointers in a data table (0x800b8bc8..): 76 load/store sites the lui scan could not see
- src/tool: hwtrap.c + hw_trampoline (guest_call.S) + tools/mkhwsites.py/image_hwsites.c - 344 native device loads/stores (rombank, shared RAM, key chip, libgpu pointers) patched into per-site stubs -> C device registry (hw_register_device); delay-slot sites redo the branch in the stub. WRITTEN, not run
- src: GPU on the GE (gpu_vram/gpu_texture/gpu_ge/gpu_commands/gpu_registers): GP0/GP1 + DMA2 ordering-table walk + DMA6 clear -> GE draw calls, textures copied by the GE from the VRAM mirror, STP/semi-trans via GE blend; guest RAM pinned to one 16 MiB window (24-bit OT links). WRITTEN, syntax-checked, not run
- src: main.c now boots the ORIGINAL game natively (loader_load -> loader_run_boot); old title/ranking/portrait viewer (dpk/assets/gfx/text/attract) removed; gpu_ge_init does GE bring-up (sceGuInit, 480x272 buffers, display) and presents on vblank
- fix: main.c opens danceyes.zip (rom_open) before loader_load; the removed assets.c used to do it (boot failed with 'ROM zip not open')
- fix: PSP_HEAP_SIZE_KB(12 MiB) so the C heap leaves the fixed guest-RAM window 0x09800000 free (alloc failed 0x800200d9); loader logs free memory on failure
- fix: guest RAM no longer at a fixed address: PSP_SMEM_High in the user partition, loader checks it does not straddle a 16 MiB window
- fix: bios_trampoline passes table/function/guest_sp in $8-$10 (psp-gcc EABI passes args 5-8 in registers; the stack copy made bios_dispatch read garbage)
- src: bios_calls.c now has A0 strcat/strcmp/strcpy/strlen/toupper/memset, the BIOS rand (original LCG), GPU_cw -> gp0_write, CdRemove/ChangeClearRCnt/SetCustomExit stubs; setjmp in asm (bios_trampoline)
- src: kernel_traps.c - 4 in-place patches: EnterCriticalSection/ExitCriticalSection syscalls, mfc0/mtc0 status (the other syscall/break/COPX coverage entries are data after 0x8007e090)
- fix(black screen): crt0 writes the board watchdog at 0x1fb00000 (3 lui sites the coverage scan never saw) -> invalid PSP address -> fault. New 5th device window (RK_LUI_DEV 0x1fb0 -> dev+4*64K) in reloc_apply.c/h, hwtrap.c, tools/mkreloc.py
- fix: crt0 sound-driver island (image 0x538..0xf60, reached only via a function-pointer table, partly linked for RAM 0x803fxxxx) was never relocated: mkreloc.py now scans it (lui/j/jal + the 5 table pointers at 0x880); relocs 15131 -> 15263; reloc_test C==Python PASS
- fix(crash 'no device at guest 1fa0bea0'): hwtrap had no model for shared RAM, rombank or key chip (only gpu/dma were registered) -> src/devices.c: sharedram (window-backed, input mailbox idle 0xffff), rombank (-> data_rom_select), keycus C431 (2-phase challenge answers from the game's polling loops); devices_init() called by loader. WRITTEN, host-checked only, not run on a PSP
- src: data_rom.c/h + rom.c rom_read_range: data ROM bank registers load the 1 MiB slot (entry = ((v&0xc0)>>4)+(v&3)) into the guest window; reads a member range directly when the zip stores it uncompressed (deflated zip: inflates up to the range, slower)
- fix: data-ROM window was 22 pages but the game adds table offsets up to 8 MiB to lui 0x1f00 -> GUEST_DATAROM_WINDOWS 0x80 (8 MiB) in reloc_apply.h + tools/mkreloc.py; reloc_test C==Python; PSP_HEAP_SIZE_KB 12 -> 8 MiB to make room
- tool: tools/host/databank_test.sh - bank loader output byte-identical to Python interleave, from the original zip and a stored-member zip (PASS)
- fix(OOM 0x800200d9 on PSP-1000): program ROM now streamed into the window (rom_read_pair_range, 128 KiB heap, host test tools/host/progread_test.c OK) instead of a 4 MiB buffer; heap 8 -> 5 MiB; GPU pools trimmed (texture pages 24 -> 16, vertex pool 1 -> 0.5 MiB); loader logs user free / largest block. Budget: 4 RAM + 3.1 window + 8 data ROM + 5 heap = ~20 MiB of ~24. NOT run on a PSP
- src: exhaustive trace layer - de_log.c (seq/time stamped lines, flight-recorder ring, live budget + sampling), trace.c (region map, address classification, instruction/EA decode, call-chain scan, fatal report), fault.c + fault_entry.S (CPU exception report on a private stack), monitor.c (stall/heartbeat thread), bios_names.c; BIOS/hw/dev/rom/gpu/ge/loader log every call/access/command; hwtrap sites carry their guest pc; bios_dispatch gets the guest ra; unknown device / unimplemented BIOS now end in a full report instead of a bare exit. host syntaxcheck OK, NOT compiled or run on a PSP
- tool: tools/crashdecode.py - annotates de_log.txt with routine names and the original disassembly around every guest address of a crash/fatal/stall report; docs/TRACE.md
- fix(link): sceKernelRegisterDefaultExceptionHandler undefined - module is now kernel-mode (PSP_MODULE_KERNEL) and links -lpspkernel (the import lives in ExceptionManagerForKernel)
- 2026-12-20: mkreloc.py now relocates initialised data pointers (function/jump/driver tables, +327 WORD_RAM sites, e.g. the GPU ops table at 0x800b9700 that ResetGraph jumps through); unrelocated entries were the boot crash after ResetGraph
- 2026-12-20: WORD_SCRATCH relocation kind: untrapped guest device pointers (I_STAT/I_MASK/root counters/DICR in the libapi tables) now point at plain scratchpad memory, cleared at load; fixes native loads from unmapped 0x1f80107x during ResetGraph
- 2026-12-20: fix(hwtrap): the real ResetGraph crash - `j stub` runs the NEXT word as its delay slot first (lui v1 clobbered the base reg of sw v0,0(v1) at 8007a2b8, and slots ran twice / branches or 2nd sites landed in slots). Patching is now per unit (run of sites + one tail word, tail/branch+slot copied into the stub; 6 branch-target tails patch the word before; 18 delay-slot sites redo the branch). Planner checked on all 344 real sites in Python; syntax-checked against the SDK; not compiled/run
- 2026-12-20: fix(hwtrap): a run of consecutive sites needs 3 words per site, so the per-unit 28-word cap rejected site 43 (-7); only the shared pool is bounded now
- 2026-12-20: fix(hwtrap): site 148 (80057c1c) clashed with the previous unit (-10): a plain tail followed by another site is now absorbed into the same unit (27 cases); planner re-simulated on all 344 sites with patch-word clash detection, 0 errors
- 2026-12-20: fix(hwtrap): planner scratch (a 1.9 MiB copy of the image + bitmaps) was never freed and starved the GPU texture cache init (texture_init=-1, "out of memory"), which also left the crash reporter without memory - now freed at the end of hwtrap_install
- 2026-12-20: fix(reloc): the zip lacked the "relocate every absolute address in the code range" pass: 744 j/jal and 766 lui sitting in code the call-graph never reached (reached via pointer tables) still held raw guest addresses, so the game jumped into PSP kernel memory right after the ResetGraph printf (silent freeze; audit: 635 j/jal unmapped, 751 lui). mkreloc.py now relocates them (lui only when its first consumer is an address use; compare constants such as lui at,0x8000 stay): 15598 -> 16996 entries, reloc_test C==Python PASS
- 2026-12-20: tool: tools/host/r3000sim.c + r3000sim.sh - HOST-ONLY runner: executes the relocated image (same reloc_apply.c table, same windows/addresses as the PSP log, kernel patches, BIOS-stub target) with BIOS/GPU/DMA/key-chip models; reports unrelocated addresses, missing devices and hangs without a PSP; matches the PSP log through ResetGraph
- 2026-12-20: fix(hwtrap): hw_access read $zero from an uninitialised trampoline slot (every `sw zero,..` to a device wrote garbage, e.g. DMA2 BCR <- 08065d78); regs[0] = 0 now
- 2026-12-20: fix(reloc): mkreloc.py lui_is_address ignored a base-register use in the delay slot of j/jal/jr (800796ac lui at,0x8021 + j + sw -3156(at) stayed unrelocated; found by r3000sim); +55 lui relocs
- 2026-12-20: fix(freeze): the first cop2 instruction (ctc2 at 800754bc, right after the display-mode write) ran as a VFPU opcode on the Allegrex and froze the boot (the monitor thread starved too); new src/gte.c = GTE register file + mfc2/cfc2/mtc2/ctc2 + lwc2/swc2 + RTPS/RTPT/NCLIP/AVSZ3-4/MVMVA/OP/SQR/GPF/GPL/DPCS/DPCT/INTPL/NCS/NCT/NCDS/NCDT/NCCS/NCCT/CC/CDP/DCPL; all 714 cop2 sites are now trapped through the hwtrap planner (merged with the 344 device sites; tools/host/plancheck.py replicates the planner: 1058 sites, 0 errors); matrix products still integer C - VFPU slice next
- 2026-12-20: fix(boot): ScreenFontLoad copies 0x70000 bytes from guest 0x1fe00000 (flash ROM = dc1vera interleaved) which nothing mapped; new LUI_DEV window after the data-ROM window (4 lui sites, reloc C==Python), loader fills it from dc1vera.2k/.2f (512 KiB); log shows the 'flash-rom' region
2026-12-20 tools/ptrflow.py: CFG dataflow replaces ptrslots.py for device-pointer sites (delay slots, branches, pointer-table functions); hw_ptr_sites.tsv 76 -> 98 sites, fixes the DPCR/GP1 crash at 8007a2ec found under PPSSPPHeadless
2026-12-20 vblank interrupts: I_STAT/I_MASK trapped device + synchronous delivery of the game's own libapi dispatcher (0x8007d5b0) from the hw trap, critical-section flag stubs; VSync no longer times out
2026-12-20 B0:17 ReturnFromException is a no-op inside the vblank dispatcher run (its epilogue returns to devices_irq_poll); fixes the FATAL after first vblank
- 2026-12-20: VSync wait loop (guest 0x8007d284) replaced by native guest_vsync_wait in devices.c via vsync_wait_hook patch: the spin read only guest memory so the vblank interrupt was never delivered (all VSync timed out, black screen)
- 2026-12-20: rom_read_range keeps its inflate streams open between calls (was re-inflating the member from its start on every 64 KiB step: data-ROM bank loads took minutes)
- 2026-12-20: hwtrap spin finder: dumps the guest call chain at 100k/400k/1.6M trapped accesses (game spins in a wait loop after the data-ROM loads, caller unknown)
- 2026-12-20: memory meter ported from Links psp_memory.c (malloc probe thread, first sample 2 s then every 3 s, [MEMORY] line per sample in de_log.txt); ROM streaming holds a probe lock
- 2026-12-20: de_log_commit reopened de_log.txt without O_CREAT, so the file stopped at the first commit (2 s) in every run; reopen now uses O_CREAT|O_APPEND
- 2026-12-20: memory meter probe sleeps 1 ms every 64 held blocks (it starved the equal-priority game thread: PPSSPP run froze at 2 s with no MEMORY sample)
- 2026-12-20: EBOOT is now a USER-mode module; kernel-only work (exception handler registration, de_kernel_call) moved to an embedded kernel helper dekernel.prx loaded into the kernel partition at start (kernel_bridge.c, same scheme as Links kirkrng/kcall)
- 2026-12-20: dekernel.prx failed to link with libpspdebug (ld: invalid operation); it now carries the SDK's exception stub (exception_asm.S) and trap entry itself and links only libpspkernel
- 2026-12-20: memory meter probe compiled into an endless loop (GCC removed the malloc/free pair; PPSSPP profile showed beq-self at the meter thread): memory_meter.o now builds with -fno-builtin-malloc/free like Links and the probe pointers are volatile
- 2026-12-20: user-mode build linked -lpspkernel, which binds sceKernelMaxFreeMemSize etc. to the SysMemForKernel stubs (PPSSPP: unresolved import SysMemForKernel/a291f107 killed the meter thread; also the bogus 2097280 KiB 'largest block'); -lpspkernel removed from LIBS so the user stubs (libpspuser) are used
- 2026-12-20: fix(log): de_log_commit no longer closes/reopens de_log.txt (reopen failed with 0x8002032c on PPSSPP, so the file ended at the first monitor commit, 2 s); the fd opened at init stays open, every line is one unbuffered sceIoWrite, no console-only fallback
- 2026-12-20: diag(black screen, PPSSPPHeadless): boot finishes the data-ROM loads at 8.3 s, then the game spins in VSync/DrawSync called from 80010198 (jal 80078188) inside the function entered by jalr at 80008230; frames stop at 61. Cause not yet found
- 2026-12-20: fix(black screen): game's frame-pacing loop at 0x800101c4 waits for GetRCnt(1) > target but the root counters were plain scratchpad (never counted): GetRCnt (0x8007df1c) and ResetRCnt (0x8007dfb8) are now native C (devices.c guest_get_rcnt/guest_reset_rcnt, time-driven, 16 bit, per-counter reset base) via j-patches in kernel_traps.c + hooks in guest_call.S; host syntaxcheck OK, NOT run on a PSP
- 2026-12-20: fix(crash 'SIGSEGV read at 1ff0011c' in motionLoad 0x80017990): flash ROM (dc1vera.2k/.2f) is 2 MiB at 0x1fe00000..0x1fffffff but only 512 KiB was mapped and lui 0x1ff0 was never relocated; now 2 MiB window (GUEST_FLASH_WINDOWS 0x20, loader reads all of it), lui 0x1fe0..0x1fff relocate page-wise (reloc_apply.c, mkreloc.py incl. the 2 new 0x1ff0 sites, image_relocs.c 17052 -> 17054); reloc_test C==Python PASS, syntaxcheck OK. Costs +1.5 MiB: user partition free after load drops from ~1805 KiB to ~270 KiB. NOT run on a PSP
- 2026-12-20: fix(crash 'SIGSEGV read at 1fd00004' in modelFLLoad 0x80016f38): 0x1fc00000..0x1fdfffff is the program ROM (dc2verb) = the image window, so the 2 lui 0x1fd0 sites (80016f58, 80016f68) are ROM-window aliases: mkreloc.py marks them LUI_ALIAS (image_relocs.c 17054 -> 17056); reloc_test C==Python PASS, syntaxcheck OK. NOT run on a PSP
- 2026-12-20: fix(black screen with ~400 polygons/frame in gpu_ge.c): the GE divides 16-bit vertex positions by 32768 in transform mode (docs: ge-vertex-pipeline) but the projection/view matrices assumed raw pixels, so every primitive collapsed to a dot at the corner; projection now scales by 32768 and the view translation is in normalised units.
- 2026-12-20: feat(perf + coin): src/perf.c cost-center profiler for the game thread (guest gte hw gp dma bios irq vsync ge tex vram gesync present rom log + probe estimate; timestamp chain so buckets sum to the wall time; one [PERF] line per second with ms/frame, sum=, preempt=, per-frame trap/primitive counts); SELECT = insert coin (src/input.c bumps the 16-bit coin-1 counter at 0x1fa0bd1e that COIN_MGR 0x80057b2c reads); input mailbox idle is now 0 (active-high: bit-reversal tables, rising-edge coin logic, 'any input' waits), was 0xffff; syntaxcheck OK, NOT run on a PSP
- 2026-12-20: fix(input): PSP d-pad/face buttons/START now drive the active-high input word 0x1fa0bd02 (bit assignment is a first guess), so the 'press any button' screens can be skipped after the idle-polarity change; syntaxcheck OK, NOT run on a PSP
- 2026-12-20: fix(input): mailbox 0x1fa0bd02 bits taken from the game's own pad decode (0x80012138): d-pad 0x0800/0x0100/0x0400/0x0200 = up/right/down/left, 0x1000 = action button, 0x8000 = START; syntaxcheck OK, NOT run on a PSP
- 2026-12-20: fix(model load: motion record misaligned -> allocator request 20480 -> NULL channel buffer -> >1000 NULL-page stores): mkreloc.py scanned the whole 1.9 MB image for pointer-looking words and 'lui 0x1fb0/1fe0/1ff0/1fd0', so 80 relocations landed inside the LZ-compressed model/motion archives behind the code and corrupted the streams (guest output lost 9 bytes at 0x609f of model file 15); both scans now stop at the code/data ranges (image_relocs.c 17056 -> 16976 entries); found with PPSSPPHeadless (breakpoint 0x80013454: a0=20480 > free=7712) + offline LZ diff; reloc_test C==Python run; NOT run on a PSP
- 2026-12-21: perf(profiler made cheap): src/perf.c/perf.h now count entries/triangles/draws with plain increments on every frame (no syscall) and read the clock only on 1 frame in 8 (PERF_SAMPLE_EVERY); each timed interval has one calibrated clock-read cost subtracted from the bucket it fell in (was subtracted from guest only -> guest went negative); perf_on_game_thread no longer calls sceKernelGetThreadId on untimed frames; the [PERF] line prints 'timed N of M frames'; NOT built or run
- 2026-12-21: gte: all matrix*vector products (RTPS/RTPT/MVMVA/NCxx/CC/CDP) moved to the VFPU - new src/gte_matrix_vfpu.c/.h (exact via 8-bit hi/lo split, matrices re-split only on ctc2), gte.c wired + Makefile; split proven bit-exact on 200k random/extreme cases (tools/vfpu_split_check.py); host syntax-check OK, NOT built for PSP
- 2026-12-21: fix(build): gte_matrix_vfpu.c used nonexistent VFPU columns C040/C050 (columns are C<matrix><col 0-3><row>); temporaries moved to C100/C110 (assembler errors from the user's build)
- 2026-12-21: gte: register file now lives in VFPU matrices 0..3 (reg n = S[n>>4][(n>>2)&3][n&3], VFPU idx row*32+m*4+c); plain mtc2/mfc2/ctc2/cfc2 -> mtv/mfv and lwc2/swc2 -> lv.s/sv.s are rewritten IN PLACE at load (gte_native_word, hwtrap_install) and no longer trap; only commands and special registers (IR/SZ/OTZ/SXYP/IRGB/ORGB/LZCR writes, VZ/SXYP/IRGB/ORGB/LZCR reads, sext16 and FLAG control writes) stay trapped, synced VFPU<->C copy (sync_in/out) around each trap; matrix kernel scratch moved to matrices 4..7; matrix dirty detected by comparing control words on sync_in; host syntax-check of gte.c OK, hwtrap.c needs the PSP SDK, NOT built
- 2026-12-21: gte fast path: RTPS/RTPT/NCLIP/AVSZ3/AVSZ4 now run with NO trap-time register save or sync - new src/gte_fast.c works directly on the VFPU-resident register file (gr/gw = mfv/mtv, generated src/gte_regs_vfpu.h), gte_fast_trampoline (guest_call.S) saves only at/a0/ra/k0/hi/lo, gte_fast.c + gte_matrix_vfpu.c built with every guest scratch register fixed (Makefile GTE_FIXED), planner picks the trampoline via gte_fast_handles(); shared matrix cache gte_vfpu_matrix_sync replaces the dirty mask; tools/check_fast_objs.sh verifies the objects after a build; host syntax-check OK, NOT built
- GTE on VFPU: gte_fast.c now runs all 22 commands the game uses (lighting, colour, MVMVA, OP, SQR, GPF/GPL, depth cue) straight on the VFPU register file via the lean trampoline; matrix kernel is now always-inline (gte_matrix_vfpu_inl.h) so fast code makes no calls that would clobber guest a1/a2
- 2026-12-21: loader out-of-memory at start (needs 4096+13760 KiB, largest block was 17832 KiB): C heap cut from 5 MiB to 4.5 MiB so guest RAM and windows fit with ~500 KiB to spare
- 2026-12-21: GPU ordering-table walk: packets now execute in place from guest RAM (gp0_run_packet) with an inlined bounds check instead of one gp0_write state-machine step per word (the DMA bucket was ~9 ms/frame)
- 2026-12-21: GPU: quads and rects go to the GE batch as one six-vertex emit (gpu_ge_quad) instead of two triangle emits
2026-12-21: per-site trap counters (top-10 hot sites in each [PERF] line) + inline ALU/VFPU stubs for the remaining cop2 moves (VZ/SXYP/LZCR reads; IR/SZ/OTZ/SXYP writes; 16-bit ctrl and FLAG writes) - no trampoline, no register save
2026-12-21: site counters moved to static arrays (the heap allocations fragmented the heap and GPU texture_init failed with out of memory)
2026-12-21: data ROM no longer resident: the 8 MiB window is virtual (only the 64 KiB directory page is memory, ~8 MiB saved); the game's LZ unpacker 0x800199cc is native C (data_rom.c guest_lz_decompress) reading straight from the ROM zip; flash window split from the data window (RelocBases.flash); NOT built or run
2026-12-21: removed fallbacks: RelocBases.flash is required (no default base), data-ROM streaming stops loudly (trace_fatal) on an unselected bank slot or an unreadable page instead of returning 0 bytes; host tools updated
2026-12-21: fix(crash after first streamed LZ unpack): the motion loader (0x800178c8) reads its directory with plain loads at guest 0x1f150000 (slot 1 page 5) which was no longer resident, so it read unrelated host memory; data ROM backing is now 0x160000 bytes (DATAROM_RESIDENT_SIZE) and data_rom_select loads slot 1 page 5 at window+0x150000 next to slot 0 page 0; NOT built or run
2026-12-21: fix(crash right after modelSCLoad's unpack): the 'j lz_decompress_hook' patch at 0x800199cc left the original 'sw s2,32(sp)' (0x800199d0) in its delay slot with sp not yet adjusted, overwriting the caller's saved ra at sp+32 (modelSCLoad frame: ra at 32) so it returned to garbage; delay slot is now a nop (kernel_traps.c); source stream decoded offline with tools/lz.py matches header size and the end offset in the log; NOT built or run
2026-12-21: startup: removed the host-side ROM CRC-32 check and the image audit pass from loader.c (no guest ROM checksum exists in the game: the 'check 0..4' prints are crt0 copy/clear steps); NOT built or run
2026-12-21: startup: rom/danceyes.zip repacked with every member stored (content identical, 25.4 MB) so the loader's direct reads replace the inflate-from-start reads that cost 0.5 s per data-ROM page and ~1 s for the program ROM; NOT run
2026-12-21: build.sh: output folder is now danceyes_YYYYMMDD/ at the project root (EBOOT.PBP + danceyes.zip), no dist/ nesting
2026-12-21: switched the engine to the JP version only: JP program ROM (dc1vera.2l/2j) loaded, rom/danceyes.zip is the JP set, world->JP address map in catalog/ver_jp_ops.json, JP disasm in disasm/jp/, catalogs and relocation/hw/GTE tables regenerated, kernel/IRQ/LZ hook addresses remapped
2026-12-21: fixed stale CLUT cache: a palette whose VRAM contents changed between frames was reused unrefreshed (wrong colours on characters and backgrounds)
- fix: gpu texture - 15-bit pages derive alpha (0000 transparent, rest opaque) via word-parallel build; sprite UVs widened to 0..511 with x2 GE tex scale (no wrap at 256)
- gte: push_color (RGB FIFO shift, >>4, 0..255 clamp, R/G/B saturation flags, colour pack) moved from ALU to VFPU (src/gte_fast.c)
- fix: gpu rects - sprites split into <=256 texel tiles with wrapped start UV (full-page sprites no longer collapse to one texel column; font/logo rows at v>=248 no longer smear)
- fix: gpu - queued GE page copies are drained before any VRAM-mirror write (GE reads the mirror at list run time, so mid-frame uploads corrupted earlier draws)
- pack: output zip now includes rom/danceyes.zip
- FIX (root cause): gpu VRAM mirror 1024x512 -> 1024x1024, texpage Y bit 11, 10-bit Y in GP0 A0/C0/80/02/E3/E4/CLUT; textures at y>=512 were aliasing onto the frame buffer rows (all rects=0 in log: earlier sprite fixes were not the cause)
- fix: boot - heap 4608 -> 7168 KB (2 MiB VRAM mirror made the GPU pool allocation fail, GE never started)
- fix: boot - heap back to 4608 KB; 2 MiB VRAM mirror and 2 MiB texture pages now come from the user partition (gpu_partition_alloc), keeping the guest block layout so the virtual data-ROM window stays below guest RAM
- GPU: replaced the PSX VRAM mirror + page-copy cache with a native PSP image store (gpu_images.c): uploads/fills/copies become images, draws sample them in place on the GE
- GPU: libgpu LoadImage (0x80077f18) hooked natively (load_image_hook -> guest_load_image -> vram_load_block); plan in docs/GE_RENDERER.md
- GPU: libgpu StoreImage/ClearImage/MoveImage/DrawOTag hooked natively (gpu_libgpu.c); DrawOTag walks the ordering table with no DMA2 write
- GPU: libgpu PutDrawEnv's DMA-send jalr (0x800782d8) patched to a native hook that walks the DR_ENV packet directly (draw_env_send_hook); no GP0/DMA2 register traffic for draw environments
- GPU: libgpu driver table (0x800b8730) entries GP1-write, GP0-word-send, linked-list DMA start and ClearOTag replaced by native hooks (gpu_libgpu.c); the table words are rewritten at load
2026-12-21: gpu: native primitive walker src/gpu_prim.c (OT walk, packet decode, display control, no GP0/GP1/DMA state machine) and native libgpu driver routines in src/gpu_libgpu.c written; entry patches, asm hooks, Makefile and deletion of gpu_commands.c/gpu_registers.c still to do; NOT built
2026-12-21: gpu: deleted gpu_commands.c and gpu_registers.c (GP0 state machine, GP1/DMA2/DMA6 device models); new src/gpu_prim.c = native OT walker + in-place packet decoder + display control; NOT built
2026-12-21: libgpu: 13 driver routines (GetGPUstat/info, GP1 write, GP0 array, start OT, ClearOTag, queue add/exec, reset, DrawSync, driver Load/StoreImage bodies) patched at entry to native C (kernel_traps.c driver_entries, guest_call.S GUEST_HOOK); queue and timeouts dropped
2026-12-21: catalog: GPU/DMA/DICR rows removed from hw_ptr_sites.tsv, image_relocs.c (16907) and image_hwsites.c (295) regenerated; reloc_test PASS, syntaxcheck OK
2026-12-21: gpu_images: GE-aligned LoadImage uploads (w%8==0, 16-byte aligned source) no longer copied into the image pool; the image points at the game's own buffer and the GE samples it there (Image.ext); other uploads still copy; NOT built or run
2026-12-21: gpu_images: image pool (3.5 MiB + 0.5 MiB slack) deleted; uploads point at the game's buffer, MoveImage is an alias into the source image rows, fills are colour records; 15-bit page windows (8x128 KiB) and CLUTs keep fixed conversion buffers; NOT built or run
2026-12-21: gpu_images: REVERTED the zero-copy / no-pool change (game upload buffers are reused after LoadImage: corrupted textures in the screenshots); gpu_images.c and gpu.h back to the version from danceyes_20261221_045650
2026-12-21: gpu_images: no pool, no texel copy: uploads (TIM data in the resident stage archive) are sampled in place from the game's RAM with the 16-byte-aligned base + lead halfwords carried into the texture origin (earlier no-pool build handed the GE unaligned pointers: garbage textures); MoveImage = alias, fills = colour records; 15-bit windows + CLUTs keep fixed conversion buffers; NOT built or run
2026-12-21: gpu_images: texels of each upload now live in their own partition block (shared by MoveImage aliases, freed a frame after the last image using it is superseded) instead of a fixed 3.5 MiB pool or the game's reused buffer; fixes the corrupted textures of the in-place build; NOT built or run
2026-12-21: CLUT native: sceGuClutLoad points at the palette row inside its image (no CLUT copy, no signature gather, no 128 CLUT slots); semi-transparent palette draws are one blended pass (assumes the game's palettes carry bit 15 on opaque colours); 15-bit pages keep the two-pass STP variants; NOT built or run
2026-12-21: gpu_images: 15-bit page windows (8x128 KiB) and the per-draw gather/STP two-pass deleted; 15-bit pages sample the image block in place, converted once (0000 transparent, else bit 15 set); no CLUT buffer exists (native CLUT); semi-transparent 15-bit draws now one blended pass; stale CLUT comments removed; host syntax check OK, NOT built
2026-12-21: profiling: [PERF-GUEST] guest hot-site table (guest time charged to the next trap/hook guest address; hook entries store ra in g_perf_site), tools/perfsyms.py names routines from catalog; NOT built or run
2026-12-21: profiling: [PERF-GE] batch-cut reasons per frame, GE probe frame (per-batch finish+sync: GE ms by category, kpx, ns/px, worst batches), ge bucket split into ge (submit) and gebuild (front end); docs/TRACE.md; NOT built or run
2026-12-21: startup "Japan only" text still invisible: NOT fixed (palette conversion tried and removed on request: no texel/palette conversion); GE reads CLUT bit 15 as alpha
2026-12-21: perf: hook-site report addresses now resolve host ra inside guest RAM to guest 0x8xxxxxxx (log showed raw 09bxxxxx); NOT built or run
2026-12-21: gpu_images: palette rows made opaque in place once per image upload (no buffer, no slots; bit 15 set on non-zero entries), every conversion timed: [PERF-CLUT] line (rows, entries, us total/avg/max, ms/frame); NOT built or run
2026-12-21: gpu_images: image_find uses a 32x32 spatial grid index (cells list the images touching them, overflow cells fall back to the scan) instead of scanning all 1024 slots on every cache miss; targets the gebuild bucket (12-39 ms/frame in heavy scenes); NOT built or run
2026-12-21: restored danceyes_20261221_061809 (hardware-profiler attempt dropped); perf: [PERF-GUEST] phases = guest time before each call of the game own load-meter routine (0x80065d70) grouped by the meter colour left in 0x800c94f4..6, i.e. the game own per-phase split of the frame; NOT built
- perf.c/guest_call.S/perf.h: fix stale g_perf_site attribution (unattributed enters now site 1); new [PERF-GUEST] per-phase split by load-meter caller ra (36(sp) of 0x80065d70 frame). Not compiled.
- perf.c/hwtrap.c: full profiling log: [PROF-TASK] per-handler cost by bucket, [PROF-SEQ] task order+us of one frame, [PERF-FRAMES] every-frame times+histogram, top-48 trapped sites, unattributed enters split by bucket. Not compiled.
2026-12-21: tools: old coverage.py + COVERAGE.md + PLAN.md deleted; new tools/gtecov.py (GTE-only, priority list of routines to port, done = @native gte:<ADDR> tag in src) + catalog/gte_hot.cfg; result 55 routines to convert (HOT 18, M2 15, data-ptr 18, unrooted 4; 74 dead library routines not counted); catalog/GTE_PLAN.md, gte_routines.tsv generated
2026-12-21: gte native: src/gte_native.c (SetRotMatrix/SetLightMatrix/SetColorMatrix/SetTransMatrix/SetBackColor 80073af8 80073b28 80073b58 80073b88 80074e00, MulRotMatrix 8007315c, CompMatrix 80072ef0) entry-patched to native C via GUEST_HOOK (kernel_traps.c native_entries); VFPU exact kernel, original register state left behind; 48 routines left; NOT built or run
2026-12-21: gte native: 80067800 TransformVertexTriples, 80067874 ProjectFadeByTable, 8006791c ProjectFadeRamp in gte_native.c (calls gte_fast_command directly, no trap; hooked via native_entries); NOT built or run
2026-12-21: gte native: LightColors 80067a98, LightColorsDepthFaded 80067ae0, LightColorsKeyed 80067c1c, LightColorTriples 80067ca4, LightColorsTinted 80067d14, BoxOutsideScreen 800675c0 (gte_native.c, hooked); NOT built or run
2026-12-21: gte native: polygon builders 80067e2c BuildModelPrimitivesSorted + 800688b4 BuildModelPrimitivesFixedSlot (one section-table implementation; NCLIP/cull/OT link in C, stale-t7 y-test of triangles dropped); NOT built or run
2026-12-21: gte native: TransformPackedVertices 800679c4, CrossProduct 80074cf4, ProjectThreeVertices 800748ac, ProjectVertex 80074880, RotateVector 80073650, RotateTranslateVector 80074900, DepthCueColor 800749c4, DepthCueColorTriple 800749e0, CountLeadingSigns 80074d4c, SetFarColor 80074e20, SetGeometryOffset 80074eb4, SetGeometryScreen 80074ecc (gte_native.c; guest_call.S GUEST_HOOK_STACK for stack args 5..8); NOT built or run
2026-12-21: gte native: 80067274 QuadFacingDepthKeys (+ 800673c4 its second-triangle tail) and 800755a0 SquareRootSeed in gte_native.c, hooked via native_entries; NOT built or run
2026-12-21: gte native: 80073240 MultiplyMatrixInPlace, 800736fc RotateLongVector in gte_native.c, hooked; NOT built or run
2026-12-21: gte native: 80076754 80076870 80076974 80076a94 ProjectTriangleVisible* (one shared body, four vertex-number layouts) in gte_native.c, hooked; NOT built or run
2026-12-21: gte native: 8 triangle packet builders (F3 / FT3 / G3 / GT3, lit by NCCS/NCCT or depth-cued NCDS/NCDT, unlit fallback of the original) 80076bb4 80077080 80076cb0 80077174 80076dd0 80077294 80076f1c 800773d4 in gte_native.c, hooked; NOT built or run
2026-12-21: gte native: 80073ba8 PushGeometryMatrix, 80073c48 PopGeometryMatrix, 80073d78 GetColorMatrixAndFarColor, 80075010 InitGeometryEngine, 80075488 SquareRoot, 80074c9c OuterProduct12, 80074b54 LightColorOfNormal, 80074b74 LightColorsOfNormals in gte_native.c, hooked; NOT built or run
2026-12-21: kernel_traps: native entry check accepts a relocated lui (reloc runs before the check; imm differs, opcode+reg must match) - latent boot failure for the lui-entry hooks
2026-12-21: hwtrap: cop2 sites whose word is no longer a cop2 instruction (entry replaced by a native hook) are skipped instead of being trapped
2026-12-21: gpu_prim: ordering-table walker logs [gpu] BAD NODE (node, previous node + its tag, head, step, address class, first words) for every packet gpu_run_packet drops - names the link that reaches the junk nodes seen after the stage load in de_log; NOT built or run
2026-12-21: gte_native: FT3/GT3 packet builders log [gte] the first 12 lit packets whose code byte is not 0x24/0x34 (with RGBC, RGB0-2, FLAG) - the walker's BAD NODEs in de_log_1 are FT3 packets with command 0x20; NOT built or run
2026-12-21: gte_native: de_log.h include moved above the diagnostic helper (implicit declaration build error); NOT built
2026-12-21: gte_fast push_color: blue channel weight (65536) was applied after the weighting multiply, so packed RGB2 was wrong; reordered; NOT built or run
2026-12-21: gte_fast push_color: blue channel weight (65536) was applied after the weighting multiply (packed RGB wrong); reordered; NOT built or run
2026-12-21: guest_call.S + trace.c: HOOK_TRACE logs the first 2 entries of every native GTE/libgpu hook (name, caller) before it runs, to name the routine the silent crash at ~14s happens in; NOT built or run
2026-12-21: HOOK_TRACE now logs every native hook entry (ra, a0, a1) and exit (v0) once the OT walker reports its first BAD NODE (g_hook_trace_all), to pin the crash that follows; NOT built or run
2026-12-21: gte_native: LightColorsKeyed keeps the unmasked record word as RGBC (the original only masks for the compare); [gte] probe logs the first 16 lit words with a non-zero top byte (the guest adds it to the packet command byte, 0x24+0xfc wraps to the 0x20 seen in the BAD NODEs); NOT built or run
2026-12-21: gte_native: build_model_primitives logs [gte] the first 12 packet bodies whose length/command byte do not match their primitive kind (full body, frame) to separate prefill from later overwrites; NOT built or run
2026-12-21: gte_native LightColorsKeyed: RGBC is the 24-bit masked record colour (original masks t1 in place before mtc2 d6; the unmasked version leaked record top bytes into the packet command byte, 0x24 -> 0x20 BAD NODEs); removed mis-offset packet-body probe; NOT built or run
2026-12-21: gte_native: light destination pointer lives at guest 0x8021e890 (lui 0x8022 + addiu -6000 in the original, sign slip gave 0x8022e890) - every LightColors* wrote its lit words to a stale buffer, the packet consumer 80069294 then added stale top bytes to the 0x24 command byte (BAD NODEs, garbage 3D); NOT built or run
2026-12-21: gte_native QuadFacingDepthKeys: marker-band mask is 0xfc00fc00 as in the original (was 0xfffffc00, which demoted nearly every quad's first triangle to key -100 / facing 1 and lost quads such as the dress); NOT built or run
2026-12-21: frame-pacing loops at 0x80010174/0x800101c0 (GetRCnt(1) > [0x802157d4], DrawSync(0) per pass) replaced by native guest_wait_pacing (sleep until the hblank counter passes the target, irq poll every <=1 ms) via pacing_wait_hook; removes ~thousands of GetRCnt hook calls per frame (hw bucket)\n2026-12-21: per-hook profile blocks in the GUEST_HOOK stubs (calls every frame, us on timed frames) + [PERF-HOOK] report line (top 14 native hooks by ms, calls/frame, us/call) to split the ~12 ms of task 800163bc by routine; src/hook_prof_table.c lists the hooks\n2026-12-21: HOOK_PROF_EXIT preserves a0-a3/t0-t3 around perf_hook_end (it clobbered the argument registers the original leaf routines leave intact -> crash on the first timed 3D frame)\n2026-12-21: HOOK_PROF/HOOK_PROF_EXIT use only k0/k1 as scratch and preserve a0-a3/t0-t9 on the timed path (the first version clobbered t4-t6 on EVERY hook call; the original hand-written library callers can keep live values there -> crash in the first 3D scene)\n2026-12-21: gte native: TransformVertexTriples / ProjectFadeByTable / ProjectFadeRamp rewritten as a VFPU-pipelined batch kernel (src/gte_vertex_pipeline_inl.h: rotation split matrix parked in VFPU regs once per call, vertex i+1 products overlap the ALU half of vertex i, flags/FIFOs/RGB/MAC state computed only for the tail the original leaves behind); targets the 8.6 ms/frame of the two top hooks; NOT built or run
2026-12-21: gte native: LightColors / LightColorsDepthFaded / LightColorsKeyed / LightColorTriples / LightColorsTinted rewritten on a VFPU NCCS pipeline (src/gte_light_pipeline_inl.h: both split matrices + constants + BK parked in VFPU regs per call, clamps / colour multiply / RGB pack all in float on the VFPU, one mtv-in / one mfv-out per record; DPCS step of the depth-faded hook as exact integer lerp; FLAG/MAC/IR/RGB FIFO published for the last record only; removed the top-byte diagnostic from the hot loops); NOT built or run
2026-12-21: gpu_ge present: no vblank wait on the game thread any more - triple-buffered (3 x 512x272 frames in VRAM), sceGuSync then sceDisplaySetFrameBuf(NEXTFRAME) and the GE draws the next frame into the third buffer (sceGuDrawBufferList in start_list); the log showed present (15 ms vblank wait) + pacing wait (19 ms) serialized after ~30 ms of work = 4-vblank frames; the game's own pacing loop sets the rate; Makefile +pspge; NOT built or run
2026-12-21: gte native: BoxOutsideScreen and TransformPackedVertices moved onto the VFPU projection pipeline (gte_vertex_pipeline_inl.h, last-group registers/FLAG published once); NCLIP in the polygon builders reduced to exact 32-bit arithmetic (only the low 32 bits of the sum are kept); NOT built or run
- GE: batches break only on real binding changes (offsets/window no longer break), GE texture/blend/clut state cached per list, redundant binds and TexFlush skipped
2026-12-21: kernel_traps: Japan-only NOTICE screen (boot call site 0x800698a8 -> ShowNoticeScreen 0x8006c490) removed by load-time call-site nop, boot goes straight to title sequence; NOT built or run
2026-12-21: sound slice 1: src/sound_sas.c/.h - mailbox ack thread for the C76 protocol, dc1sprog sample table + dc1wave decode (linear / mu-law), SAS PCM voices + sceAudio mixer thread, started from main; Makefile +pspsascore +pspaudio; docs/SOUND.md; NOT built or run
2026-12-21: sound_sas: sample table now 18 records (end<start carries into the next 64K bank; slice 1 stopped at 7); mailbox acks one poll after first sight and logs each distinct (cmd, param64@1fa04180, param65@1fa04182) once - the old log read the wrong param word; tools/dump_wave_samples.py + docs/sample_preview WAVs (linear and mu-law) to settle the encoding by ear; NOT built or run
2026-12-21: docs/SOUND.md: command/id census from de_log_1 (ids 0xc0..0xcc are scene-level music selects; mapping is inside the C76 BIOS driver, no table in dc1sprog); no code change
2026-12-21: sound_sas: decode per MAME c352.h - mu-law only for flag 0x08 (all 18 samples are linear), flag 0x80 = right-channel phase invert (negative right SAS volume); NOT built or run
2026-12-21: tools/m7700_c76_dis.py + disasm/sound_c76_bios_c000.asm: verified c76.bin (CRC 399faac7) disassembled from its vectors, the sprog RAM stubs and the 100-entry default RAM vector table (1982 instructions); main loop c4d6, mailbox scan near cd3e located; docs/SOUND.md updated; no runtime code change
2026-12-21: docs/SOUND.md corrected: cd3e is the shared-RAM test, script records are bytecode not code
2026-12-21: BIOS: command word -> script pointer table decoded (sprog 0x10000, 3 bytes/cmd); tools/c76_command_table.py + docs/c76_command_scripts.tsv (427 scripts); track/voice/tick structure documented in docs/SOUND.md; no runtime code change
2026-12-21: C76 script VM located: sprog RAM stub b928 (vector $010a) jumps to BIOS track interpreter d915/d92e/d967; opcode byte -> `and #$3f` -> handler table at DP 0x130 (49 handlers, BIOS image 0xeda2); M7700 RTS pulls the exact address (no +1), so table values are handler addresses; tools/m7700_c76_dis.py now follows them + both default vector tables; disasm/sound_c76_bios_c000.asm regenerated (3.7k instrs); no runtime code change
2026-12-21: docs/C76_SCRIPT_VM.md: track dispatch, 49-opcode table, note-on path, port slices; tools/m7700_c76_dis.py also follows the $f0 per-voice callbacks (8-bit entry) - disasm now covers the whole script VM; no runtime code change
2026-12-21: docs/C76_SCRIPT_VM.md addendum (120 Hz tick, tempo/gain step, group-op parser, variable arithmetic and compare/branch ops decoded); tools/m7700_c76_dis.py also follows the op 1f/20 jump tables; BIOS disasm regenerated (3.9k instrs); no runtime code change
- sound: restored the native C76 sequencer and voice engine (src/c76*.c, tools/c76_tables.py); not yet wired into the PSP build.
- sound: sound_sas.c rewritten to run the native sequencer on 32 SAS voices; added c76 objects to the Makefile.
- sound: fixed driver start failure (4 MB wave ROM allocation): waves are now read per sample into a 1 MB cache; added [snd] log lines.
- sound: every wave was rejected (bank addresses above 4 MB were not masked); masked them and logged SAS failures.
2026-12-21: renderer cost cut: texture pages composed in main RAM by GE block transfer (no per-upload texture switches), one-word draw-state key, packets written straight into the GE vertex pool (no GpuVertex copy / batch memcpy); NOT built or run
2026-12-21: GE build timer restored around the ordering-table walk; NOT built or run
2026-12-21: vertex transform / fade / box cull: non-tail vertices fully on the VFPU in float (gte_vertex_float_inl.h); GE stall address moved every 16th draw; empty ordering-table slots skipped in a tight loop; NOT built or run
2026-12-21: float VFPU lighting (light_fast) for LightColors, LightColorsDepthFaded, LightColorsTinted, applied on the 202823 base; not built or run
2026-12-21: opaque polygons of unmorphed models (sorted builder) drawn by the GE in transform mode with a 16-bit depth buffer in place of the third frame buffer; no new memory (top 256 KiB of the vertex pool); CPU transform and culling still run; not built or run
2026-12-21: depth buffer decides all visibility: every list packet gets its slot depth, opaque model polygons get per-vertex depth (morphed and fixed-slot too), semi-transparent tests without writing, fills bypass; NOT built or run
2026-12-21: ordering-table walk removed; all link sites draw at once (gpu_link); DrawOTag/ClearOTag are no-ops; semi-transparency deferred to present; screen clear applied at frame open; fixes table address used for slot depth; NOT built or run
2026-12-21: depth value is the game's table slot, one per polygon (models included), linear mapping; GE transform path for models removed; semi-transparent uses GEQUAL; NOT built or run
2026-12-22: clock stuck at 767: keycus model returned the fixed boot answer to the game's binary-to-decimal requests; C431 now converts the written value (devices.c); NOT built or run
2026-12-22: bottom-left panel covering its icons: packets in one table slot now take descending depth in link order (gpu_prim.c); NOT built or run
2026-12-22: ROM loading: any zip name, chips found by CRC across all zips; compressed chips unpacked once to romcache/ (audio stutter: each wave read inflated dc1wave.8k from its start on the sound thread); README added; NOT built or run
2026-12-22: real-HW power-off: crash handler entered kernel memory from user mode; now copies regs out and runs user-side, not installed under PSPLINK; FPU traps off; 'nosound' file switch; sound grain log lines; cause of the fault itself still unknown; NOT built or run
2026-12-22: hard-freeze probes before boot entry (sound idle, syscalls on guest stack, first BIOS call); removed nosound switch and FPU change; NOT built or run
2026-12-22: freeze was syscalls with sp outside the thread stack; game now runs on a thread whose stack contains guest RAM; NOT built or run
2026-12-22: 0x8002032c on the game thread: working directory is per thread; game and sound threads now chdir to the game folder; NOT built or run
2026-12-22: game thread found asleep after first SquareRootSeed call (likely a crash); crash handler now installed under PSPLINK too and runs on a thread stack, report goes to de_log.txt; NOT built or run
2026-12-22: crash at 8007537c (t7 clobbered across SquareRootSeed hook); GUEST_HOOK wrappers now preserve every register but v0, plus hi/lo; NOT built or run
2026-12-22: link error: restored the 25 GUEST_HOOK declarations cut from guest_call.S; NOT built or run
2026-12-22: real-HW start screen crawl: per-call trace lines over host0 cut to a small live budget (flight recorder unchanged); NOT built or run
2026-12-22: once-a-second hitch: profiler, memory sampler and console echo off by default (file 'perflog' enables); 10 s fps line and >500 ms frame line added; NOT built or run
2026-12-22: stall monitor behind 'perflog' too; model polygons write GE vertices directly into the pool (stack copy + memcpy removed); NOT built or run
2026-12-22: analog stick wired as 8-way lever; per-frame display-mode log line now on change only; NOT built or run
2026-12-22: 'perflog' file replaced by build flags LOG_PSPLINK / LOG_NORMAL (default 1): all logging on/off; NOT built or run
2026-12-22: runtime PSPLINK detection removed; logging is a build flag only (LOG; LOG_NORMAL in build.sh, LOG_PSPLINK in run.sh); README documents it; NOT built or run
2026-12-22: README: performance section (time breakdown, hot routines, to-do)
2026-12-22: psp-gprof: make PROF=1 (-pg, not on gte_fast/gte_matrix_vfpu); L+R starts/writes a capture (input.c); run.sh defaults PROF_PSPLINK=1, LOG_PSPLINK=0 and runs psp-gprof on each gmon.out; NOT built or run
2026-12-22: psp-gprof fixes: tables in partition 5 (src/gprof_rt.c, from PSPSDK prof.c) instead of the C heap; -pg filtered out of gte_fast/gte_matrix_vfpu after build.mak's := (first fix did not hold); run.sh stops on check_fast_objs FAIL; NOT built or run
2026-12-22: psp-gprof: optional PROF_EXITS=1 (-finstrument-functions, shadow stack of the game thread, prof_game_code for time outside C); off by default; NOT built or run
2026-12-22: perf: CompMatrix's four MVMVAs batched in one VFPU block (rotate_four, gte_native.c); 2.0-2.2 ms/frame before (gprof/hook timers); NOT built or run
2026-12-22: model polygon emit: vertex reservation inline (gpu_model_take), vertex cache lines claimed with CACHE 0x18, texture-window test once per object; hw-trap last-access string only built with LOG=1; NOT built or run
2026-12-22: packet path: linked polygons/lines run from link_at without the gpu_run_packet loop, link_slot no longer goes through a table address, 2D batch cache lines claimed with CACHE 0x18; NOT built or run
2026-12-22: box_outside_screen: vertex 0 no longer transformed, vertices 1..4 only while the box can still be off screen; NOT built or run
2026-12-22: sound_sas: viewer-song crackle: a looped wave padded past 65535 samples was decimated and then never matched in the cache (reloaded on every key-on, on the sound thread); full-rate waves are no longer padded past the limit, and the cache also matches the level asked for; NOT built or run on PSP
- 2026-12-22: pause menu (src/pause.c): START while the GAME task (0x8001c204, handler entry patched to report it) is in states 2..9; RESUME / EXIT GAME (with confirm) over the frozen frame in the game's big font (dc1vera TIM 0, read from the flash window); sound held, root counters moved on, stall monitor and fps line skip the gap; parse check and host layout preview only, NOT built or run

## 2026-12-22 exit to title, link list (not compiled, not run)
- Pause menu EXIT GAME returns to the attract loop: SEQUENCE (0x8005d4d0) entry is hooked (guest_call.S sequence_task_hook); it kills the task's
  children (0x800127c4), resets state and player flags (pause.c pause_reset_to_title) and clears the 32 sound mailbox words.
  To check on hardware: title appears, music stops, a new credit + START plays normally, no leftover graphics or fades, two players.
- src/Makefile: dropped pspgum and the duplicate debug/display/ge/ctrl; pspnet, pspnet_apctl (added by build.mak) are filtered out.

## 2026-12-22 texture filter (not compiled, not run)
- Bilinear by default, FILTER item in the pause menu switches to nearest (gpu_ge_linear). Alpha test threshold 0x7f while bilinear.
  To check on hardware: cutout edges, seams between sprites/tiles sharing a texture page, small text, frame rate in both settings.

## 2026-12-22 sound on the Media Engine (not compiled, not run)
- c76 sequencer/voice engine runs as a MIST task (src/me_audio*.c, third_party/me-mist + me-core + tools/embed_prx.py, taken from Yoshi's
  Island PSP). State and the dc1sprog copy live in ME eDRAM. SAS calls, wave decode, PCM cache and output buffers stay on the SC / in main RAM.
  SC fallback on PPSSPP ("kemulator:" devctl) or a failed start. c76 state is now reached through pointers.
- To check on hardware: "AUDIO ON:" line, music and effects, pause, EXIT GAME stops the music, PSPLINK reload, PROF=1 build, sleep/resume.
- build.sh release copies danceyes.zip and README.md.

## 2026-12-22 all sound on the Media Engine (not compiled, not run)
- sound_sas.c (SAS, decode cache, per-tick shared RAM copy) removed. New: snd_engine.c (sequencer host, mixer, eDRAM wave cache), sound.c
  (wave reads only; SC fallback), me_audio*.c (looping MIST task, direct audio FIFO as in me-core's audio-local sample).
- Device window is mapped uncached (loader.c) so both CPUs share the sound mailbox.
- Before this: a 22:25 gprof showed the sound thread at 24.7% of samples (shared RAM copy 40.5 s, voice updates 25.4 s of 268 s).
- Unverified: output sample rate and FIFO behaviour, volume keys, sleep/resume, PSPLINK reload while the loop runs, free eDRAM.

## 2026-12-22 bilinear seam lines (not compiled, not run)
- Vertex u,v now in 1/16 texel (tex scale 8). In bilinear mode sprites and textured polygons are kept half a texel inside their own texels
  (rect_tile, gpu_uv_fit in gpu.h). No extra memory or GE work; a few CPU instructions per textured vertex.
- To check on hardware: seam lines gone in both 2D and 3D, small text, nearest mode unchanged. Dark rims on cutout edges inside a sprite are
  a separate effect (transparent texels are black) and are not addressed by this.

## 2026-12-22 power-up icon quarter slice (not compiled, not run)
- Packet dump: each icon glow is 4 see-through quads in one slot; the first got z = the slot's base, equal to the directly emitted model polygon
  under it, and passed GU_GEQUAL. Direct model polygons now mark their slot (gpu_slot_take), so later links get a lower z. Dump removed.

## 2026-12-23 XMB icon (not compiled, not run)
- src/ICON0.PNG (144x80, user-supplied logo) packed into EBOOT.PBP via PSP_EBOOT_ICON.

## 2026-12-23 high scores saved to file (not compiled, not run)
- src/hiscore.c: RANKING table (guest 0x802b57a0, 6 x 8 bytes) -> hiscore.dat in the game folder. Loaded once the boot code has written the
  default table (0x80060d7c), saved 1 s after a change and on HOME exit. The arcade does not persist it (outside the EEPROM block).
- EEPROM settings/bookkeeping (0x802b56b0, 232 bytes <-> 1fa30400) are still not saved.
- To check on hardware: set a score, wait for the ranking screen, quit, restart: score and initials are back.

## 2026-12-23 "stubs out of order" link warning (not compiled, not run)
- Likely cause (from pspsdk sources, not from a link map): sceRtc stubs pulled in two passes (history.c early, cglue utime late).
- Fix: -Wl,-u,sceRtcSetTime_t in src/Makefile pulls both in the same pass. history.c keeps sceRtcGetCurrentClockLocalTime.

## 2026-12-23 exit hang since the ME audio (not compiled, not run)
- me_audio_stop: meMistWait() before anything else goes to the ME; audio clock bits restored to what they were (were cleared); no eDRAM free on
  exit or when the task did not stop. Cause not confirmed on hardware. de_log lines "[exit]" / "[me] stop" name the step it stops at (LOG=1).

## 2026-12-23 intraFont from psp-packages (not compiled, not run)
- third_party/intraFont removed; src/Makefile links -lintrafont, build.sh installs libintrafont if missing.

## 2026-12-23 vendored copies removed (not compiled, not run)
- third_party/me-core -> psp-packages libmecore (-lme-core); dmacplus.h is not in it and moved to third_party/me-mist.
- third_party/miniz removed (host tests fetch it to ~/.cache, tools/host/miniz.sh).
- src/pspprof.h, src/kernel/as_reg_compat.h, src/gprof_mcount.S were copies of PSPSDK files: removed, PROF=1 links -lpspprof.
- Exit fix (2026-12-23) confirmed working on hardware by the user, before this change.

## 2026-12-23 model runs span objects (not compiled, not run)
- gpu_ge.c: back-to-back models with the same texture/palette share one draw; closed by opaque 2D, uploads, area changes, present. Draw order of models unchanged. texbind now counts real GE texture changes.

## 2026-12-23 model polygon builder (not compiled, not run)
- gte_native.c: uv bounds read from the packet and each GE vertex stored once (no read-back); one loop per primitive kind (copies removed again, next entry). Same vertex output intended. Instrumentation unchanged.

## 2026-12-23 "virtual data-ROM window overlaps guest RAM" (not compiled, not run)
- Heap and program sit below the guest block, so their size decides whether the 8 MiB virtual data-ROM window stops short of guest RAM.
  Suspected trigger: the eight builder loop copies growing the program (PROF_EXITS=1 most of all). Not confirmed by a link map or log.
- gte_native.c: the eight loop copies stay (they are what is being tested).
- hwtrap.c: the ~3 MB planner scratch is a temporary partition block, not heap.  GE vertex pool (512 KiB) is a partition block too.
- main.c: PSP_HEAP_SIZE_KB 4608 -> 2048.  Data-ROM window moves 2.5 MiB down; 2 MiB more user memory free at run time.
- loader.c: logs the headroom in KiB; the error reports the excess.

## 2026-12-23 model facing test (not compiled, not run)
- gte_native.c: nclip_area uses two multiplies (same result mod 2^32, checked on the host with 1e6 cases).  The model builder calls it after the
  screen tests, and for a quad's second triangle only if the first faces away; the last NCLIP's registers are written once after the loops.

## 2026-12-23 vertex routines: slow tails removed (not compiled, not run)
- gte_native.c: TransformVertexTriples, ProjectFade*, BoxOutsideScreen use the VFPU float path for every vertex and publish no GTE data registers
  or FLAG (ProjectFade still writes the far colour).  CompMatrix no longer publishes its last MVMVA.
- Basis: gtecov summary (live GTE routines all native), native readers checked, the 8 packet-builder call sites follow a projector.
- To check on hardware: model shapes, fades, objects appearing/disappearing at screen edges and close to the camera.
- 2026-12-23: graphics on the Media Engine: model transform / fade / polygon build and the 2D packet path run from one queue (src/gme.c, src/gme_exec.c) served by the audio task while its ring is full; vertices + run list come back, the game thread binds and draws at fences; frame list built unstalled (GU_SEND) and sent at present; superseded image blocks live one frame longer; slot counters start at 1. NOT compiled, NOT run.
- 2026-12-23: ME model jobs now write back / invalidate only the ranges they read (whole cache only when a range exceeds 16 KiB). NOT compiled, NOT run.
- 2026-12-23: GE no longer waited for at present (two list + vertex pool halves, flip from the GE finish callback); ME queue wait reads the timer only while waiting; queue 256 -> 1024 slots. NOT compiled, NOT run.
- 2026-12-23: ME executor: commands read through the cache, output counts private until the queue drains, vertex lines claimed with cache 0x18; idle pause; 0xBCC00000 block off while the ME task runs (restored on exit). Switches in gme.h. NOT compiled, NOT run.
- 2026-12-23: model job handoff and GTE maths (NOT compiled, NOT run): vertex snapshots claim/fill/write back line by line, builder writes back only the lines the ME reads, inline cache ops instead of syscalls (gte_native.c); CompMatrix on the integer ALU (2e6 host cases match the definition); LightColors bulk records in one VFPU loop, light_fast_run (gte_light_pipeline_inl.h).
- 2026-12-23: sound level (NOT compiled for PSP, NOT run): snd_engine_frame applies +6 dB through a peak limiter (SND_GAIN_Q12, snd_engine.c) in place of the hard clamp; measured by rendering every track on the host from the ROM.
- 2026-12-23: memory (NOT compiled, NOT run): both GE vertex pools (1 MiB) moved into the unused part of the resident data-ROM block; PSP_LARGE_MEMORY = 0 (no extended memory on Slim).

## 2026-12-23 high score save: logging and retry (not compiled for PSP, not run)
- src/hiscore.c: logs ready / table changed / saved / missing default table; a failed save stays pending. No file until the table changes.
- Why no file appears after entering a score is still unknown.

## 2026-12-23 high score table address (not compiled for PSP, not run)
- Cause of nothing being saved: hiscore.c used 0x802b57a0, from disasm/game_80008000.asm. The port runs the JP program: table is 0x802b5350
  (disasm/jp, init 0x800609ac). de_log showed 0x802b57a0 all zeros for a whole session.
- 2026-12-24: frame buffers, display and pause frozen frame 8888 -> 5551 (eDRAM use 1968 -> 1152 KiB). No GE dithering. NOT compiled, NOT run.
- 2026-12-24: reverted the +6 dB limiter (snd_engine.c): unity gain with hard clamp again. NOT compiled, NOT run.
- 2026-12-24: EBOOT background src/PIC1.PNG (480x272). NOT built.

## 2026-12-24 2D elements at whole-number scale (not compiled, not run)
- gme_exec.c flags sprites and axis-aligned textured quads (GE_HUD); gpu_ge.c draws them 1/2 x 1 (640 wide), with the pause menu's filter, about their
  on-screen centres. Groups over 320x160 game pixels stay stretched.
- To check on hardware: score, credit, START, GO, small text columns, seams between tiles, anything that should not have shrunk.

## 2026-12-25 stray polygons while the camera moves (not compiled, not run)
- gme_exec.c gme_project: screen x/y sum in 64 bits, then clamped (was wrapping in 32 bits). Not confirmed as the cause of the reported flashes.

## 2026-12-25 wide messages at whole-number scale (not compiled, not run)
- gpu_ge.c: groups up to 48 game pixels high may be 480 wide (was 320 for all), so the MESSAGESET banners (up to 416 x 32) are no longer stretched.
- HUD score size unchanged: its quads are not identified yet.

## 2026-12-25 PANEL stretched while STAGE CLEAR shows (not compiled, not run)
- gpu_ge.c hud_layout: touching quads of the same texture/palette group first; different groups merge only if the result is still scalable.

## 2026-12-25 UI chosen by palette, score 2x (not compiled, not run)
- Replaces the size rules above, which split the title art and stretched labels.  gpu.h gpu_ui_family: 4bpp, palette x 640, rows 200..253
  except 247 (namco).  Read from the TIMs in the flash ROM and the game's message tables (0x800809f0, 0x80080a54).
- No size limit.  Quads group only within one family.  Score (digits, rule, SCORE label at the top right) drawn at 1.5 times the size (was 2x: too big).
- Sprites that are not UI get the half-texel inset in gme_exec.c.

## 2026-12-25 occasional noise in sound effects (not compiled for PSP, not run)
- Host render of every command: several exceed full scale on their own (0x030 peak 64204, 0x03d, 0x02c, 0x079), more when they overlap.
- snd_engine.c: hard clamp -> unity-gain peak limiter (instant attack, ~0.1 s release).  Wave cache checked against the ROM: no mismatch.
