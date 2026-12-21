/* printf_test.c - host check of src/bios_printf.c (the BIOS A0:3F formatter) - @tested bios:A0:3F */
#include "bios_printf.h"
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
static int fails;
static uint32_t guest_str(const char *s)      /* a string below 4 GiB, like every pointer the 32-bit guest can hold */
{
    static char *page; static size_t used;
    if (!page) page = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    char *d = page + used; strcpy(d, s); used += strlen(s) + 1; return (uint32_t)(uintptr_t)d;
}
static void check(const char *want, const char *fmt, uint32_t a1, uint32_t a2, uint32_t a3, const uint32_t *st)
{
    char out[128]; const uint32_t r[3] = { a1, a2, a3 };
    size_t n = bios_format(out, sizeof out, fmt, r, st);
    if (strcmp(out, want) || n != strlen(want)) { printf("FAIL %s -> '%s' (want '%s')\n", fmt, out, want); fails++; }
}
int main(void)
{
    const uint32_t stack[4] = { 77, (uint32_t)-5, 0xbeef, 0 };
    check("a 5 -3 ff", "a %d %i %x", 5, (uint32_t)-3, 255, stack);
    check("x:  42|42  |0042", "x: %3d|%-4d|%04d", 42, 42, 42, stack);
    check("1 2 3 77 -5 BEEF", "%d %d %d %d %d %X", 1, 2, 3, stack);
    check("hi 100%", "%s 100%%", guest_str("hi"), 0, 0, stack);
    check("(null)", "%s", 0, 0, 0, stack);
    check("[  ab]", "[%*s]", 4, guest_str("ab"), 0, stack);
    check("ffff 255 A", "%hx %hhu %c", 0x1ffff, 0x1ff, 'A', stack);
    check("1234", "%u", 1234, 0, 0, stack);
    check("%z", "%z", 0, 0, 0, stack);
    char tiny[6]; const uint32_t r[3] = { 0 };
    if (bios_format(tiny, sizeof tiny, "0123456789", r, stack) != 10 || strcmp(tiny, "01234")) { puts("FAIL truncation"); fails++; }
    puts(fails ? "[printf_test] FAIL" : "[printf_test] PASS"); return fails != 0;
}
