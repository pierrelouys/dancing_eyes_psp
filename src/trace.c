/* trace.c - see trace.h. */
#include <pspkernel.h>
#include <pspdebug.h>
#include <pspdisplay.h>
#include <stdio.h>
#include <string.h>
#include "trace.h"
#include "de_log.h"

#define MAX_REGIONS 12
typedef struct { const char *name; uint32_t lo, size, guest, flags; } Region;
static Region g_reg[MAX_REGIONS];
static int g_nreg;

void trace_region_add(const char *name, uint32_t host_lo, uint32_t size, uint32_t guest_lo, uint32_t flags)
{
    if (g_nreg < MAX_REGIONS) g_reg[g_nreg++] = (Region){ name, host_lo, size, guest_lo, flags };
    de_log("[trace] region %-12s host %08x..%08x  guest %08x%s", name, (unsigned)host_lo, (unsigned)(host_lo + size), (unsigned)guest_lo, (flags & TRACE_REGION_CODE) ? "  (code)" : "");
}

static const Region *find_region(uint32_t a)
{
    for (int i = 0; i < g_nreg; i++) if (a - g_reg[i].lo < g_reg[i].size) return &g_reg[i];
    return 0;
}
const char *trace_region_of(uint32_t a, uint32_t *guest_out)
{
    const Region *r = find_region(a);
    if (!r) return 0;
    if (guest_out) *guest_out = r->guest + (a - r->lo);
    return r->name;
}
uint32_t trace_guest_pc(uint32_t host_pc)
{
    const Region *r = find_region(host_pc);
    return r && (r->flags & TRACE_REGION_CODE) ? r->guest + (host_pc - r->lo) : 0;
}

void trace_describe_addr(uint32_t a, char *out, size_t n)
{
    const Region *rg = find_region(a);
    if (rg) { snprintf(out, n, "%s+0x%x (guest %08x)", rg->name, (unsigned)(a - rg->lo), (unsigned)(rg->guest + (a - rg->lo))); return; }
    if (a < 0x10000u)                                  snprintf(out, n, "NULL page (null/small pointer)");
    else if (a >= 0x00010000u && a < 0x00014000u)      snprintf(out, n, "PSP scratchpad");
    else if (a >= 0x04000000u && a < 0x04200000u)      snprintf(out, n, "PSP VRAM");
    else if (a >= 0x08800000u && a < 0x0a000000u)      snprintf(out, n, "PSP user RAM, outside every registered guest window (heap / stack / module / GPU pool)");
    else if (a >= 0x1f000000u && a < 0x1f800000u)      snprintf(out, n, "UNRELOCATED guest data-ROM address (lui 0x1f00.. was not moved to the host window)");
    else if (a >= 0x1f800000u && a < 0x1f810000u)      snprintf(out, n, "UNRELOCATED guest scratchpad/IO address (lui 0x1f80 was not moved)");
    else if (a >= 0x1fa00000u && a < 0x1fb10000u)      snprintf(out, n, "UNRELOCATED guest board-device address (lui 0x1fa0..0x1fb0 was not moved)");
    else if (a >= 0x1fc00000u && a < 0x1fc80000u)      snprintf(out, n, "UNRELOCATED guest BIOS/program-ROM window address");
    else if (a >= 0x1f801000u && a < 0x1f802000u)      snprintf(out, n, "raw guest GPU/DMA/IRQ register address (a pointer slot value that was never trapped)");
    else if (a >= 0x80000000u && a < 0xa0000000u)      snprintf(out, n, "UNRELOCATED guest KSEG0 address (lui/jal/pointer was not rebased)");
    else if (a >= 0xa0000000u && a < 0xc0000000u)      snprintf(out, n, "UNRELOCATED guest KSEG1 address (uncached alias was not rebased)");
    else if (a == 0xdeadbeefu)                         snprintf(out, n, "0xdeadbeef marker");
    else                                               snprintf(out, n, "not a mapped address on the PSP");
}

int trace_safe_read(uint32_t a, uint32_t *out)
{
    const int ok = find_region(a) || (a >= 0x00010000u && a < 0x00014000u) || (a >= 0x08800000u && a < 0x0a000000u) || (a >= 0x04000000u && a < 0x04200000u);
    if (!ok || (a & 3)) return -1;
    *out = *(volatile uint32_t *)(uintptr_t)a;
    return 0;
}

static const char *const k_regs[32] = { "zr", "at", "v0", "v1", "a0", "a1", "a2", "a3", "t0", "t1", "t2", "t3", "t4", "t5", "t6", "t7",
                                        "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "t8", "t9", "k0", "k1", "gp", "sp", "fp", "ra" };
const char *trace_reg_name(unsigned r) { return k_regs[r & 31]; }

void trace_describe_insn(uint32_t w, const uint32_t *regs, char *out, size_t n)
{
    static const char *const mem[0x40 - 0x20] = { "lb", "lh", "lwl", "lw", "lbu", "lhu", "lwr", "?", "sb", "sh", "swl", "sw", "?", "?", "swr", "cache" };
    const unsigned op = w >> 26, rs = (w >> 21) & 31, rt = (w >> 16) & 31, fn = w & 63;
    const int32_t imm = (int16_t)w;
    if (op >= 0x20 && op <= 0x2f && mem[op - 0x20][0] != '?') {
        const uint32_t base = regs ? regs[rs] : 0;
        char d[110]; d[0] = 0;
        if (regs) { char dd[100]; trace_describe_addr(base + (uint32_t)imm, dd, sizeof dd); snprintf(d, sizeof d, " EA=%08x -> %s", (unsigned)(base + (uint32_t)imm), dd); }
        snprintf(out, n, "%s %s,%d(%s)%s", mem[op - 0x20], k_regs[rt], (int)imm, k_regs[rs], d);
    }
    else if (op == 0x31 || op == 0x39) snprintf(out, n, "%s fpr%u,%d(%s)  (COP1 memory op)", op == 0x31 ? "lwc1" : "swc1", rt, (int)imm, k_regs[rs]);
    else if (op == 0x32 || op == 0x3a) snprintf(out, n, "%s GTE%u,%d(%s)  ** UNPATCHED GTE MEMORY OP: runs as a VFPU %s on the Allegrex **", op == 0x32 ? "lwc2" : "swc2", rt, (int)imm, k_regs[rs], op == 0x32 ? "lv.s" : "sv.s");
    else if (op == 0x12) snprintf(out, n, "cop2 %08x  ** UNPATCHED GTE INSTRUCTION: a VFPU/other opcode on the Allegrex **", (unsigned)w);
    else if (op == 0x10) snprintf(out, n, "cop0 %08x  (privileged R3000 instruction; Allegrex: reserved/unusable)", (unsigned)w);
    else if (op == 0x11) snprintf(out, n, "cop1 %08x", (unsigned)w);
    else if (op == 0 && fn == 0x0c) snprintf(out, n, "syscall  (unpatched: raises a PSP syscall exception)");
    else if (op == 0 && fn == 0x0d) snprintf(out, n, "break %u  (code field %05x)", (unsigned)((w >> 6) & 0xfffff), (unsigned)((w >> 6) & 0xfffff));
    else if (op == 0 && (fn == 8 || fn == 9)) {
        char d[100]; d[0] = 0;
        if (regs) trace_describe_addr(regs[rs], d, sizeof d);
        snprintf(out, n, "%s %s  (%s = %08x -> %s)", fn == 8 ? "jr" : "jalr", k_regs[rs], k_regs[rs], regs ? (unsigned)regs[rs] : 0u, d);
    }
    else if (op == 2 || op == 3) snprintf(out, n, "%s %08x", op == 2 ? "j" : "jal", (unsigned)(((w & 0x03ffffffu) << 2)));
    else if (op == 0x0f) snprintf(out, n, "lui %s,0x%04x", k_regs[rt], (unsigned)(w & 0xffff));
    else snprintf(out, n, "op=%02x rs=%s rt=%s imm=%04x fn=%02x", op, k_regs[rs], k_regs[rt], (unsigned)(w & 0xffff), fn);
}

void trace_dump_registers(const uint32_t r[32], uint32_t lo, uint32_t hi)
{
    for (int i = 0; i < 32; i += 4)
        de_log("  %s=%08x %s=%08x %s=%08x %s=%08x", k_regs[i], (unsigned)r[i], k_regs[i + 1], (unsigned)r[i + 1], k_regs[i + 2], (unsigned)r[i + 2], k_regs[i + 3], (unsigned)r[i + 3]);
    de_log("  lo=%08x hi=%08x", (unsigned)lo, (unsigned)hi);
    static const unsigned interesting[] = { 28, 29, 31, 4, 5, 6, 7, 2, 3, 16, 17, 18, 19, 8, 9, 10 };
    for (unsigned k = 0; k < sizeof interesting / sizeof interesting[0]; k++) {
        const unsigned i = interesting[k];
        char d[130]; trace_describe_addr(r[i], d, sizeof d);
        de_log("  %s = %08x : %s", k_regs[i], (unsigned)r[i], d);
    }
}

void trace_dump_code(uint32_t pc, int before, int after)
{
    de_log("---- code around host %08x (guest %08x) ----", (unsigned)pc, (unsigned)trace_guest_pc(pc));
    for (int i = -before; i <= after; i++) {
        const uint32_t a = pc + (uint32_t)(i * 4);
        uint32_t w;
        char d[160];
        if (trace_safe_read(a, &w)) { de_log("  %08x : (unreadable)", (unsigned)a); continue; }
        trace_describe_insn(w, 0, d, sizeof d);
        de_log("  %s %08x  guest %08x : %08x  %s", i == 0 ? ">>" : "  ", (unsigned)a, (unsigned)trace_guest_pc(a), (unsigned)w, d);
    }
}

void trace_dump_stack(uint32_t sp, unsigned words)
{
    de_log("---- stack at sp=%08x (%u words) ----", (unsigned)sp, words);
    for (unsigned i = 0; i < words; i += 4) {
        uint32_t v[4]; int ok = 1;
        for (unsigned k = 0; k < 4; k++) if (trace_safe_read(sp + (i + k) * 4, &v[k])) ok = 0;
        if (!ok) { de_log("  +%03x: (unreadable beyond here)", i * 4); break; }
        de_log("  +%03x: %08x %08x %08x %08x", i * 4, (unsigned)v[0], (unsigned)v[1], (unsigned)v[2], (unsigned)v[3]);
    }
}

static int is_call_site_before(uint32_t ra)
{
    uint32_t w;
    if ((ra & 3) || trace_safe_read(ra - 8, &w)) return 0;
    return (w >> 26) == 3 || ((w >> 26) == 0 && (w & 0x3f) == 9);
}
void trace_dump_callchain(uint32_t sp, uint32_t ra, unsigned words)
{
    de_log("---- probable call chain (return addresses whose caller word is a jal/jalr) ----");
    if (is_call_site_before(ra)) de_log("  ra : caller at host %08x guest %08x", (unsigned)(ra - 8), (unsigned)trace_guest_pc(ra - 8));
    else de_log("  ra = %08x does not follow a jal/jalr (leaf function, or a stub/trap frame)", (unsigned)ra);
    unsigned found = 0;
    for (unsigned i = 0; i < words && found < 24; i++) {
        uint32_t v;
        if (trace_safe_read(sp + i * 4, &v)) break;
        if (find_region(v) && (find_region(v)->flags & TRACE_REGION_CODE) && is_call_site_before(v)) {
            de_log("  [sp+%03x] caller at host %08x guest %08x", i * 4, (unsigned)(v - 8), (unsigned)trace_guest_pc(v - 8)); found++;
        }
    }
    if (!found) de_log("  (none found on the stack)");
}

void trace_dump_memory_state(void)
{
    de_log("[mem] user free %u KiB, largest free block %u KiB (total user %u KiB)", (unsigned)sceKernelTotalFreeMemSize() / 1024u, (unsigned)sceKernelMaxFreeMemSize() / 1024u, 0u);
}

void trace_screen_and_wait(const char *headline)
{
    char tail[2600];
    pspDebugScreenInit();
    pspDebugScreenSetBackColor(0x00300000);
    pspDebugScreenSetTextColor(0xffffffff);
    pspDebugScreenClear();
    pspDebugScreenPrintf("Dancing Eyes PSP - STOPPED\n%s\n\n", headline);
    de_log_tail(tail, sizeof tail, 22);
    pspDebugScreenPrintf("%s\n\nFull report: de_log.txt (flight recorder + registers). HOME quits.\n", tail);
    for (;;) sceKernelDelayThread(200 * 1000);
}

void trace_fatal(const char *why, const uint32_t *regs, uint32_t host_pc, uint32_t sp)
{
    de_log_unlocked();
    de_log("==== FATAL STOP: %s ====", why);
    if (regs) trace_dump_registers(regs, 0, 0);
    if (host_pc) trace_dump_code(host_pc, 6, 4);
    if (sp) { trace_dump_stack(sp, 48); trace_dump_callchain(sp, regs ? regs[31] : 0, 256); }
    trace_dump_memory_state();
    de_log_ring_dump(400, why);
    de_log("==== END OF FATAL REPORT ====");
    de_log_commit();
    trace_screen_and_wait(why);
}


volatile uint32_t g_hook_trace_all;   /* set by the OT walker at the first bad node: every native hook entry/exit is then logged */
void trace_hook_entry(const char *name, uint32_t caller_host_ra, uint32_t a0, uint32_t a1)
{
    de_log("[hook] %s enter ra=%08x a0=%08x a1=%08x", name, (unsigned)caller_host_ra, (unsigned)a0, (unsigned)a1);
}
void trace_hook_exit(const char *name, uint32_t ret)
{
    de_log("[hook] %s exit v0=%08x", name, (unsigned)ret);
}
