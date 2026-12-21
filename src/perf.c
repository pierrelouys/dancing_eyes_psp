/* perf.c - see perf.h.  One line per second in de_log.txt:
 *   [PERF] t=3s fps=14.2 | ms/frame (timed 1 of 8): total=.. guest=.. gte=.. ... probe=.. | per frame: gte=.. hw=.. ... | free=.. KiB */
#include <pspkernel.h>
#include <psprtc.h>
#include <stdio.h>
#include <string.h>
#include "perf.h"
#include "de_log.h"
#include "hwtrap.h"
#include "loader.h"
#include "reloc_apply.h"
#include <stdlib.h>

static const char *const k_name[PB_COUNT] = { "guest", "gte", "hw", "gp", "dma", "bios", "irq", "vsync", "ge", "gebuild", "tex", "vram", "gesync", "present", "rom", "log" };
static const char *const k_cname[PC_COUNT] = { "tri", "line", "draws", "texbind" };

int      g_perf_timing, g_perf_geprobe;
uint32_t g_perf_ent[PB_COUNT], g_perf_cnt[4], g_perf_why[PW_COUNT], g_perf_site, g_perf_sp;
static const char *const k_why[PW_COUNT] = { "tex-image", "tex-clut", "tex-page", "tex-offset", "blend", "textured", "prim", "cap", "env", "image-upload", "present" };

/* ---- guest hotspot table: ns of native guest time per site, timed frames only ---- */
#define HOT_N 512
typedef struct { uint32_t site, n; int64_t ns; } Hot;
static Hot g_hot[HOT_N];
static void hot_add(uint32_t site, int64_t ns)
{
    uint32_t i = (site >> 2) * 2654435761u >> 23;                 /* 9 bits */
    for (int k = 0; k < 8; k++, i = (i + 1) & (HOT_N - 1)) {
        if (g_hot[i].site == site || !g_hot[i].site) { g_hot[i].site = site; g_hot[i].n++; g_hot[i].ns += ns; return; }
    }
}
static uint32_t site_to_guest(uint32_t s)
{
    const GuestMap *m = loader_map();
    if (!m) return s;
    const uint32_t win = (uint32_t)(uintptr_t)m->win;
    const uint32_t ram = (uint32_t)(uintptr_t)m->ram;
    if (s - ram < GUEST_RAM_SIZE) return 0x80000000u + (s - ram);              /* hook sites arrive as host return addresses: the game runs from guest RAM ... */
    return (s - win < m->win_size) ? GUEST_IMAGE_BASE + (s - win) : s;          /* ... or the ROM-window mirror */
}
static int hot_cmp(const void *a, const void *b) { const int64_t d = ((const Hot *)b)->ns - ((const Hot *)a)->ns; return d > 0 ? 1 : d < 0 ? -1 : 0; }

/* ---- GE probe: per category and worst batches ---- */
#define GE_CATS 128
typedef struct { uint16_t cat; uint32_t draws, verts; uint64_t pixels, us; } GeCat;
static GeCat g_gecat[GE_CATS]; static int g_gecats;
static PerfGeBatch g_worst[6]; static uint32_t g_ge_batches, g_ge_us_min = 0xffffffffu, g_ge_probe_frames;
void perf_ge_batch(const PerfGeBatch *b)
{
    g_ge_batches++; if (b->us < g_ge_us_min) g_ge_us_min = b->us;
    int i = 0; while (i < g_gecats && g_gecat[i].cat != b->cat) i++;
    if (i == g_gecats) { if (g_gecats == GE_CATS) return; g_gecat[g_gecats++] = (GeCat){ b->cat, 0, 0, 0, 0 }; }
    g_gecat[i].draws++; g_gecat[i].verts += b->verts; g_gecat[i].pixels += b->pixels; g_gecat[i].us += b->us;
    int w = 0; for (int k = 1; k < 6; k++) if (g_worst[k].us < g_worst[w].us) w = k;
    if (b->us > g_worst[w].us) g_worst[w] = *b;
}
static const char *cat_name(uint16_t c, char *o, size_t n)
{
    static const char *const m[3] = { "T4", "T8", "15bit" };
    if (c & 0x40) snprintf(o, n, "line%s", (c & 8) ? " semi" : "");
    else if (c & 1) { int md = (c >> 1) & 3; snprintf(o, n, "tex-%s%s", m[md > 2 ? 2 : md], (c & 8) ? "-semi" : ""); }
    else snprintf(o, n, "flat%s", (c & 8) ? "-semi" : "");
    return o;
}
static int worst_cmp(const void *a, const void *b) { return (int)((const PerfGeBatch *)b)->us - (int)((const PerfGeBatch *)a)->us; }
/* The game has its own load meter: routine 0x80065d70(r,g,b) is called at the end of every phase of the frame; at the call 0x800c94f4..6 still hold the
 * colour of the phase that just ended.  Guest time before that call is therefore charged to that colour = the game's own phase list. */
#define PH_N 32
static struct { uint32_t rgb, n; int64_t ns; } g_phase[PH_N];
static uint32_t g_meter_site; static const volatile uint8_t *g_meter_col;
static void phase_add(int64_t ns)
{
    const uint32_t rgb = ((uint32_t)g_meter_col[0] << 16) | ((uint32_t)g_meter_col[1] << 8) | g_meter_col[2];
    int i = 0; while (i < PH_N - 1 && g_phase[i].n && g_phase[i].rgb != rgb) i++;
    g_phase[i].rgb = rgb; g_phase[i].n++; g_phase[i].ns += ns;
}
/* Per-phase split: every phase of the game's frame ends with a call to its load-meter routine 0x80065d70, whose GetRCnt call (return address 0x80065e68)
 * is the meter_site.  The routine's frame holds its CALLER's return address at 36(sp) (sw ra,36(sp) at 0x80065d8c): that address says WHICH phase just
 * ended, so the guest time charged here is binned by it.  Cheap (timed frames only) and needs no PC sampling. */
#define CALLER_N 256
static Hot g_caller[CALLER_N];
static void caller_add(int64_t ns)
{
    if (g_perf_sp < 0x08000000u || g_perf_sp >= 0x0a000000u) return;                  /* not a user-memory stack address: ignore */
    const uint32_t key = *(const volatile uint32_t *)(uintptr_t)(g_perf_sp + 36u);
    uint32_t i = (key >> 2) * 2654435761u >> 24;
    for (int k = 0; k < 16; k++, i = (i + 1) & (CALLER_N - 1)) {
        if (g_caller[i].site == key || !g_caller[i].site) { g_caller[i].site = key; g_caller[i].n++; g_caller[i].ns += ns; return; }
    }
}
static int phase_cmp(const void *a, const void *b) { const int64_t d = ((const typeof(g_phase[0]) *)b)->ns - ((const typeof(g_phase[0]) *)a)->ns; return d > 0 ? 1 : d < 0 ? -1 : 0; }
static int cat_cmp(const void *a, const void *b) { const int64_t d = (int64_t)((const GeCat *)b)->us - (int64_t)((const GeCat *)a)->us; return d > 0 ? 1 : d < 0 ? -1 : 0; }

static int      g_on, g_tid, g_cur;
static uint64_t g_last;                          /* timestamp of the previous clock read in the timed frame */
static int64_t  g_acc[PB_COUNT];                 /* ns per bucket over the timed frames of this window, probe already taken out */
static uint64_t g_tswitches, g_twall_us, g_tstart; static uint32_t g_tframes;
static uint32_t g_ent_snap[PB_COUNT], g_cnt_snap[4];
static uint32_t g_frames, g_frames_snap;
static uint64_t g_t_begin, g_t_report, g_run_snap;
static int64_t  g_read_cost_ns;                  /* calibrated cost of one clock read */

static inline uint64_t now_us(void) { return (uint64_t)sceKernelGetSystemTimeWide(); }
static void report(uint64_t now);
static void report_detail(unsigned fdiv);

void perf_start(int game_thread_id)
{
    g_tid = game_thread_id;
    const uint64_t c0 = now_us();
    for (int i = 0; i < 2000; i++) (void)now_us();
    g_read_cost_ns = (int64_t)(((now_us() - c0) * 1000u) / 2000u);
    g_meter_site = loader_guest_to_host(0x80065e68u); g_meter_col = (const volatile uint8_t *)loader_guest_to_host(0x800c94f4u);
    g_t_begin = g_t_report = now_us();
    memcpy(g_ent_snap, g_perf_ent, sizeof g_ent_snap); memcpy(g_cnt_snap, g_perf_cnt, sizeof g_cnt_snap);
    g_frames_snap = g_frames; g_run_snap = 0; g_on = 1;
    de_log("[PERF] profiler on: counts every frame; clock read (~%u ns each) only on 1 frame in %d; buckets: guest gte hw gp dma bios irq vsync ge gebuild tex vram gesync present rom log; plus [PERF-GUEST] hot sites, [PERF-GE] batch cuts and probe-frame GE time", (unsigned)g_read_cost_ns, PERF_SAMPLE_EVERY);
}

int perf_on_game_thread(void) { return g_perf_timing && sceKernelGetThreadId() == g_tid; }

/* one interval ends: charge it to the active bucket, less the one clock read it contains */
static inline void charge(uint64_t now)
{
    const int64_t ns = (int64_t)(now - g_last) * 1000 - g_read_cost_ns;
    g_acc[g_cur] += ns; g_last = now; g_tswitches++;
    if (g_cur == PB_GUEST) { const uint32_t st = g_perf_site ? g_perf_site : 1u; hot_add(st, ns); if (st == g_meter_site) { phase_add(ns); caller_add(ns); } }   /* site 1 = the enter did not say where it came from (bios/irq/vsync/..): shown as 'unattrib', never charged to a stale site */
}

int perf_enter_timed(PerfBucket b)
{
    charge(now_us());
    g_perf_site = 0;                                  /* the site belonged to this enter only: a later enter that sets none must not inherit it */
    const int prev = g_cur; g_cur = (int)b; return prev;
}
void perf_leave_timed(int previous)
{
    if (!g_perf_timing) return;                  /* the timed frame already ended (the frame boundary sits inside nested scopes): drop */
    charge(now_us()); g_cur = previous;
}

/* called once per presented frame, outside every bucket of its own */
void perf_frame(void)
{
    g_frames++;
    if (!g_on) return;
    const uint64_t now = now_us();
    if (g_perf_timing) { charge(now); g_perf_timing = 0; g_tframes++; g_twall_us += now - g_tstart; }
    if (now - g_t_report >= 1000000u) report(now);
    g_perf_geprobe = (g_frames % PERF_SAMPLE_EVERY == PERF_SAMPLE_EVERY / 2);
    if (g_perf_geprobe) g_ge_probe_frames++;
    if (g_frames % PERF_SAMPLE_EVERY == 0) { g_cur = PB_GUEST; g_last = g_tstart = now_us(); g_perf_timing = 1; }
}

static struct { uint32_t rows, entries, us, max_us; } g_clut;
void perf_clut_note(uint32_t entries, uint32_t us) { g_clut.rows++; g_clut.entries += entries; g_clut.us += us; if (us > g_clut.max_us) g_clut.max_us = us; }
static uint32_t g_why_snap[PW_COUNT];
static void report_detail(unsigned fdiv)
{
    char b[600]; int n = 0;
    /* guest: hottest sites (guest address = where the native code was heading when it trapped / called a hook; tools/perfsyms.py names the function) */
    if (g_tframes) {
        qsort(g_hot, HOT_N, sizeof(Hot), hot_cmp);
        n = snprintf(b, sizeof b, "[PERF-GUEST] ms/frame by next trap/call site (timed %u frames):", (unsigned)g_tframes);
        for (int i = 0; i < 10 && g_hot[i].ns > 0; i++) n += snprintf(b + n, sizeof b - n, " %08x=%.2f(x%u)", (unsigned)site_to_guest(g_hot[i].site), (double)g_hot[i].ns / 1e6 / g_tframes, (unsigned)(g_hot[i].n / g_tframes));
        de_log("%s", b);
        memset(g_hot, 0, sizeof g_hot);
        qsort(g_phase, PH_N, sizeof g_phase[0], phase_cmp);
        n = snprintf(b, sizeof b, "[PERF-GUEST] game load-meter phases, ms/frame by colour rrggbb (calls/frame):");
        for (int i = 0; i < 10 && g_phase[i].ns > 0; i++) n += snprintf(b + n, sizeof b - n, " %06x=%.2f(x%u)", (unsigned)g_phase[i].rgb, (double)g_phase[i].ns / 1e6 / g_tframes, (unsigned)(g_phase[i].n / g_tframes));
        de_log("%s", b);
        memset(g_phase, 0, sizeof g_phase);
        qsort(g_caller, CALLER_N, sizeof(Hot), hot_cmp);
        n = snprintf(b, sizeof b, "[PERF-GUEST] game phases, ms/frame by the guest address that called the load meter (= the phase that just ended) (calls/frame):");
        for (int i = 0; i < 12 && g_caller[i].ns > 0; i++) n += snprintf(b + n, sizeof b - n, " %08x=%.2f(x%u)", (unsigned)site_to_guest(g_caller[i].site), (double)g_caller[i].ns / 1e6 / g_tframes, (unsigned)(g_caller[i].n / g_tframes));
        de_log("%s", b);
        memset(g_caller, 0, sizeof g_caller);
    }
    if (g_clut.rows) { de_log("[PERF-CLUT] palette rows made opaque in place: %u rows, %u entries, %u us total (%.1f us/row avg, %u us max, %.3f ms/frame)", (unsigned)g_clut.rows, (unsigned)g_clut.entries, (unsigned)g_clut.us, (double)g_clut.us / g_clut.rows, (unsigned)g_clut.max_us, (double)g_clut.us / 1000.0 / fdiv); memset(&g_clut, 0, sizeof g_clut); }
    /* GE: why batches were cut, per frame */
    n = snprintf(b, sizeof b, "[PERF-GE] batch cuts/frame:");
    for (int i = 0; i < PW_COUNT; i++) { n += snprintf(b + n, sizeof b - n, " %s=%u", k_why[i], (unsigned)((g_perf_why[i] - g_why_snap[i]) / fdiv)); g_why_snap[i] = g_perf_why[i]; }
    de_log("%s", b);
    /* GE: hardware time per batch category on the probe frames */
    if (g_ge_probe_frames && g_gecats) {
        qsort(g_gecat, g_gecats, sizeof(GeCat), cat_cmp);
        uint64_t tot = 0; for (int i = 0; i < g_gecats; i++) tot += g_gecat[i].us;
        n = snprintf(b, sizeof b, "[PERF-GE] GE time on %u probe frames: %.2f ms/frame in %u batches/frame (floor %u us/batch) |", (unsigned)g_ge_probe_frames, (double)tot / 1000.0 / g_ge_probe_frames, (unsigned)(g_ge_batches / g_ge_probe_frames), (unsigned)g_ge_us_min);
        for (int i = 0; i < g_gecats && i < 6; i++) { char nm[24]; const GeCat *g = &g_gecat[i];
            n += snprintf(b + n, sizeof b - n, " %s: %.2fms %ud %.0fkpx %.1fns/px;", cat_name(g->cat, nm, sizeof nm), (double)g->us / 1000.0 / g_ge_probe_frames, (unsigned)(g->draws / g_ge_probe_frames), (double)g->pixels / 1000.0 / g_ge_probe_frames, g->pixels ? (double)g->us * 1000.0 / (double)g->pixels : 0.0); }
        de_log("%s", b);
        qsort(g_worst, 6, sizeof(PerfGeBatch), worst_cmp);
        n = snprintf(b, sizeof b, "[PERF-GE] worst batches (us verts px kind page clut):");
        for (int i = 0; i < 6 && g_worst[i].us; i++) { char nm[24]; const PerfGeBatch *w = &g_worst[i]; n += snprintf(b + n, sizeof b - n, " [%u %u %u %s p%04x c%u,%u]", (unsigned)w->us, (unsigned)w->verts, (unsigned)w->pixels, cat_name(w->cat, nm, sizeof nm), (unsigned)w->page, (unsigned)w->clut_x, (unsigned)w->clut_y); }
        de_log("%s", b);
        memset(g_gecat, 0, sizeof g_gecat); g_gecats = 0; memset(g_worst, 0, sizeof g_worst); g_ge_batches = 0; g_ge_us_min = 0xffffffffu; g_ge_probe_frames = 0;
    }
}

static void report(uint64_t now)
{
    const uint64_t wall = now - g_t_report;
    const unsigned frames = g_frames - g_frames_snap, fdiv = frames ? frames : 1u;
    SceKernelThreadInfo ti; memset(&ti, 0, sizeof ti); ti.size = sizeof ti;
    uint64_t run = 0; if (sceKernelReferThreadStatus(g_tid, &ti) == 0) run = ((uint64_t)ti.runClocks.hi << 32) | ti.runClocks.low;
    const double preempt = ((double)wall - (double)(run - g_run_snap)) / 1000.0 / fdiv;      /* ms/frame the game thread was not running */

    char b[900]; int n = 0;
    n += snprintf(b + n, sizeof b - n, "[PERF] t=%us fps=%.1f | ms/frame (timed %u of %u frames):", (unsigned)((now - g_t_begin) / 1000000u), (double)frames * 1e6 / (double)wall, (unsigned)g_tframes, frames);
    if (g_tframes) {
        const double td = 1e6 * g_tframes;                                                    /* ns -> ms per timed frame */
        n += snprintf(b + n, sizeof b - n, " total=%.2f", (double)g_twall_us / 1000.0 / g_tframes);
        for (int i = 0; i < PB_COUNT; i++) n += snprintf(b + n, sizeof b - n, " %s=%.2f", k_name[i], (double)g_acc[i] / td);
        n += snprintf(b + n, sizeof b - n, " probe=%.2f", (double)((int64_t)g_tswitches * g_read_cost_ns) / td);
    } else n += snprintf(b + n, sizeof b - n, " (no timed frame in this window)");
    n += snprintf(b + n, sizeof b - n, " | preempt=%.2f | per frame:", preempt);
    for (int i = PB_GTE; i <= PB_IRQ; i++) n += snprintf(b + n, sizeof b - n, " %s=%u", k_name[i], (unsigned)((g_perf_ent[i] - g_ent_snap[i]) / fdiv));
    for (int i = 0; i < PC_COUNT; i++) n += snprintf(b + n, sizeof b - n, " %s=%u", k_cname[i], (unsigned)((g_perf_cnt[i] - g_cnt_snap[i]) / fdiv));
    n += snprintf(b + n, sizeof b - n, " | frames=%u | free=%u KiB", frames, (unsigned)sceKernelTotalFreeMemSize() / 1024u);
    de_log("%s", b);
    report_detail(fdiv);
    { char hot[420]; if (hwtrap_hot_sites(hot, sizeof hot, fdiv) > 0) de_log("[PERF] hot trapped sites (guest pc, kind+reg, entries/frame):%s", hot); }

    if (g_tframes) { memset(g_acc, 0, sizeof g_acc); g_tswitches = 0; g_twall_us = 0; g_tframes = 0; }
    memcpy(g_ent_snap, g_perf_ent, sizeof g_ent_snap); memcpy(g_cnt_snap, g_perf_cnt, sizeof g_cnt_snap);
    g_frames_snap = g_frames; g_run_snap = run; g_t_report = now;
}
