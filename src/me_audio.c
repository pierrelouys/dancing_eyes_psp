/* me_audio.c - main-CPU side of me_audio.h: inject the task, give it eDRAM, switch the audio hardware on, start and stop it. */
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include "me-mist-easy.h"
#include "me_audio.h"
#include "gme.h"
#include "de_log.h"
#include "kernel_bridge.h"

#define ME_EDRAM_SIZE 0x00200000u
int kMeMalloc(unsigned int size);           /* kcall.prx: sceMeMalloc / sceMeFree, Sony's ME eDRAM heap */
int kMeFree(int p);
extern int me_audio_task(int index, void *param);

SndMail me_audio_mail;
static MistTrigger g_trigger;
static int g_running, g_edram;

static int on_emulator(void)                /* PPSSPP answers this devctl; real firmware has no "kemulator:" device */
{
    uint32_t yes = 0;
    sceIoDevctl("kemulator:", 0x00000003, NULL, 0, &yes, sizeof yes);
    return yes == 1;
}

/* kernel mode: clocks of the audio hardware (as me-core's audio-local sample).  The system's own audio driver uses the same hardware,
 * so stopping puts the bits back as they were found instead of clearing them.  0xbc100050 |= 0x300 is done by the task on the ME. */
#define REG(a) (*(volatile uint32_t *)(a))
#define BUS_BITS 0x00000300u            /* 0xbc100050 */
#define IO_BITS  0x01010000u            /* 0xbc100058 */
static uint32_t g_old_bus, g_old_io, g_old_audio;
static int audio_clocks_on(void)
{
    g_old_bus = REG(0xBC100050); g_old_io = REG(0xBC100058); g_old_audio = REG(0xBC10006C);
    REG(0xBC100058) |= IO_BITS; REG(0xBC10006C) = 1; __asm__ volatile("sync"); return 0;
}
static int audio_clocks_off(void)
{
    REG(0xBC10006C) = g_old_audio;
    REG(0xBC100058) = (REG(0xBC100058) & ~IO_BITS) | (g_old_io & IO_BITS);
    REG(0xBC100050) = (REG(0xBC100050) & ~BUS_BITS) | (g_old_bus & BUS_BITS);
    __asm__ volatile("sync"); return 0;
}

int me_audio_start(const uint8_t *sprog, volatile uint16_t *shared, uint8_t *staging)
{
    if (on_emulator()) return -1;
    sceKernelDcacheWritebackInvalidateAll();           /* no dirty line may be left over the mail or the task's data */
    g_trigger.index = MIST_SYSCALL_INDEX_13;
    g_trigger.param = (void *)ME_MAIL;
    if (meEasyMistRegisterTrigger(&g_trigger, (u32)me_audio_task) < 0) return -2;

    static const uint32_t sizes[] = { 512u * 1024u, 384u * 1024u, 256u * 1024u };
    uint32_t cache = 0, base = 0;
    for (int i = 0; i < 3 && !base; i++) {              /* after the injection: a reloaded ME has a new heap */
        const uint32_t need = (uint32_t)snd_engine_bytes(sizes[i]) + SND_SPROG_BYTES + 64u;
        const int p = kMeMalloc(need);
        const uint32_t phys = (uint32_t)p & 0x1fffffffu;
        if (p && phys + need <= ME_EDRAM_SIZE) { g_edram = p; base = (phys + 63u) & ~63u; cache = sizes[i]; }
        else if (p) kMeFree(p);
    }
    if (!base) return -3;

    volatile SndMail *m = ME_MAIL;
    m->stop = m->paused = m->state = m->stopped = m->beat = 0;
    m->req_seq = m->ack_seq = 0;
    m->sprog = (uint32_t)sprog;
    m->shared = (uint32_t)shared;
    m->staging = (uint32_t)staging;
    m->ed_base = base;
    m->cache_bytes = cache;
    kCall(audio_clocks_on, CACHED_KERNEL_MASK);
    GME_SH->me_exited = 0;
    sceKernelDcacheWritebackInvalidateAll();
    const int held = de_kernel_hold_pll(1);             /* a clock change while the task holds the ME would never return */
    de_log("[me] PLL clock changes refused while the ME task runs: %08x", (unsigned)held);
    meEasyMistTrigger(&g_trigger);                      /* does not wait: the task loops until m->stop */
    for (int ms = 0; ms < 2000 && m->state != SND_ALIVE; ms++) sceKernelDelayThread(1000);
    if (m->state != SND_ALIVE) { m->stop = 1; kCall(audio_clocks_off, CACHED_KERNEL_MASK); de_kernel_hold_pll(0); return -4; }
    g_running = 1;
#if ME_QUIET_EDRAM
    de_log("[me] eDRAM block 0xBCC00000 +00/30/40: %08x %08x %08x -> %08x %08x %08x", (unsigned)m->quiet[0], (unsigned)m->quiet[1],
           (unsigned)m->quiet[2], (unsigned)m->quiet[3], (unsigned)m->quiet[4], (unsigned)m->quiet[5]);
#endif
    gme_set_me(1);
    return 0;
}

/* The ME must be out of the task before it is sent anything else (MIST README): `stopped` is set while the task is still returning,
 * meMistWait() waits for its finish mark.  A free that reaches a busy ME never returns, so it is skipped if the task did not stop.
 * On exit (release = 0) the ME is also reset, so the system does not inherit our patched syscall entry and heap block. */
void me_audio_stop(int release)
{
    if (!g_running) return;
    g_running = 0;
    gme_set_me(0);                                  /* the game thread stops queueing; the task drains the queue before it leaves */
    ME_MAIL->stop = 1;
    for (int ms = 0; ms < 100 && !ME_MAIL->stopped; ms++) sceKernelDelayThread(1000);
    const int stopped = ME_MAIL->stopped != 0;
    de_log("[me] stop: task %s", stopped ? "left its loop" : "DID NOT STOP");
    if (stopped) { meMistWait(); de_kernel_hold_pll(0); }
    de_log("[me] stop: restoring the audio clocks");
    kCall(audio_clocks_off, CACHED_KERNEL_MASK);
    if (stopped) { de_log("[me] stop: freeing eDRAM"); kMeFree(g_edram); }
    if (!release) { de_log("[me] stop: resetting the ME"); de_log("[me] stop: reset returned %d", meMistInit()); }
    de_log("[me] stop: done");
}
