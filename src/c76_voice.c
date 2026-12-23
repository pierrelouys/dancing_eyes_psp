/* c76_voice.c - per-voice synthesis parameters (behaviour of BIOS e2af..ed96, rewritten in C): event queue, volume envelope,
 * pitch envelope, glide, vibrato, pan. All volume math is in attenuation steps and converted once at the end, so a voice costs
 * a few table lookups per 1/120 s. Sample playback is the host's job. */
#include <string.h>
#include "c76.h"
#include "c76_tables.h"

enum { ENV_NONE, ENV_UP, ENV_DOWN, ENV_HOLD };
typedef struct {
    C76Event q[8]; uint8_t rd, wr;
    int active;
    uint16_t wave, param, tune, cur, pitch;            /* pitch: target in 1/256 semitones */
    C76Wave  info;
    uint8_t  vol, pan, venv, penv, gate, lfo, porta, ptype, pvar, offset;
    int      env_state; uint16_t level, rate, env_table, env_pos; uint8_t target, gate_count;
    uint16_t p_pos, p_loop, p_val; uint8_t p_rate, p_depth, p_frac, p_prev; int16_t p_out;
    uint8_t  l_wave, l_delay, l_speed_t, l_depth_t, l_phase; uint16_t l_speed, l_depth, l_rs, l_rd; int16_t l_out;
    uint8_t  att[4];                                    /* 0 front right, 1 front left, 2 rear right, 3 rear left */
} Voice;
typedef struct { Voice v[C76_VOICES]; uint16_t noise; } __attribute__((aligned(64))) VoiceState;
static VoiceState g_main_voices = { .noise = 0x1234 };
static struct { VoiceState *p; } __attribute__((aligned(64))) g_vs = { &g_main_voices };
#define g_v     (g_vs.p->v)
#define g_noise (g_vs.p->noise)
size_t c76_voice_state_bytes(void) { return sizeof(VoiceState); }
void c76_voice_attach(void *mem) { g_vs.p = (VoiceState *)mem; g_noise = 0x1234; }

void c76_voice_reset(void)
{
    memset(g_v, 0, sizeof g_v);
    for (int i = 0; i < C76_VOICES; i++) g_v[i].wave = 0xffff;
}
void c76_voice_event(int v, const C76Event *e) { g_v[v].q[g_v[v].wr++ & 7] = *e; }
void c76_voice_drop_events(int v) { g_v[v].rd = g_v[v].wr; }

static void stop(int i) { g_v[i].active = 0; g_v[i].env_state = ENV_NONE; c76_host.voice_stop(i); }

void c76_voice_end(int i, int ignore_release)
{
    Voice *v = &g_v[i];
    if (v->venv && !(ignore_release & 0x7f)) v->gate_count = 1;
    else if (v->info.loop >= 0) stop(i);
}

/* ---- wave table entry ---- */
static void load_wave(Voice *v, uint16_t n)
{
    const uint16_t p = c76_d16((uint16_t)(c76_d16(2) + 2u * n));
    v->wave = n;
    v->tune = c76_d16(p);
    const uint32_t bank = (uint32_t)(c76_d16((uint16_t)(p + 2)) & 0xff) << 16;
    const uint8_t flags = c76_d8((uint16_t)(p + 4));
    const uint32_t start = bank | c76_d16((uint16_t)(p + 6));
    uint32_t end = bank | c76_d16((uint16_t)(p + 8));
    if (end < start) end += 0x10000;
    v->info.start = start; v->info.end = end; v->info.flags = flags; v->info.loop = -1;
    if (flags & 0x02) {
        uint32_t loop = (end & 0xff0000) | c76_d16((uint16_t)(p + 10));
        if (loop > end) loop -= 0x10000;
        if (loop >= start) v->info.loop = (int32_t)(loop - start);
    }
}

/* ---- volume envelope: a stream of {rate, target attenuation}; 0xfe holds until release, 0xff ends, 0,n switches ---- */
static void env_next(int i)
{
    Voice *v = &g_v[i];
    for (int guard = 0; guard < 16; guard++) {
        uint8_t b = c76_d8(v->env_pos);
        if (b == 0) {
            const uint8_t n = c76_d8((uint16_t)(v->env_pos + 1));
            v->env_pos = c76_d16((uint16_t)(v->env_table + 2u * n));
            continue;
        }
        if (b == 0xfe) { v->env_pos++; v->env_state = ENV_HOLD; return; }
        if (b == 0xff) { stop(i); return; }
        const uint8_t target = c76_d8((uint16_t)(v->env_pos + 1));
        v->env_pos += 2;
        v->target = target;
        if (target == (v->level >> 8)) continue;
        v->rate = c76_rate[b & 0x7f];
        v->env_state = target > (v->level >> 8) ? ENV_UP : ENV_DOWN;
        return;
    }
    v->env_state = ENV_HOLD;
}
static void env_release(int i)                          /* skip to the part after the 0xfe marker */
{
    Voice *v = &g_v[i];
    for (int guard = 0; guard < 64; guard++) {
        const uint8_t b = c76_d8(v->env_pos);
        if (b == 0) { v->env_pos += 2; continue; }
        v->env_pos++;
        if (b == 0xff) { stop(i); return; }
        if (b == 0xfe) { v->level = (uint16_t)(v->target << 8 | 0x80); env_next(i); return; }
        v->env_pos++;
    }
    stop(i);
}
static void env_tick(int i)
{
    Voice *v = &g_v[i];
    if (v->env_state == ENV_NONE) return;
    if (v->env_state != ENV_HOLD) {
        const int32_t x = v->env_state == ENV_UP ? (int32_t)v->level + v->rate : (int32_t)v->level - v->rate;
        const int reached = x < 0 || x > 0xffff || (v->env_state == ENV_UP ? (x >> 8) >= v->target : (x >> 8) <= v->target);
        if (reached) { v->level = (uint16_t)(v->target << 8 | 0x80); env_next(i); return; }
        v->level = (uint16_t)x;
    }
    if (v->gate_count && !--v->gate_count) env_release(i);
}

/* ---- pitch envelope ---- */
static void penv_tick(Voice *v)
{
    if (!v->penv) return;
    const unsigned f = v->p_frac + v->p_rate;
    v->p_frac = (uint8_t)f;
    if (f > 0xff) { v->p_prev = c76_d8(v->p_pos); v->p_pos++; }
    const uint8_t next = c76_d8(v->p_pos);
    if (next < 0xf0) v->p_val = (uint16_t)((next - v->p_prev) * v->p_frac + (v->p_prev << 8));
    else if (next == 0xfe) { v->p_frac = 0; v->p_pos = v->p_loop; return; }
    else if (next == 0xfd) { v->p_rate = c76_d8((uint16_t)(v->p_pos + 1)); v->p_pos = v->p_loop = (uint16_t)(v->p_pos + 3); return; }
    else { v->p_val = (uint16_t)(v->p_prev << 8); v->penv = 0; }
    const int d = (int)v->p_val - 0x6400;
    const int m = (int)((((uint32_t)(d < 0 ? -d : d) >> 1) * v->p_depth) >> 8);
    v->p_out = (int16_t)(d < 0 ? -m : m);
}

/* ---- vibrato ---- */
static uint8_t noise8(void) { g_noise = (uint16_t)(g_noise * 25173 + 13849); return (uint8_t)(g_noise >> 8); }
static void slide(uint16_t *cur, uint8_t target, uint16_t step)
{
    const int t = target << 8;
    if ((*cur >> 8) == target) return;
    int x = *cur;
    if (x < t) { x += step; if (x > t) x = t; } else { x -= step; if (x < t) x = t; }
    *cur = (uint16_t)x;
}
static void lfo_tick(Voice *v)
{
    if (!v->lfo) return;
    if (v->l_delay) { v->l_delay--; return; }
    slide(&v->l_speed, v->l_speed_t, v->l_rs);
    slide(&v->l_depth, v->l_depth_t, v->l_rd);
    const uint8_t speed = (uint8_t)(v->l_speed >> 8);
    int out;
    if (v->l_wave < 12) {
        const unsigned i = v->l_wave * 16u + (v->l_phase >> 5);
        const uint8_t d = c76_lfo[2 * i + 1];
        const int h = (((d & 0x7f) << 1) * ((v->l_phase & 0x1f) << 3)) >> 8;
        out = (int8_t)(c76_lfo[2 * i] + ((d & 0x80) ? -h : h));
        v->l_phase = (uint8_t)(v->l_phase + speed);
    } else if (v->l_wave == 12) { v->l_phase = (uint8_t)(v->l_phase + speed); out = (int8_t)v->l_phase; }
    else {                                              /* random shapes: sample and hold */
        if (++v->l_phase < speed) return;
        v->l_phase = 0; out = (int8_t)noise8();
    }
    const int m = ((out < 0 ? -out : out) * (v->l_depth >> 8)) >> 2;
    v->l_out = (int16_t)(out < 0 ? -m : m);
}

/* ---- pan ---- */
static uint8_t sat(int x) { return (uint8_t)(x > 255 ? 255 : x); }
static void pan_surround(Voice *v, uint8_t a)
{
    const uint8_t t = (uint8_t)(a + 0x20), x = c76_pan[(t & 0x3f) ^ 0x3f], y = c76_pan[t & 0x3f];
    static const uint8_t first[4] = { 0, 2, 3, 1 }, second[4] = { 1, 0, 2, 3 };
    memset(v->att, 0xff, 4);
    v->att[first[t >> 6]] = x; v->att[second[t >> 6]] = y;
}
static void pan_law(Voice *v, uint8_t pan, uint8_t fade)
{
    if (!c76_pan_law) {
        const int p = (int8_t)pan, f = (int8_t)fade;
        int c[4] = { 0, 0, 0, 0 };
        if (p >= 0) c[1] = c[3] = (p << 2) & 0xff; else c[0] = c[2] = (~p << 2) & 0xff;
        if (f >= 0) { c[3] += (f << 2) & 0xff; c[2] += (f << 2) & 0xff; } else { c[1] += (~f << 2) & 0xff; c[0] += (~f << 2) & 0xff; }
        for (int i = 0; i < 4; i++) v->att[i] = sat(c[i]);
    } else {
        const unsigned i = ((uint8_t)(pan + 0x3f) >> 1) & 0x3f, j = ((uint8_t)(fade + 0x3f) >> 1) & 0x3f;
        const int a = c76_pan[i], b = c76_pan[i ^ 0x3f], n = c76_pan[j], f = c76_pan[j ^ 0x3f];
        v->att[1] = sat(a + f); v->att[3] = sat(a + n); v->att[0] = sat(b + f); v->att[2] = sat(b + n);
    }
}
static void pan_tick(Voice *v)
{
    const uint8_t t = v->ptype;
    if (t == 0x7f) pan_surround(v, v->pan);
    else if (t == 0x7d) pan_surround(v, c76_rd8((uint16_t)(0x4100 + 2 * v->pan)));
    else if (t >= 0x40 && t < 0x7c) { const uint16_t x = c76_rd16((uint16_t)(0x4100 + 2 * v->pan)); pan_law(v, (uint8_t)(x >> 8), (uint8_t)x); }
    else if (t == 0x7c || t == 0x7e) {                  /* moving pan: held at the first position of its table (approximation) */
        const uint16_t p = c76_d16((uint16_t)(c76_d16(8) + 2u * (uint8_t)(v->pan - 1)));
        pan_law(v, c76_d8((uint16_t)(p + 1)), 0);
    } else pan_law(v, v->pan, t);
}

/* ---- note start ---- */
static void start_note(int i)
{
    Voice *v = &g_v[i];
    if (v->penv) {
        const uint16_t p = c76_d16((uint16_t)(c76_d16(4) + 2u * (v->penv - 1)));
        v->p_rate = c76_d8(p); v->p_depth = c76_d8((uint16_t)(p + 1)); v->p_frac = 0;
        v->p_loop = (uint16_t)(p + 2); v->p_prev = c76_d8(v->p_loop); v->p_pos = (uint16_t)(p + 3);
    }
    v->p_out = 0; v->l_out = 0;
    if (v->venv) {
        v->env_table = (uint16_t)(c76_d16(6) + 2u * (v->venv - 1));
        v->env_pos = c76_d16(v->env_table);
        v->gate_count = v->gate;
        if (!(c76_d8(v->env_pos) & 0x80)) v->level = 0xffff;
        v->active = 1;
        env_next(i);
    } else { v->level = 0; v->env_state = ENV_NONE; v->gate_count = 0; }
    if (v->lfo) {
        const uint16_t p = (uint16_t)(c76_d16(10) + 8u * (v->lfo - 1));
        v->l_wave = c76_d8(p); v->l_delay = c76_d8((uint16_t)(p + 1)); v->l_phase = 0;
        v->l_speed = (uint16_t)(c76_d8((uint16_t)(p + 2)) << 8); v->l_depth = (uint16_t)(c76_d8((uint16_t)(p + 3)) << 8);
        v->l_speed_t = c76_d8((uint16_t)(p + 4)); v->l_depth_t = c76_d8((uint16_t)(p + 5));
        v->l_rs = c76_rate[c76_d8((uint16_t)(p + 6)) & 0x7f]; v->l_rd = c76_rate[c76_d8((uint16_t)(p + 7)) & 0x7f];
    }
    pan_tick(v);
    c76_host.voice_start(i, &v->info);
}

static void handle_event(int i, const C76Event *e)
{
    Voice *v = &g_v[i];
    const uint16_t r = e->rec;
    v->param = e->param;
    const int cls = e->cls & 0x7f;
    if (cls == 0 && e->key == 0x7f) {                   /* rest: release */
        if (v->venv) v->gate_count = 1; else stop(i);
        return;
    }
    v->vol = c76_rd8((uint16_t)(r + 2)); v->pan = c76_rd8((uint16_t)(r + 3)); v->pitch = c76_rd16((uint16_t)(r + 4));
    int direct_wave = -1;
    if (cls == 0) {
        if (e->key & 0x80) direct_wave = e->key & 0x7f;
        else v->pitch = (uint16_t)((v->pitch & 0x00ff) | e->key << 8);
    } else if (cls == 1) v->vol = e->key;
    else if (cls == 3) { c76_wr8((uint16_t)(r + 0x0e), 0x7f); v->pan = e->key; }
    v->offset = c76_rd8((uint16_t)(r + 0x0a));
    const uint8_t transpose = c76_rd8((uint16_t)(r + 0x0b));
    if (direct_wave >= 0) load_wave(v, (uint16_t)direct_wave);
    else {
        const uint16_t n = c76_rd16(r);
        if (n & 0x8000) { c76_wr16(r, n & 0x7fff); load_wave(v, n & 0x7fff); }
        else if (n != v->wave) load_wave(v, n);
    }
    v->venv = c76_rd8((uint16_t)(r + 6)); v->penv = c76_rd8((uint16_t)(r + 7)); v->gate = c76_rd8((uint16_t)(r + 9));
    v->lfo = c76_rd8((uint16_t)(r + 0x0c)); v->porta = c76_rd8((uint16_t)(r + 0x0d));
    v->ptype = c76_rd8((uint16_t)(r + 0x0e)); v->pvar = c76_rd8((uint16_t)(r + 0x0f));
    v->pitch = (uint16_t)(v->pitch + (transpose << 8));
    v->active = 1;
    if (!(e->cls & 0x80)) {
        const uint32_t start = v->info.start;
        v->info.start += v->offset;
        start_note(i);
        v->info.start = start;
    }
}

static void voice_update(int i)
{
    Voice *v = &g_v[i];
    if (!c76_host.voice_busy(i)) { v->active = 0; return; }
    if (v->pvar) v->pitch = c76_rd16((uint16_t)(0x4100 + 2 * v->pvar));
    env_tick(i);
    if (!v->active) return;
    penv_tick(v);
    if (!v->porta) v->cur = v->pitch;
    else if (v->cur != v->pitch) {                      /* glide, faster the further away */
        const int d = (int16_t)(v->pitch - v->cur), hi = d >> 8;
        int x = v->cur + (((hi >= 0 ? hi + 1 : hi - 1) * v->porta) >> 1);
        if ((d > 0 && x > v->pitch) || (d < 0 && x < v->pitch)) x = v->pitch;
        v->cur = (uint16_t)x;
    }
    lfo_tick(v);
    const uint16_t p = (uint16_t)(v->cur + v->p_out + v->l_out + v->tune);
    unsigned s = p >> 8;
    if (s > 106) s = 106;
    const uint32_t freq = c76_freq[s] + (((uint32_t)(c76_freq[s + 1] - c76_freq[s]) * (p & 0xff)) >> 8);
    if ((v->ptype >= 0x40 && v->ptype < 0x80)) pan_tick(v);
    const int base = sat((v->level >> 8) + v->vol + c76_rd8(v->param));
    int lin[4];
    for (int k = 0; k < 4; k++) lin[k] = c76_atten[sat(base + v->att[k])];
    int left = lin[1] > lin[3] ? lin[1] : lin[3], right = lin[0] > lin[2] ? lin[0] : lin[2];   /* rear pair folded into stereo */
    if (v->info.flags & C76_W_PHASE_R) right = -right;
    c76_host.voice_set(i, freq, left, right);
}

void c76_voices_tick(void)
{
    for (int i = 0; i < C76_VOICES; i++) {
        Voice *v = &g_v[i];
        if ((uint8_t)(v->wr - v->rd) > 8) v->rd = (uint8_t)(v->wr - 8);
        if (v->rd != v->wr && (int16_t)(v->q[v->rd & 7].time - c76_time) <= 0) {
            C76Event e = v->q[v->rd++ & 7];
            while (v->rd != v->wr && (int16_t)(v->q[v->rd & 7].time - c76_time) < 0) e = v->q[v->rd++ & 7];
            handle_event(i, &e);
        }
        if (v->active) voice_update(i);
    }
}
