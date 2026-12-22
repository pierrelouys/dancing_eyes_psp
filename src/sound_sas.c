/* sound_sas.c - PSP side of the native sound driver: runs the sequencer (c76_track.c / c76_voice.c) at 120 Hz off the SAS grain
 * clock, reads each wave's own bytes from dc1wave.8k when it is
 * first keyed, keeps a small decoded cache and plays it on SAS PCM voices.
 * The SAS here plays PCM no faster than 1.0x (pitch 0x1000), so fast notes use half / quarter rate copies (VFPU half-band filter). */
#include <pspkernel.h>
#include <pspaudio.h>
#include <psputility.h>
#include <pspsascore.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include "sound_sas.h"
#include "c76.h"
#include "devices.h"
#include "rom.h"
#include "memory_meter.h"
#include "de_log.h"

#define SHARED_BASE    0x1fa04000u
#define GRAIN          256
#define WAVE_ROM_SIZE  0x400000u
#define VOICES         C76_VOICES
#define CACHE_ENTRIES  256
#define CACHE_BUDGET   (1024u * 1024u)
#define SAS_LEN_MAX    65535u
#define LOOP_MIN       64u
#define NOISE_LEN      4096u

typedef struct { uint32_t start, end; int32_t loop; uint8_t flags, level; int16_t *pcm; uint32_t count, used; int loop_out; } Sample;
typedef struct { C76Wave wave; const int16_t *pcm; uint8_t level, pending, on; uint32_t keyed; } SasVoice;

static SceSasCore g_sas __attribute__((aligned(64)));
static int16_t    g_mix[2][GRAIN * 2] __attribute__((aligned(64)));
static Sample     g_cache[CACHE_ENTRIES];
static SasVoice   g_voice[VOICES];
static uint8_t   *g_sprog;
static int16_t    g_mulaw[256];
static uint32_t   g_cache_bytes, g_grain;
static int        g_channel = -1;
static unsigned   g_logged_keys, g_logged_acks;

static void build_mulaw_table(void)
{
    unsigned base = 0;
    for (int i = 0; i < 128; i++) {
        g_mulaw[i] = (int16_t)(base << 5);
        base += i < 16 ? 1 : i < 24 ? 2 : i < 48 ? 4 : i < 100 ? 8 : 16;
    }
    for (int i = 128; i < 256; i++) g_mulaw[i] = (int16_t)(~g_mulaw[i - 128] & 0xffe0);
}

/* ---- half-band (-1 0 9 16 9 0 -1)/32 : the four outer taps are one vdot.q, the centre tap is added on the VFPU ---- */
static const float k_half_taps[4] __attribute__((aligned(16))) = { -1.0f / 32, 9.0f / 32, 9.0f / 32, -1.0f / 32 };

static inline int halfband(const float *outer, float centre)
{
    int out;
    __asm__ volatile(
        "lv.q    C000, 0(%1)\n"
        "lv.q    C010, 0(%2)\n"
        "vdot.q  S020, C000, C010\n"
        "mtv     %3, S021\n"
        "vadd.s  S020, S020, S021\n"
        "vf2in.s S020, S020, 0\n"
        "mfv     %0, S020\n"
        : "=r"(out) : "r"(outer), "r"(k_half_taps), "r"(centre) : "memory");
    return out;
}

/* loop_at < 0: one-shot (silence past the end) */
static inline int16_t looped_at(const int16_t *x, int n, int loop_at, int j)
{
    if (j < 0) return x[0];
    if (j >= n) { if (loop_at < 0) return 0; j = loop_at + (j - n) % (n - loop_at); }
    return x[j];
}
static void halve(const int16_t *in, int n, int loop_at, int16_t *out)
{
    float outer[4] __attribute__((aligned(16)));
    for (int m = 0; m < n / 2; m++) {
        const int c = 2 * m;
        outer[0] = looped_at(in, n, loop_at, c - 3); outer[1] = looped_at(in, n, loop_at, c - 1);
        outer[2] = looped_at(in, n, loop_at, c + 1); outer[3] = looped_at(in, n, loop_at, c + 3);
        const float centre = 0.5f * in[c];
        int v = halfband(outer, centre);
        out[m] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}

static int sample_in_use(const Sample *s)
{
    for (int v = 0; v < VOICES; v++) if (g_voice[v].pcm == s->pcm) return 1;
    return 0;
}
static Sample *cache_evict(void)                    /* oldest entry no voice is reading */
{
    Sample *old = NULL;
    for (int i = 0; i < CACHE_ENTRIES; i++) {
        Sample *s = &g_cache[i];
        if (s->pcm && g_grain - s->used > 2 && !sample_in_use(s) && (!old || s->used < old->used)) old = s;
    }
    if (old) { g_cache_bytes -= old->count * 2; free(old->pcm); old->pcm = NULL; }
    return old;
}

static void *sound_alloc(size_t bytes)
{
    for (;;) {
        memory_meter_probe_lock();
        void *p = memalign(64, bytes);
        memory_meter_probe_unlock();
        if (p || !cache_evict()) return p;
    }
}

/* Loop points are kept exact under decimation by unrolling the loop until both its start and length are multiples of 4. */
static int decode(Sample *s)
{
    const int noise = s->flags & C76_W_NOISE;
    const uint32_t n = noise ? NOISE_LEN : s->end - s->start + 1;
    const uint32_t at = s->start & (WAVE_ROM_SIZE - 1);   /* bank bits above the 4 MB ROM are not wired (0x80.., 0x90.. banks) */
    if (!noise && (s->end < s->start || n > WAVE_ROM_SIZE - at)) return -1;
    int32_t loop = noise ? 0 : s->loop;
    uint32_t s0 = 0, total;
    if (loop >= 0 && (uint32_t)loop < n) {
        const uint32_t len = n - loop;
        uint32_t period = len * ((len & 3) == 0 ? 1 : (len & 1) == 0 ? 2 : 4);
        while (period < LOOP_MIN) period *= 2;
        s0 = (loop + 3) & ~3u;
        total = s0 + period;
    } else { loop = -1; total = (n + 3) & ~3u; }

    uint8_t *raw = NULL;                            /* only this wave's bytes: the member is stored, so one seek and read */
    if (!noise) {
        raw = (uint8_t *)sound_alloc(n);
        if (!raw || rom_read_range("dc1wave.8k", at, n, raw)) { free(raw); return -3; }
    }
    int16_t *full = (int16_t *)sound_alloc(total * 2);
    if (!full) { de_log("[snd] no heap for %u samples", (unsigned)total); free(raw); return -2; }
    uint16_t lfsr = 0x1234;
    for (uint32_t i = 0; i < total; i++) {
        uint32_t j = i;
        if (j >= n) { if (loop < 0) { full[i] = 0; continue; } j = loop + (j - n) % (n - loop); }
        if (noise) { lfsr = (uint16_t)((lfsr >> 1) ^ (-(lfsr & 1) & 0xfff6)); full[i] = (int16_t)lfsr; }
        else full[i] = (s->flags & C76_W_MULAW) ? g_mulaw[raw[j]] : (int16_t)((int8_t)raw[j] << 8);
    }
    free(raw);

    int count = (int)total, loop_at = loop < 0 ? -1 : (int)s0, level = 0;
    while (level < 2 && (level < s->level || (uint32_t)count > SAS_LEN_MAX)) {
        int16_t *half = (int16_t *)sound_alloc((count / 2) * 2 + 4);
        if (!half) { free(full); return -2; }
        halve(full, count, loop_at, half);
        free(full);
        full = half; count /= 2; if (loop_at >= 0) loop_at /= 2;
        level++;
    }
    if ((uint32_t)count > SAS_LEN_MAX) { count = SAS_LEN_MAX; if (loop_at >= count) loop_at = -1; }
    sceKernelDcacheWritebackRange(full, count * 2);
    s->pcm = full; s->count = count; s->loop_out = loop_at; s->level = (uint8_t)level;
    return 0;
}

static const Sample *sample_get(const C76Wave *w, int level)
{
    Sample *free_slot = NULL;
    const uint8_t flags = w->flags & (C76_W_MULAW | C76_W_NOISE);
    if (flags & C76_W_NOISE) level = 0;
    for (int i = 0; i < CACHE_ENTRIES; i++) {
        Sample *s = &g_cache[i];
        if (!s->pcm) { if (!free_slot) free_slot = s; continue; }
        if (s->start == w->start && s->end == w->end && s->loop == w->loop && s->flags == flags && (s->level == level || (s->level > level && s->count == SAS_LEN_MAX))) {
            s->used = g_grain;
            return s;
        }
    }
    while (g_cache_bytes > CACHE_BUDGET && cache_evict()) {}
    if (!free_slot) free_slot = cache_evict();
    if (!free_slot) return NULL;
    *free_slot = (Sample){ w->start, w->end, w->loop, flags, (uint8_t)level, NULL, 0, g_grain, -1 };
    if (decode(free_slot)) return NULL;
    g_cache_bytes += free_slot->count * 2;
    return free_slot;
}

/* ---- C76Host ---- */
static uint16_t shared_read16(uint32_t off) { return (uint16_t)device_shared_read16(SHARED_BASE + off); }
static void shared_write16(uint32_t off, uint16_t v)
{
    if (off < 0x100u && (v & 0x8000u) && g_logged_acks < 64) { g_logged_acks++; de_log("[snd] slot %u ack %04x", (unsigned)(off / 2), (unsigned)v); }
    device_shared_write16(SHARED_BASE + off, v);
}

static void voice_stop(int v)
{
    __sceSasSetKeyOff(&g_sas, v);
    g_voice[v].on = g_voice[v].pending = 0;
    g_voice[v].pcm = NULL;
}
static void voice_start(int v, const C76Wave *w)    /* the key-on waits for the pitch, which picks the copy */
{
    voice_stop(v);
    g_voice[v].wave = *w;
    g_voice[v].pending = g_voice[v].on = 1;
}
static void key_on(int v, const Sample *s)
{
    const int flat = PSP_SAS_ADSR_CURVE_MODE_LINEAR_INCREASE, fall = PSP_SAS_ADSR_CURVE_MODE_LINEAR_DECREASE;
    const int rc = __sceSasSetVoicePCM(&g_sas, v, s->pcm, (int)s->count, s->loop_out);
    static unsigned refused;
    if (rc < 0 && refused < 16) { refused++; de_log("[snd] SetVoicePCM %08x (len %u loop %d)", (unsigned)rc, (unsigned)s->count, s->loop_out); }
    __sceSasSetADSRmode(&g_sas, v, PSP_SAS_ADSR_EVERYTHING, flat, fall, flat, fall);
    __sceSasSetADSR(&g_sas, v, PSP_SAS_ADSR_EVERYTHING, PSP_SAS_ENVELOPE_HEIGHT_MAX, 0, 0, PSP_SAS_ENVELOPE_HEIGHT_MAX);
    __sceSasSetSL(&g_sas, v, PSP_SAS_ENVELOPE_HEIGHT_MAX);
}
static void voice_set(int v, uint32_t freq, int left, int right)
{
    SasVoice *sv = &g_voice[v];
    if (!sv->on) return;
    int pitch = (int)(freq >> 3);                   /* freq * 88200 / 65536 Hz in SAS units of 44100 / 4096 */
    const int starting = sv->pending;
    if (starting) {
        const Sample *s = sample_get(&sv->wave, pitch <= 3400 ? 0 : pitch <= 6800 ? 1 : 2);
        if (!s) {
            static unsigned failed;
            if (failed < 16) { failed++; de_log("[snd] wave %06x..%06x not loaded", (unsigned)sv->wave.start, (unsigned)sv->wave.end); }
            sv->on = sv->pending = 0;
            return;
        }
        sv->pcm = s->pcm; sv->level = s->level; sv->pending = 0; sv->keyed = g_grain;
        key_on(v, s);
        if (g_logged_keys < 64) { g_logged_keys++; de_log("[snd] key-on v%d wave %06x len %u pitch %x vol %d %d", v, (unsigned)sv->wave.start, (unsigned)s->count, pitch, left, right); }
    }
    pitch >>= sv->level;
    if (pitch > PSP_SAS_PITCH_BASE) pitch = PSP_SAS_PITCH_BASE;
    if (pitch < PSP_SAS_PITCH_MIN) pitch = PSP_SAS_PITCH_MIN;
    __sceSasSetPitch(&g_sas, v, pitch);
    __sceSasSetVolume(&g_sas, v, left * 8, right * 8, 0, 0);   /* a negative volume inverts the phase */
    if (starting) {
        const int rc = __sceSasSetKeyOn(&g_sas, v);
        static unsigned refused;
        if (rc < 0 && refused < 16) { refused++; de_log("[snd] SetKeyOn %08x voice %d", (unsigned)rc, v); }
    }
}
static int voice_busy(int v)
{
    const SasVoice *sv = &g_voice[v];
    if (!sv->on) return 0;
    if (sv->pending || g_grain - sv->keyed < 2) return 1;
    return !PSP_SAS_GET_FLAG_AT(__sceSasGetEndFlag(&g_sas), v);
}

static int sound_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    unsigned clock = 0, buffer = 0;
    de_enter_game_dir();
    for (;;) {
        for (clock += GRAIN * C76_TICK_HZ; clock >= PSP_SAS_SAMPLE_RATE; clock -= PSP_SAS_SAMPLE_RATE) c76_tick();
        __sceSasCore(&g_sas, g_mix[buffer]);
        g_grain++;
        if (g_grain == 1 || g_grain == 16 || g_grain == 172) de_log("[snd] grain %u mixed", (unsigned)g_grain);
        sceAudioOutputPannedBlocking(g_channel, PSP_AUDIO_VOLUME_MAX, PSP_AUDIO_VOLUME_MAX, g_mix[buffer]);
        buffer ^= 1;
    }
    return 0;
}

int sound_sas_start(void)
{
    static const C76Host host = { shared_read16, shared_write16, voice_start, voice_set, voice_stop, voice_busy };
    size_t sprog_len = 0;
    g_sprog = rom_read("dc1sprog.6d", &sprog_len);
    if (!g_sprog || sprog_len < 0x40000) { de_log("[snd] dc1sprog.6d: %s", rom_error()); return -1; }
    build_mulaw_table();
    if (sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC) < 0 || sceUtilityLoadModule(PSP_MODULE_AV_SASCORE) < 0) { de_log("[snd] SAS modules failed to load"); return -2; }
    if (__sceSasInit(&g_sas, GRAIN, VOICES, PSP_SAS_OUTPUTMODE_STEREO, PSP_SAS_SAMPLE_RATE) < 0) { de_log("[snd] sceSasInit failed"); return -3; }
    g_channel = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, GRAIN, PSP_AUDIO_FORMAT_STEREO);
    if (g_channel < 0) { de_log("[snd] no audio channel"); return -4; }
    c76_init(g_sprog, &host);
    const SceUID th = sceKernelCreateThread("de_sound", sound_thread, 0x12, 0x4000, PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, NULL);
    if (th < 0) return -5;
    sceKernelStartThread(th, 0, NULL);
    de_log("[snd] driver running");
    return 0;
}
