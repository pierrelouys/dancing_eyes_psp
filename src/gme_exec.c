/* gme_exec.c - runs the graphics queue, normally ON THE MEDIA ENGINE (from the audio task's loop): no syscalls, no logging, no VFPU,
 * no floating point.  Built without -pg / instrumentation (Makefile).  Guest memory is only read.  @service gpu */
#include "gme.h"
#include "gpu.h"
#include "me-mist-easy.h"
#include <pspkernel.h>

#define SUB_MAX 14u                          /* see slot_depth */
#define FEED_EVERY 31u

/* one output stream (0 opaque, 1 semi-transparent).  Kept here, cached; GmeShared gets a copy only when the queue drains (publish). */
typedef struct { uint32_t used, nruns, key, count, claim; } Out;   /* key/count: the open run, runs[nruns - 1]; claim: next unclaimed line */

/* executor-private state: owned by whichever CPU runs the queue */
typedef struct {
    Out out[2];
    GeVertex *verts;
    uint32_t dropped, beat, on_me;
    uint8_t links[4096];                     /* links made into each table slot this frame; starts at 1 */
    uint32_t z;                              /* depth of the packet being drawn */
    uint32_t wb_nv, wb_ns;                   /* vertices already written back */
    uint32_t sxy[GME_OBJ_VERTS + 2];
    uint32_t dep[GME_OBJ_VERTS + 2];
} __attribute__((aligned(64))) Private;
static Private P;
_Static_assert(sizeof(Private) % 64 == 0, "private state must be whole cache lines");

void gme_private_invalidate(void) { sceKernelDcacheInvalidateRange(&P, sizeof P); }    /* main CPU only */

/* ---- output ------------------------------------------------------------------------------------------------------------------------ */
/* The lines [claim, end) hold nothing of this frame and every vertex taken is written before the line is used, so they can be created
 * in the cache without the RAM read a write miss costs.  What is left unwritten at the end of the last line lies past the vertex count. */
static inline void claim_lines(Out *o, const GeVertex *end)
{
    uint32_t a = o->claim;
    for (; a < (uint32_t)end; a += 64u) {
#if GME_CLAIM_LINES
        if (P.on_me) __asm__ volatile ("cache 0x18, 0(%0)" :: "r" (a) : "memory");
#endif
    }
    o->claim = a;
}

/* No uncached reads here: only the rare start of a new run writes to GmeShared. */
static GeVertex *out_take(uint32_t key, uint32_t n)
{
    const int semi = (key & GE_SEMI) != 0;
    Out *const o = &P.out[semi];
    const uint32_t at = o->used;
    if (at + n > (semi ? GME_SEMI_VERTS : GME_VERTS)) { P.dropped++; return 0; }
    if (o->nruns && o->key == key && o->count + n <= 30000u) o->count += n;
    else {
        GmeShared *s = GME_SH;
        GmeRun *const runs = semi ? s->sruns : s->runs;
        if (o->nruns >= (semi ? GME_SRUNS : GME_RUNS)) { P.dropped++; return 0; }
        if (o->nruns) ((volatile GmeRun *)runs)[o->nruns - 1u].count = o->count;          /* close the open run */
        volatile GmeRun *const r = &runs[o->nruns];
        r->key = key; r->first = at; r->count = n;
        o->nruns++; o->key = key; o->count = n;
    }
    o->used = at + n;
    GeVertex *const v = P.verts + (semi ? GME_VERTS : 0u) + at;
    claim_lines(o, v + n);
    return v;
}

static void write_back(const GeVertex *v, uint32_t n, int on_me)
{
    const uint32_t a = (uint32_t)v & ~63u, bytes = (((uint32_t)(v + n) + 63u) & ~63u) - a;
    if (on_me) meCoreDcacheWritebackRange((void *)a, bytes);
    else sceKernelDcacheWritebackRange((void *)a, bytes);
}
/* write back what was produced since the last time and hand the counts over: before the queue is reported empty, not after every command */
static void flush_output(int on_me)
{
    GmeShared *s = GME_SH;
    const uint32_t nv = P.out[0].used, ns = P.out[1].used;
    if (nv > P.wb_nv) { write_back(P.verts + P.wb_nv, nv - P.wb_nv, on_me); P.wb_nv = nv; }
    if (ns > P.wb_ns) { write_back(P.verts + GME_VERTS + P.wb_ns, ns - P.wb_ns, on_me); P.wb_ns = ns; }
    if (P.out[0].nruns) ((volatile GmeRun *)s->runs)[P.out[0].nruns - 1u].count = P.out[0].count;
    if (P.out[1].nruns) ((volatile GmeRun *)s->sruns)[P.out[1].nruns - 1u].count = P.out[1].count;
    s->nv = nv; s->ns = ns; s->nruns = P.out[0].nruns; s->nsruns = P.out[1].nruns; s->dropped = P.dropped;
    if (on_me) __asm__ volatile ("sync" ::: "memory");
}

/* ---- depth inside a table slot ----------------------------------------------------------------------------------------------------- */
/* The console prepends, so a packet linked LATER lies UNDER the earlier ones.  A slot spans 16 depth values; each link takes the next
 * lower one.  Counters start at 1, so anything linked into a slot also lies under the model polygons drawn at the slot's own depth. */
static uint32_t slot_depth(uint32_t slot)
{
    const uint32_t sub = P.links[slot];
    if (sub < SUB_MAX) P.links[slot] = (uint8_t)(sub + 1u);
    return (uint16_t)(gpu_z_from_slot(slot) - sub);
}

/* ---- primitives -------------------------------------------------------------------------------------------------------------------- */
/* one polygon: w = packet words from the command word, xy = its screen words already in GE form */
static void polygon(const uint32_t *w, const uint32_t xy[4], uint32_t key, uint32_t env, uint32_t z)
{
    const uint32_t cmd = w[0] >> 24, quad = (cmd >> 3) & 1u, tex = (cmd >> 2) & 1u, gouraud = (cmd >> 4) & 1u, raw = cmd & 1u;
    const uint32_t stride = 1u + tex + gouraud, corners = quad ? 4u : 3u;
    GeVertex *const t = out_take(key, quad ? 6u : 3u);
    if (!t) return;
    const uint32_t flat = 0xff000000u | ((tex && raw) ? 0x808080u : (w[0] & 0xffffffu));
    const uint32_t *const p = w + 1;
    uint32_t color[4], uv[4] = { 0, 0, 0, 0 };
    color[0] = flat;
    for (uint32_t i = 1; i < corners; i++) color[i] = (gouraud && !(tex && raw)) ? 0xff000000u | (p[i * stride - 1] & 0xffffffu) : flat;
    if (tex) {                                                       /* same half-texel inset as gpu_uv_fit */
        const uint32_t mx = (env >> 1) & 31u, my = (env >> 6) & 31u, ox = (env >> 11) & 31u, oy = (env >> 16) & 31u;
        int u[4], v[4], u0 = 255, v0 = 255, u1 = 0, v1 = 0;
        for (uint32_t i = 0; i < corners; i++) {
            const uint32_t c = p[i * stride + 1];
            uint32_t cu = c & 0xffu, cv = (c >> 8) & 0xffu;
            if (mx) cu = (cu & ~(mx * 8u)) | ((ox & mx) * 8u);
            if (my) cv = (cv & ~(my * 8u)) | ((oy & my) * 8u);
            u[i] = (int)cu; v[i] = (int)cv;
            u0 = u[i] < u0 ? u[i] : u0; u1 = u[i] > u1 ? u[i] : u1;
            v0 = v[i] < v0 ? v[i] : v0; v1 = v[i] > v1 ? v[i] : v1;
        }
        int ul = 0, vl = 0, uh = 0x7fff, vh = 0x7fff;
        if ((env & GME_ENV_LINEAR) && !(key & GE_HUD)) {
            ul = u0 * 16 + 8; uh = u1 * 16 + (((u1 - u0) & 1) ? 8 : -8); if (uh < ul) uh = ul;
            vl = v0 * 16 + 8; vh = v1 * 16 + (((v1 - v0) & 1) ? 8 : -8); if (vh < vl) vh = vl;
        }
        for (uint32_t i = 0; i < corners; i++) uv[i] = (uint32_t)gpu_uv_clamp(u[i] * 16, ul, uh) | (uint32_t)gpu_uv_clamp(v[i] * 16, vl, vh) << 16;
    }
    t[0] = (GeVertex){ uv[0], color[0], xy[0], z };
    t[1] = (GeVertex){ uv[1], color[1], xy[1], z };
    t[2] = (GeVertex){ uv[2], color[2], xy[2], z };
    if (quad) {
        t[3] = (GeVertex){ uv[1], color[1], xy[1], z };
        t[4] = (GeVertex){ uv[2], color[2], xy[2], z };
        t[5] = (GeVertex){ uv[3], color[3], xy[3], z };
    }
}

static inline uint32_t pack_xy(uint32_t xy) { return (uint32_t)(uint16_t)((int32_t)(xy << 21) >> 21) | (uint32_t)((int32_t)(xy << 5) >> 21) << 16; }

static void quad_rect(uint32_t key, uint32_t l, uint32_t r, uint32_t t, uint32_t b, uint32_t ul, uint32_t ur, uint32_t vt, uint32_t vb, uint32_t color, uint32_t z)
{
    GeVertex *o = out_take(key, 6);
    if (!o) return;
    o[0] = (GeVertex){ ul | vt, color, l | t, z }; o[1] = o[3] = (GeVertex){ ur | vt, color, r | t, z };
    o[2] = o[4] = (GeVertex){ ul | vb, color, l | b, z }; o[5] = (GeVertex){ ur | vb, color, r | b, z };
}

/* a UI or message quad (gpu_ui_family), textured, flat or raw, axis-aligned */
static inline uint32_t hud_flag(uint32_t cmd, uint32_t key, const uint32_t xy[4])
{
    if (!gpu_ui_family(key) || (cmd & 0x0cu) != 0x0cu || ((cmd & 0x10u) && !(cmd & 1u))) return 0;
    const int flat_edges = (xy[0] >> 16) == (xy[1] >> 16) && (xy[2] >> 16) == (xy[3] >> 16);
    const int upright = (uint16_t)xy[0] == (uint16_t)xy[2] && (uint16_t)xy[1] == (uint16_t)xy[3];
    return flat_edges && upright ? GE_HUD : 0u;
}

/* ---- model: transform, fade, polygon build ------------------------------------------------------------------------------------------ */
static inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

/* RTPS in integers (screen word and depth), as project_vertex of gte_vertex_pipeline_inl.h */
void gme_project(const GmeMatrix *m, const uint32_t *v, uint32_t *sxy, uint32_t *z)
{
    const int32_t x = (int16_t)v[0], y = (int32_t)v[0] >> 16, vz = (int16_t)v[1];
    const int16_t r11 = (int16_t)m->rot[0], r12 = (int16_t)(m->rot[0] >> 16), r13 = (int16_t)m->rot[1];
    const int16_t r21 = (int16_t)(m->rot[1] >> 16), r22 = (int16_t)m->rot[2], r23 = (int16_t)(m->rot[2] >> 16);
    const int16_t r31 = (int16_t)m->rot[3], r32 = (int16_t)(m->rot[3] >> 16), r33 = (int16_t)m->rot[4];
    const int32_t k1 = (int32_t)(((int64_t)(r11 * x) + (int64_t)(r12 * y) + (int64_t)(r13 * vz)) >> 12);
    const int32_t k2 = (int32_t)(((int64_t)(r21 * x) + (int64_t)(r22 * y) + (int64_t)(r23 * vz)) >> 12);
    const int32_t k3 = (int32_t)(((int64_t)(r31 * x) + (int64_t)(r32 * y) + (int64_t)(r33 * vz)) >> 12);
    const int32_t ir1 = clampi((int32_t)((uint32_t)m->tr[0] + (uint32_t)k1), -0x8000, 0x7fff);
    const int32_t ir2 = clampi((int32_t)((uint32_t)m->tr[1] + (uint32_t)k2), -0x8000, 0x7fff);
    const uint32_t sz = (uint32_t)clampi((int32_t)((uint32_t)m->tr[2] + (uint32_t)k3), 0, 0xffff);
    uint32_t n = 0x1ffffu;
    if (m->h < sz * 2u) {
        const uint32_t num = m->h << 16, q = num / sz, r = num - q * sz;
        n = q + ((r * 2u) >= sz);
        if (n > 0x1ffffu) n = 0x1ffffu;
    }
    /* the sum in 64 bits: n * ir passes 2^31 for a vertex far to one side, and wrapping would put it on the opposite screen edge */
    const int32_t px = clampi((int32_t)(((int64_t)(int32_t)n * ir1 + m->ofx) >> 16), -0x400, 0x3ff);
    const int32_t py = clampi((int32_t)(((int64_t)(int32_t)n * ir2 + m->ofy) >> 16), -0x400, 0x3ff);
    *sxy = ((uint32_t)py << 16) | ((uint32_t)px & 0xffffu);
    *z = sz;
}

static inline int32_t sat16(int32_t v) { return clampi(v, -0x8000, 0x7fff); }

static void transform(const GmeObject *o, void (*feed)(void))
{
    for (uint32_t i = 0; i < o->nv; i++) {
        gme_project(&o->a, o->va + 2 * i, &P.sxy[i], &P.dep[i]);
        if (feed && !(i & FEED_EVERY)) feed();
    }
    /* project the second set and INTPL (screen x, y, depth) towards the first pass's values by ir0 / 4096 */
    for (uint32_t i = 0; i < o->nfade; i++) {
        uint32_t xy, z;
        gme_project(&o->b, o->vb + 2 * i, &xy, &z);
        const int32_t i0 = o->fade == GME_FADE_TABLE ? (int16_t)((int32_t)o->table[i] << 4) : (int16_t)(o->ramp_ir0 + (int32_t)(2 * i));
        const int32_t ir[3] = { (int16_t)xy, (int32_t)xy >> 16, (int16_t)z };
        const int32_t fc[3] = { (int16_t)P.sxy[i], (int32_t)P.sxy[i] >> 16, (int16_t)P.dep[i] };
        int32_t r[3];
        for (int c = 0; c < 3; c++) r[c] = sat16(ir[c] + (int32_t)(((int64_t)sat16(fc[c] - ir[c]) * i0) >> 12));
        P.sxy[i] = (uint32_t)(uint16_t)r[0] | (uint32_t)r[1] << 16;
        P.dep[i] = (P.dep[i] & 0xffff0000u) | (uint16_t)r[2];
        if (feed && !(i & FEED_EVERY)) feed();
    }
}

static inline int32_t nclip_area(uint32_t a, uint32_t b, uint32_t c)
{
    const int32_t x0 = (int16_t)a, y0 = (int32_t)a >> 16, x1 = (int16_t)b, y1 = (int32_t)b >> 16, x2 = (int16_t)c, y2 = (int32_t)c >> 16;
    return (int32_t)((uint32_t)(x1 - x0) * (uint32_t)(y2 - y0) - (uint32_t)(x2 - x0) * (uint32_t)(y1 - y0));
}

/* Model record: u8 count[8] at +44..+51, 40-byte primitive records from +124 with four packed vertex numbers in the word at +4.
 * The packet chain (word 0 = next) holds this frame's 52-byte body at +4 + frame * 52; its screen words stay untouched. */
static void build(const GmeObject *o, uint32_t env, void (*feed)(void))
{
    static const struct { uint8_t count_at, corners, words; } kinds[8] = {
        { 44, 3, 1 }, { 45, 3, 2 }, { 46, 3, 2 }, { 47, 3, 3 }, { 48, 4, 1 }, { 49, 4, 2 }, { 50, 4, 2 }, { 51, 4, 3 },
    };
    const uint8_t *const model = o->model;
    const uint32_t *packet = o->packet;
    const uint32_t body = o->frame * 52u + 4u;
    const uint32_t *record = (const uint32_t *)(model + 124);
    const uint32_t slot_arg = o->fixed_slot ? o->slot_arg << 2 : o->slot_arg;
    const uint32_t window = (env >> 1) & 0x3ffu;
    uint32_t done = 0;
    for (int k = 0; k < 8; k++) {
        const int quad = kinds[k].corners == 4;
        for (uint32_t n = model[kinds[k].count_at]; n != 0; n--, record += 10) {
            if (feed && !(++done & FEED_EVERY)) feed();
            const uint32_t w = record[1];
            const uint32_t i0 = w & 0xffu, i1 = (w >> 8) & 0xffu, i2 = (w >> 16) & 0xffu, i3 = w >> 24;
            const uint32_t *const prim = (const uint32_t *)((const uint8_t *)packet + body);
            packet = (const uint32_t *)(uintptr_t)packet[0];
            const uint32_t s0 = P.sxy[i0], s1 = P.sxy[i1], s2 = P.sxy[i2], s3 = quad ? P.sxy[i3] : 0;
            int x_inside = ((s0 & 0xffff) < 640) | ((s1 & 0xffff) < 640) | ((s2 & 0xffff) < 640);
            int y_inside = (s0 < 0xf00000u) | (s1 < 0xf00000u) | (s2 < 0xf00000u);
            if (quad) { x_inside |= (s3 & 0xffff) < 640; y_inside |= s3 < 0xf00000u; }
            if (!(x_inside && y_inside && (nclip_area(s2, s1, s0) > 0 || (quad && nclip_area(s2, s3, s1) > 0)))) continue;
            uint32_t at;
            if (!o->fixed_slot) {
                if (!quad) {
                    at = ((P.dep[i0] + P.dep[i1] + 2u * P.dep[i2]) >> 3) + slot_arg;
                    if ((int32_t)at <= 0) continue;
                } else {
                    const uint32_t d = (P.dep[i1] + P.dep[i2]) >> 2;
                    if ((int32_t)d <= 0) continue;
                    at = d + slot_arg;
                }
                at = ((int32_t)(at - 16344u) <= 0) ? (at & 0x3ffcu) : 16344u;
            } else {
                uint32_t d;
                if (quad) d = (P.dep[i0] + P.dep[i3]) >> 2;
                else if (k == 2) d = (P.dep[i0] >> 3) + (P.dep[i1] >> 3) + (P.dep[i2] >> 2);
                else d = ((P.dep[i0] >> 1) + (P.dep[i1] >> 1) + P.dep[i2]) >> 2;
                if ((int32_t)d <= 0) continue;
                at = slot_arg;
            }
            const uint32_t *const pw = prim + 1;                          /* command word of the packet */
            const uint32_t cmd = pw[0] >> 24;
            const uint32_t tex = (cmd >> 2) & 1u, semi = (cmd >> 1) & 1u, stride = kinds[k].words;
            uint32_t key = semi ? GE_SEMI | o->abr << GE_ABR_SHIFT : 0;
            if (tex) {
                const uint32_t tp = pw[2 + stride] >> 16;
                uint32_t mode = (tp >> 7) & 3u; if (mode == 3u) mode = 2u;
                if (semi) key = GE_SEMI | ((tp >> 5) & 3u) << GE_ABR_SHIFT;
                key |= GE_TEXTURED | mode << GE_MODE_SHIFT | (tp & 15u) << GE_PX_SHIFT | (((tp >> 4) & 1u) | (((tp >> 11) & 1u) << 1)) << GE_PY_SHIFT;
                if (mode != 2u) key |= (pw[2] >> 16) << GE_CLUT_SHIFT;
            }
            const uint32_t xy[4] = { s0, s1, s2, s3 };
            uint32_t z = gpu_z_from_slot(at >> 2);
            if (semi || window) {                                          /* drawn as a linked packet: takes its own depth in the slot */
                const uint32_t off = (o->frame << 14) + at;
                z = off < 0x8000u ? slot_depth((off & 0x3fffu) >> 2) : 0x7fffu;
            }
            polygon(pw, xy, key, env, z);
        }
    }
}

/* drop the ME's stale copies of what a model job reads.  The ME never writes these lines, so a plain invalidate is safe. */
static void job_invalidate(const uint32_t *w)
{
    if (w[1] > GME_DCACHE || w[3] > GME_DCACHE || w[5] > GME_DCACHE) { meCoreDcacheWritebackInvalidateAll(); return; }
    for (int i = 0; i < 6; i += 2) meCoreDcacheInvalidateRange((void *)w[i], w[i + 1]);
}

/* ---- dispatch ------------------------------------------------------------------------------------------------------------------------ */
void gme_exec(const GmeCmd *c, void (*feed)(void))
{
    GmeShared *s = GME_SH;
    const int on_me = feed != 0;
    P.on_me = (uint32_t)on_me;
    s->op = c->op; s->stage = 1;
    if (c->z & GME_Z_SET) P.z = slot_depth(c->z & 0xfffu);
    else if (c->z == GME_Z_BG) P.z = 0x7fffu;
    const uint32_t *const w = c->w;
    switch (c->op) {
    case GME_NEWFRAME:
        for (int i = 0; i < 4096; i++) P.links[i] = 1;
        P.wb_nv = P.wb_ns = 0;
        P.verts = (GeVertex *)s->verts;
        for (int q = 0; q < 2; q++) P.out[q] = (Out){ 0, 0, 0, 0, (uint32_t)(P.verts + (q ? GME_VERTS : 0u)) };
        P.dropped = 0;
        break;
    case GME_POLY: {
        const uint32_t cmd = w[0] >> 24, stride = 1u + ((cmd >> 2) & 1u) + ((cmd >> 4) & 1u), corners = (cmd & 8u) ? 4u : 3u;
        uint32_t xy[4] = { 0, 0, 0, 0 };
        for (uint32_t i = 0; i < corners; i++) xy[i] = pack_xy(w[1 + i * stride]);
        polygon(w, xy, c->key | hud_flag(cmd, c->key, xy), c->env, P.z);
        break; }
    case GME_RECT: {                        /* w: x, y, u, v, width, height, colour */
        const int x = (int)w[0], y = (int)w[1], u = (int)w[2], v = (int)w[3], rw = (int)w[4], rh = (int)w[5];
        const int ui = gpu_ui_family(c->key) != 0;
        int ul = u * 16, uh = (u + rw) * 16, vl = v * 16, vh = (v + rh) * 16;
        if (!ui && (c->env & GME_ENV_LINEAR)) {                /* stretched art: half-texel inset against seams */
            if (rw > 0) { ul += 8; if (!(rw & 1)) uh -= 8; }
            if (rh > 0) { vl += 8; if (!(rh & 1)) vh -= 8; }
        }
        quad_rect(c->key | (ui ? GE_HUD : 0u), (uint16_t)x, (uint16_t)(x + rw), (uint32_t)(uint16_t)y << 16, (uint32_t)(uint16_t)(y + rh) << 16,
                  (uint32_t)ul, (uint32_t)uh, (uint32_t)vl << 16, (uint32_t)vh << 16, w[6], P.z);
        break; }
    case GME_LINE: {                        /* w: rgb0, xy0, rgb1, xy1 */
        GeVertex *o = out_take(c->key, 2);
        if (o) {
            o[0] = (GeVertex){ 0, 0xff000000u | (w[0] & 0xffffffu), pack_xy(w[1]), P.z };
            o[1] = (GeVertex){ 0, 0xff000000u | (w[2] & 0xffffffu), pack_xy(w[3]), P.z };
        }
        break; }
    case GME_FILL:                          /* w: left, right, top, bottom (GE packed), colour */
        quad_rect(c->key, w[0], w[1], w[2], w[3], 0, 0, 0, 0, w[4], 0);
        break;
    case GME_MODEL: {
        if (on_me) job_invalidate(w);                                  /* the game thread wrote these ranges back */
        const GmeObject *const o = (const GmeObject *)(uintptr_t)w[0];
        s->ptr0 = (uint32_t)o->model; s->ptr1 = (uint32_t)o->packet;
        s->stage = 2; transform(o, feed);
        s->stage = 3; build(o, c->env, feed);
        break; }
    default: break;
    }
    s->stage = 4;
    if (!on_me) flush_output(0);
    s->beat = ++P.beat;
    s->stage = 0;
}

int gme_run_one(void (*feed)(void))
{
    GmeShared *s = GME_SH;
    const uint32_t t = s->tail;
    if (t == s->head) return 0;
    /* the command through the cache: one 64-byte line read instead of a bus access per word (the game thread wrote it uncached) */
    const GmeCmd *const c = &gme_shared_mem.cmd[t & (GME_SLOTS - 1u)];
    meCoreDcacheInvalidateRange((void *)c, sizeof *c);
    gme_exec(c, feed);
    if (s->head == t + 1u) flush_output(1);
    s->tail = t + 1u;
    __asm__ volatile ("sync" ::: "memory");
    return 1;
}
