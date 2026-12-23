/* me_audio_task.c - runs ON THE MEDIA ENGINE: no syscalls, no logging.  Renders a short ring ahead and feeds the audio FIFO. */
#include "me-mist-easy.h"
#include "me_audio.h"
#include "gme.h"

#define REG(a) (*(volatile uint32_t *)(a))
#define RING   512u                                    /* stereo samples, 11.6 ms */

typedef struct { uint32_t rd, wr; uint32_t s[RING]; } __attribute__((aligned(64))) Ring;
static struct { Ring *p; } __attribute__((aligned(64))) g_out;
static Ring g_ring;

static void feed(void)
{
    Ring *r = g_out.p;
    while (r->rd != r->wr && (REG(0xBE000028) & 0x20)) {
        REG(0xBE000070) = r->s[r->rd++ & (RING - 1u)];
        __asm__ volatile("sync");
    }
}

/* queue empty: do not read head / tail over the bus back to back while the main CPU is using it (about 0.3 us) */
static inline void idle_pause(void) { for (int i = 0; i < 64; i++) __asm__ volatile("nop"); }

static __attribute__((noinline)) void run(volatile SndMail *m)
{
    meCoreDcacheWritebackInvalidateAll();
#if ME_QUIET_EDRAM
    /* this block works on the eDRAM (where the sound engine lives) in the background by default */
    const uint32_t q00 = REG(0xBCC00000), q30 = REG(0xBCC00030), q40 = REG(0xBCC00040);
    REG(0xBCC00000) = 0xffffffffu; REG(0xBCC00030) = 1; REG(0xBCC00040) = 1;
    __asm__ volatile("sync");
    m->quiet[0] = q00; m->quiet[1] = q30; m->quiet[2] = q40;
    m->quiet[3] = REG(0xBCC00000); m->quiet[4] = REG(0xBCC00030); m->quiet[5] = REG(0xBCC00040);
#endif
    Ring *r = &g_ring;
    r->rd = r->wr = 0;
    g_out.p = r;

    uint8_t *ed = (uint8_t *)(0x80000000u | m->ed_base);              /* [engine block][sound program] */
    uint32_t *sprog = (uint32_t *)(ed + snd_engine_bytes(m->cache_bytes));
    const uint32_t *from = (const uint32_t *)m->sprog;
    for (uint32_t i = 0; i < SND_SPROG_BYTES / 4u; i++) sprog[i] = from[i];
    snd_engine_init(ed, m->cache_bytes, (const uint8_t *)sprog, m, feed);

    REG(0xBC100050) |= 0x300;
    REG(0xBE000000) = 1;
    __asm__ volatile("sync");
    REG(0xBE000050) = 0x100;
    REG(0xBE000004) = 2;
    REG(0xBE000010) = REG(0xBE000004);
    __asm__ volatile("sync");

    m->state = SND_ALIVE;
    uint32_t n = 0;
    while (!m->stop) {
        feed();
        if (r->wr - r->rd < RING) {
            r->s[r->wr & (RING - 1u)] = m->paused ? 0 : snd_engine_frame();
            r->wr++;
            if (!(++n & 1023u)) m->beat = m->beat + 1;
        } else if (!gme_run_one(feed)) idle_pause();   /* ring full: graphics work (the job calls feed() as it goes) */
    }
    while (gme_run_one(feed)) {}
    meCoreDcacheWritebackInvalidateAll();
#if ME_QUIET_EDRAM
    REG(0xBCC00000) = q00; REG(0xBCC00030) = q30; REG(0xBCC00040) = q40;
    __asm__ volatile("sync");
#endif
    GME_SH->me_exited = 1;
    m->stopped = 1;
}

int me_audio_task(int index, void *param)
{
    (void)index;
    if (param) run((volatile SndMail *)param);
    return meMistFinish();
}
