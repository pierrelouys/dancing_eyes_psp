/* de_log.c - see de_log.h.  Sinks: de_log.txt (fd kept open, one write per line), stdout (PSPLINK console), a small in-memory tail. */
#include "perf.h"
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "de_log.h"

#define LINE_MAX   400
#define TAIL_LINES 48
#define TAIL_WIDTH 100
#define SAMPLE_MASK 0xfffu

typedef struct { uint32_t seq, t_us; const char *fmt; uint32_t a[6]; uint32_t cat; } RingEvent;

static RingEvent g_ring[DE_RING_EVENTS];
static volatile uint32_t g_ring_pos, g_seq;
static SceUID g_fd = -1, g_lock = -1;
static uint32_t g_t0;
static int g_unlocked;
static char g_tail[TAIL_LINES][TAIL_WIDTH];
static volatile uint32_t g_tail_pos;
volatile uint32_t de_log_count[LC_COUNT];
static uint32_t g_budget[LC_COUNT] = { 2000, 2000, 100, 100, 100, 50, 100, 50, 100, 100, 1000, 1000 };
static uint8_t  g_budget_notice[LC_COUNT];
static const char *const k_cat[LC_COUNT] = { "main", "loader", "rom", "bios", "hw", "dev", "gpu", "dma", "ge", "gte", "fault", "mon" };

const char *de_log_cat_name(LogCat c) { return c < LC_COUNT ? k_cat[c] : "?"; }
void de_log_set_budget(LogCat c, uint32_t n) { if (c < LC_COUNT) g_budget[c] = n; }
void de_log_unlocked(void) { g_unlocked = 1; }
uint32_t de_log_seconds(void) { return (sceKernelGetSystemTimeLow() - g_t0) / 1000000u; }

static uint32_t next_seq(void)
{
    const unsigned f = sceKernelCpuSuspendIntr();
    const uint32_t s = ++g_seq;
    sceKernelCpuResumeIntr(f);
    return s;
}

static void lock(void)   { if (!g_unlocked && g_lock >= 0) { SceUInt to = 300000; sceKernelWaitSema(g_lock, 1, &to); } }
static void unlock(void) { if (!g_unlocked && g_lock >= 0) sceKernelSignalSema(g_lock, 1); }

int g_log_on = LOG;                                       /* build flag (Makefile), the only switch */

void de_log_init(void)
{
    g_t0 = sceKernelGetSystemTimeLow();
    g_lock = sceKernelCreateSema("delog", 0, 1, 1, NULL);
    if (!g_log_on) return;
    g_fd = sceIoOpen("de_log.txt", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (g_fd < 0) printf("de_log: cannot open de_log.txt (0x%08x); logging to the console only\n", g_fd);
}

void de_log_commit(void)
{
    /* sceIoWrite is unbuffered at the API level and the fd stays open for the whole run: there is nothing to flush, and no close/reopen
       (it failed with 0x8002032c on PPSSPP host0: and cut de_log.txt off after the first monitor commit at 2 s). */
}

static void emit_line(uint32_t seq, const char *text)
{
    char line[LINE_MAX + 40];
    const uint32_t us = sceKernelGetSystemTimeLow() - g_t0;
    int n = snprintf(line, sizeof line, "%4u.%03u #%-6u %s\n", (unsigned)(us / 1000000u), (unsigned)(us / 1000u % 1000u), (unsigned)seq, text);
    if (n < 0) return;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    lock();
    if (g_fd >= 0) sceIoWrite(g_fd, line, (SceSize)n);
    unlock();
    if (g_fd < 0) fputs(line, stdout);        /* echoing every line to the console doubles the USB traffic */
    const uint32_t t = g_tail_pos++ % TAIL_LINES;
    strncpy(g_tail[t], line, TAIL_WIDTH - 1); g_tail[t][TAIL_WIDTH - 1] = 0;
}

void de_log(const char *fmt, ...)
{
    if (!g_log_on) return;
    const int perf_prev = perf_on_game_thread() ? perf_enter(PB_LOG) : -1;
    char text[LINE_MAX];
    va_list ap; va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    emit_line(next_seq(), text);
    perf_leave(perf_prev);
}

void de_trace(LogCat cat, const char *fmt, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f)
{
    if (!g_log_on) return;
    const int perf_prev = perf_enter(PB_LOG);                 /* de_trace is only called on the game thread */
    const uint32_t n = ++de_log_count[cat];
    const uint32_t seq = next_seq();
    {
        const unsigned fl = sceKernelCpuSuspendIntr();
        RingEvent *r = &g_ring[g_ring_pos++ % DE_RING_EVENTS];
        r->seq = seq; r->t_us = sceKernelGetSystemTimeLow() - g_t0; r->fmt = fmt; r->cat = cat;
        r->a[0] = a; r->a[1] = b; r->a[2] = c; r->a[3] = d; r->a[4] = e; r->a[5] = f;
        sceKernelCpuResumeIntr(fl);
    }
    const int live = n <= g_budget[cat];
    if (!live) {
        if (!g_budget_notice[cat]) { g_budget_notice[cat] = 1; de_log("[%s] live budget of %u events used up: from here only 1 in %u is written, every event stays in the flight recorder (dumped on crash/stall)", k_cat[cat], (unsigned)g_budget[cat], SAMPLE_MASK + 1u); }
        if (n & SAMPLE_MASK) { perf_leave(perf_prev); return; }
    }
    char text[LINE_MAX - 24], full[LINE_MAX];
    snprintf(text, sizeof text, fmt, a, b, c, d, e, f);
    snprintf(full, sizeof full, "[%s] %s%s", k_cat[cat], text, live ? "" : "  (sampled)");
    emit_line(seq, full);
    perf_leave(perf_prev);
}

void de_log_ring_dump(unsigned max_events, const char *why)
{
    if (!g_log_on) return;
    const uint32_t pos = g_ring_pos;
    uint32_t have = pos < DE_RING_EVENTS ? pos : DE_RING_EVENTS;
    if (max_events < have) have = max_events;
    de_log("---- flight recorder: %s: last %u of %u events (oldest first) ----", why, (unsigned)have, (unsigned)pos);
    for (uint32_t i = pos - have; i != pos; i++) {
        const RingEvent *r = &g_ring[i % DE_RING_EVENTS];
        char text[LINE_MAX - 60];
        snprintf(text, sizeof text, r->fmt, r->a[0], r->a[1], r->a[2], r->a[3], r->a[4], r->a[5]);
        char line[LINE_MAX];
        snprintf(line, sizeof line, "  ring #%-6u +%u.%03u [%s] %s", (unsigned)r->seq, (unsigned)(r->t_us / 1000000u), (unsigned)(r->t_us / 1000u % 1000u), k_cat[r->cat < LC_COUNT ? r->cat : 0], text);
        emit_line(next_seq(), line);
    }
    de_log("---- end of flight recorder ----");
}

unsigned de_log_tail(char *out, unsigned out_size, unsigned lines)
{
    unsigned used = 0;
    const uint32_t pos = g_tail_pos;
    if (lines > TAIL_LINES) lines = TAIL_LINES;
    if (lines > pos) lines = pos;
    for (uint32_t i = pos - lines; i != pos; i++) {
        const char *s = g_tail[i % TAIL_LINES];
        const unsigned n = (unsigned)strlen(s);
        if (used + n + 1 >= out_size) break;
        memcpy(out + used, s, n); used += n;
    }
    out[used] = 0;
    return used;
}
