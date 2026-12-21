/* bios_calls.h - the Sony BIOS functions the game calls, as native C (bios_calls.c) + names for the log (bios_names.c). */
#ifndef BIOS_CALLS_H
#define BIOS_CALLS_H
#include <stddef.h>
#include <stdint.h>
const char *bios_label(unsigned table, unsigned function);        /* static string like "A0:3F printf" (never NULL) */
void        bios_names_init(void);
void        bios_last_summary(char *out, size_t n);               /* for the monitor: the last call and the total */
unsigned    bios_dispatch(unsigned a0, unsigned a1, unsigned a2, unsigned a3, unsigned table, unsigned function, unsigned guest_sp, unsigned guest_ra);
#endif
