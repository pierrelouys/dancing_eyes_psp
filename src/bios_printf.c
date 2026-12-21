/* bios_printf.c - formatter behind BIOS A0:3F printf.  Integer-only conversions (the R3000 game has no float varargs):
 * %d %i %u %x %X %o %c %s %p %% with flags - + space # 0, width, .precision, * and the l/h/hh length modifiers. */
#include "bios_printf.h"
#include <stdio.h>
#include <string.h>

typedef struct { const uint32_t *reg, *stack; unsigned next; } ArgCursor;
static uint32_t take_arg(ArgCursor *c) { const unsigned i = c->next++; return i < 3 ? c->reg[i] : c->stack[i - 3]; }

static size_t emit(char *out, size_t cap, size_t pos, const char *text, size_t len)
{
    for (size_t i = 0; i < len; i++) { if (pos + 1 < cap) out[pos] = text[i]; pos++; }
    return pos;
}

size_t bios_format(char *out, size_t cap, const char *fmt, const uint32_t reg_args[3], const uint32_t *stack_args)
{
    ArgCursor args = { reg_args, stack_args, 0 };
    size_t pos = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { pos = emit(out, cap, pos, p, 1); continue; }
        char spec[24]; size_t n = 0; spec[n++] = '%'; p++;
        while (*p && strchr("-+ #0", *p) && n < 8) spec[n++] = *p++;
        if (*p == '*') { n += (size_t)snprintf(spec + n, sizeof spec - n, "%d", (int)take_arg(&args)); p++; }
        else while (*p >= '0' && *p <= '9' && n < 14) spec[n++] = *p++;
        if (*p == '.') {
            spec[n++] = *p++;
            if (*p == '*') { n += (size_t)snprintf(spec + n, sizeof spec - n, "%d", (int)take_arg(&args)); p++; }
            else while (*p >= '0' && *p <= '9' && n < 20) spec[n++] = *p++;
        }
        int shortness = 0;                                           /* h = 1, hh = 2 ; l/ll are 32 bit on the R3000 */
        while (*p == 'l' || *p == 'h') { if (*p == 'h') shortness++; p++; }
        char conv = *p;
        if (!conv) break;
        char piece[160]; int len;
        spec[n] = 0;
        switch (conv) {
        case 'd': case 'i': {
            int32_t v = (int32_t)take_arg(&args); if (shortness == 1) v = (int16_t)v; else if (shortness == 2) v = (int8_t)v;
            strcat(spec, "d"); len = snprintf(piece, sizeof piece, spec, v); break; }
        case 'u': case 'x': case 'X': case 'o': {
            uint32_t v = take_arg(&args); if (shortness == 1) v &= 0xffffu; else if (shortness == 2) v &= 0xffu;
            spec[n] = conv; spec[n + 1] = 0; len = snprintf(piece, sizeof piece, spec, v); break; }
        case 'c': { const char ch = (char)take_arg(&args); strcat(spec, "c"); len = snprintf(piece, sizeof piece, spec, ch); break; }
        case 'p': { const uint32_t v = take_arg(&args); len = snprintf(piece, sizeof piece, "0x%x", v); break; }
        case 's': {
            const char *s = (const char *)(uintptr_t)take_arg(&args);
            if (!s) s = "(null)";
            strcat(spec, "s"); len = snprintf(piece, sizeof piece, spec, s); break; }
        case '%': len = 1; piece[0] = '%'; break;
        default:  len = snprintf(piece, sizeof piece, "%%%c", conv); break;
        }
        if (len < 0) len = 0;
        if ((size_t)len >= sizeof piece) len = (int)sizeof piece - 1;
        pos = emit(out, cap, pos, piece, (size_t)len);
    }
    if (cap) out[pos < cap ? pos : cap - 1] = 0;
    return pos;
}
