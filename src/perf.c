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
/* ---- per-task cost: the game's task loop (guest 0x800126cc) stores the task object at 0x802157f0 and its handler at 0x802157f4 right before it calls the
 * handler, so at ANY instant those two words say which task is running.  Every timed interval (all buckets: guest, hw, bios, ge ...) is charged to that
 * handler: that is the cost-center table.  The same intervals, cut at each load-meter call, give the task ORDER and per-task microseconds of one frame. */
#define H_N 256
typedef struct { uint32_t key, obj, calls; int64_t ns[PB_COUNT]; } HandlerCost;
static HandlerCost g_h[H_N];
static const volatile uint32_t *g_task_h, *g_task_obj;
static HandlerCost *h_find(uint32_t key)
{
    uint32_t i = (key >> 2) * 2654435761u >> 24;
    for (int k = 0; k < 32; k++, i = (i + 1) & (H_N - 1)) {
        if (g_h[i].key == key) return &g_h[i];
        if (!g_h[i].key) { g_h[i].key = key; return &g_h[i]; }
    }
    return &g_h[H_N - 1];
}
#define SEQ_N 192
static struct { uint32_t h, obj; int32_t us; } g_seq[SEQ_N]; static unsigned g_seq_n; static int64_t g_seg_ns;
static uint32_t task_guest(uint32_t v) { return (v >= 0x80000000u && v < 0x80000000u + GUEST_RAM_SIZE) ? v : site_to_guest(v); }
static int task_rgb(uint32_t obj, uint32_t *rgb)                 /* the task object's meter colour bytes at +32..34 */
{
    const GuestMap *m = loader_map(); if (!m) return 0;
    uint32_t o = obj;
    if (o >= 0x80000000u && o < 0x80000000u + GUEST_RAM_SIZE) o = (uint32_t)(uintptr_t)m->ram + (o - 0x80000000u);
    if (o - (uint32_t)(uintptr_t)m->ram >= GUEST_RAM_SIZE - 40u) return 0;
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)o;
    *rgb = ((uint32_t)p[32] << 16) | ((uint32_t)p[33] << 8) | p[34]; return 1;
}
/* ---- every-frame timing (one clock read per presented frame): histogram + the last 32 frame times ---- */
static uint64_t g_fh_last; static uint32_t g_fh_n, g_fh_max, g_fh_min = 0xffffffffu, g_fh_hist[8], g_fh_ring[32], g_fh_ri; static uint64_t g_fh_sum;
static void frame_time_note(uint64_t now)
{
    if (g_fh_last && now - g_fh_last < 5000000u) {
        const uint32_t us = (uint32_t)(now - g_fh_last), b = us / 16667u;
        g_fh_hist[b > 7 ? 7 : b]++; g_fh_n++; g_fh_sum += us; if (us > g_fh_max) g_fh_max = us; if (us < g_fh_min) g_fh_min = us;
        g_fh_ring[g_fh_ri++ & 31] = us;
    }
    g_fh_last = now;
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
    g_task_h = (const volatile uint32_t *)loader_guest_to_host(0x802157f4u); g_task_obj = (const volatile uint32_t *)loader_guest_to_host(0x802157f0u);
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
    const uint32_t st = g_perf_site ? g_perf_site : 1u;                            /* site 1 = the enter did not say where it came from (perf_enter_timed tags it 0x100+bucket) */
    if (g_cur == PB_GUEST) { hot_add(st, ns); if (st == g_meter_site) { phase_add(ns); caller_add(ns); } }
    if (g_task_h) {                                                                 /* cost center = the task handler running right now (all buckets) */
        HandlerCost *h = h_find(*g_task_h ? *g_task_h : 0xfffffffeu); h->ns[g_cur] += ns; h->obj = *g_task_obj;
        g_seg_ns += ns;
        if (g_cur == PB_GUEST && st == g_meter_site) {                              /* a task boundary: the task that just ended is the one still in the words */
            h->calls++;
            if (g_seq_n < SEQ_N) { g_seq[g_seq_n].h = *g_task_h; g_seq[g_seq_n].obj = *g_task_obj; g_seq[g_seq_n].us = (int32_t)(g_seg_ns / 1000); g_seq_n++; }
            g_seg_ns = 0;
        }
    }
}

int perf_enter_timed(PerfBucket b)
{
    if (!g_perf_site) g_perf_site = 0x100u + (uint32_t)b;                          /* an enter that said nothing: tag it with its bucket so the table can tell bios/irq/vsync/.. apart */
    charge(now_us());
    g_perf_site = 0;                                  /* the site belonged to this enter only: a later enter that sets none must not inherit it */
    const int prev = g_cur; g_cur = (int)b; return prev;
}
void perf_leave_timed(int previous)
{
    if (!g_perf_timing) return;                  /* the timed frame already ended (the frame boundary sits inside nested scopes): drop */
    charge(now_us()); g_cur = previous;
}

/* make FPS=1: the only measurement, identical in both builds compared.  One line per 600 presented frames to fps.txt. */
#if FPS
#include <pspiofilemgr.h>
static void fps_frame(void)
{
    static uint32_t start, last, n, worst, slow, window;
    static uint64_t total_us;
    static SceUID fd = -1;                       /* stays open: reopening to append can fail on host0: */
    const uint32_t t = sceKernelGetSystemTimeLow();
    if (!last) { start = last = t; return; }
    const uint32_t d = t - last;
    last = t; n++;
    if (d > worst) worst = d;
    if (d > 34000u) slow++;
    if (n < 600u) return;
    const uint32_t us = t - start;
    total_us += us; window++;
    const unsigned fps = (unsigned)(60000000000ull / us);                                 /* hundredths */
    const unsigned avg = (unsigned)((uint64_t)window * 60000000000ull / total_us);
    char line[128];
    const int len = snprintf(line, sizeof line, "window %u: %u.%02u fps (average %u.%02u), %u of 600 frames over 34 ms, worst %u ms\n",
                             (unsigned)window, fps / 100u, fps % 100u, avg / 100u, avg % 100u, (unsigned)slow, (unsigned)(worst / 1000u));
    if (fd < 0) fd = sceIoOpen("fps.txt", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd >= 0) sceIoWrite(fd, line, (SceSize)len);
    n = worst = slow = 0;
    start = last = sceKernelGetSystemTimeLow();                                           /* the write itself is not counted */
}
#endif

/* called once per presented frame, outside every bucket of its own */
static uint32_t g_plain[5];                  /* unprofiled fps line: window start, last frame, frames, worst, slow */
void perf_skip_gap(void)                     /* the frames stopped on purpose (pause): don't count the gap */
{
    memset(g_plain, 0, sizeof g_plain);
    g_fh_last = 0;
    g_perf_timing = 0;
}
void perf_frame(void)
{
#if FPS
    fps_frame();
#endif
    g_frames++;
    if (!g_on) {                              /* normal run: one line every 10 s, plus any frame over 500 ms */
        uint32_t *const w = g_plain;
        uint32_t t0 = w[0], last = w[1], n = w[2], worst = w[3], slow = w[4];
        const uint32_t t = sceKernelGetSystemTimeLow();
        if (!last) { w[0] = w[1] = t; return; }
        const uint32_t d = t - last; last = t; n++;
        if (d > worst) worst = d;
        if (d > 34000u) slow++;
        if (d > 500000u) de_log("[fps] long frame: %u ms", (unsigned)(d / 1000u));
        if (t - t0 >= 10000000u) {
            de_log("[fps] %u.%u fps, %u of %u frames over 34 ms, worst %u ms", (unsigned)(n * 1000000ull / (t - t0)),
                   (unsigned)(n * 10000000ull / (t - t0) % 10u), (unsigned)slow, (unsigned)n, (unsigned)(worst / 1000u));
            t0 = last = sceKernelGetSystemTimeLow(); n = worst = slow = 0;
        }
        w[0] = t0; w[1] = last; w[2] = n; w[3] = worst; w[4] = slow;
        return;
    }
    const uint64_t now = now_us();
    frame_time_note(now);
    if (g_perf_timing) { charge(now);
        if (g_task_h && g_seq_n < SEQ_N) { g_seq[g_seq_n].h = 0xffffffffu; g_seq[g_seq_n].obj = 0; g_seq[g_seq_n].us = (int32_t)(g_seg_ns / 1000); g_seq_n++; }   /* tail: everything after the last task of the frame */
        g_perf_timing = 0; g_tframes++; g_twall_us += now - g_tstart; }
    if (now - g_t_report >= 1000000u) report(now);
    g_perf_geprobe = (g_frames % PERF_SAMPLE_EVERY == PERF_SAMPLE_EVERY / 2);
    if (g_perf_geprobe) g_ge_probe_frames++;
    if (g_frames % PERF_SAMPLE_EVERY == 0) { g_cur = PB_GUEST; g_last = g_tstart = now_us(); g_perf_timing = 1; g_seq_n = 0; g_seg_ns = 0; }
}

static struct { uint32_t rows, entries, us, max_us; } g_clut;
void perf_clut_note(uint32_t entries, uint32_t us) { g_clut.rows++; g_clut.entries += entries; g_clut.us += us; if (us > g_clut.max_us) g_clut.max_us = us; }
static uint32_t g_why_snap[PW_COUNT];
static void report_detail(unsigned fdiv)
{
    char b[600]; int n = 0;
    /* guest: hottest sites (guest address = where the native code was heading when it trapped / called a hook; tools/delog.py perf names the function) */
    if (g_tframes) {
        qsort(g_hot, HOT_N, sizeof(Hot), hot_cmp);
        n = snprintf(b, sizeof b, "[PERF-GUEST] ms/frame by next trap/call site (timed %u frames):", (unsigned)g_tframes);
        for (int i = 0; i < 16 && g_hot[i].ns > 0; i++) { char tmp[24]; const uint32_t s = g_hot[i].site;
            if (s >= 0x100u && s < 0x100u + PB_COUNT) snprintf(tmp, sizeof tmp, "enter:%s", k_name[s - 0x100u]); else if (s == 1u) snprintf(tmp, sizeof tmp, "enter:?"); else snprintf(tmp, sizeof tmp, "%08x", (unsigned)site_to_guest(s));
            n += snprintf(b + n, sizeof b - n, " %s=%.2f(x%u)", tmp, (double)g_hot[i].ns / 1e6 / g_tframes, (unsigned)(g_hot[i].n / g_tframes)); }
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
        /* per-task cost centers: ms per timed frame, split by bucket; calls = task runs per frame */
        { int idx[H_N], ni = 0; for (int i = 0; i < H_N; i++) if (g_h[i].key) idx[ni++] = i;
          for (int a = 0; a < ni; a++) for (int z = a + 1; z < ni; z++) { int64_t ta = 0, tz = 0; for (int k = 0; k < PB_COUNT; k++) { ta += g_h[idx[a]].ns[k]; tz += g_h[idx[z]].ns[k]; } if (tz > ta) { int t = idx[a]; idx[a] = idx[z]; idx[z] = t; } }
          int64_t all = 0; for (int i = 0; i < ni; i++) for (int k = 0; k < PB_COUNT; k++) all += g_h[idx[i]].ns[k];
          de_log("[PROF-TASK] cost centers by task handler (guest addr of the function the task loop calls), ms per timed frame; %d handlers, %.2f ms total over %u timed frames", ni, (double)all / 1e6 / g_tframes, (unsigned)g_tframes);
          for (int i = 0; i < ni && i < 40; i++) { const HandlerCost *h = &g_h[idx[i]]; int64_t tot = 0; for (int k = 0; k < PB_COUNT; k++) tot += h->ns[k];
              if (tot <= 0) break;
              uint32_t rgb = 0; const int hr = task_rgb(h->obj, &rgb); char col[12]; if (hr) snprintf(col, sizeof col, "%06x", (unsigned)rgb); else strcpy(col, "?");
              n = snprintf(b, sizeof b, "[PROF-TASK] h=%08x obj=%08x rgb=%s runs/frame=%.1f total=%.3f ms |", (unsigned)task_guest(h->key), (unsigned)task_guest(h->obj), col, (double)h->calls / g_tframes, (double)tot / 1e6 / g_tframes);
              for (int k = 0; k < PB_COUNT; k++) if (h->ns[k] > 20000 * (int64_t)g_tframes) n += snprintf(b + n, sizeof b - n, " %s=%.3f", k_name[k], (double)h->ns[k] / 1e6 / g_tframes);
              de_log("%s", b); }
          memset(g_h, 0, sizeof g_h); }
        /* one timed frame in task order: handler=microseconds (all buckets) from the previous task boundary; tail = after the last task */
        if (g_seq_n) { int64_t tot = 0; for (unsigned i = 0; i < g_seq_n; i++) tot += g_seq[i].us;
          de_log("[PROF-SEQ] last timed frame: %u task boundaries, %.2f ms accounted (handler=us; obj rgb; 'tail'=after the last task)", g_seq_n, (double)tot / 1000.0);
          n = 0; for (unsigned i = 0; i < g_seq_n; i++) { uint32_t rgb = 0; const int hr = g_seq[i].obj && task_rgb(g_seq[i].obj, &rgb);
              if (g_seq[i].h == 0xffffffffu) n += snprintf(b + n, sizeof b - n, " tail=%d", (int)g_seq[i].us);
              else n += snprintf(b + n, sizeof b - n, " %08x=%d%s%06x", (unsigned)task_guest(g_seq[i].h), (int)g_seq[i].us, hr ? "/" : "", hr ? (unsigned)rgb : 0u);
              if (n > 480 || i + 1 == g_seq_n) { de_log("[PROF-SEQ]%s", b); n = 0; } } }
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

void perf_hook_begin(uint32_t *prof) { prof[2] = sceKernelGetSystemTimeLow() | 1u; }
void perf_hook_end(uint32_t *prof) { prof[1] += (sceKernelGetSystemTimeLow() | 1u) - prof[2]; prof[3]++; prof[2] = 0; }
static uint32_t g_hook_calls_snap[160], g_hook_us_snap[160], g_hook_tc_snap[160];
static void report_hooks(unsigned fdiv)          /* native hooks: calls/frame, and ms per timed frame (each timed call includes ~2 clock reads of overhead) */
{
    unsigned idx[160], cnt = 0; double ms[160], cpf[160], uspc[160];
    const unsigned rows = g_perf_hook_row_count < 160 ? g_perf_hook_row_count : 160;
    for (unsigned i = 0; i < rows; i++) {
        const uint32_t *p = g_perf_hook_rows[i].prof;
        const uint32_t dc = p[0] - g_hook_calls_snap[i], du = p[1] - g_hook_us_snap[i], dt = p[3] - g_hook_tc_snap[i];
        g_hook_calls_snap[i] = p[0]; g_hook_us_snap[i] = p[1]; g_hook_tc_snap[i] = p[3];
        if (!dc) continue;
        cpf[i] = (double)dc / fdiv; uspc[i] = dt ? (double)du / dt : 0.0; ms[i] = (dt && g_tframes) ? (double)du / 1000.0 / g_tframes : 0.0;
        idx[cnt++] = i;
    }
    for (unsigned a = 1; a < cnt; a++) { unsigned k = idx[a], b = a; while (b && ms[idx[b - 1]] < ms[k]) { idx[b] = idx[b - 1]; b--; } idx[b] = k; }
    char b[1400]; int n = snprintf(b, sizeof b, "[PERF-HOOK] native hooks, ms per timed frame (calls/frame, us/call incl. ~2.4us timing overhead):");
    for (unsigned a = 0; a < cnt && a < 14; a++) { const unsigned i = idx[a]; n += snprintf(b + n, sizeof b - n, " %s=%.2f(%.0f,%.1f)", g_perf_hook_rows[i].name, ms[i], cpf[i], uspc[i]); }
    if (cnt) de_log("%s", b);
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
    report_hooks(fdiv);
    { char hot[1900]; if (hwtrap_hot_sites(hot, sizeof hot, fdiv) > 0) { const char *p = hot; while (*p) { char ln[420]; size_t k = 0, last = 0; while (p[k] && k < 360) { if (p[k] == ' ' && k) last = k; k++; } if (p[k]) k = last ? last : k; memcpy(ln, p, k); ln[k] = 0; de_log("[PERF] hot trapped sites (guest pc, kind+reg, entries/frame):%s", ln); p += k; } } }
    if (g_fh_n) { char t[300]; int m = 0; for (unsigned i = 0; i < 32 && i < g_fh_n; i++) m += snprintf(t + m, sizeof t - m, " %.1f", g_fh_ring[(g_fh_ri - 1u - i) & 31] / 1000.0);
        de_log("[PERF-FRAMES] n=%u avg=%.1f min=%.1f max=%.1f ms (all frames, incl. timed ones) | hist by 16.7ms vblanks (<=1,2,3,4,5,6,7,8+): %u %u %u %u %u %u %u %u | newest first:%s", (unsigned)g_fh_n, g_fh_sum / 1000.0 / g_fh_n, g_fh_min / 1000.0, g_fh_max / 1000.0,
               (unsigned)g_fh_hist[0], (unsigned)g_fh_hist[1], (unsigned)g_fh_hist[2], (unsigned)g_fh_hist[3], (unsigned)g_fh_hist[4], (unsigned)g_fh_hist[5], (unsigned)g_fh_hist[6], (unsigned)g_fh_hist[7], t);
        g_fh_n = 0; g_fh_sum = 0; g_fh_max = 0; g_fh_min = 0xffffffffu; memset(g_fh_hist, 0, sizeof g_fh_hist); }

    if (g_tframes) { memset(g_acc, 0, sizeof g_acc); g_tswitches = 0; g_twall_us = 0; g_tframes = 0; }
    memcpy(g_ent_snap, g_perf_ent, sizeof g_ent_snap); memcpy(g_cnt_snap, g_perf_cnt, sizeof g_cnt_snap);
    g_frames_snap = g_frames; g_run_snap = run; g_t_report = now;
}
