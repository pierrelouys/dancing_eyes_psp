/* bios_calls.c - the Sony BIOS functions the game calls (A0/B0/C0 tables), as native C.  Every patched BIOS stub of the game
 * image jumps to bios_trampoline (guest_call.S), which lands in bios_dispatch with the guest's a0-a3, the table, the function
 * and the guest stack pointer.  Guest pointers are already host addresses (the image is relocated at load).
 * An unimplemented function is a loud, logged stop - never a silent return.
 *
 * @shim bios:A0:3F   printf: formatted to the log (the arcade board's TTY)
 * @shim bios:A0:13   setjmp: handled in assembly (bios_trampoline), it must see the guest's callee-saved registers
 * @shim bios:A0:15   strcat
 * @shim bios:A0:17   strcmp
 * @shim bios:A0:19   strcpy
 * @shim bios:A0:1B   strlen
 * @shim bios:A0:25   toupper
 * @shim bios:A0:2B   memset
 * @shim bios:A0:2F   rand: the BIOS's own generator (seed*0x41C64E6D+0x3039, bits 16..30), kept exactly
 * @shim bios:A0:49   GPU_cw: one GP0 command word
 * @shim bios:A0:72   CdRemove: no CD drive on this board
 * @shim bios:C0:0A   ChangeClearRCnt: root-counter IRQ handling does not exist here
 * @shim bios:B0:19   SetCustomExitFromException: no exceptions are raised on the PSP side
 * @shim bios:B0:17   ReturnFromException: no-op inside the synchronously run interrupt dispatcher (devices_irq_poll); stops loudly anywhere else
 */
#include "perf.h"
#include "bios_printf.h"
#include "bios_calls.h"
#include "devices.h"
#include "trace.h"
#include "gpu.h"
#include "de_log.h"
#include <pspkernel.h>
#include <stdint.h>
#include <stdio.h>

static uint32_t g_rand_seed = 1;                      /* BIOS power-on seed */

static unsigned bios_printf(unsigned fmt, unsigned a1, unsigned a2, unsigned a3, unsigned guest_sp)
{
    const uint32_t regs[3] = { a1, a2, a3 };
    char text[256];
    const size_t len = bios_format(text, sizeof text, (const char *)(uintptr_t)fmt, regs, (const uint32_t *)(uintptr_t)(guest_sp + 16));
    for (char *e = text + (len < sizeof text ? len : sizeof text - 1); e > text && (e[-1] == '\n' || e[-1] == '\r'); *--e = 0) {}
    de_log("[bios printf] %s", text);                 /* the game's own TTY output: also a progress marker */
    return (unsigned)len;
}

static unsigned bios_strcat(unsigned dst, unsigned src)
{
    char *d = (char *)(uintptr_t)dst; const char *s = (const char *)(uintptr_t)src;
    while (*d) d++;
    while ((*d++ = *s++)) {}
    return dst;
}
static unsigned bios_strcpy(unsigned dst, unsigned src)
{
    char *d = (char *)(uintptr_t)dst; const char *s = (const char *)(uintptr_t)src;
    while ((*d++ = *s++)) {}
    return dst;
}
static unsigned bios_strlen(unsigned str)
{
    const char *s = (const char *)(uintptr_t)str; unsigned n = 0;
    while (s[n]) n++;
    return n;
}
static unsigned bios_strcmp(unsigned a, unsigned b)
{
    const uint8_t *x = (const uint8_t *)(uintptr_t)a, *y = (const uint8_t *)(uintptr_t)b;
    while (*x && *x == *y) { x++; y++; }
    return (unsigned)((int)*x - (int)*y);
}
static unsigned bios_memset(unsigned dst, unsigned c, unsigned n)
{
    uint8_t *d = (uint8_t *)(uintptr_t)dst;
    while (n--) *d++ = (uint8_t)c;
    return dst;
}
static unsigned bios_rand(void)
{
    g_rand_seed = g_rand_seed * 0x41c64e6du + 0x3039u;
    return (g_rand_seed >> 16) & 0x7fffu;
}

static char g_last[96];
void bios_last_summary(char *out, size_t n) { snprintf(out, n, "%s | calls=%u", g_last[0] ? g_last : "(none yet)", (unsigned)de_log_count[LC_BIOS]); }

static unsigned bios_dispatch_inner(unsigned a0, unsigned a1, unsigned a2, unsigned a3, unsigned table, unsigned function, unsigned guest_sp, unsigned guest_ra);
unsigned bios_dispatch(unsigned a0, unsigned a1, unsigned a2, unsigned a3, unsigned table, unsigned function, unsigned guest_sp, unsigned guest_ra)
{
    static int reached;
    if (!reached) { reached = 1; de_log("[probe] 3: first BIOS call reached C (sp %08x)", guest_sp); }
    perf_site(guest_ra);
    const int perf_prev = perf_enter(PB_BIOS);
    const unsigned perf_ret = bios_dispatch_inner(a0, a1, a2, a3, table, function, guest_sp, guest_ra);
    perf_leave(perf_prev);
    return perf_ret;
}

static unsigned bios_dispatch_inner(unsigned a0, unsigned a1, unsigned a2, unsigned a3, unsigned table, unsigned function, unsigned guest_sp, unsigned guest_ra)
{
    const char *label = bios_label(table, function);
    de_trace(LC_BIOS, "call %s(a0=%08x a1=%08x a2=%08x a3=%08x) from ra=%08x", (uint32_t)(uintptr_t)label, a0, a1, a2, a3, guest_ra);
    snprintf(g_last, sizeof g_last, "%s ra=%08x", label, guest_ra);
    unsigned ret = 0;
    switch ((table << 8) | function) {
    case 0xa03f: ret = bios_printf(a0, a1, a2, a3, guest_sp); break;
    case 0xa015: ret = bios_strcat(a0, a1); break;
    case 0xa017: ret = bios_strcmp(a0, a1); break;
    case 0xa019: ret = bios_strcpy(a0, a1); break;
    case 0xa01b: ret = bios_strlen(a0); break;
    case 0xa025: ret = (a0 >= 'a' && a0 <= 'z') ? a0 - 32 : a0; break;
    case 0xa02b: ret = bios_memset(a0, a1, a2); break;
    case 0xa02f: ret = bios_rand(); break;
    case 0xa049: { uint32_t cmd = a0; gpu_run_packet(&cmd, 1); } ret = 0; break;
    case 0xa072: case 0xc00a: case 0xb019: ret = 0; break;
    default:
        if (((table << 8) | function) == 0xb017 && devices_in_irq()) { ret = 0; break; }   /* ReturnFromException: the dispatcher is run synchronously by devices_irq_poll() and its own epilogue returns, so this call is a no-op */
        {
        uint32_t regs[32] = { 0 };
        regs[4] = a0; regs[5] = a1; regs[6] = a2; regs[7] = a3; regs[29] = guest_sp; regs[31] = guest_ra;
        char why[120];
        snprintf(why, sizeof why, "BIOS call %s is not implemented (called from guest ra=%08x)", label, guest_ra);
        de_log("[bios] UNIMPLEMENTED %s  a0=%08x a1=%08x a2=%08x a3=%08x  sp=%08x ra=%08x", label, a0, a1, a2, a3, guest_sp, guest_ra);
        trace_fatal(why, regs, guest_ra ? guest_ra - 8 : 0, guest_sp);
    }
    }
    de_trace(LC_BIOS, "  %s returns %08x", (uint32_t)(uintptr_t)label, ret, 0, 0, 0, 0);
    return ret;
}
