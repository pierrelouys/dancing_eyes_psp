/* hwtrap.c - hardware-access traps.  Each load/store of the game that reaches a board device (rombank, shared RAM, key chip,
 * the libgpu register pointers...) is replaced by `j stub`; the stub (generated at load) loads k0 = its site record and jumps to
 * hw_trampoline (guest_call.S), which saves the guest registers and calls hw_access() below.  A site in a branch delay slot is
 * handled by patching the branch instead: the stub runs the access, then re-does the branch (the access never changes a branch input).
 *
 * @service hwtrap
 */
#include "hwtrap.h"
#include "devices.h"
#include "perf.h"
#include "de_log.h"
#include "trace.h"
#include "reloc_apply.h"
#include "gte.h"
#include "gte_fast.h"
#include <pspkernel.h>
#include <stdlib.h>
#include <malloc.h>
#include <string.h>
#include <stdio.h>

typedef struct { uint32_t resume; uint8_t op, rs, rt, pad; int16_t imm; uint16_t idx; uint32_t ins; } HwSite;     /* idx = index in image_hw_sites[] */     /* resume first: the trampoline reads it */
typedef struct { const char *name; uint32_t lo, hi; HwReadFn read; HwWriteFn write; } HwDevice;
#define MAX_DEVICES 16
static HwDevice g_dev[MAX_DEVICES]; static int g_ndev;
static uint32_t g_dev_host, g_rom_host, g_flash_host;

extern void hw_trampoline(void);
extern void gte_fast_trampoline(void);
extern const uint32_t image_gte_sites[];
extern const uint32_t image_gte_site_count;
#define MAX_SITE_COUNTERS 2048u
static uint32_t g_hits[MAX_SITE_COUNTERS], g_hits_snap[MAX_SITE_COUNTERS];   /* trap entries per site (all trapped sites), and the snapshot at the previous report */
static HwSite *g_recs;
static uint32_t *g_sites;      /* image offsets of every trapped site: device loads/stores and cop2 (GTE) instructions, sorted */
static uint32_t  g_nsites;

void hw_register_device(const char *name, uint32_t lo, uint32_t hi, HwReadFn read, HwWriteFn write)
{
    if (g_ndev < MAX_DEVICES) g_dev[g_ndev++] = (HwDevice){ name, lo, hi, read, write };
}
void hwtrap_set_windows(uint32_t dev_host, uint32_t datarom_host, uint32_t flash_host) { g_dev_host = dev_host; g_rom_host = datarom_host; g_flash_host = flash_host; }

static uint32_t guest_address(uint32_t a)
{
    if (a - g_dev_host < GUEST_DEV_WINDOWS * 0x10000u) return 0x1fa00000u + (a - g_dev_host);
    if (a - g_dev_host < DEV_BLOCK_SIZE)        return 0x1fb00000u + (a - g_dev_host - GUEST_DEV_WINDOWS * 0x10000u);
    if (a - g_flash_host < FLASH_BLOCK_SIZE)    return 0x1fe00000u + (a - g_flash_host);
    if (a - g_rom_host < DATAROM_BLOCK_SIZE)    return 0x1f000000u + (a - g_rom_host);
    if (a - PSP_SCRATCHPAD < 0x4000u)           return 0x1f800000u + (a - PSP_SCRATCHPAD);
    return a & 0x1fffffffu;                      /* raw guest pointer (the libgpu slots keep 0x1f801810 etc. as plain data) */
}
static const HwDevice *find_device(uint32_t g) { for (int i = 0; i < g_ndev; i++) if (g >= g_dev[i].lo && g < g_dev[i].hi) return &g_dev[i]; return 0; }

/* Repeat collapse: a guest polling loop hits the same register over and over; only the first access of a run is logged, the run length is
 * kept in g_rep (the monitor shows it, and the run is closed with one "repeated xN" line when something else happens). */
static struct { uint32_t pc, addr, value; uint8_t store, bytes; } g_prev;
static volatile uint32_t g_rep;
static char g_last_hw[110];
void hw_last_summary(char *out, size_t n) { snprintf(out, n, "%s%s | accesses=%u", g_last_hw[0] ? g_last_hw : "(none yet)", g_rep ? " (+repeats, see rep)" : "", (unsigned)de_log_count[LC_HW]); }
uint32_t hw_repeat_count(void) { return g_rep; }

static void close_repeat_run(void)
{
    if (g_rep) { de_trace(LC_HW, "      ... the same access repeated %u more times (pc %08x addr %08x)", g_rep, g_prev.pc, g_prev.addr, 0, 0, 0); g_rep = 0; }
}
static void log_access(const HwDevice *d, uint32_t pc, uint32_t g, int store, int bytes, uint32_t value)
{
    if (g_prev.pc == pc && g_prev.addr == g && g_prev.store == store && g_prev.value == value && g_prev.bytes == bytes && de_log_count[LC_HW]) { g_rep++; return; }
    close_repeat_run();
    g_prev.pc = pc; g_prev.addr = g; g_prev.value = value; g_prev.store = (uint8_t)store; g_prev.bytes = (uint8_t)bytes;
    static const char *const k_op[2][5] = { { "?", "R1 ->", "R2 ->", "?", "R4 ->" }, { "?", "W1 <-", "W2 <-", "?", "W4 <-" } };
    de_trace(LC_HW, "%s guest %08x %s %08x   pc=%08x", (uint32_t)(uintptr_t)d->name, g, (uint32_t)(uintptr_t)k_op[store][bytes], value, pc, 0);
    if (g_log_on) snprintf(g_last_hw, sizeof g_last_hw, "%s %s%d %08x %s %08x pc=%08x", d->name, store ? "W" : "R", bytes, (unsigned)g, store ? "<-" : "->", (unsigned)value, (unsigned)pc);
}

static uint32_t site_host_pc(uint32_t idx);
/* regs[0..31] = guest registers at the access (regs[29] = guest sp).  Loads write regs[rt] back. */
void hw_access(const HwSite *s, uint32_t *regs)
{
    g_hits[s->idx]++;
    g_perf_site = GUEST_IMAGE_BASE + g_sites[s->idx];                           /* profiler: guest time before this trap is charged to this address */
    regs[0] = 0;                                                                     /* the trampoline never stores $zero: slot 0 held stack garbage (sw zero,.. wrote 08065d78 to DMA2 BCR) */
    const uint32_t pc = GUEST_IMAGE_BASE + g_sites[s->idx];                   /* exact guest address of the original load/store */
    if (s->op == 0x12 || s->op == 0x32 || s->op == 0x3a) { const int pp = perf_enter(PB_GTE); gte_exec_site(s->ins, regs); perf_leave(pp); return; }       /* coprocessor 2: the GTE model */
    const uint32_t g = guest_address(regs[s->rs] + (int32_t)s->imm);
    const int perf_prev = perf_enter(g >= 0x1f801810u && g < 0x1f801818u ? PB_GP : g >= 0x1f801080u && g < 0x1f801100u ? PB_DMA : PB_HW);
    const HwDevice *d = find_device(g);
    {   /* spin finder: the guest call chain after 100k, 400k and 1.6M trapped accesses (a wait loop shows up as the same chain every time) */
        static uint32_t n, next = 100000u;
        if (++n == next) {
            next *= 4u;
            de_log("[hw] spin check: %u trapped accesses so far; at guest %08x, ra=%08x sp=%08x", (unsigned)n, (unsigned)pc, (unsigned)regs[31], (unsigned)regs[29]);
            trace_dump_callchain(regs[29], regs[31], 256);
        }
    }
    const int store = s->op >= 0x28;
    const int bytes = (s->op & 3) == 0 ? 1 : (s->op & 3) == 1 ? 2 : 4;
    if (!d) {
        close_repeat_run();
        char why[140];
        snprintf(why, sizeof why, "no device model at guest %08x (%s %d bytes by the instruction at guest %08x, site #%u)", (unsigned)g, store ? "write" : "read", bytes, (unsigned)pc, (unsigned)s->idx);
        de_log("[hw] %s; base %s=%08x + imm %d = host %08x; value reg %s=%08x", why, trace_reg_name(s->rs), (unsigned)regs[s->rs], (int)s->imm, (unsigned)(regs[s->rs] + (int32_t)s->imm), trace_reg_name(s->rt), (unsigned)regs[s->rt]);
        trace_fatal(why, regs, site_host_pc(s->idx), regs[29]);
    }
    if (store) {
        const uint32_t v = bytes == 4 ? regs[s->rt] : bytes == 2 ? regs[s->rt] & 0xffffu : regs[s->rt] & 0xffu;
        log_access(d, pc, g, 1, bytes, v);
        d->write(g, bytes, v);
        devices_irq_poll();
        perf_leave(perf_prev);
        return;
    }
    uint32_t v = d->read(g, bytes);
    log_access(d, pc, g, 0, bytes, v);
    if (s->op == 0x20) v = (uint32_t)(int32_t)(int8_t)v; else if (s->op == 0x21) v = (uint32_t)(int32_t)(int16_t)v;
    if (s->rt) regs[s->rt] = v;
    devices_irq_poll();
    perf_leave(perf_prev);
}

#define J(t)        (0x08000000u | (((t) >> 2) & 0x03ffffffu))
#define LUI(rt, i)  (0x3c000000u | ((rt) << 16) | ((i) & 0xffffu))
#define ORI(rt, rs, i) (0x34000000u | ((rs) << 21) | ((rt) << 16) | ((i) & 0xffffu))
#define K0 26
/* ---- site patching -------------------------------------------------------------------------------------------------------------------
 * A site word becomes `j stub`.  MIPS runs the word AFTER a jump (its delay slot) BEFORE the jump lands, so the old one-site-one-stub scheme
 * (a) ran the next instruction first, clobbering the base register when it was e.g. `lui v1,..` (the ResetGraph crash: sw v0,0(v1) got v1 =
 * 0x09c40000), (b) ran it twice, and (c) put a jump/branch or a second site into a delay slot.  So a UNIT is now patched as a whole:
 *   unit = run of consecutive sites + ONE tail word (a plain instruction, or a branch/jump with its delay slot)
 *   site word 0 := j stub, word 1 := nop (so the delay slot is harmless); the stub performs the accesses in order, then the tail, then jumps
 *   to the code after the unit.  Rare shapes: a site in a branch delay slot (branch patched, stub redoes it), and a unit whose tail is a branch
 *   target (the word BEFORE the site is patched instead and moved into the stub).
 * Everything is derived from the (relocated) image words; branch targets come from a one-pass bitmap. */
#define J(t)        (0x08000000u | (((t) >> 2) & 0x03ffffffu))
#define LUI(rt, i)  (0x3c000000u | ((rt) << 16) | ((i) & 0xffffu))
#define ORI(rt, rs, i) (0x34000000u | ((rs) << 21) | ((rt) << 16) | ((i) & 0xffffu))
#define K0 26
#define RA 31
#define POOL_WORDS_PER_SITE 28

static int is_cti(uint32_t w)
{
    const uint32_t op = w >> 26, fn = w & 0x3f;
    if (op >= 1 && op <= 7) return 1;
    if (op == 0 && (fn == 8 || fn == 9 || fn == 12 || fn == 13)) return 1;
    if (op >= 0x10 && op <= 0x13 && ((w >> 21) & 31) == 8) return 1;           /* bc0f..bc3t */
    return 0;
}

static struct { uint8_t *orig; uint8_t *mod; uint8_t *img; size_t len; uint32_t win, ram; uint8_t *tgt; uint16_t *sidx; uint32_t *pool; uint32_t *pp; HwSite *recs; } G;

static uint32_t hostof(uint32_t off) { return off >= 0x8000u ? G.ram + 0x8000u + off : G.win + off; }
static int off_of_host(uint32_t t, uint32_t *off)
{
    if (t - (G.ram + 0x8000u) < G.len && t - (G.ram + 0x8000u) >= 0x8000u) { *off = t - (G.ram + 0x8000u); return 1; }
    if (t - G.win < 0x8000u) { *off = t - G.win; return 1; }
    return 0;
}
static void mark_target(uint32_t off) { if (off < G.len) G.tgt[off >> 5] |= (uint8_t)(1u << ((off >> 2) & 7)); }
static int is_target(uint32_t off) { return off < G.len && (G.tgt[off >> 5] >> ((off >> 2) & 7)) & 1; }
static uint32_t W(uint32_t off) { return *(uint32_t *)(G.orig + off); }            /* ORIGINAL (relocated, unpatched) word */
static int patch_word(uint32_t off, uint32_t v)
{
    if ((G.mod[off >> 5] >> ((off >> 2) & 7)) & 1) return -1;                         /* two units want the same word */
    G.mod[off >> 5] |= (uint8_t)(1u << ((off >> 2) & 7)); *(uint32_t *)(G.img + off) = v; return 0;
}
static int is_site(uint32_t off) { return off < G.len && G.sidx[off >> 2] != 0; }
/* a site in the delay slot of a branch/jump handled as its own case (the branch is patched, not the site) */
static int is_delay_site(uint32_t off) { return is_site(off) && off >= 4 && is_cti(W(off - 4)) && !is_site(off - 4); }

static uint32_t site_host_pc(uint32_t idx) { return hostof(g_sites[idx]); }

static void build_target_map(void)
{
    for (uint32_t off = 0; off + 4 <= G.len; off += 4) {
        const uint32_t w = W(off), op = w >> 26;
        if (op == 2 || op == 3) { uint32_t o; if (off_of_host((hostof(off) & 0xf0000000u) | ((w & 0x03ffffffu) << 2), &o)) mark_target(o); }
        else if ((op >= 4 && op <= 7) || op == 1 || (op >= 0x10 && op <= 0x13 && ((w >> 21) & 31) == 8)) mark_target(off + 4 + ((uint32_t)(int32_t)(int16_t)w << 2));
    }
}

static uint32_t *emit(uint32_t w) { *G.pp = w; return G.pp++; }
/* one trampoline call performing the access of site j (resume = the word right after the 3-word call sequence) */
static void emit_call(uint32_t j)
{
    const uint32_t off = g_sites[j], ins = W(off);
    HwSite *r = G.recs + j;
    { uint32_t w[12]; const int nw = gte_inline_words(ins, w);                                   /* a cop2 move that needs only a few ALU words: no trampoline at all */
      if (nw) { for (int q = 0; q < nw; q++) emit(w[q]); r->resume = (uint32_t)(uintptr_t)G.pp; r->ins = ins; return; } }
    r->op = (uint8_t)(ins >> 26); r->rs = (ins >> 21) & 31; r->rt = (ins >> 16) & 31; r->imm = (int16_t)ins; r->idx = (uint16_t)j; r->ins = ins;
    emit(LUI(K0, (uint32_t)(uintptr_t)r >> 16)); emit(J((uint32_t)(uintptr_t)(gte_fast_handles(ins) ? gte_fast_trampoline : hw_trampoline))); emit(ORI(K0, K0, (uint32_t)(uintptr_t)r));
    r->resume = (uint32_t)(uintptr_t)G.pp;
}
/* redo the branch/jump `c` that was at host address ca, with `s2` as its delay slot word (0 = nop).  0 = ok */
static int emit_cti(uint32_t c, uint32_t ca, uint32_t s2)
{
    const uint32_t op = c >> 26, pf = c & 0x3f, after = ca + 8;
    if (op == 2 || (op == 0 && pf == 8)) { emit(c); emit(s2); return 0; }                                                   /* j / jr */
    if (op == 3) { emit(LUI(RA, after >> 16)); emit(ORI(RA, RA, after)); emit(J((ca & 0xf0000000u) | ((c & 0x03ffffffu) << 2))); emit(s2); return 0; }   /* jal */
    if (op == 0 && pf == 9) { const uint32_t rd = (c >> 11) & 31, rs = (c >> 21) & 31; if (rd == rs) return -4;
        emit(LUI(rd, after >> 16)); emit(ORI(rd, rd, after)); emit((rs << 21) | 8); emit(s2); return 0; }                    /* jalr rd,rs */
    if ((op >= 4 && op <= 7) || (op == 1 && ((c >> 16) & 31) < 2)) {                                                        /* conditional */
        const uint32_t tgt = ca + 4 + ((uint32_t)(int32_t)(int16_t)c << 2);
        emit((c & 0xffff0000u) | 3); emit(s2); emit(J(after)); emit(0); emit(J(tgt)); emit(0); return 0; }
    return -5;
}

int hwtrap_install(uint8_t *image, size_t len, uint32_t win_base, uint32_t ram_base)
{
    /* one table for device accesses and GTE instructions (merged, sorted, de-duplicated) */
    /* plain cop2 moves/loads/stores become one native VFPU instruction in place (gte_native_word) and leave the table */
    uint32_t *gsites = malloc(image_gte_site_count * sizeof *gsites); if (!gsites) return -1;
    uint32_t ngs = 0, nnative = 0;
    for (uint32_t b = 0; b < image_gte_site_count; b++) {
        const uint32_t off = image_gte_sites[b];
        if (off + 4 <= len) { const uint32_t op = *(const uint32_t *)(image + off) >> 26; if (op != 0x12 && op != 0x32 && op != 0x3a) continue; }   /* entry already replaced by a native hook (kernel_traps.c): no longer a cop2 site */
        if (off + 4 <= len) { uint32_t *wp = (uint32_t *)(image + off); const uint32_t nw = gte_native_word(*wp); if (nw || (*wp >> 26 == 0x12 && !(*wp & (1u << 25)) && (((*wp >> 21) & 31) == 0 || ((*wp >> 21) & 31) == 2) && !((*wp >> 16) & 31))) { *wp = nw; nnative++; continue; } }
        gsites[ngs++] = off;
    }
    de_log("[hwtrap] %u of %u cop2 sites run natively on the VFPU register file, %u stay trapped", (unsigned)nnative, (unsigned)image_gte_site_count, (unsigned)ngs);
    const uint32_t cap = image_hw_site_count + ngs;
    g_sites = malloc(cap * sizeof *g_sites); if (!g_sites) return -1;
    for (uint32_t a = 0, b = 0, k = 0; a < image_hw_site_count || b < ngs; ) {
        uint32_t v;
        if (b >= ngs || (a < image_hw_site_count && image_hw_sites[a] <= gsites[b])) { v = image_hw_sites[a++]; if (b < ngs && gsites[b] == v) b++; }
        else v = gsites[b++];
        g_sites[k++] = v; g_nsites = k;
    }
    free(gsites);
    const uint32_t n = g_nsites;
    uint32_t *pool = memalign(16, n * POOL_WORDS_PER_SITE * 4);
    HwSite   *recs = memalign(16, n * sizeof(HwSite));
    G.img = image; G.len = len; G.win = win_base; G.ram = ram_base;
    /* Planner scratch (about 3 MB) lives in a partition block that is given back below.  It must not come from the heap: the heap is one fixed
     * block below the guest block for the whole session, so room for a one-off buffer there is lost for good. */
    const size_t bits = len / 32 + 8, idx_bytes = (len / 4 + 2) * 2, orig_bytes = (len + 3u) & ~(size_t)3u;
    const SceUID scratch = sceKernelAllocPartitionMemory(PSP_MEMORY_PARTITION_USER, "hwplan", PSP_SMEM_High, orig_bytes + idx_bytes + 2 * bits, NULL);
    uint8_t *const sm = scratch >= 0 ? (uint8_t *)sceKernelGetBlockHeadAddr(scratch) : 0;
    if (sm) { memcpy(sm, image, len); memset(sm + orig_bytes, 0, idx_bytes + 2 * bits); }
    G.orig = sm; G.sidx = sm ? (uint16_t *)(sm + orig_bytes) : 0; G.mod = sm ? sm + orig_bytes + idx_bytes : 0; G.tgt = sm ? G.mod + bits : 0;
    G.pool = pool; G.pp = pool; G.recs = recs;
    if (!pool || !recs || !G.tgt || !G.sidx || !G.orig || !G.mod) { de_log("[hwtrap] out of memory for %u sites", (unsigned)n); return -1; }
    de_log("[hwtrap] installing %u sites: stubs %08x (pool, %u words per site), records %08x, hw_trampoline %08x", (unsigned)n, (unsigned)(uintptr_t)pool, POOL_WORDS_PER_SITE, (unsigned)(uintptr_t)recs, (unsigned)(uintptr_t)hw_trampoline);
    memset(pool, 0, n * POOL_WORDS_PER_SITE * 4); memset(recs, 0, n * sizeof(HwSite));
    g_recs = recs;
    if (n > MAX_SITE_COUNTERS) { de_log("[hwtrap] %u sites exceed the %u site counters", (unsigned)n, MAX_SITE_COUNTERS); return -1; }
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t off = g_sites[i];
        if (off < 8 || off + 12 > len) { de_log("[hwtrap] site %u offset %08x outside the image (len %08x)", i, (unsigned)off, (unsigned)len); return -2; }
        const uint32_t op = W(off) >> 26;
        if (op != 0x12 && op != 0x32 && op != 0x3a && (op < 0x20 || op == 0x22 || op == 0x26 || op > 0x2b)) { de_log("[hwtrap] site %u at guest %08x holds %08x, which is not a load/store", i, (unsigned)(GUEST_IMAGE_BASE + off), (unsigned)W(off)); return -3; }
        G.sidx[off >> 2] = (uint16_t)(i + 1);
    }
    build_target_map();
    unsigned n_run = 0, n_delay = 0, n_cti = 0, n_front = 0, n_plain = 0;
    uint8_t *done = calloc(1, n);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t off = g_sites[i];
        if (done[i]) continue;
        uint32_t *stub = G.pp; uint32_t patch_off, rc = 0;
        const uint32_t here = hostof(off);
        if (is_delay_site(off)) {
            /* site in a branch delay slot: patch the branch itself; the stub does the access, then redoes the branch */
            const uint32_t c = W(off - 4);
            emit_call(i); done[i] = 1;
            if ((rc = (uint32_t)emit_cti(c, here - 4, 0))) { de_log("[hwtrap] site %u at guest %08x: cannot redo branch %08x (%d)", i, (unsigned)(GUEST_IMAGE_BASE + off), (unsigned)c, (int)rc); return -5; }
            patch_off = off - 4; n_delay++;
            if (patch_word(off, 0)) goto clash;                                      /* the access sat in the branch's delay slot: it must not run natively */
        } else {
            uint32_t pos = off, k, tail, tw, absorbed = 0;
            for (;;) {                                                                /* run of consecutive sites, then a tail; a plain non-target tail followed by another site is absorbed */
                k = 1;
                while (is_site(pos + 4 * k) && !is_delay_site(pos + 4 * k)) { if (is_target(pos + 4 * k)) { de_log("[hwtrap] site %u: a branch targets the middle (%08x) of a run of sites", i, (unsigned)(GUEST_IMAGE_BASE + pos + 4 * k)); return -8; } k++; }
                tail = pos + 4 * k; tw = W(tail);
                if (!is_cti(tw) && !is_target(tail) && is_site(tail + 4) && !is_delay_site(tail + 4) && !is_target(tail + 4)) {
                    for (uint32_t m = 0; m < k; m++) { const uint32_t jm = G.sidx[(pos >> 2) + m] - 1; emit_call(jm); done[jm] = 1; }
                    emit(tw); absorbed++; pos = tail + 4; continue;
                }
                break;
            }
            const int tcti = is_cti(tw), tail_tgt = is_target(tail);
            if (!absorbed && k == 1 && tail_tgt) {
                /* the tail is a branch target, so it cannot be nop'd: patch the word BEFORE the site, move it into the stub */
                const uint32_t pw = W(off - 4);
                if (is_cti(pw) || is_site(off - 4) || is_cti(W(off - 8)) || is_target(off)) { de_log("[hwtrap] site %u at guest %08x: tail is a branch target and the word before cannot be moved", i, (unsigned)(GUEST_IMAGE_BASE + off)); return -9; }
                emit(pw); emit_call(i); emit(J(here + 4)); emit(0);
                done[i] = 1; patch_off = off - 4; n_front++;
                if (patch_word(off, 0)) goto clash;
            } else if (!tcti) {
                for (uint32_t m = 0; m < k; m++) { const uint32_t jm = G.sidx[(pos >> 2) + m] - 1; emit_call(jm); done[jm] = 1; }
                emit(tw); emit(J(hostof(tail) + 4)); emit(0);
                patch_off = off; n_plain++; if (k > 1 || absorbed) n_run++;
                if (patch_word(off + 4, 0)) goto clash;                              /* the jump's delay slot: harmless */
            } else {
                const uint32_t s2off = tail + 4, s2 = W(s2off);
                for (uint32_t m = 0; m < k; m++) { const uint32_t jm = G.sidx[(pos >> 2) + m] - 1; emit_call(jm); done[jm] = 1; }
                if (is_cti(s2) && !is_site(s2off)) { de_log("[hwtrap] site %u: branch %08x with a branch in its delay slot", i, (unsigned)tw); return -6; }
                if (is_site(s2off)) { const uint32_t j2 = G.sidx[s2off >> 2] - 1; emit_call(j2); done[j2] = 1; }
                if ((rc = (uint32_t)emit_cti(tw, hostof(tail), is_site(s2off) ? 0 : s2))) { de_log("[hwtrap] site %u at guest %08x: cannot redo branch %08x (%d)", i, (unsigned)(GUEST_IMAGE_BASE + off), (unsigned)tw, (int)rc); return -5; }
                patch_off = off; n_cti++;
                if (patch_word(off + 4, 0)) goto clash;
            }
        }
        if ((uint32_t)(G.pp - pool) + 40 > n * POOL_WORDS_PER_SITE) { de_log("[hwtrap] site %u: stub pool exhausted (%u words)", i, (unsigned)(G.pp - pool)); return -7; }
        const uint32_t hp = hostof(patch_off);
        if (((uint32_t)(uintptr_t)stub ^ hp) & 0xf0000000u || ((uint32_t)(uintptr_t)hw_trampoline ^ (uint32_t)(uintptr_t)stub) & 0xf0000000u) {
            de_log("[hwtrap] site %u: stub %08x is not in the same 256 MiB jump region as the site at host %08x / the trampoline %08x", i, (unsigned)(uintptr_t)stub, (unsigned)hp, (unsigned)(uintptr_t)hw_trampoline); return -6; }
        if (patch_word(patch_off, J((uint32_t)(uintptr_t)stub))) goto clash;
        continue;
    clash:
        de_log("[hwtrap] site %u at guest %08x: two patch units need the same word", i, (unsigned)(GUEST_IMAGE_BASE + off)); return -10;
    }
    trace_region_add("hw-stubs", (uint32_t)(uintptr_t)pool, n * POOL_WORDS_PER_SITE * 4, 0, 0);
    sceKernelDcacheWritebackAll(); sceKernelIcacheInvalidateAll();
    de_log("[hwtrap] done: %u plain units (%u runs of consecutive sites), %u units ending in a branch, %u delay-slot sites, %u patched at the word before; %u pool words used", n_plain, n_run, n_cti, n_delay, n_front, (unsigned)(G.pp - pool));
    free(done); sceKernelFreePartitionMemory(scratch);
    G.orig = G.mod = G.tgt = 0; G.sidx = 0;
    return 0;
}

/* Top-10 trapped sites by entries per frame since the previous call (the perf report prints it): the sites worth moving off the trap next. */
static const char *site_kind(uint32_t ins, uint32_t *reg)
{
    const uint32_t op = ins >> 26, rs = (ins >> 21) & 31;
    *reg = 0;
    if (op == 0x32) { *reg = (ins >> 16) & 31; return "lwc2 d"; }
    if (op == 0x3a) { *reg = (ins >> 16) & 31; return "swc2 d"; }
    if (op == 0x12) {
        if (ins & (1u << 25)) { *reg = ins & 0x3f; return "cmd fn"; }
        *reg = (ins >> 11) & 31;
        return rs == 0 ? "mfc2 d" : rs == 2 ? "cfc2 c" : rs == 4 ? "mtc2 d" : "ctc2 c";
    }
    return op >= 0x28 ? "dev store" : "dev load";
}
int hwtrap_hot_sites(char *out, size_t cap, unsigned frames)
{
    if (!g_recs || !cap) return 0;
    const unsigned fdiv = frames ? frames : 1u;
    int n = 0; out[0] = 0;
    static uint8_t taken[MAX_SITE_COUNTERS]; memset(taken, 0, sizeof taken);
    for (int rank = 0; rank < 48; rank++) {
        uint32_t best = 0, bv = 0;
        for (uint32_t i = 0; i < g_nsites; i++) { const uint32_t d = g_hits[i] - g_hits_snap[i]; if (!taken[i] && d > bv) { bv = d; best = i; } }
        if (!bv) break;
        taken[best] = 1;
        uint32_t reg; const char *k = site_kind(g_recs[best].ins, &reg);
        n += snprintf(out + n, cap - n, " %08x %s%u x%u", (unsigned)(GUEST_IMAGE_BASE + g_sites[best]), k, (unsigned)reg, (unsigned)(bv / fdiv));
        if (n >= (int)cap - 40) break;
    }
    for (uint32_t i = 0; i < g_nsites; i++) g_hits_snap[i] = g_hits[i];
    return n;
}
