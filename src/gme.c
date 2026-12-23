/* gme.c - game-thread side of the ME graphics queue (gme.h).  @service gpu */
#include "gme.h"
#include "gpu.h"
#include "de_log.h"
#include <pspkernel.h>

GmeShared gme_shared_mem __attribute__((aligned(64)));
#define ARENA_BYTES (128u * 1024u)
static uint8_t g_arena[ARENA_BYTES] __attribute__((aligned(64)));
static uint32_t g_arena_used;
static volatile int g_me_up;                 /* set by me_audio.c (any thread) */
static int g_remote;                         /* game thread only: commands go to the ME */
static GmeCmd g_local;

void gme_init(void *verts)
{
    sceKernelDcacheWritebackInvalidateRange(&gme_shared_mem, sizeof gme_shared_mem);
    GmeShared *s = GME_SH;
    s->head = s->tail = s->nv = s->ns = s->nruns = s->nsruns = s->dropped = 0;
    s->verts = verts;
    __asm__ volatile ("sync" ::: "memory");
}

void gme_set_me(int up) { g_me_up = up; }

/* the ME is gone (or hung): run what it left, on this CPU */
static void take_over(void)
{
    GmeShared *s = GME_SH;
    g_remote = 0;
    gme_private_invalidate();
    sceKernelDcacheWritebackInvalidateAll();
    while (s->tail != s->head) { gme_exec(&s->cmd[s->tail & (GME_SLOTS - 1u)], 0); s->tail = s->tail + 1u; }
}

static void me_hung(void)
{
    GmeShared *s = GME_SH;
    de_log("[gme] ME queue did not move for 3 s: stage %u op %u ptr %08x %08x beat %u head %u tail %u - graphics back on the main CPU",
           (unsigned)s->stage, (unsigned)s->op, (unsigned)s->ptr0, (unsigned)s->ptr1, (unsigned)s->beat, (unsigned)s->head, (unsigned)s->tail);
    g_me_up = 0;
    s->tail = s->head;                        /* the command that hung it is not run again */
    s->me_exited = 1;
    take_over();
    static const GmeCmd reset = { .op = GME_NEWFRAME };
    gme_exec(&reset, 0);                     /* the output counts died in the ME's cache: start this frame's output again */
}

/* spin until the ME has at most `left` commands queued.  Called for every command: nothing to wait for = two reads and out.
 * The timer is a kernel call, so it is read only while waiting, and then only every 1024 spins. */
static void wait_queue(uint32_t left)
{
    GmeShared *s = GME_SH;
    if (s->head - s->tail <= left) return;
    uint32_t seen = s->tail, since = sceKernelGetSystemTimeLow(), spins = 0;
    while (s->head - s->tail > left) {
        if (!g_me_up && s->me_exited) { take_over(); return; }
        if (++spins & 1023u) continue;
        if (s->tail != seen) { seen = s->tail; since = sceKernelGetSystemTimeLow(); }
        else if (sceKernelGetSystemTimeLow() - since > 3000000u) { me_hung(); return; }
    }
}

/* follow the ME coming and going; game thread only */
static void follow_me(void)
{
    if (g_me_up == g_remote) return;
    if (g_me_up) { sceKernelDcacheWritebackInvalidateAll(); g_remote = 1; return; }
    GmeShared *s = GME_SH;
    const uint32_t t0 = sceKernelGetSystemTimeLow();
    while (!s->me_exited && sceKernelGetSystemTimeLow() - t0 < 3000000u) {}
    take_over();
}

GmeCmd *gme_begin(uint32_t op)
{
    follow_me();
    if (g_remote) wait_queue(GME_SLOTS - 1u);
    GmeShared *s = GME_SH;
    GmeCmd *c = g_remote ? &s->cmd[s->head & (GME_SLOTS - 1u)] : &g_local;
    c->op = op; c->z = GME_Z_BG; c->key = 0; c->env = 0;
    return c;
}

void gme_submit(void)
{
    if (!g_remote) { gme_exec(&g_local, 0); return; }
    __asm__ volatile ("sync" ::: "memory");
    GME_SH->head = GME_SH->head + 1u;
    __asm__ volatile ("sync" ::: "memory");
}

void gme_wait(void)
{
    follow_me();
    if (g_remote) wait_queue(0);
}

void gme_arena_reserve(uint32_t bytes)
{
    if (g_arena_used + bytes > ARENA_BYTES) { gme_wait(); g_arena_used = 0; }
}

void *gme_arena(uint32_t bytes)
{
    bytes = (bytes + 63u) & ~63u;
    void *const p = g_arena + g_arena_used;
    g_arena_used += bytes;
    return p;
}

uint32_t gme_arena_since(const void *p) { return (uint32_t)(g_arena + g_arena_used - (const uint8_t *)p); }
