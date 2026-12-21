/* gte.h - the PlayStation geometry coprocessor (GTE, COP2) of the original game code, reimplemented for the PSP.
 * Every cop2 instruction of the game is patched into a trap (hwtrap.c) that lands in gte_exec_site(). */
#ifndef GTE_H
#define GTE_H
#include <stdint.h>
/* ins = the original cop2 / lwc2 / swc2 instruction word; regs[] = guest registers saved by the trampoline (loads write regs[rt]) */
void gte_exec_site(uint32_t ins, uint32_t *regs);
void gte_reset(void);
/* load-time: the single-VFPU-instruction form of a plain cop2 move/load/store (0 = leave it trapped) */
uint32_t gte_native_word(uint32_t ins);
/* load-time: straight-line words (k0/k1 scratch, max 10) that do a still-trapped cop2 move/load/store inline; 0 = needs the trap */
int gte_inline_words(uint32_t ins, uint32_t *words);
uint32_t gte_op_count(void);
#endif
