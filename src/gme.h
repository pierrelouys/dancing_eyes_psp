/* gme.h - the graphics work queue of the Media Engine: model transform / fade / polygon build and the 2D packet path.
 * One ring, one writer per pointer: the game thread writes `head`, the executor writes `tail`.  The executor (gme_exec.c) writes GE
 * vertices into the vertex pool and lists them as (state key, first, count) runs; the game thread binds textures and issues the draws
 * at each fence (gpu_ge.c).  It never writes guest memory.  Without the ME (PPSSPP, suspend, failed start) the same code runs at submit. */
#ifndef GME_H
#define GME_H
#include <stdint.h>

#define GME_SLOTS      1024u
#define GME_VERTS      24576u                /* opaque vertices per frame (384 KiB) */
#define GME_SEMI_VERTS 8192u                 /* semi-transparent vertices per frame (128 KiB) */
#define GME_RUNS       2048u
#define GME_SRUNS      1024u
#define GME_OBJ_VERTS  510u

#define GME_CLAIM_LINES 1   /* executor, ME only: allocate new vertex cache lines without reading them from RAM (cache 0x18) */
#define ME_QUIET_EDRAM  1   /* me_audio_task.c: the 0xBCC00000 block off while the task runs */

enum { GME_NEWFRAME = 1, GME_ZONLY, GME_POLY, GME_RECT, GME_LINE, GME_FILL, GME_MODEL };
/* z word of a command: the background depth, keep the packet's depth, or take the next depth of table slot (z & 0xfff) */
#define GME_Z_BG   0u
#define GME_Z_KEEP 1u
#define GME_Z_SET  0x10000u
/* env word: bit 0 bilinear; bits 1..20 texture window (mask x, mask y, offset x, offset y: GP0 E2 fields) */
#define GME_ENV_LINEAR 1u

typedef struct { uint32_t op, z, key, env, w[12]; } GmeCmd;              /* 64 bytes */
typedef struct { uint32_t key, first, count, pad; } GmeRun;

/* GME_MODEL words: (address, bytes) of the three things the job reads, all 64-byte aligned: the job's arena data (the GmeObject is at its
 * start), the model record, the packet chain.  Larger than the data cache = the whole cache is flushed instead. */
#define GME_DCACHE 16384u

/* one object's model job (in the job arena) */
typedef struct { uint32_t rot[5]; int32_t tr[3]; int32_t ofx, ofy; uint32_t h; } GmeMatrix;
enum { GME_FADE_NONE, GME_FADE_TABLE, GME_FADE_RAMP };
typedef struct {
    GmeMatrix a, b;                          /* b: matrix of the fade pass */
    const uint32_t *va, *vb;                 /* vertex snapshots, two words per vertex */
    const int16_t *table;                    /* fade table snapshot */
    uint32_t nv, nfade, fade;
    int32_t ramp_ir0;
    const uint8_t *model;
    const uint32_t *packet;                  /* head of the object's packet chain */
    uint32_t frame, slot_arg, fixed_slot, abr;
} GmeObject;

typedef struct {                             /* shared, accessed through the uncached alias only */
    volatile uint32_t head __attribute__((aligned(64)));
    volatile uint32_t tail __attribute__((aligned(64)));
    volatile uint32_t me_exited __attribute__((aligned(64)));
    volatile uint32_t stage, op, ptr0, ptr1, beat;          /* ME crash evidence */
    /* output counters: the executor writes them while busy, the game thread resets them only when the queue is empty */
    volatile uint32_t nv __attribute__((aligned(64)));
    volatile uint32_t ns, nruns, nsruns, dropped;
    void *volatile verts;                    /* cached address of GME_VERTS + GME_SEMI_VERTS GeVertex */
    GmeCmd cmd[GME_SLOTS] __attribute__((aligned(64)));
    GmeRun runs[GME_RUNS];
    GmeRun sruns[GME_SRUNS];
} GmeShared;

extern GmeShared gme_shared_mem;
#define GME_SH ((GmeShared *)(0x40000000u | (uint32_t)&gme_shared_mem))

/* executor (gme_exec.c).  `feed` is non-null on the ME */
void gme_exec(const GmeCmd *c, void (*feed)(void));
int  gme_run_one(void (*feed)(void));        /* ME side: run the oldest queued command; 0 = queue empty */
void gme_private_invalidate(void);
void gme_project(const GmeMatrix *m, const uint32_t *v, uint32_t *sxy, uint32_t *z);

/* game thread (gme.c) */
void    gme_init(void *verts);
void    gme_set_me(int up);                  /* me_audio.c: the queue's consumer exists / is going away */
GmeCmd *gme_begin(uint32_t op);              /* fill the returned command, then gme_submit() */
void    gme_submit(void);
void    gme_wait(void);                      /* fence: everything submitted has run */
void    gme_arena_reserve(uint32_t bytes);   /* make room for one object: the takes that follow cannot recycle the arena */
void   *gme_arena(uint32_t bytes);           /* job data, valid until the command using it has run */
uint32_t gme_arena_since(const void *p);     /* bytes from p (an arena take) to the end of the last take */
#endif
