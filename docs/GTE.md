# GTE on the PSP
- Register file, flags, colour FIFO: `src/gte.c` (integer, bit-exact). Every cop2 site is trapped (hwtrap) into `gte_exec_site`.
- Matrix * vector (RTPS/RTPT/MVMVA/lighting): VFPU, `src/gte_matrix_vfpu.c`. m = 256*hi + lo keeps every dot product < 2^24 so floats are exact; outputs h, l (P = 256h + l) and k = floor(P/4096).
- Matrices are re-split only after a ctc2 to RT/L/LC (`g_matrix_dirty`). Game thread only (VFPU attr set in main.c).
- Proof of the arithmetic: `python3 tools/vfpu_split_check.py`.

## Register file on the VFPU (no trap for plain moves)
- GTE register n (data 0..31, control 32..63) = VFPU single `S[n>>4][(n>>2)&3][n&3]`; encoding index = row*32 + matrix*4 + column. Matrices 0..3 are reserved for it, the matrix kernel uses 4..7.
- At load `hwtrap_install` rewrites plain cop2 words in place: mfc2/cfc2 -> `mfv`, mtc2/ctc2 -> `mtv`, lwc2/swc2 -> `lv.s`/`sv.s` (same word position, same delay-slot behaviour). Policy: `gte_native_word()`.
- Still trapped: commands, writes to IR/SZ/OTZ/SXYP/IRGB/ORGB/LZCR, reads of VZ/SXYP/IRGB/ORGB/LZCR, writes to the sign-extended control words and FLAG. A trap does `sync_in` (sv.q x16) -> C model -> `sync_out` (lv.q x16).

## Fast commands (no sync)
- RTPS, RTPT, NCLIP, AVSZ3, AVSZ4: `src/gte_fast.c`, called through `gte_fast_trampoline` straight on the VFPU register file (`gr()/gw()` = `mfv`/`mtv`, constants folded). Every other command still takes the synced C path in gte.c.
- gte_fast.c and gte_matrix_vfpu.c are built with the guest's scratch registers fixed (Makefile `GTE_FIXED`); run `tools/check_fast_objs.sh` after a build to confirm no libgcc call or fixed register slipped in.
