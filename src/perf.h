/* perf.h - cost-center profiler for the GAME THREAD.  Cheap by construction:
 *  - counts (entries per bucket, triangles, draws ...) are plain increments on EVERY frame: no syscall, no timestamp;
 *  - time is measured only on every PERF_SAMPLE_EVERY-th frame ("timed frame"): there each switch reads the clock (one syscall) and charges the
 *    time since the previous read to the active bucket, minus one calibrated read cost, so the profiler's own cost is taken out of the bucket
 *    it fell in (not out of guest); buckets + probe add up to the timed frame's wall time.
 * Code that runs natively on the Allegrex (the original game, trampolines, stubs) is the PB_GUEST bucket.
 * Use:  int p = perf_enter(PB_GE);  ...  perf_leave(p);     (nesting is fine; calls from other threads are NOT: only the game thread may call) */
#ifndef PERF_H
#define PERF_H
#include <stdint.h>
typedef enum {
    PB_GUEST,        /* original game code running natively (+ trampoline/stub overhead) */
    PB_GTE,          /* GTE ops executed for the trapped COP2 sites */
    PB_HW,           /* other trapped device accesses (shared RAM, rombank, key chip, irq, root counters) */
    PB_GP,           /* GP0/GP1 command decode (net of GE / texture / VRAM work nested inside) */
    PB_DMA,          /* DMA2/DMA6 transfers: ordering-table walks, block copies, OT clears */
    PB_BIOS,         /* BIOS calls */
    PB_IRQ,          /* the game's interrupt dispatcher, run natively on vblank */
    PB_VSYNC,        /* waiting in the native VSync wait (blocked on the display) */
    PB_GE,           /* GE submit: flush of a batch (vertex copy, state commands, draw call) */
    PB_GE_BUILD,     /* GE front end: texture lookup + vertex build + batching decision per primitive */
    PB_TEX,          /* texture binding: image lookup, one-time 15-bit conversion */
    PB_VRAM,         /* VRAM mirror fills / copies / read-back set-up */
    PB_GESYNC,       /* waiting for the GE to finish the frame's list (sceGuSync) */
    PB_PRESENT,      /* waiting for the display vblank before the buffer swap */
    PB_ROM,          /* data ROM bank loads from the ROM zip */
    PB_LOG,          /* logging: de_log / de_trace and the perf report itself */
    PB_COUNT
} PerfBucket;
typedef enum { PC_TRIANGLE, PC_LINE, PC_DRAW_CALL, PC_TEX_BIND, PC_COUNT } PerfCounter;
/* why a batch was cut (every cut is one more GE draw call): the lever for merging draws */
typedef enum { PW_TEX_IMAGE, PW_TEX_CLUT, PW_TEX_PAGE, PW_TEX_OFFSET, PW_BLEND, PW_TEXTURED, PW_PRIM, PW_CAP, PW_ENV, PW_IMAGE, PW_PRESENT, PW_COUNT } PerfWhy;
extern uint32_t g_perf_why[PW_COUNT];
static inline void perf_why(PerfWhy w) { g_perf_why[w]++; }

/* Guest hotspots: the time the native game code ran before it trapped (or called a hook) is charged to the guest address of that trap / call site.
 * Callers set g_perf_site (guest pc of the trapped access, or the host ra of a hook) BEFORE perf_enter().  Timed frames only. */
extern uint32_t g_perf_site;
extern uint32_t g_perf_sp;                        /* guest sp at the last GetRCnt hook entry (guest_call.S) */
static inline void perf_site(uint32_t pc) { g_perf_site = pc; }

/* GE probe frame (one frame in PERF_SAMPLE_EVERY, offset from the timed frame): every batch is finished and synced on its own so the GE time of each
 * batch is known.  The frame is slower than normal; its numbers are GE hardware time per batch category and the worst individual batches. */
typedef struct { uint32_t us, verts, pixels; uint16_t cat, page, clut_x, clut_y; } PerfGeBatch;
#define PERF_CAT(textured, mode, semi, abr, line)  ((uint16_t)((textured) | ((mode) << 1) | ((semi) << 3) | ((abr) << 4) | ((line) << 6)))
extern int g_perf_geprobe;
void perf_skip_gap(void);
void perf_clut_note(uint32_t entries, uint32_t us);   /* one palette row converted in place: how long it took (every conversion is timed, they are rare) */
void perf_ge_batch(const PerfGeBatch *b);

#define PERF_SAMPLE_EVERY 8                   /* one timed frame in this many */
typedef struct { const char *name; uint32_t *prof; } PerfHookRow;     /* prof: [0] calls, [1] us on timed frames, [2] entry stamp, [3] timed calls */
extern const PerfHookRow g_perf_hook_rows[]; extern const unsigned g_perf_hook_row_count;
void perf_hook_begin(uint32_t *prof); void perf_hook_end(uint32_t *prof);
extern int      g_perf_timing;                /* 1 while a timed frame is running */
extern uint32_t g_perf_ent[PB_COUNT], g_perf_cnt[4];
int  perf_enter_timed(PerfBucket b);
void perf_leave_timed(int previous);
static inline int perf_enter(PerfBucket b) { g_perf_ent[b]++; return __builtin_expect(!g_perf_timing, 1) ? -1 : perf_enter_timed(b); }
static inline void perf_leave(int previous) { if (__builtin_expect(previous < 0, 1)) return; perf_leave_timed(previous); }
static inline void perf_count(PerfCounter c, unsigned n) { g_perf_cnt[c] += n; }
void perf_start(int game_thread_id);          /* call on the game thread right before the original code is entered */
void perf_frame(void);                        /* one game frame was presented */
int  perf_on_game_thread(void);
#endif
