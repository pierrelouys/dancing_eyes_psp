/* sound.c - main-CPU side of the sound.  With the Media Engine running, the only work here is reading a wave from the ROM file when the
 * engine asks for one (the ME has no file system).  If the ME cannot be started (PPSSPP, or a failed load), the same engine runs on
 * this CPU and plays through sceAudio. */
#include <pspkernel.h>
#include <pspaudio.h>
#include <malloc.h>
#include <stdlib.h>
#include "sound.h"
#include "snd_engine.h"
#include "me_audio.h"
#include "devices.h"
#include "rom.h"
#include "de_log.h"

#define SHARED_BASE  0x1fa04000u
#define GRAIN        256
#define SC_CACHE     (512u * 1024u)

static uint8_t g_staging[SND_STAGE_BYTES] __attribute__((aligned(64)));
#define STAGING ((uint8_t *)(0x40000000u | (uint32_t)g_staging))
static int16_t g_mix[2][GRAIN * 2] __attribute__((aligned(64)));
static SndMail g_sc_mail;
static volatile SndMail *g_mail;
static int g_channel = -1, g_on_me, g_started;
static volatile int g_hold;                     /* 1 while the ME is being stopped or restarted */

void sound_pause(int on) { if (g_mail) g_mail->paused = (uint32_t)on; }

/* the game's way to stop a track is to clear its mailbox word; the sequencer then ends it on its next tick */
void sound_stop_all(void)
{
    for (unsigned slot = 0; slot < 32; slot++) device_shared_write16(SHARED_BASE + 2u * slot, 0);
}

static void serve_wave(uint32_t *done)
{
    volatile SndMail *m = g_mail;
    const uint32_t seq = m->req_seq;
    if (seq == *done) return;
    const uint32_t at = m->req_at, len = m->req_len;
    const int ok = len <= SND_STAGE_BYTES && !rom_read_range("dc1wave.8k", at, len, STAGING);
    if (!ok) de_log("[snd] wave %06x +%u: %s", (unsigned)at, (unsigned)len, rom_error());
    sceKernelDcacheWritebackInvalidateRange(g_staging, sizeof g_staging);    /* a read may have gone through the cache */
    __asm__ volatile("sync" ::: "memory");
    m->ack_ok = (uint32_t)ok;
    m->ack_seq = *done = seq;
}

static int loader_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    uint32_t done = 0, beat = 0, polls = 0;
    de_enter_game_dir();
    for (;;) {
        sceKernelDelayThread(8000);
        if (g_hold) { done = 0; continue; }
        serve_wave(&done);
        if (++polls >= 1250u) {                 /* about every 10 s */
            polls = 0;
            volatile SndMail *m = g_mail;
            de_log("[snd] ME %s: %u waves loaded, %u evicted, %u rejected, %u late samples, cache %u KB",
                   m->beat != beat ? "running" : "*** NOT RUNNING ***", (unsigned)m->loads, (unsigned)m->evictions,
                   (unsigned)m->rejected, (unsigned)m->late_frames, (unsigned)(m->cache_bytes / 1024u));
            beat = m->beat;
        }
    }
    return 0;
}

static int sc_thread(SceSize args, void *argp)  /* fallback only */
{
    (void)args; (void)argp;
    uint32_t done = 0;
    unsigned buffer = 0;
    de_enter_game_dir();
    for (;;) {
        uint32_t *out = (uint32_t *)g_mix[buffer];
        for (int i = 0; i < GRAIN; i++) out[i] = g_mail->paused ? 0 : snd_engine_frame();
        serve_wave(&done);
        sceAudioOutputPannedBlocking(g_channel, PSP_AUDIO_VOLUME_MAX, PSP_AUDIO_VOLUME_MAX, g_mix[buffer]);
        buffer ^= 1;
    }
    return 0;
}

static int start_me(uint8_t *sprog)
{
    g_mail = ME_MAIL;
    sceKernelDcacheWritebackInvalidateRange(g_staging, sizeof g_staging);
    return me_audio_start(sprog, (volatile uint16_t *)device_shared_ptr(), STAGING);
}

static uint8_t *read_sprog(void)
{
    size_t len = 0;
    uint8_t *p = rom_read("dc1sprog.6d", &len);
    if (p && len < SND_SPROG_BYTES) { free(p); p = NULL; }
    if (!p) de_log("[snd] dc1sprog.6d: %s", rom_error());
    return p;
}

int sound_start(void)
{
    uint8_t *sprog = read_sprog();
    if (!sprog) return -1;
    const int me = start_me(sprog);
    g_on_me = me == 0;
    int (*entry)(SceSize, void *) = loader_thread;
    if (g_on_me) {
        free(sprog);                            /* the ME works from its eDRAM copy */
        de_log("[snd] ####  ALL AUDIO ON THE MEDIA ENGINE, eDRAM wave cache %u KB  ####", (unsigned)(ME_MAIL->cache_bytes / 1024u));
    } else {
        de_log("[snd] ####  AUDIO ON THE MAIN CPU: the Media Engine did not start (%d)  ####", me);
        void *mem = memalign(64, snd_engine_bytes(SC_CACHE));
        if (!mem) return -2;
        g_mail = &g_sc_mail;
        g_sc_mail.shared = (uint32_t)device_shared_ptr();
        g_sc_mail.staging = (uint32_t)STAGING;
        g_sc_mail.cache_bytes = SC_CACHE;
        snd_engine_init(mem, SC_CACHE, sprog, g_mail, NULL);
        g_channel = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, GRAIN, PSP_AUDIO_FORMAT_STEREO);
        if (g_channel < 0) return -3;
        entry = sc_thread;
    }
    const SceUID th = sceKernelCreateThread("de_sound", entry, 0x12, 0x4000, PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, NULL);
    if (th < 0) return -4;
    sceKernelStartThread(th, 0, NULL);
    g_started = 1;
    return 0;
}

static void stop_me(int release) { if (g_started && g_on_me) { g_hold = 1; me_audio_stop(release); } }
void sound_suspend(void) { stop_me(1); }
void sound_resume(void)                         /* the engine starts afresh: the game's next sound command is heard */
{
    if (!g_started || !g_on_me || !g_hold) return;
    de_enter_game_dir();
    uint8_t *sprog = read_sprog();
    if (sprog) { sound_stop_all(); if (!start_me(sprog)) g_hold = 0; free(sprog); }
}
void sound_shutdown(void) { stop_me(0); }
