/* bios_printf.h - the Sony BIOS printf (A0:3F) formatter: o32 varargs read from the guest registers a1-a3 and the guest stack. Pure C, host-tested. */
#ifndef BIOS_PRINTF_H
#define BIOS_PRINTF_H
#include <stddef.h>
#include <stdint.h>
/* fmt: host pointer to the guest format string.  reg_args: guest a1, a2, a3.  stack_args: the guest stack words from sp+16 up.
 * Returns the length the formatted text has (like snprintf); out is always NUL terminated when cap > 0. */
size_t bios_format(char *out, size_t cap, const char *fmt, const uint32_t reg_args[3], const uint32_t *stack_args);
#endif
