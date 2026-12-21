/* r3000sim.c - HOST-ONLY check tool (never part of src/).  Runs the game image exactly as the PSP loader leaves it: the same
 * reloc_apply.c table, the same four kernel patches, the same memory windows at the same host addresses, the same BIOS-stub
 * jump target.  An access outside the windows is reported like a PSP fault, a raw 0x1f80xxxx access like a trapped device.
 * It exists so that the next boot problem (unrelocated address, missing device, hang) is found here and not on a PSP.
 * usage: r3000sim IMAGE.bin [max_million_instructions]      (IMAGE.bin = original image, tools/host/r3000sim.sh makes it)
 * @tested loader
 * @tested hwtrap */
#include "reloc_apply.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* the PSP-1000 layout seen in de_log.txt */
#define RAM_BASE   0x09b80000u
#define WIN_BASE   0x08d10000u
#define WIN_SIZE   0x310000u
#define DEV_BASE   0x09020000u
#define ROM_BASE   0x09070000u
#define SCR_BASE   PSP_SCRATCHPAD
#define SCR_SIZE   0x4000u
#define TRAMP      0x08024600u
#define GUEST_GP   0xa0012ff0u

typedef struct { uint32_t base, size; uint8_t *mem; const char *name; } Region;
static Region R[5];
static uint32_t r[32], hi, lo, pc, npc; static uint64_t icount;
static int g_stop;

static uint8_t *ptr(uint32_t a, uint32_t n)
{
    for (int i = 0; i < 5; i++) if (a - R[i].base < R[i].size && a - R[i].base + n <= R[i].size) return R[i].mem + (a - R[i].base);
    return 0;
}
static const char *gname(uint32_t a)
{
    static char b[64];
    for (int i = 0; i < 5; i++) if (a - R[i].base < R[i].size) { snprintf(b, sizeof b, "%s+0x%x", R[i].name, (unsigned)(a - R[i].base)); return b; }
    snprintf(b, sizeof b, "unmapped"); return b;
}

static void fatal(const char *why)
{
    printf("==== FATAL at pc=%08x (guest %08x), icount=%llu: %s ====\n", pc, pc - WIN_BASE + 0x80008000u, (unsigned long long)icount, why);
    for (int i = 0; i < 32; i += 4) printf("  r%-2d=%08x r%-2d=%08x r%-2d=%08x r%-2d=%08x\n", i, r[i], i + 1, r[i + 1], i + 2, r[i + 2], i + 3, r[i + 3]);
    uint8_t *p = ptr(pc - 16, 40); if (p) { printf("  words around pc:"); for (int i = 0; i < 10; i++) printf(" %08x", ((uint32_t *)p)[i]); printf("\n"); }
    g_stop = 1;
}

/* ---- devices (trapped raw guest addresses, as hwtrap does) and the models of src/devices.c / gpu_registers.c ---- */
static uint32_t g_dma[7][3], g_dpcr = 0x07654321u, g_gp1_count, g_gp0_count; static uint32_t g_dispmode;
static unsigned g_frames; static uint32_t g_status_toggle; static uint32_t g_dma_dir;
static uint16_t keyreg[16]; static int keyphase;
static uint32_t g_ev;                                   /* count of "events": device accesses and BIOS calls (hang detector) */
static uint32_t g_last_ev_icount;

static uint32_t ot_host(uint32_t a) { return (RAM_BASE & 0xff000000u) | (a & 0xffffffu); }
static void ot_clear(uint32_t madr, uint32_t bcr)
{
    uint32_t n = bcr & 0xffff; if (!n) n = 0x10000;
    for (uint32_t i = 0, a = madr & 0xffffffu; i < n; i++, a -= 4) {
        uint32_t *p = (uint32_t *)ptr(ot_host(a), 4); if (!p) { printf("[gpu] DMA6 table %08x outside guest RAM\n", a); return; }
        *p = (i == n - 1) ? 0x00ffffffu : ((a - 4) & 0xffffffu);
    }
}
static void gp0_word(uint32_t w) { g_gp0_count++; if (g_gp0_count < 60) printf("[gpu] GP0 %08x\n", w); }
static void ot_walk(uint32_t head)
{
    uint32_t addr = head, pk = 0, words = 0;
    for (; pk < (1u << 20); pk++) {
        uint32_t *h = (uint32_t *)ptr(ot_host(addr), 4); if (!h) { printf("[gpu] OT link %08x outside guest RAM\n", addr); fatal("bad OT link"); return; }
        uint32_t n = *h >> 24;
        if (n) { if (!ptr(ot_host(addr), 4 + 4 * n)) { printf("[gpu] packet at %08x runs outside RAM\n", addr); fatal("bad OT packet"); return; } for (uint32_t i = 0; i < n; i++) { gp0_word(h[1 + i]); words++; } }
        if ((*h & 0xffffffu) == 0xffffffu) break;
        addr = *h & 0xffffffu;
    }
    printf("[dma] OT walk: %u nodes, %u GP0 words\n", pk + 1, words);
}
static uint32_t dev_read(uint32_t g, int bytes)
{
    g_ev++; g_last_ev_icount = (uint32_t)icount; (void)bytes;
    if (g == 0x1f801810) return 0;
    if (g == 0x1f801814) { g_status_toggle ^= 1; return 0x1c000000u | (1u << 25) | (g_dma_dir << 29) | (0x1e800000u & 0x02000000u) | 0x00000000u | (g_status_toggle << 31 & 0); }
    if (g == 0x1f8010f0) return g_dpcr;
    if (g == 0x1f8010f4) return 0;
    if (g >= 0x1f801080 && g < 0x1f8010f0) return g_dma[(g - 0x1f801080) >> 4][((g & 15) >> 2) % 3];
    char w[80]; snprintf(w, sizeof w, "no device model at guest %08x (read %d bytes)", g, bytes); fatal(w); return 0;
}
static void dev_write(uint32_t g, int bytes, uint32_t v)
{
    g_ev++; g_last_ev_icount = (uint32_t)icount; (void)bytes;
    if (g == 0x1f801810) { gp0_word(v); return; }
    if (g == 0x1f801814) {
        g_gp1_count++; printf("[gpu] GP1 %02x param=%06x\n", v >> 24, v & 0xffffff);
        if ((v >> 24) == 4) g_dma_dir = v & 3;
        if ((v >> 24) == 5) { g_frames++; printf("[gpu] frame %u (display start)\n", g_frames); }
        if ((v >> 24) == 8) g_dispmode = v;
        return;
    }
    if (g == 0x1f8010f0) { g_dpcr = v; return; }
    if (g == 0x1f8010f4) return;
    if (g >= 0x1f801080 && g < 0x1f8010f0) {
        int ch = (g - 0x1f801080) >> 4, reg = (g & 15) >> 2; if (reg > 2) return;
        g_dma[ch][reg] = v;
        if (reg == 2 && (v & 0x11000000u)) {
            printf("[dma] ch%d start madr=%08x bcr=%08x chcr=%08x\n", ch, g_dma[ch][0], g_dma[ch][1], v);
            if (ch == 2 && ((v >> 9) & 3) == 2) ot_walk(g_dma[2][0]); else if (ch == 6) ot_clear(g_dma[6][0], g_dma[6][1]);
            else if (ch == 2) printf("[dma] DMA2 block not modelled in sim\n");
            else printf("[dma] ch%d NOT modelled\n", ch);
            g_dma[ch][2] = v & ~0x11000000u;
        }
        return;
    }
    char w[80]; snprintf(w, sizeof w, "no device model at guest %08x (write %d bytes <- %08x)", g, bytes, v); fatal(w);
}
/* device windows (lui 0x1fa0..): plain memory + the key chip */
static void win_dev_write(uint32_t off, int bytes, uint32_t v)
{
    uint32_t g = 0x1fa00000u + off; g_ev++; g_last_ev_icount = (uint32_t)icount;
    if (g >= 0x1fa20000u && g < 0x1fa20020u && bytes == 2) {
        uint32_t o = g - 0x1fa20000u; keyreg[o >> 1] = (uint16_t)v;
        if (o == 0x18) { keyreg[8] = keyphase ? 3 : 0; keyreg[4] = keyphase ? 0x207 : 4; keyreg[0] = keyphase ? 0x607 : 0x301; }
        else if (o == 0 && v == 0x9e61) keyphase = 1;
        return;
    }
    if (g >= 0x1fa10020u && g < 0x1fa10030u) { printf("[dev] rombank %u <- %04x\n", (g - 0x1fa10020u) >> 1, v); return; }
    if (g >= 0x1fa04000u && g < 0x1fa10000u) return;
}

/* ---- memory access ---- */
static uint32_t rd(uint32_t a, int n)
{
    if (a - 0x1f801000u < 0x2000u) return dev_read(a, n);
    if (a - 0x1f000000u < 0x1000000u || a - 0x1f800000u < 0x10000u) { char w[80]; snprintf(w, sizeof w, "raw guest address %08x read: unrelocated device pointer", a); fatal(w); return 0; }
    uint8_t *p = ptr(a, n);
    if (!p) { char w[100]; snprintf(w, sizeof w, "load %d bytes from %08x (not a mapped PSP window)", n, a); fatal(w); return 0; }
    if (a - DEV_BASE < 0x50000u && a - DEV_BASE >= 0x20000u && a - DEV_BASE < 0x20020u + 0u) {}
    if (a - (DEV_BASE + 0x20000u) < 0x20u) { uint32_t o = a - (DEV_BASE + 0x20000u); uint16_t h = keyreg[o >> 1]; g_ev++; g_last_ev_icount = (uint32_t)icount; return n == 1 ? ((o & 1) ? h >> 8 : h & 0xff) : h; }
    return n == 1 ? *p : n == 2 ? *(uint16_t *)p : *(uint32_t *)p;
}
static void wr(uint32_t a, int n, uint32_t v)
{
    if (a - 0x1f801000u < 0x2000u) { dev_write(a, n, v); return; }
    if (a - 0x1f000000u < 0x1000000u || a - 0x1f800000u < 0x10000u) { char w[80]; snprintf(w, sizeof w, "raw guest address %08x write: unrelocated device pointer", a); fatal(w); return; }
    uint8_t *p = ptr(a, n);
    if (!p) { char w[100]; snprintf(w, sizeof w, "store %d bytes to %08x (not a mapped PSP window) value %08x", n, a, v); fatal(w); return; }
    if (a - DEV_BASE < 0x50000u) win_dev_write(a - DEV_BASE, n, v);
    if (n == 1) *p = (uint8_t)v; else if (n == 2) *(uint16_t *)p = (uint16_t)v; else *(uint32_t *)p = v;
}

/* ---- BIOS (same set as src/bios_calls.c) ---- */
static unsigned g_bios_calls; static uint32_t g_rand = 1;
static void bios_call(void)
{
    const uint32_t tab = r[10], fn = r[9], key = (tab << 8) | fn; g_bios_calls++; g_ev++; g_last_ev_icount = (uint32_t)icount;
    uint32_t ret = 0;
    switch (key) {
    case 0xa03f: { char s[128]; int i = 0; uint8_t *p = ptr(r[4], 1); while (p && i < 120 && ptr(r[4] + i, 1) && p[i]) { s[i] = p[i]; i++; } s[i] = 0; while (i && (s[i - 1] == '\n')) s[--i] = 0; printf("[bios printf] %s\n", s); ret = (uint32_t)i; break; }
    case 0xa015: { uint32_t d = r[4]; while (rd(d, 1)) d++; uint32_t s = r[5]; uint32_t c; do { c = rd(s++, 1); wr(d++, 1, c); } while (c); ret = r[4]; break; }
    case 0xa017: { uint32_t x = r[4], y = r[5]; uint32_t a, b; for (;;) { a = rd(x++, 1); b = rd(y++, 1); if (!a || a != b) break; } ret = a - b; break; }
    case 0xa019: { uint32_t d = r[4], s = r[5], c; do { c = rd(s++, 1); wr(d++, 1, c); } while (c); ret = r[4]; break; }
    case 0xa01b: { uint32_t n = 0; while (rd(r[4] + n, 1)) n++; ret = n; break; }
    case 0xa025: ret = (r[4] >= 'a' && r[4] <= 'z') ? r[4] - 32 : r[4]; break;
    case 0xa02b: for (uint32_t i = 0; i < r[6]; i++) wr(r[4] + i, 1, r[5] & 0xff); ret = r[4]; break;
    case 0xa02f: g_rand = g_rand * 0x41c64e6du + 0x3039u; ret = (g_rand >> 16) & 0x7fff; break;
    case 0xa013: { static const int o[12] = {31,29,30,16,17,18,19,20,21,22,23,28}; for (int i = 0; i < 12; i++) wr(r[4] + 4 * i, 4, r[o[i]]); ret = 0; break; }
    case 0xa049: gp0_word(r[4]); break;
    case 0xa072: case 0xc00a: case 0xb019: break;
    default: { char w[80]; snprintf(w, sizeof w, "BIOS call %02x:%02x not implemented (a0=%08x a1=%08x a2=%08x ra=%08x)", tab, fn, r[4], r[5], r[6], r[31]); fatal(w); }
    }
    r[2] = ret; pc = r[31]; npc = pc + 4;
}

static int32_t sx16(uint32_t v) { return (int16_t)v; }
static uint64_t g_gte_hits; static uint32_t g_gte_first;
static void step(void)
{
    if (pc == TRAMP) { bios_call(); return; }
    uint8_t *ip = ptr(pc, 4);
    if (!ip) { char w[80]; snprintf(w, sizeof w, "instruction fetch from %08x (not a mapped PSP window): jumped through an unrelocated pointer", pc); fatal(w); return; }
    uint32_t ins = *(uint32_t *)ip, op = ins >> 26, rs = (ins >> 21) & 31, rt = (ins >> 16) & 31, rdx = (ins >> 11) & 31, sa = (ins >> 6) & 31, fn = ins & 63;
    uint32_t imm = ins & 0xffff, tgt = (ins & 0x3ffffff) << 2; int32_t simm = sx16(ins);
    uint32_t next = npc, nn = npc + 4; int branch = 0; uint32_t bt = 0;
    icount++;
#define BR(c) do { if (c) { branch = 1; bt = pc + 4 + (simm << 2); } } while (0)
    switch (op) {
    case 0: switch (fn) {
        case 0: r[rdx] = r[rt] << sa; break;  case 2: r[rdx] = r[rt] >> sa; break;  case 3: r[rdx] = (uint32_t)((int32_t)r[rt] >> sa); break;
        case 4: r[rdx] = r[rt] << (r[rs] & 31); break; case 6: r[rdx] = r[rt] >> (r[rs] & 31); break; case 7: r[rdx] = (uint32_t)((int32_t)r[rt] >> (r[rs] & 31)); break;
        case 8: branch = 1; bt = r[rs]; break;
        case 9: { uint32_t t = r[rs]; r[rdx] = pc + 8; branch = 1; bt = t; break; }
        case 12: fatal("syscall reached (EnterCriticalSection patches missed one)"); return;
        case 13: { char w[40]; snprintf(w, sizeof w, "break %x", (ins >> 6) & 0xfffff); fatal(w); return; }
        case 16: r[rdx] = hi; break; case 17: hi = r[rs]; break; case 18: r[rdx] = lo; break; case 19: lo = r[rs]; break;
        case 24: { int64_t p = (int64_t)(int32_t)r[rs] * (int32_t)r[rt]; lo = (uint32_t)p; hi = (uint32_t)(p >> 32); break; }
        case 25: { uint64_t p = (uint64_t)r[rs] * r[rt]; lo = (uint32_t)p; hi = (uint32_t)(p >> 32); break; }
        case 26: if (!r[rt]) { fatal("div by zero (game guards it with break)"); return; } lo = (uint32_t)((int32_t)r[rs] / (int32_t)r[rt]); hi = (uint32_t)((int32_t)r[rs] % (int32_t)r[rt]); break;
        case 27: if (!r[rt]) { fatal("divu by zero"); return; } lo = r[rs] / r[rt]; hi = r[rs] % r[rt]; break;
        case 32: case 33: r[rdx] = r[rs] + r[rt]; break; case 34: case 35: r[rdx] = r[rs] - r[rt]; break;
        case 36: r[rdx] = r[rs] & r[rt]; break; case 37: r[rdx] = r[rs] | r[rt]; break; case 38: r[rdx] = r[rs] ^ r[rt]; break; case 39: r[rdx] = ~(r[rs] | r[rt]); break;
        case 42: r[rdx] = (int32_t)r[rs] < (int32_t)r[rt]; break; case 43: r[rdx] = r[rs] < r[rt]; break;
        default: { char w[60]; snprintf(w, sizeof w, "unknown SPECIAL fn %d (ins %08x)", fn, ins); fatal(w); return; } } break;
    case 1: { int32_t v = (int32_t)r[rs]; int lnk = (rt & 0x1e) == 0x10; if (lnk) r[31] = pc + 8; BR((rt & 1) ? v >= 0 : v < 0); break; }
    case 2: branch = 1; bt = (pc & 0xf0000000u) | tgt; break;
    case 3: r[31] = pc + 8; branch = 1; bt = (pc & 0xf0000000u) | tgt; break;
    case 4: BR(r[rs] == r[rt]); break; case 5: BR(r[rs] != r[rt]); break; case 6: BR((int32_t)r[rs] <= 0); break; case 7: BR((int32_t)r[rs] > 0); break;
    case 8: case 9: r[rt] = r[rs] + simm; break; case 10: r[rt] = (int32_t)r[rs] < simm; break; case 11: r[rt] = r[rs] < (uint32_t)simm; break;
    case 12: r[rt] = r[rs] & imm; break; case 13: r[rt] = r[rs] | imm; break; case 14: r[rt] = r[rs] ^ imm; break; case 15: r[rt] = imm << 16; break;
    case 16: fatal("COP0 instruction reached (only the patched SR accesses are expected)"); return;
    case 50: case 58: { uint32_t a = r[rs] + simm; if (!ptr(a, 4)) { char w[120]; snprintf(w, sizeof w, "%s through an unmapped address %08x (base r%u=%08x, imm %d)", op == 50 ? "lwc2" : "swc2", a, rs, r[rs], (int)simm); fatal(w); return; } }
    /* fallthrough */
    case 18: if (!g_gte_hits++) { g_gte_first = pc; printf("[gte] first COP2 instruction %08x at guest %08x - treated as nop in the sim\n", ins, pc - WIN_BASE + 0x80008000u); } break;
    case 32: { uint32_t v = rd(r[rs] + simm, 1); if (g_stop) return; r[rt] = (uint32_t)(int32_t)(int8_t)v; break; }
    case 33: { uint32_t v = rd(r[rs] + simm, 2); if (g_stop) return; r[rt] = (uint32_t)(int32_t)(int16_t)v; break; }
    case 35: { uint32_t v = rd(r[rs] + simm, 4); if (g_stop) return; r[rt] = v; break; }
    case 36: { uint32_t v = rd(r[rs] + simm, 1); if (g_stop) return; r[rt] = v; break; }
    case 37: { uint32_t v = rd(r[rs] + simm, 2); if (g_stop) return; r[rt] = v; break; }
    case 34: { uint32_t a = r[rs] + simm, w = rd(a & ~3u, 4); int sh = (3 - (a & 3)) * 8; r[rt] = (r[rt] & ~(0xffffffffu << sh)) | (w << sh); break; }   /* lwl (LE) */
    case 38: { uint32_t a = r[rs] + simm, w = rd(a & ~3u, 4); int sh = (a & 3) * 8; r[rt] = (r[rt] & ~(0xffffffffu >> sh)) | (w >> sh); break; }   /* lwr (LE) */
    case 40: wr(r[rs] + simm, 1, r[rt]); break; case 41: wr(r[rs] + simm, 2, r[rt]); break; case 43: wr(r[rs] + simm, 4, r[rt]); break;
    case 42: case 46: { uint32_t a = r[rs] + simm; int s = (a & 3); uint32_t w = rd(a & ~3u, 4); if (op == 42) { int sh = (3 - s) * 8; uint32_t m = 0xffffffffu >> sh; w = (w & ~m) | (r[rt] >> sh); } else { int sh = s * 8; uint32_t m = 0xffffffffu << sh; w = (w & ~m) | (r[rt] << sh); } wr(a & ~3u, 4, w); break; }
    default: { char w[60]; snprintf(w, sizeof w, "unknown opcode %d (ins %08x)", op, ins); fatal(w); return; }
    }
    r[0] = 0;
    pc = next; npc = nn; if (branch) npc = bt;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s IMAGE.bin [Minstr]\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END); size_t n = (size_t)ftell(f); fseek(f, 0, SEEK_SET);
    uint64_t maxi = (argc > 2 ? strtoull(argv[2], 0, 10) : 1500) * 1000000ull;
    R[0] = (Region){ WIN_BASE, WIN_SIZE, calloc(1, WIN_SIZE), "window" };
    R[1] = (Region){ RAM_BASE, GUEST_RAM_SIZE, calloc(1, GUEST_RAM_SIZE), "guestram" };
    R[2] = (Region){ DEV_BASE, DEV_BLOCK_SIZE, calloc(1, DEV_BLOCK_SIZE), "dev" };
    R[3] = (Region){ ROM_BASE, DATAROM_BLOCK_SIZE, calloc(1, DATAROM_BLOCK_SIZE), "datarom" };
    R[4] = (Region){ SCR_BASE, SCR_SIZE, calloc(1, SCR_SIZE), "scratch" };
    if (fread(R[0].mem, 1, n, f) != n) return 2; fclose(f);
    RelocBases b = { RAM_BASE, WIN_BASE, DEV_BASE, ROM_BASE, TRAMP, ROM_BASE + DATAROM_BLOCK_SIZE }; uint32_t bad;
    int rc = reloc_apply(R[0].mem, n < WIN_SIZE ? n : WIN_SIZE, &b, &bad);
    if (rc) { printf("reloc_apply failed %d at offset %x\n", rc, bad); return 1; }
    static const struct { uint32_t g, was, now; } kp[] = { { 0x800754a4u, 0x40026000u, 0x00001025u }, { 0x800754b0u, 0x40826000u, 0 }, { 0x8007e044u, 0x0000000cu, 0x24020001u }, { 0x8007e074u, 0x0000000cu, 0 } };
    for (int i = 0; i < 4; i++) { uint32_t *w = (uint32_t *)(R[0].mem + kp[i].g - 0x80008000u); if (*w != kp[i].was) { printf("kernel patch %d mismatch\n", i); return 1; } *w = kp[i].now; }
    for (int i = 0; i < 4; i++) {}
    for (int i = 0x13fe; i < 0x13fe; i++) {}
    r[28] = RAM_BASE + (GUEST_GP & 0x1fffffffu); r[29] = RAM_BASE + 0x3fffe0u; pc = WIN_BASE + 0x38; npc = pc + 4;
    printf("[sim] relocated %u sites, entry %08x gp %08x\n", image_reloc_count, pc, r[28]);
    uint32_t last_pc_report = 0; (void)last_pc_report;
    static uint32_t hist[1 << 16];
    while (!g_stop && icount < maxi) {
        step();
        if (icount > 2000000 && (icount & 0xfffff) == 0) {
            if (icount - g_last_ev_icount > 60000000 && g_last_ev_icount) {
                printf("[sim] no device/BIOS event for >60M instructions: HANG near pc=%08x (guest %08x)\n", pc, pc - WIN_BASE + 0x80008000u); break; }
        }
        if (icount > 1000000 && !(icount & 0x3f) && pc - WIN_BASE < WIN_SIZE) hist[((pc - WIN_BASE) >> 2) & 0xffff]++;
    }
    printf("[sim] stopped after %llu instructions; bios calls %u, gpu GP1 writes %u, frames %u, COP2 hits %llu\n", (unsigned long long)icount, g_bios_calls, g_gp1_count, g_frames, (unsigned long long)g_gte_hits);
    uint32_t top[8] = {0}, topc[8] = {0};
    for (uint32_t i = 0; i < (1 << 16); i++) for (int k = 0; k < 8; k++) if (hist[i] > topc[k]) { for (int j = 7; j > k; j--) { topc[j] = topc[j - 1]; top[j] = top[j - 1]; } topc[k] = hist[i]; top[k] = i; break; }
    printf("[sim] hottest guest pcs:"); for (int k = 0; k < 8; k++) if (topc[k]) printf(" %08x(%u)", 0x80008000u + top[k] * 4, topc[k]); printf("\n");
    printf("[sim] final pc %08x guest %08x\n", pc, pc - WIN_BASE + 0x80008000u);
    return 0;
}
