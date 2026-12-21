/* trace.h - address-space knowledge + crash/fatal reporting (docs/TRACE.md).
 * The loader registers every host window that stands for a guest region; from then on any host address printed in the log can be shown
 * as "region+offset = guest address", and an address that LOOKS like an unrelocated guest address is called out as such. */
#ifndef TRACE_H
#define TRACE_H
#include <stddef.h>
#include <stdint.h>

#define TRACE_REGION_CODE 1u            /* guest code may execute here */
void        trace_region_add(const char *name, uint32_t host_lo, uint32_t size, uint32_t guest_lo, uint32_t flags);
const char *trace_region_of(uint32_t addr, uint32_t *guest_out);                  /* NULL if outside every region */
void        trace_describe_addr(uint32_t addr, char *out, size_t n);              /* one-line classification of any 32-bit address */
int         trace_safe_read(uint32_t addr, uint32_t *out);                        /* 0 = word read, -1 = not a mapped address (never faults) */
uint32_t    trace_guest_pc(uint32_t host_pc);                                      /* host code address -> guest address (0 if unknown) */

const char *trace_reg_name(unsigned r);
void        trace_describe_insn(uint32_t insn, const uint32_t *regs, char *out, size_t n);   /* what the instruction is, incl. effective address; regs may be NULL */
void        trace_dump_registers(const uint32_t regs[32], uint32_t lo, uint32_t hi);
void        trace_dump_code(uint32_t host_pc, int before, int after);              /* instruction words around a host code address, with guest addresses */
void        trace_dump_stack(uint32_t sp, unsigned words);
void        trace_dump_callchain(uint32_t sp, uint32_t ra, unsigned words);        /* return addresses found by scanning the stack: word-8 must be a jal/jalr */
void        trace_dump_memory_state(void);

/* Fatal stop of the game: full report (registers, code, stack, call chain, flight recorder, memory), log committed, text on the
 * screen, then waits for HOME.  regs may be NULL.  Never returns. */
void trace_fatal(const char *why, const uint32_t *regs, uint32_t host_pc, uint32_t sp) __attribute__((noreturn));
void trace_screen_and_wait(const char *headline) __attribute__((noreturn));
#endif
