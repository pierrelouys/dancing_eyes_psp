/* snd_engine.c - see snd_engine.h.  Voices read the raw 8-bit wave ROM bytes from the cache and decode them while mixing: any pitch,
 * no decimated copies.  A wave that is not cached is requested from the main CPU; its voice starts when the bytes arrive. */
#include "snd_engine.h"
#include "c76.h"

#define WAVE_ROM_SIZE 0x400000u
#define ENTRIES       128
#define NOISE_WAVE    (-1)
#define SND_GAIN_Q12     (2u << 12)          /* output gain when nothing is being limited: +6 dB */
#define SND_CEILING_Q12  (32767u << 12)

enum { E_FREE, E_PENDING, E_READY };
typedef struct { uint32_t at, len, off, size, used; uint8_t state; } Entry;
typedef struct {
    uint32_t pos, frac, step, len;
    int32_t  loop, left, right;
    int16_t  entry;
    uint16_t lfsr;
    uint8_t  on, mulaw;
} MixVoice;
typedef struct {
    MixVoice voice[C76_VOICES];
    Entry    entry[ENTRIES];
    int16_t  mulaw[256];
    volatile SndMail *mail;
    volatile uint16_t *shared;
    uint8_t *cache;
    uint32_t cache_bytes, head, clock, tick_clock;
    int      loading;                       /* entry the request in flight fills, -1 = none */
    void   (*pump)(void);
    uint32_t gain;                           /* limiter gain now, Q12 */
} Engine;

/* reached through a pointer with a cache line of its own, as c76_ptr: the ME writes it */
static struct { Engine *p; } __attribute__((aligned(64))) g_snd;
#define E (g_snd.p)

#define ALIGN64(x) (((x) + 63u) & ~63u)
size_t snd_engine_bytes(uint32_t cache_bytes) { return ALIGN64(c76_state_bytes()) + ALIGN64(sizeof(Engine)) + cache_bytes; }

static inline void pump(void) { if (E->pump) E->pump(); }

/* ---- wave cache: a ring allocator that steps over waves still in use ---- */
static int in_use(int e)
{
    if (e == E->loading) return 1;
    for (int v = 0; v < C76_VOICES; v++) if (E->voice[v].on && E->voice[v].entry == e) return 1;
    return 0;
}
static void drop(int e) { if (E->entry[e].state == E_READY) E->mail->evictions++; E->entry[e].state = E_FREE; }

static int cache_get(uint32_t at, uint32_t len)
{
    for (int i = 0; i < ENTRIES; i++) {
        Entry *c = &E->entry[i];
        if (c->state != E_FREE && c->at == at && c->len == len) { c->used = E->clock; return i; }
    }
    const uint32_t size = ALIGN64(len);
    if (size > E->cache_bytes) return -1;
    uint32_t start = E->head;
    for (int tries = 0; tries < 2 * ENTRIES; tries++) {
        if (start + size > E->cache_bytes) start = 0;
        int blocker = -1;
        for (int i = 0; i < ENTRIES && blocker < 0; i++) {
            const Entry *c = &E->entry[i];
            if (c->state != E_FREE && c->off < start + size && start < c->off + c->size && in_use(i)) blocker = i;
        }
        if (blocker >= 0) { start = E->entry[blocker].off + E->entry[blocker].size; continue; }
        int slot = -1, oldest = -1;
        for (int i = 0; i < ENTRIES; i++) {
            Entry *c = &E->entry[i];
            if (c->state != E_FREE && c->off < start + size && start < c->off + c->size) drop(i);
            if (c->state == E_FREE) { if (slot < 0) slot = i; }
            else if (!in_use(i) && (oldest < 0 || c->used < E->entry[oldest].used)) oldest = i;
        }
        if (slot < 0) { if (oldest < 0) return -1; drop(oldest); slot = oldest; }
        E->entry[slot] = (Entry){ at, len, start, size, E->clock, E_PENDING };
        E->head = start + size;
        return slot;
    }
    return -1;
}

/* take a delivered wave out of the staging buffer, then ask for the next one a voice is waiting for */
static void cache_service(void)
{
    volatile SndMail *m = E->mail;
    if (E->loading >= 0) {
        if (m->ack_seq != m->req_seq) return;
        Entry *c = &E->entry[E->loading];
        if (m->ack_ok) {
            const volatile uint8_t *from = (const volatile uint8_t *)(uintptr_t)m->staging;    /* uncached */
            uint8_t *to = E->cache + c->off;
            for (uint32_t i = 0; i < c->len; i += 4u) {
                *(uint32_t *)(to + i) = *(const volatile uint32_t *)(from + i);
                if (!(i & 0xfcu)) pump();
            }
            c->state = E_READY;
            m->loads++;
        } else {
            for (int v = 0; v < C76_VOICES; v++) if (E->voice[v].entry == E->loading) E->voice[v].on = 0;
            c->state = E_FREE;
            m->rejected++;
        }
        E->loading = -1;
    }
    for (int v = 0; v < C76_VOICES; v++) {
        const MixVoice *x = &E->voice[v];
        if (!x->on || x->entry < 0 || E->entry[x->entry].state != E_PENDING) continue;
        E->loading = x->entry;
        m->req_at = E->entry[x->entry].at;
        m->req_len = E->entry[x->entry].len;
        __asm__ volatile("sync" ::: "memory");
        m->req_seq = m->req_seq + 1;
        return;
    }
}

/* ---- C76Host ---- */
static uint16_t host_read16(uint32_t off) { pump(); return off < 0x500u ? E->shared[off >> 1] : 0; }
static void host_write16(uint32_t off, uint16_t v) { if (off < 0x500u) E->shared[off >> 1] = v; }
static void host_start(int v, const C76Wave *w)
{
    MixVoice *x = &E->voice[v];
    x->on = 0; x->pos = x->frac = x->step = 0; x->left = x->right = 0;
    if (w->flags & C76_W_NOISE) { x->entry = NOISE_WAVE; x->lfsr = 0x1234; x->len = 0; x->loop = -1; x->on = 1; return; }
    const uint32_t at = w->start & (WAVE_ROM_SIZE - 1);
    const uint32_t len = w->end - w->start + 1;
    if (w->end < w->start || len > SND_STAGE_BYTES || len > WAVE_ROM_SIZE - at) { E->mail->rejected++; return; }
    const int e = cache_get(at, len);
    if (e < 0) { E->mail->rejected++; return; }
    x->entry = (int16_t)e; x->len = len; x->mulaw = (w->flags & C76_W_MULAW) != 0;
    x->loop = w->loop >= 0 && (uint32_t)w->loop < len ? w->loop : -1;
    x->on = 1;
}
static void host_set(int v, uint32_t freq, int left, int right)
{
    MixVoice *x = &E->voice[v];
    x->step = freq * 2u;                    /* source rate freq * 88200 / 65536, 16.16 per 44100 Hz output sample */
    x->left = left; x->right = right;       /* -255..255; a negative volume inverts the phase */
    pump();
}
static void host_stop(int v) { E->voice[v].on = 0; }
static int  host_busy(int v) { return E->voice[v].on; }

void snd_engine_init(void *mem, uint32_t cache_bytes, const uint8_t *sprog, volatile SndMail *mail, void (*pump_fn)(void))
{
    const uint32_t state = ALIGN64(c76_state_bytes()), all = state + ALIGN64(sizeof(Engine));
    uint32_t *w = (uint32_t *)mem;
    for (uint32_t i = 0; i < all / 4u; i++) w[i] = 0;
    E = (Engine *)((uint8_t *)mem + state);
    E->mail = mail;
    E->shared = (volatile uint16_t *)(uintptr_t)mail->shared;
    E->cache = (uint8_t *)mem + all;
    E->cache_bytes = cache_bytes;
    E->loading = -1;
    E->pump = pump_fn;
    E->gain = SND_GAIN_Q12;
    unsigned base = 0;
    for (int i = 0; i < 128; i++) { E->mulaw[i] = (int16_t)(base << 5); base += i < 16 ? 1 : i < 24 ? 2 : i < 48 ? 4 : i < 100 ? 8 : 16; }
    for (int i = 128; i < 256; i++) E->mulaw[i] = (int16_t)(~E->mulaw[i - 128] & 0xffe0);
    static const C76Host host = { host_read16, host_write16, host_start, host_set, host_stop, host_busy };
    c76_state_attach(mem);
    c76_init(sprog, &host);
}

static inline int decode(uint8_t b, int mulaw) { return mulaw ? E->mulaw[b] : (int8_t)b * 256; }

uint32_t snd_engine_frame(void)
{
    E->tick_clock += C76_TICK_HZ;
    if (E->tick_clock >= SND_RATE) { E->tick_clock -= SND_RATE; E->clock++; c76_tick(); cache_service(); }
    int left = 0, right = 0;
    for (int v = 0; v < C76_VOICES; v++) {
        MixVoice *x = &E->voice[v];
        if (!x->on) continue;
        int s;
        if (x->entry == NOISE_WAVE) {
            for (x->frac += x->step; x->frac >= 0x10000u; x->frac -= 0x10000u) x->lfsr = (uint16_t)((x->lfsr >> 1) ^ (-(x->lfsr & 1) & 0xfff6));
            s = (int16_t)x->lfsr;
        } else {
            const Entry *c = &E->entry[x->entry];
            if (c->state != E_READY) { E->mail->late_frames++; continue; }
            const uint8_t *d = E->cache + c->off;
            uint32_t next = x->pos + 1u;
            if (next >= x->len) next = x->loop >= 0 ? (uint32_t)x->loop : x->pos;
            const int a = decode(d[x->pos], x->mulaw), b = decode(d[next], x->mulaw);
            s = a + (((b - a) * (int)(x->frac >> 2)) >> 14);
            x->frac += x->step;
            x->pos += x->frac >> 16;
            x->frac &= 0xffffu;
            if (x->pos >= x->len) {
                if (x->loop >= 0) x->pos = (uint32_t)x->loop + (x->pos - x->len) % (x->len - (uint32_t)x->loop);
                else x->on = 0;
            }
        }
        left  += (s * x->left) >> 9;
        right += (s * x->right) >> 9;
    }
    /* Output level.  The voice mix is quiet for a handheld (measured over the game's own tracks: median RMS about -19 dBFS) and yet its
     * peaks pass full scale (up to +8 dB), so it is amplified through a limiter rather than multiplied and clipped: one gain for both
     * sides (the stereo image stays), pulled down at once when a sample would not fit, recovering over about 0.1 s. */
    E->gain += (SND_GAIN_Q12 - E->gain + 4095u) >> 12;
    const uint32_t al = (uint32_t)(left < 0 ? -left : left), ar = (uint32_t)(right < 0 ? -right : right), peak = al > ar ? al : ar;
    if (peak * E->gain > SND_CEILING_Q12) E->gain = SND_CEILING_Q12 / peak;
    left  = (left  * (int)E->gain) >> 12;
    right = (right * (int)E->gain) >> 12;
    return (uint16_t)left | (uint32_t)(uint16_t)right << 16;
}
