/* gte_native.c - game routines that used the GTE, reimplemented as native engine code (no cop2 trap runs for them any more).
 * Each routine's ENTRY in the ROM image is patched to `j hook; nop` (kernel_traps.c native_entries, guest_call.S GUEST_HOOK), so the guest
 * code that called it now calls this C function with the same arguments.  Pointers are real host pointers (the image is relocated).
 * The GTE register file stays VFPU-resident (gte_regs_vfpu.h): a routine leaves the registers the original left behind
 * (rotation/translation/colour control words, last vector, MAC/IR, FLAG), because later still-trapped GTE code may read them.
 * Matrix products use the exact integer kernel of gte_matrix_vfpu_inl.h; every result is bit-identical to the original instruction sequence.
 * @service gte */
#include <stdint.h>
#include "gpu.h"
#include "gme.h"
#include "de_log.h"
#include "gte_matrix_vfpu_inl.h"
#include "gte_regs_vfpu.h"

#define F_IR1 (1u << 24)                         /* FLAG bit of IR1 saturation; IR2 / IR3 are the next bits down */

/* 3x3 matrix of the game: int16 m[3][3] row-major, then a pad halfword, then int32 trans[3] at byte 20 */
typedef struct { int16_t m[3][3]; int16_t pad; int32_t trans[3]; } GameMatrix;

/* ---- control-register setters ------------------------------------------------------------------------------------------------------- */

/* @native gte:80073af8   SetRotMatrix(m): the five packed rotation words -> RT */
void gte_native_set_rotation_matrix(const uint32_t *m)
{
    gw(R_CRT0, m[0]); gw(R_CRT1, m[1]); gw(R_CRT2, m[2]); gw(R_CRT3, m[3]); gw(R_CRT4, m[4]);
}

/* @native gte:80073b28   SetLightMatrix(m): five packed words -> LLM */
void gte_native_set_light_matrix(const uint32_t *m)
{
    gw(R_CL0, m[0]); gw(R_CL1, m[1]); gw(R_CL2, m[2]); gw(R_CL3, m[3]); gw(R_CL4, m[4]);
}

/* @native gte:80073b58   SetColorMatrix(m): five packed words -> LCM */
void gte_native_set_color_matrix(const uint32_t *m)
{
    gw(R_CLC0, m[0]); gw(R_CLC1, m[1]); gw(R_CLC2, m[2]); gw(R_CLC3, m[3]); gw(R_CLC4, m[4]);
}

/* @native gte:80073b88   SetTransMatrix(m): the translation words (byte 20) -> TR */
void gte_native_set_translation(const uint32_t *m)
{
    gw(R_CTRX, m[5]); gw(R_CTRY, m[6]); gw(R_CTRZ, m[7]);
}

/* @native gte:80074e00   SetBackColor(r, g, b): 12-bit fixed point (value * 16) -> RBK GBK BBK */
void gte_native_set_back_color(int32_t r, int32_t g, int32_t b)
{
    gw(R_CRBK, (uint32_t)r << 4); gw(R_CGBK, (uint32_t)g << 4); gw(R_CBBK, (uint32_t)b << 4);
}

/* ---- matrix products ---------------------------------------------------------------------------------------------------------------- */

/* One MVMVA (rotation matrix * vector, sf = 1, no translation, lm = 0): MAC = floor(P / 4096), IR = MAC saturated to int16.  Returns the FLAG
 * bits the command raises; the caller decides whether this was the last command (only the last one leaves its FLAG, MAC and IR behind). */
static inline __attribute__((always_inline)) uint32_t rotate_vector(const int32_t v[3], int32_t mac[3], int32_t ir[3])
{
    gte_mv_products p;
    gte_matrix_vector_inl(GTE_VM_ROTATION, v[0], v[1], v[2], &p);
    uint32_t fl = 0;
    for (int i = 0; i < 3; i++) {
        int32_t k = p.k[i];
        mac[i] = k;
        if (k > 0x7fff) { fl |= F_IR1 >> i; k = 0x7fff; } else if (k < -0x8000) { fl |= F_IR1 >> i; k = -0x8000; }
        ir[i] = k;
    }
    return fl;
}

/* leave the registers of the last MVMVA behind */
static inline __attribute__((always_inline)) void publish_last_vector(const uint32_t vxy, const uint32_t vz, const int32_t mac[3], const int32_t ir[3], uint32_t fl)
{
    gw(R_VXY0, vxy); gw(R_VZ0, vz);
    gw(R_MAC1, (uint32_t)mac[0]); gw(R_MAC2, (uint32_t)mac[1]); gw(R_MAC3, (uint32_t)mac[2]);
    gw(R_IR1, (uint32_t)ir[0]); gw(R_IR2, (uint32_t)ir[1]); gw(R_IR3, (uint32_t)ir[2]);
    if (fl & 0x7f87e000u) fl |= 0x80000000u;
    gw(R_CFLAG, fl);
}

/* column c of a game matrix as a GTE input vector */
static inline __attribute__((always_inline)) void column(const int16_t *m, const int c, int32_t v[3])
{
    v[0] = m[c]; v[1] = m[3 + c]; v[2] = m[6 + c];
}

/* RT * src.rot -> dst.rot (rows packed back as halfwords; the last word is the full IR3 of column 2, as the original's swc2).  Shared body of
 * both products; `ir` receives the three result columns, `last_*` describe the final MVMVA (column 2) for the register state. */
static inline __attribute__((always_inline)) void multiply_rotation(const GameMatrix *src, int32_t ir[3][3], int32_t mac2[3], uint32_t *fl2)
{
    int32_t v[3], mac[3];
    for (int c = 0; c < 3; c++) {
        column(&src->m[0][0], c, v);
        const uint32_t fl = rotate_vector(v, mac, ir[c]);
        if (c == 2) { *fl2 = fl; mac2[0] = mac[0]; mac2[1] = mac[1]; mac2[2] = mac[2]; }
    }
}

static inline __attribute__((always_inline)) void store_rotation(GameMatrix *dst, const int32_t ir[3][3])
{
    dst->m[0][0] = (int16_t)ir[0][0]; dst->m[0][1] = (int16_t)ir[1][0]; dst->m[0][2] = (int16_t)ir[2][0];
    dst->m[1][0] = (int16_t)ir[0][1]; dst->m[1][1] = (int16_t)ir[1][1]; dst->m[1][2] = (int16_t)ir[2][1];
    dst->m[2][0] = (int16_t)ir[0][2]; dst->m[2][1] = (int16_t)ir[1][2];
    *(int32_t *)&dst->m[2][2] = ir[2][2];                       /* word at byte 16: m22 + pad, written as the whole IR3 register */
}

/* @native gte:8007315c   MulRotMatrix(src, dst): dst.rot = RT * src.rot, RT = the rotation matrix currently in the GTE.  Returns dst. */
GameMatrix *gte_native_mul_rotation_by_current(const GameMatrix *src, GameMatrix *dst)
{
    gte_matrix_sync_inl(GTE_VM_ROTATION, gr(R_CRT0), gr(R_CRT1), gr(R_CRT2), gr(R_CRT3), gr(R_CRT4));
    const uint32_t w4 = ((const uint32_t *)src)[4];                   /* VZ0 of the last column, loaded as a whole word like the original */
    const uint32_t vxy = (uint16_t)src->m[0][2] | ((uint32_t)(uint16_t)src->m[1][2] << 16);
    int32_t ir[3][3], mac[3]; uint32_t fl;
    multiply_rotation(src, ir, mac, &fl);
    store_rotation(dst, ir);
    publish_last_vector(vxy, w4, mac, ir[2], fl);
    return dst;
}

/* CompMatrix on the integer ALU: k = floor(row . v / 4096) from a 64-bit sum, the value the split VFPU kernel computes, without building the
 * split matrix or passing anything through memory.  No other code relies on this call leaving the VFPU rotation slot loaded: every user of the
 * slot syncs it from the control registers first. */
static inline __attribute__((always_inline, no_instrument_function)) int32_t compose_row(int32_t a0, int32_t a1, int32_t a2, int32_t v0, int32_t v1, int32_t v2)
{
    const int32_t k = (int32_t)(((int64_t)(a0 * v0) + (int64_t)(a1 * v1) + (int64_t)(a2 * v2)) >> 12);
    return k > 0x7fff ? 0x7fff : k < -0x8000 ? -0x8000 : k;
}

/* @native gte:80072ef0   CompMatrix(a, b, out): out.rot = a.rot * b.rot, out.trans = a.rot * b.trans(low 16 bits of each) + a.trans.  RT = a.rot afterwards.  Returns out. */
GameMatrix *gte_native_compose_matrix(const GameMatrix *a, const GameMatrix *b, GameMatrix *out)
{
    const uint32_t *aw = (const uint32_t *)a;
    gw(R_CRT0, aw[0]); gw(R_CRT1, aw[1]); gw(R_CRT2, aw[2]); gw(R_CRT3, aw[3]); gw(R_CRT4, aw[4]);
    const int32_t at0 = a->trans[0], at1 = a->trans[1], at2 = a->trans[2];
    const int32_t t0 = (int16_t)b->trans[0], t1 = (int16_t)b->trans[1], t2 = (int16_t)b->trans[2];
    const int32_t a00 = a->m[0][0], a01 = a->m[0][1], a02 = a->m[0][2];
    const int32_t a10 = a->m[1][0], a11 = a->m[1][1], a12 = a->m[1][2];
    const int32_t a20 = a->m[2][0], a21 = a->m[2][1], a22 = a->m[2][2];

    int32_t ir[3][3];                                         /* ir[column][row], all inputs read before `out` is written */
    for (int c = 0; c < 3; c++) {
        const int32_t x = b->m[0][c], y = b->m[1][c], z = b->m[2][c];
        ir[c][0] = compose_row(a00, a01, a02, x, y, z);
        ir[c][1] = compose_row(a10, a11, a12, x, y, z);
        ir[c][2] = compose_row(a20, a21, a22, x, y, z);
    }
    const int32_t tx = compose_row(a00, a01, a02, t0, t1, t2), ty = compose_row(a10, a11, a12, t0, t1, t2), tz = compose_row(a20, a21, a22, t0, t1, t2);

    store_rotation(out, ir);
    out->trans[0] = tx + at0; out->trans[1] = ty + at1; out->trans[2] = tz + at2;   /* added to the saturated value, without further saturation */
    return out;
}

/* ---- vertex transform loops ----------------------------------------------------------------------------------------------------------- */
#include "gte_fast.h"
#include "reloc_apply.h"
#include "gte_vertex_pipeline_inl.h"
#include "gte_vertex_float_inl.h"
#include "gte_light_pipeline_inl.h"

#define CMD_RTPS 0x4a180001u
#define CMD_RTPT 0x4a280030u
#define CMD_INTPL 0x4a980011u

static inline __attribute__((always_inline)) void load_vertex_triple(const uint32_t *p)      /* lwc2 d0..d5 */
{
    gw(R_VXY0, p[0]); gw(R_VZ0, p[1]); gw(R_VXY1, p[2]); gw(R_VZ1, p[3]); gw(R_VXY2, p[4]); gw(R_VZ2, p[5]);
}
static inline __attribute__((always_inline)) void load_vertex(const uint32_t *p) { gw(R_VXY0, p[0]); gw(R_VZ0, p[1]); }
static inline __attribute__((always_inline)) uint32_t sext16(uint32_t v) { return (uint32_t)(int32_t)(int16_t)v; }

/* TransformVertexTriples, ProjectFade*, BoxOutsideScreen and CompMatrix do not publish the GTE data registers or FLAG the originals left behind.
 * Every live guest routine that uses the GTE is native (tools/gtecov.py summary: TO CONVERT 0), and each native reader of those registers runs
 * its own command or loads them first; the packet builders read SXY straight after a ProjectTriangleVisible call (all 8 call sites).
 * Control registers, which persist as settings, are still written.  A new reader of leftover state must restore the publishing. */

/* ---- model drawing on the Media Engine --------------------------------------------------------------------------------------------- */
/* The per-object draw function (0x80015d44) calls transform, then optionally one project-and-fade pass, then one polygon builder; only the
 * builder reads what the first two produce.  So each call here just records its part of one job: matrices, a copy of the vertices and of
 * the fade table, and the packet chain.  The builder call queues it.  Control registers, which persist as settings, are still set here. */
#define OBJECT_WORST (sizeof(GmeObject) + GME_OBJ_VERTS * (8u + 8u + 2u) + 4u * 64u)
static GmeObject *g_object;
static const uint32_t *g_object_depth;

static void matrix_snapshot(GmeMatrix *m)
{
    m->rot[0] = gr(R_CRT0); m->rot[1] = gr(R_CRT1); m->rot[2] = gr(R_CRT2); m->rot[3] = gr(R_CRT3); m->rot[4] = gr(R_CRT4);
    m->tr[0] = (int32_t)gr(R_CTRX); m->tr[1] = (int32_t)gr(R_CTRY); m->tr[2] = (int32_t)gr(R_CTRZ);
    m->ofx = (int32_t)gr(R_COFX); m->ofy = (int32_t)gr(R_COFY); m->h = gr(R_CH) & 0xffffu;
}
/* ---- handing a job's data to the Media Engine ---------------------------------------------------------------------------------------
 * Inline cache instructions instead of the sceKernelDcache* system calls. */
#define HANDOFF static inline __attribute__((always_inline, no_instrument_function))
HANDOFF void line_write_back(uint32_t a) { __asm__ volatile ("cache 0x1a, 0(%0)\n cache 0x1a, 0(%0)" :: "r" (a) : "memory"); }
HANDOFF void line_claim(const void *p) { __asm__ volatile ("cache 0x18, 0(%0)" :: "r" (p) : "memory"); }
HANDOFF void write_back_span(uintptr_t from, uintptr_t to)
{
    for (uint32_t a = (uint32_t)from & ~63u; a < (uint32_t)to; a += 64u) line_write_back(a);
}
/* Copy into job-arena memory and leave it in RAM.  `d` is 64-byte aligned and the arena rounds every block up to whole lines, so each line
 * belongs to this copy: it is created in the cache (no RAM read), filled and written back.  What lies past `n` in the last line is unused. */
HANDOFF void snapshot_words(uint32_t *d, const uint32_t *s, uint32_t n)
{
    for (; n >= 16u; n -= 16u, d += 16, s += 16) {
        line_claim(d);
        for (int i = 0; i < 16; i += 4) {
            const uint32_t w0 = s[i], w1 = s[i + 1], w2 = s[i + 2], w3 = s[i + 3];
            d[i] = w0; d[i + 1] = w1; d[i + 2] = w2; d[i + 3] = w3;
        }
        line_write_back((uint32_t)(uintptr_t)d);
    }
    if (n) {
        line_claim(d);
        for (uint32_t i = 0; i < n; i++) d[i] = s[i];
        line_write_back((uint32_t)(uintptr_t)d);
    }
}

/* @native gte:80067800   TransformVertexTriples(src, szOut, count): `count` vertices rounded up to groups of three */
void gte_native_transform_vertex_triples(const uint32_t *src, uint32_t *sz_out, int32_t count)
{
    if (count <= 0) return;
    uint32_t total = (((uint32_t)count + 2u) / 3u) * 3u;
    if (total > GME_OBJ_VERTS) total = GME_OBJ_VERTS;
    gme_arena_reserve(OBJECT_WORST);                         /* so nothing recycles the arena before the builder queues the job */
    GmeObject *const o = gme_arena(sizeof *o);
    uint32_t *const va = gme_arena(total * 8u);
    matrix_snapshot(&o->a);
    snapshot_words(va, src, total * 2u);
    o->va = va; o->nv = total; o->nfade = 0; o->fade = GME_FADE_NONE;
    g_object = o; g_object_depth = sz_out;
}

static void fade_pass(const uint32_t *src, const int16_t *out, int32_t count, const int16_t *table, int32_t ir0, uint32_t mode)
{
    GmeObject *const o = g_object;
    if (count <= 0) return;
    if (!o || (const uint32_t *)out != g_object_depth) { static int told; if (!told++) de_log("[gme] fade pass without its transform: skipped"); return; }
    uint32_t n = (uint32_t)count;
    if (n > GME_OBJ_VERTS) n = GME_OBJ_VERTS;
    matrix_snapshot(&o->b);
    uint32_t *const vb = gme_arena(n * 8u);
    snapshot_words(vb, src, n * 2u);
    o->vb = vb;
    if (mode == GME_FADE_TABLE) {
        int16_t *const t = gme_arena(n * 2u);
        for (uint32_t i = 0; i < n; i++) t[i] = table[i];
        write_back_span((uintptr_t)t, (uintptr_t)(t + n));
        o->table = t;
    }
    o->nfade = n; o->fade = mode; o->ramp_ir0 = ir0;
    /* the original leaves FC = the last vertex's first-pass result */
    uint32_t sxy, z;
    gme_project(&o->a, o->va + 2u * (n - 1u < o->nv ? n - 1u : o->nv - 1u), &sxy, &z);
    gw(R_CRFC, (uint32_t)(int32_t)(int16_t)sxy); gw(R_CGFC, (uint32_t)((int32_t)sxy >> 16)); gw(R_CBFC, (uint32_t)(int32_t)(int16_t)z);
}

/* @native gte:80067874   ProjectFadeByTable(src, out, count, fadeTable): per vertex IR0 = fadeTable[i] << 4 */
void gte_native_project_fade_by_table(const uint32_t *src, int16_t *out, int32_t count, const int16_t *fade_table)
{
    fade_pass(src, out, count, fade_table, 0, GME_FADE_TABLE);
}

/* @native gte:8006791c   ProjectFadeRamp(src, out, count, start): per vertex IR0 = (4096 - start) + 2 * i */
void gte_native_project_fade_ramp(const uint32_t *src, int16_t *out, int32_t count, int32_t start)
{
    fade_pass(src, out, count, 0, 4096 - start, GME_FADE_RAMP);
}

/* ---- vertex lighting loops (destination colour buffer = the pointer stored at guest 0x8021e890) ---------------------------------------- */
#include "loader.h"
#include "de_log.h"
#include <pspkernel.h>

#define CMD_NCCS 0x4b08041bu
#define CMD_NCCT 0x4b18043fu
#define CMD_DPCS 0x4a780010u

static inline __attribute__((always_inline)) uint32_t *light_destination(void)
{
    return (uint32_t *)(uintptr_t)*(const uint32_t *)(uintptr_t)loader_guest_to_host(0x8021e890u);
}
static inline __attribute__((always_inline)) void load_normal_color(const uint32_t *p)        /* lwc2 d0,d1 (normal) + d6 (colour) */
{
    gw(R_VXY0, p[0]); gw(R_VZ0, p[1]); gw(R_RGBC, p[2]);
}


/* The game ADDS the light word's top byte (the record colour's top byte) to the packet command byte, so every lit word keeps its RGBC code byte. */

/* @native gte:80067a98   LightColors(src, count): NCCS per 12-byte record (normal xy, normal z, colour) -> light destination, one word each */
void gte_native_light_colors(const uint32_t *src, int32_t count)
{
    uint32_t *dst = light_destination();
    light_setup();
    uint32_t ring[3] = { gr(R_RGB0), gr(R_RGB1), gr(R_RGB2) };
    light_state st = { {0, 0, 0}, 0 };
    const int32_t total = count > 0 ? count : 1;         /* the original is a do-while */
    const int32_t bulk = total > 3 ? total - 3 : 0;      /* the last three stay in the RGB FIFO: exact */
    const uint32_t *p = src + 3 * bulk;
    for (int32_t i = bulk; i < total; i++, p += 3) {
        const uint32_t lit = light_vertex(p[0], p[1], p[2], i == total - 1, &st);
        dst[i] = lit;
        ring[0] = ring[1]; ring[1] = ring[2]; ring[2] = lit;
    }
    light_fast_setup();
    light_fast_run(src, dst, bulk);
    gw(R_VXY0, p[0]); gw(R_VZ0, p[1]); gw(R_RGBC, p[2]);
    gw(R_RGB0, ring[0]); gw(R_RGB1, ring[1]); gw(R_RGB2, ring[2]);
    light_publish_state(&st);
}

/* @native gte:80067ae0   LightColorsDepthFaded(src, count, fade): as LightColors, but per record with fade[i] <= 240 the lit colour is then
 * depth-cued (DPCS) towards the colour already in the destination, by fade[i] / 256; records with a larger fade are skipped (destination untouched).
 * Per channel (c = lit, o = old, d = o - c, i0 = sext16(fade << 4)): MAC = ((d * i0) >> 8) + 16 c, result = clamp(MAC >> 4, 0..255) - the exact DPCS arithmetic. */
void gte_native_light_colors_depth_faded(const uint32_t *src, int32_t count, const int16_t *fade)
{
    if (count <= 0) return;
    int32_t last = -1;
    for (int32_t i = count - 1; i >= 0; i--) if (fade[i] <= 240) { last = i; break; }
    if (last < 0) return;                                /* nothing processed: the original leaves every register alone */
    uint32_t *dst = light_destination();
    light_setup();
    uint32_t ring[3] = { gr(R_RGB0), gr(R_RGB1), gr(R_RGB2) };
    light_state unused_state;
    int32_t last_mac[3] = {0, 0, 0}, last_fc[3] = {0, 0, 0}, last_i0 = 0;
    uint32_t last_flags = 0, last_lit = 0;
    const uint32_t exact_last = light_vertex(src[3 * last], src[3 * last + 1], src[3 * last + 2], 0, &unused_state);
    light_fast_setup();
    for (int32_t i = 0; i <= last; i++) {
        const int32_t f = fade[i];
        if (f > 240) continue;
        const uint32_t lit = i == last ? exact_last : light_fast(src + 3 * i, src[3 * i + 2]);
        const uint32_t old = dst[i];
        const int32_t i0 = (int16_t)(f << 4);
        uint32_t out = lit & 0xff000000u;
        int32_t mac[3], fc[3];
        uint32_t fl = 0;
        for (int c = 0; c < 3; c++) {
            const int32_t lc = (int32_t)((lit >> (8 * c)) & 255u), oc = (int32_t)((old >> (8 * c)) & 255u);
            mac[c] = (((oc - lc) * i0) >> 8) + 16 * lc;
            fc[c] = oc << 4;
            const int32_t q = gv_clamp(mac[c] >> 4, 0, 255);
            out |= (uint32_t)q << (8 * c);
            if (i == last) {
                if (mac[c] != gv_clamp(mac[c], -0x8000, 0x7fff)) fl |= GV_F_IR1 >> c;
                if (q != (mac[c] >> 4)) fl |= (1u << 21) >> c;
            }
        }
        dst[i] = out;
        ring[0] = ring[2]; ring[1] = lit; ring[2] = out;
        if (i == last) {
            for (int c = 0; c < 3; c++) { last_mac[c] = mac[c]; last_fc[c] = fc[c]; }
            last_i0 = i0; last_flags = fl; last_lit = lit;
        }
    }
    const uint32_t *lp = src + 3 * last;
    gw(R_VXY0, lp[0]); gw(R_VZ0, lp[1]); gw(R_RGBC, last_lit);
    gw(R_RGB0, ring[0]); gw(R_RGB1, ring[1]); gw(R_RGB2, ring[2]);
    gw(R_IR0, (uint32_t)last_i0);
    gw(R_CRFC, (uint32_t)last_fc[0]); gw(R_CGFC, (uint32_t)last_fc[1]); gw(R_CBFC, (uint32_t)last_fc[2]);
    gw(R_MAC1, (uint32_t)last_mac[0]); gw(R_MAC2, (uint32_t)last_mac[1]); gw(R_MAC3, (uint32_t)last_mac[2]);
    gw(R_IR1, (uint32_t)gv_clamp(last_mac[0], -0x8000, 0x7fff)); gw(R_IR2, (uint32_t)gv_clamp(last_mac[1], -0x8000, 0x7fff));
    gw(R_IR3, (uint32_t)gv_clamp(last_mac[2], -0x8000, 0x7fff));
    if (last_flags & 0x7f87e000u) last_flags |= 0x80000000u;
    gw(R_CFLAG, last_flags);
}

/* @native gte:80067c1c   LightColorsKeyed(src, count, key, replacement): NCCS per record, where a record whose colour word (low 24 bits) equals
 * `key` is lit with `replacement` as its colour instead. */
void gte_native_light_colors_keyed(const uint32_t *src, int32_t count, uint32_t key, uint32_t replacement)
{
    uint32_t *dst = light_destination();
    key &= 0xffffffu;
    light_setup();
    uint32_t ring[3] = { gr(R_RGB0), gr(R_RGB1), gr(R_RGB2) };
    light_state st = { {0, 0, 0}, 0 };
    int32_t rem = count > 0 ? count : 1;
    const uint32_t *p = src;
    do {
        const uint32_t col = p[2] & 0xffffffu, rgbc = col == key ? replacement : col;
        const uint32_t lit = rem == 1 ? light_vertex(p[0], p[1], rgbc, 1, &st) : light_vertex(p[0], p[1], rgbc, 0, &st);
        p += 3;
        *dst++ = lit;
        if (rem <= 3) { ring[0] = ring[1]; ring[1] = ring[2]; ring[2] = lit; }
    } while (--rem > 0);
    const uint32_t ncol = p[2] & 0xffffffu;
    gw(R_VXY0, p[0]); gw(R_VZ0, p[1]); gw(R_RGBC, ncol == key ? replacement : ncol);
    gw(R_RGB0, ring[0]); gw(R_RGB1, ring[1]); gw(R_RGB2, ring[2]);
    light_publish_state(&st);
}

/* @native gte:80067ca4   LightColorTriples(src, count, color): NCCT over groups of three normals (36 bytes: 3 x {xy, z} with a 4-byte gap),
 * colour fixed; the three results go to the light destination, three words per group. */
void gte_native_light_color_triples(const uint32_t *src, int32_t count, uint32_t color)
{
    uint32_t *dst = light_destination();
    light_setup();
    light_state st = { {0, 0, 0}, 0 };
    uint32_t group_flags = 0, lit[3] = {0, 0, 0};
    int32_t rem = count;
    do {
        const int final_group = rem <= 3;
        for (int j = 0; j < 3; j++) {
            if (final_group) { lit[j] = light_vertex(src[3 * j], src[3 * j + 1], color, 1, &st); group_flags |= st.fl; }
            else lit[j] = light_vertex(src[3 * j], src[3 * j + 1], color, 0, &st);
            dst[j] = lit[j];
        }
        src += 9; dst += 3; rem -= 3;
    } while (rem > 0);
    gw(R_VXY0, src[0]); gw(R_VZ0, src[1]); gw(R_VXY1, src[3]); gw(R_VZ1, src[4]); gw(R_VXY2, src[6]); gw(R_VZ2, src[7]);
    gw(R_RGBC, color);
    gw(R_RGB0, lit[0]); gw(R_RGB1, lit[1]); gw(R_RGB2, lit[2]);
    st.fl = group_flags;
    light_publish_state(&st);
}

/* @native gte:80067d14   LightColorsTinted(src, count, tint): NCCS per record, then each result byte R,G,B is scaled by tint[0..2] / 256
 * (unsigned 16-bit factors, saturating at 255); the code byte is kept. */
void gte_native_light_colors_tinted(const uint32_t *src, uint32_t count, const uint16_t *tint)
{
    uint32_t *dst = light_destination();
    if (count == 0) return;
    light_setup();
    uint32_t ring[3] = { gr(R_RGB0), gr(R_RGB1), gr(R_RGB2) };
    light_state st = { {0, 0, 0}, 0 };
    /* last three: exact (they stay in the RGB FIFO); the rest in float */
    const uint32_t bulk = count > 3 ? count - 3 : 0;
    uint32_t exact[3] = {0, 0, 0};
    const uint32_t *p = src + 3 * bulk;
    for (uint32_t i = bulk; i < count; i++, p += 3) {
        exact[i - bulk] = light_vertex(p[0], p[1], p[2], i == count - 1, &st);
        ring[0] = ring[1]; ring[1] = ring[2]; ring[2] = exact[i - bulk];
    }
    light_fast_setup();
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t lit = i >= bulk ? exact[i - bulk] : light_fast(src + 3 * i, src[3 * i + 2]);
        uint32_t out = lit & 0xff000000u;
        for (int c = 0; c < 3; c++) {
            uint32_t v = (((lit >> (8 * c)) & 0xffu) * tint[c]) >> 8;
            if (v >= 256) v = 255;
            out |= v << (8 * c);
        }
        dst[i] = out;
    }
    gw(R_VXY0, p[0]); gw(R_VZ0, p[1]); gw(R_RGBC, p[2]);
    gw(R_RGB0, ring[0]); gw(R_RGB1, ring[1]); gw(R_RGB2, ring[2]);
    light_publish_state(&st);
}

/* @native gte:800675c0   BoxOutsideScreen(v): projects the 9 vertices of a bounding box (72 bytes, RTPT x3, SXY1..SXY2 of the first group and all three
 * of the others = 8 points) and returns 1 when every point lies beyond the same screen edge (x < 0, x >= 640, y < 0 or y >= 240), else 0. */
int gte_native_box_outside_screen(const uint32_t *v)
{
    uint32_t sxy[9], zs[9];
    float_setup_load();
    for (int i = 5; i < 9; i++) float_transform(v + 2 * i, &sxy[i], &zs[i]);
    /* Vertex 0 takes no part in the test.  Vertices 5..8 are done; 1..4 are only transformed while the box can still be outside. */
    int all_left = 1, all_right = 1, all_above = 1, all_below = 1;
#define BOX_TEST(i) do { const int32_t x = (int16_t)sxy[i], y = (int32_t)sxy[i] >> 16; \
        all_left &= x < 0; all_right &= x >= 640; all_above &= y < 0; all_below &= y >= 240; } while (0)
    for (int i = 5; i < 9; i++) BOX_TEST(i);
    if (all_left | all_right | all_above | all_below) {
        for (int i = 1; i < 5 && (all_left | all_right | all_above | all_below); i++) { float_transform(v + 2 * i, &sxy[i], &zs[i]); BOX_TEST(i); }
    }
#undef BOX_TEST
    return all_left | all_right | all_above | all_below;
}

static inline __attribute__((always_inline)) int32_t nclip_area(const uint32_t a, const uint32_t b, const uint32_t c)   /* GTE NCLIP of (a, b, c) = SXY0, SXY1, SXY2; only the low 32 bits of the sum are kept, so 32-bit arithmetic is exact */
{
    const int32_t x0 = (int16_t)a, y0 = (int32_t)a >> 16, x1 = (int16_t)b, y1 = (int32_t)b >> 16, x2 = (int16_t)c, y2 = (int32_t)c >> 16;
    /* (b - a) x (c - a): algebraically the same sum as NCLIP's six products, so identical modulo 2^32, with two multiplies */
    return (int32_t)((uint32_t)(x1 - x0) * (uint32_t)(y2 - y0) - (uint32_t)(x2 - x0) * (uint32_t)(y1 - y0));
}

/* ---- polygon builders: queue the object's job (gme_exec.c builds the polygons) ------------------------------------------------------ */
/* a range the executor must invalidate, in whole lines (the writing back is done separately) */
HANDOFF void job_range(uint32_t *out, uintptr_t from, uintptr_t to)
{
    const uint32_t at = (uint32_t)from & ~63u;
    out[0] = at; out[1] = (((uint32_t)to + 63u) & ~63u) - at;
}

static void build_model_primitives(const uint8_t *model, const uint32_t *packet, const uint32_t *depth, uint32_t slot_arg, uint32_t fixed_slot)
{
    GmeObject *const o = g_object;
    if (!o || depth != g_object_depth) { static int told; if (!told++) de_log("[gme] polygon build without its transform: skipped"); return; }
    g_object = 0;
    o->model = model; o->packet = packet;
    o->frame = *(const uint32_t *)(uintptr_t)loader_guest_to_host(0x802158d8u);
    o->slot_arg = slot_arg; o->fixed_slot = fixed_slot;
    o->abr = (gpu_status() >> 5) & 3u;
    const uint32_t window = gpu_get_info(2);                 /* GP0 E2 fields: mask x, mask y, offset x, offset y */
    uint32_t polys = 0;
    for (int k = 44; k < 52; k++) polys += model[k];
    if (!polys) return;
    /* span of the chain nodes: next word at +0, this frame's 52-byte body at +4 + frame * 52 */
    const uint32_t end = o->frame * 52u + 4u + 52u;
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    const uint32_t body = o->frame * 52u + 4u;
    uint32_t done_to = 0;                                    /* end of the last line written back: neighbours in the chain share lines */
    for (const uint32_t *p = packet; polys; polys--, p = (const uint32_t *)(uintptr_t)p[0]) {
        const uintptr_t a = (uintptr_t)p;
        if (a < lo) lo = a;
        if (a + end > hi) hi = a + end;
        line_write_back((uint32_t)a & ~63u);                 /* the link word */
        uint32_t line = (uint32_t)(a + body) & ~63u;         /* this frame's body */
        if (line < done_to && line + 64u >= done_to) line = done_to;
        for (; line < (uint32_t)(a + end); line += 64u) line_write_back(line);
        done_to = line;
    }
    uint32_t records = 0;
    for (int k = 44; k < 52; k++) records += model[k];
    uint32_t range[6];
    job_range(range + 0, (uintptr_t)o, (uintptr_t)o + gme_arena_since(o));
    job_range(range + 2, (uintptr_t)model + 44u, (uintptr_t)model + 124u + records * 40u);
    job_range(range + 4, lo, hi);
    write_back_span((uintptr_t)o, (uintptr_t)(o + 1));       /* the snapshots are already in RAM */
    write_back_span((uintptr_t)model + 44u, (uintptr_t)model + 124u + records * 40u);
    gpu_mark_drawn();
    GmeCmd *const c = gme_begin(GME_MODEL);
    c->env = (gpu_ge_linear ? GME_ENV_LINEAR : 0u) | window << 1;
    for (int k = 0; k < 6; k++) c->w[k] = range[k];
    gme_submit();
}

/* @native gte:80067e2c   BuildModelPrimitivesSorted(model, packets, depth, slotBias): primitives linked by their average depth + slotBias */
void gte_native_build_primitives_sorted(const uint8_t *model, uint32_t *packet, const uint32_t *depth, uint32_t slot_bias)
{
    build_model_primitives(model, packet, depth, slot_bias, 0);
}

/* @native gte:800688b4   BuildModelPrimitivesFixedSlot(model, packets, depth, slot): every visible primitive linked into table slot `slot` */
void gte_native_build_primitives_fixed_slot(const uint8_t *model, uint32_t *packet, const uint32_t *depth, uint32_t slot)
{
    build_model_primitives(model, packet, depth, slot, 1);
}

/* ---- packed-vertex transform, small command wrappers and control setters ---------------------------------------------------------------- */
#define CMD_OP    0x4b70000cu          /* sf = 0, lm = 0 */
#define CMD_DPCT  0x4af8002au
#define CMD_MVMVA_ROT_V0_NOTR 0x4a486012u   /* RT * V0, no translation, sf = 1 */
#define CMD_MVMVA_ROT_V0_TR   0x4a480012u   /* RT * V0 + TR, sf = 1 */

/* @native gte:800679c4   TransformPackedVertices(src, out, count): 40-byte vertex records (x at +12, y at +16 as halfwords, z word at +20), RTPT per
 * three.  Per group `out` (24 bytes) gets SXY0, SZ1 >> 3, SXY1, SZ2 >> 3, SXY2, SZ3 >> 3, and the screen words also go to the scratchpad. */
void gte_native_transform_packed_vertices(const uint8_t *src, uint32_t *out, int32_t count)
{
    if (count <= 0) return;
    uint32_t *sxy_out = (uint32_t *)PSP_SCRATCHPAD;
    const int32_t total = ((count + 2) / 3) * 3;
    const uint32_t old_sz3 = gr(R_SZ3);
    projection_setup setup; projection_setup_load(&setup);
    projected_vertex pv; uint32_t group_flags = 0;
    uint32_t sxy[3], sz[3];
    const uint8_t *p = src;
#define PACKED_XY(r) ((uint32_t)*(const uint16_t *)((r) + 12) | ((uint32_t)*(const uint16_t *)((r) + 16) << 16))
    vertex_products_start(PACKED_XY(p), *(const uint32_t *)(p + 20));
    uint32_t last_sz_prev = old_sz3;
    for (int32_t v = 0; v < total; v++) {
        int32_t k[3];
        vertex_products_finish(k);
        const uint8_t *nxt = p + 40;
        if (v + 1 < total) vertex_products_start(PACKED_XY(nxt), *(const uint32_t *)(nxt + 20));
        p = nxt;
        const int j = v % 3;
        if (v >= total - 3) { project_vertex(k, &setup, 1, &pv); group_flags |= pv.fl; }
        else project_vertex(k, &setup, 0, &pv);
        sxy[j] = pv.sxy; sz[j] = pv.z;
        if (j == 2) {
            out[0] = sxy[0]; out[2] = sxy[1]; out[4] = sxy[2];
            sxy_out[0] = sxy[0]; sxy_out[1] = sxy[1]; sxy_out[2] = sxy[2]; sxy_out += 3;
            out[1] = sz[0] >> 3; out[3] = sz[1] >> 3; out[5] = sz[2] >> 3;
            out += 6;
            if (v < total - 1) last_sz_prev = sz[2];
        }
    }
    /* registers left behind: V0..V2 xy of the last group, Z of the group after it, FIFOs, last vertex' MAC/IR/IR0/MAC0, FLAG of the last group */
    const uint8_t *lg = p - 120;
    gw(R_VXY0, PACKED_XY(lg)); gw(R_VXY1, PACKED_XY(lg + 40)); gw(R_VXY2, PACKED_XY(lg + 80));
    gw(R_VZ0, *(const uint32_t *)(p + 20)); gw(R_VZ1, *(const uint32_t *)(p + 60)); gw(R_VZ2, *(const uint32_t *)(p + 100));
    gw(R_SXY0, sxy[0]); gw(R_SXY1, sxy[1]); gw(R_SXY2, sxy[2]);
    gw(R_SZ0, last_sz_prev); gw(R_SZ1, sz[0]); gw(R_SZ2, sz[1]); gw(R_SZ3, sz[2]);
    int32_t mac0; const int32_t ir0 = depth_cue(pv.n, &setup, &mac0, &group_flags);
    gw(R_MAC0, (uint32_t)mac0); gw(R_IR0, (uint32_t)ir0);
    gw(R_MAC1, (uint32_t)pv.mac[0]); gw(R_MAC2, (uint32_t)pv.mac[1]); gw(R_MAC3, (uint32_t)pv.mac[2]);
    gw(R_IR1, (uint32_t)pv.ir[0]); gw(R_IR2, (uint32_t)pv.ir[1]); gw(R_IR3, (uint32_t)pv.ir[2]);
    if (group_flags & 0x7f87e000u) group_flags |= 0x80000000u;
    gw(R_CFLAG, group_flags);
#undef PACKED_XY
}

/* @native gte:80074cf4   CrossProduct(diagonal, a, out): OP of vector `a` with the rotation diagonal replaced by `diagonal` (3 words); RT is restored. */
void gte_native_cross_product(const uint32_t *diagonal, const uint32_t *a, uint32_t *out)
{
    const uint32_t s0 = gr(R_CRT0), s2 = gr(R_CRT2), s4 = gr(R_CRT4);
    gw(R_CRT0, diagonal[0]); gw(R_CRT2, diagonal[1]); gw(R_CRT4, diagonal[2]);
    gw(R_IR3, sext16(a[2])); gw(R_IR1, sext16(a[0])); gw(R_IR2, sext16(a[1]));
    gte_fast_command(CMD_OP);
    out[0] = gr(R_MAC1); out[1] = gr(R_MAC2); out[2] = gr(R_MAC3);
    gw(R_CRT0, s0); gw(R_CRT2, s2); gw(R_CRT4, s4);
}

/* @native gte:800748ac   ProjectThreeVertices(a, b, c, sxy0Out, [sxy1Out, sxy2Out, ir0Out, flagOut]): RTPT of three vertices; returns SZ3 >> 2 */
int32_t gte_native_project_three_vertices(const uint32_t *a, const uint32_t *b, const uint32_t *c, uint32_t *sxy0_out,
                                          uint32_t *sxy1_out, uint32_t *sxy2_out, uint32_t *ir0_out, uint32_t *flag_out)
{
    gw(R_VXY0, a[0]); gw(R_VZ0, a[1]); gw(R_VXY1, b[0]); gw(R_VZ1, b[1]); gw(R_VXY2, c[0]); gw(R_VZ2, c[1]);
    gte_fast_command(CMD_RTPT);
    *sxy0_out = gr(R_SXY0); *sxy1_out = gr(R_SXY1); *sxy2_out = gr(R_SXY2); *ir0_out = gr(R_IR0);
    *flag_out = gr(R_CFLAG);
    return (int32_t)gr(R_SZ3) >> 2;
}

/* @native gte:80074880   ProjectVertex(v, sxyOut, ir0Out, flagOut): RTPS; returns SZ3 >> 2 */
int32_t gte_native_project_vertex(const uint32_t *v, uint32_t *sxy_out, uint32_t *ir0_out, uint32_t *flag_out)
{
    gw(R_VXY0, v[0]); gw(R_VZ0, v[1]);
    gte_fast_command(CMD_RTPS);
    *sxy_out = gr(R_SXY2); *ir0_out = gr(R_IR0);
    *flag_out = gr(R_CFLAG);
    return (int32_t)gr(R_SZ3) >> 2;
}

/* @native gte:80073650   RotateVector(matrix, v, out): RT = matrix (5 words), out = RT * v (3 words, no translation); returns out */
uint32_t *gte_native_rotate_vector(const uint32_t *m, const uint32_t *v, uint32_t *out)
{
    gw(R_CRT0, m[0]); gw(R_CRT1, m[1]); gw(R_CRT2, m[2]); gw(R_CRT3, m[3]); gw(R_CRT4, m[4]);
    gw(R_VXY0, v[0]); gw(R_VZ0, v[1]);
    gte_fast_command(CMD_MVMVA_ROT_V0_NOTR);
    out[0] = gr(R_MAC1); out[1] = gr(R_MAC2); out[2] = gr(R_MAC3);
    return out;
}

/* @native gte:80074900   RotateTranslateVector(v, out, flagOut): out = RT * v + TR; returns FLAG */
uint32_t gte_native_rotate_translate_vector(const uint32_t *v, uint32_t *out, uint32_t *flag_out)
{
    gw(R_VXY0, v[0]); gw(R_VZ0, v[1]);
    gte_fast_command(CMD_MVMVA_ROT_V0_TR);
    out[0] = gr(R_MAC1); out[1] = gr(R_MAC2); out[2] = gr(R_MAC3);
    const uint32_t fl = gr(R_CFLAG);
    *flag_out = fl;
    return fl;
}

/* @native gte:800749c4   DepthCueColor(color, ir0, out): DPCS of *color by ir0 towards the far colour -> *out */
void gte_native_depth_cue_color(const uint32_t *color, int32_t ir0, uint32_t *out)
{
    gw(R_RGBC, *color); gw(R_IR0, sext16((uint32_t)ir0));
    gte_fast_command(CMD_DPCS);
    *out = gr(R_RGB2);
}

/* @native gte:800749e0   DepthCueColorTriple(c0, c1, c2, ir0, [out0, out1, out2]): DPCT of three colours; the third is also the code colour */
void gte_native_depth_cue_color_triple(const uint32_t *c0, const uint32_t *c1, const uint32_t *c2, int32_t ir0,
                                       uint32_t *out0, uint32_t *out1, uint32_t *out2)
{
    gw(R_RGB0, *c0); gw(R_RGB1, *c1); gw(R_RGB2, *c2); gw(R_RGBC, *c2);
    gw(R_IR0, sext16((uint32_t)ir0));
    gte_fast_command(CMD_DPCT);
    *out0 = gr(R_RGB0); *out1 = gr(R_RGB1); *out2 = gr(R_RGB2);
}

/* @native gte:80074d4c   CountLeadingSigns(x): LZCS = x, returns LZCR (leading zero bits of a positive, leading one bits of a negative x) */
int32_t gte_native_count_leading_signs(int32_t x)
{
    const uint32_t m = (uint32_t)(x ^ (x >> 31));
    const int32_t n = m ? __builtin_clz(m) : 32;
    gw(R_LZCS, (uint32_t)x); gw(R_LZCR, (uint32_t)n);
    return n;
}

/* @native gte:80074e20   SetFarColor(r, g, b): RFC GFC BFC = value << 4 */
void gte_native_set_far_color(uint32_t r, uint32_t g, uint32_t b) { gw(R_CRFC, r << 4); gw(R_CGFC, g << 4); gw(R_CBFC, b << 4); }

/* @native gte:80074eb4   SetGeomOffset(x, y): OFX OFY = value << 16 */
void gte_native_set_geometry_offset(uint32_t x, uint32_t y) { gw(R_COFX, x << 16); gw(R_COFY, y << 16); }

/* @native gte:80074ecc   SetGeomScreen(h): H (16-bit) */
void gte_native_set_geometry_screen(uint32_t h) { gw(R_CH, sext16(h)); }

/* ---- quad facing / depth keys, square-root seed ----------------------------------------------------------------------------------------- */

/* screen word s lies in the marker band: (480 << 16 | 640) - s has both halves below 1024 (the original `and` with 0xfc00fc00) */
static inline __attribute__((always_inline)) int in_screen_marker_band(const uint32_t s)
{
    return ((0x01e00280u - s) & 0xfc00fc00u) == 0;
}

/* Depth key and facing flag of one triangle from its NCLIP area: front-facing (area > 0) gets the nearest vertex depth - 10 and flag 1,
 * otherwise the farthest depth + 10 and flag 0xffff.  Depths compare as unsigned words, like the original's sltu chains. */
static inline __attribute__((always_inline)) void facing_key(const int32_t area, const uint32_t z0, const uint32_t z1, const uint32_t z2, const uint32_t z3,
                                                            uint32_t *key, uint16_t *facing)
{
    uint32_t z;
    if (area > 0) {
        z = z0; if (z1 < z) z = z1; if (z2 < z) z = z2; if (z3 < z) z = z3;
        *key = z - 10u; *facing = 1;
    } else {
        z = z0; if (z1 > z) z = z1; if (z2 > z) z = z2; if (z3 > z) z = z3;
        *key = z + 10u; *facing = 0xffffu;
    }
}

/* @native gte:80067274   @native gte:800673c4   QuadFacingDepthKeys(records, vertices, count)
 * 28-byte records: u16 vertex numbers at +0..+6, u32 keyA at +8, u32 keyB at +12, s16 split mode at +16, u16 facingA at +20, u16 facingB at +22.
 * `vertices` are 8-byte entries (screen word, depth).  Each quad is two triangles: mode 0 -> (v0,v1,v2) and (v1,v3,v2); mode != 0 -> (v0,v3,v2)
 * and (v0,v1,v3).  The first triangle only gets a real key when v0 or v1 lies in the marker band; otherwise it is key -100, facing 1.  The second
 * always gets one.  800673c4 is the original's second-triangle tail (reached by a computed jump from the first); it is part of this routine.
 * Leaves the registers of the last NCLIP behind. */
void gte_native_quad_facing_depth_keys(uint8_t *record, const uint32_t *vertices, int32_t count)
{
    uint32_t last_a = 0, last_b = 0, last_c = 0; int32_t last_area = 0; int any = 0;
    for (; count > 0; count--, record += 28, any = 1) {
        const uint32_t w0 = *(const uint32_t *)record, w1 = *(const uint32_t *)(record + 4);
        const uint32_t *p0 = vertices + (w0 & 0xffffu) * 2u, *p1 = vertices + (w0 >> 16) * 2u;
        const uint32_t *p2 = vertices + (w1 & 0xffffu) * 2u, *p3 = vertices + (w1 >> 16) * 2u;
        const uint32_t s0 = p0[0], s1 = p1[0], s2 = p2[0], s3 = p3[0];
        const uint32_t z0 = p0[1], z1 = p1[1], z2 = p2[1], z3 = p3[1];
        const int split = *(const int16_t *)(record + 16) != 0;
        uint32_t key; uint16_t facing;

        const int32_t area_a = split ? nclip_area(s0, s3, s2) : nclip_area(s0, s1, s2);
        if (in_screen_marker_band(s0) | in_screen_marker_band(s1)) facing_key(area_a, z0, z1, z2, z3, &key, &facing);
        else { key = (uint32_t)-100; facing = 1; }
        *(uint32_t *)(record + 8) = key; *(uint16_t *)(record + 20) = facing;

        if (split) { last_a = s0; last_b = s1; last_c = s3; } else { last_a = s1; last_b = s3; last_c = s2; }
        last_area = nclip_area(last_a, last_b, last_c);
        facing_key(last_area, z0, z1, z2, z3, &key, &facing);
        *(uint32_t *)(record + 12) = key; *(uint16_t *)(record + 22) = facing;
    }
    if (any) {
        gw(R_SXY0, last_a); gw(R_SXY1, last_b); gw(R_SXY2, last_c); gw(R_MAC0, (uint32_t)last_area); gw(R_CFLAG, 0);
    }
}

/* @native gte:800755a0   SquareRootSeed(x, mantissaOut, exponentOut): normalises x by its leading-sign count (LZCR, left in the GTE like the
 * original), then looks up a 16-bit seed in the game's table at 0x800b3da4 indexed by the normalised top bits - 64.  *exponentOut = (31 - (lzcr & ~1)) / 2.
 * Returns 1, or -1 (nothing written) when x is 0 / -1. */
int32_t gte_native_square_root_seed(int32_t x, int32_t *mantissa_out, int32_t *exponent_out)
{
    const int32_t lead = x ? __builtin_clz((uint32_t)(x ^ (x >> 31))) : 32;
    gw(R_LZCS, (uint32_t)x); gw(R_LZCR, (uint32_t)lead);
    if (lead == 32 || lead == 0) return -1;
    const int32_t even = lead & ~1;
    const int32_t shift = even - 24;
    const int32_t top = shift >= 0 ? (int32_t)((uint32_t)x << shift) : x >> (24 - even);
    const int16_t *table = (const int16_t *)(uintptr_t)loader_guest_to_host(0x800b3da4u);
    *exponent_out = (31 - even) >> 1;
    *mantissa_out = table[top - 64];
    return 1;
}

/* ---- in-place matrix product, long-vector rotation --------------------------------------------------------------------------------------- */

/* @native gte:80073240   MultiplyMatrixInPlace(a, b): RT = a.rot, then a.rot = a.rot * b.rot (columns of b through the rotation, rows packed back as halfwords).
 * Returns a.  Leaves the registers of the last MVMVA (column 2 of b) behind. */
GameMatrix *gte_native_multiply_matrix_in_place(GameMatrix *a, const GameMatrix *b)
{
    const uint32_t *aw = (const uint32_t *)a;
    const uint32_t r0 = aw[0], r1 = aw[1], r2 = aw[2], r3 = aw[3], r4 = aw[4];
    gw(R_CRT0, r0); gw(R_CRT1, r1); gw(R_CRT2, r2); gw(R_CRT3, r3); gw(R_CRT4, r4);
    gte_matrix_sync_inl(GTE_VM_ROTATION, r0, r1, r2, r3, r4);
    const uint32_t w4 = ((const uint32_t *)b)[4];
    const uint32_t vxy = (uint16_t)b->m[0][2] | ((uint32_t)(uint16_t)b->m[1][2] << 16);
    int32_t ir[3][3], mac[3]; uint32_t fl;
    multiply_rotation(b, ir, mac, &fl);
    store_rotation(a, ir);
    publish_last_vector(vxy, w4, mac, ir[2], fl);
    return a;
}

/* v = high * 32768 + low, both truncated towards zero (sign-magnitude split) */
static inline __attribute__((always_inline)) int32_t split_high_low(const int32_t v, int32_t *low)
{
    if (v >= 0) { *low = v & 0x7fff; return v >> 15; }
    const uint32_t mag = 0u - (uint32_t)v;
    *low = -(int32_t)(mag & 0x7fffu);
    return -((int32_t)mag >> 15);
}

/* @native gte:800736fc   RotateLongVector(matrix, v, out): RT = matrix (5 words); out = RT * v for a vector of three 32-bit components:
 * out = ((RT * high) << 3) + ((RT * low) >> 12) with v = high * 32768 + low (first product unshifted, second sf = 1).  Returns out.
 * Leaves the registers of the second MVMVA (MAC1..3, IR1..3 saturated, FLAG) behind. */
int32_t *gte_native_rotate_long_vector(const uint32_t *m, const int32_t *v, int32_t *out)
{
    gw(R_CRT0, m[0]); gw(R_CRT1, m[1]); gw(R_CRT2, m[2]); gw(R_CRT3, m[3]); gw(R_CRT4, m[4]);
    gte_matrix_sync_inl(GTE_VM_ROTATION, m[0], m[1], m[2], m[3], m[4]);
    int32_t hi[3], lo[3];
    for (int i = 0; i < 3; i++) hi[i] = (int16_t)split_high_low(v[i], &lo[i]);       /* IR1..3 are 16-bit registers */
    gte_mv_products whole, part;
    gte_matrix_vector_inl(GTE_VM_ROTATION, hi[0], hi[1], hi[2], &whole);
    gte_matrix_vector_inl(GTE_VM_ROTATION, lo[0], lo[1], lo[2], &part);
    uint32_t fl = 0;
    for (int i = 0; i < 3; i++) {
        const int32_t k = part.k[i];
        out[i] = k + (int32_t)(((uint32_t)whole.h[i] * 256u + (uint32_t)whole.l[i]) << 3);
        int32_t sat = k;
        if (k > 0x7fff) { fl |= F_IR1 >> i; sat = 0x7fff; } else if (k < -0x8000) { fl |= F_IR1 >> i; sat = -0x8000; }
        gw(R_MAC1 + i, (uint32_t)k); gw(R_IR1 + i, (uint32_t)sat);
    }
    if (fl & 0x7f87e000u) fl |= 0x80000000u;
    gw(R_CFLAG, fl);
    return out;
}

/* ---- single-triangle projection tests (four record layouts, one body) ------------------------------------------------------------------ */
#define CMD_NCLIP 0x4b400006u
#define CMD_AVSZ3 0x4b58002du

/* Project the triangle of vertex numbers i0, i1, i2 (8-byte entries {xy word, z word}) and decide whether it is drawn.  Guest control words:
 * 0x802e19b0 != 0 skips the FLAG check, 0x802e19b4 != 0 skips the back-face test, 0x802e1948 = near depth (every SZ must exceed it),
 * 0x802e1950 = far depth (OTZ must stay below it).  *otz_out receives the average depth once the near test passed (even if the far test then
 * fails).  Returns 1 when drawn.  Leaves RTPT / NCLIP / AVSZ3 register state behind. */
static inline __attribute__((always_inline)) int32_t project_triangle_visible(uint32_t *otz_out, const uint8_t *vertices, const uint32_t i0, const uint32_t i1, const uint32_t i2)
{
    const uint32_t *p0 = (const uint32_t *)(vertices + i0 * 8u), *p1 = (const uint32_t *)(vertices + i1 * 8u), *p2 = (const uint32_t *)(vertices + i2 * 8u);
    gw(R_VXY0, p0[0]); gw(R_VZ0, p0[1]); gw(R_VXY1, p1[0]); gw(R_VZ1, p1[1]); gw(R_VXY2, p2[0]); gw(R_VZ2, p2[1]);
    gte_fast_command(CMD_RTPT);
    const int32_t skip_backface = *(const int32_t *)(uintptr_t)loader_guest_to_host(0x802e19b4u);
    const int32_t skip_flags    = *(const int32_t *)(uintptr_t)loader_guest_to_host(0x802e19b0u);
    const int32_t near_depth    = *(const int32_t *)(uintptr_t)loader_guest_to_host(0x802e1948u);
    if (!skip_flags && (gr(R_CFLAG) & 0x7f87e000u)) return 0;
    gte_fast_command(CMD_NCLIP);
    if (!skip_backface && (int32_t)gr(R_MAC0) <= 0) return 0;
    const int32_t z1 = (int32_t)gr(R_SZ1), z2 = (int32_t)gr(R_SZ2), z3 = (int32_t)gr(R_SZ3);
    gte_fast_command(CMD_AVSZ3);
    if (!(near_depth < z1) || !(near_depth < z2) || !(near_depth < z3)) return 0;
    const int32_t otz = (int32_t)gr(R_OTZ);
    *otz_out = (uint32_t)otz;
    return otz < *(const int32_t *)(uintptr_t)loader_guest_to_host(0x802e1950u);
}

/* @native gte:80076754   ProjectTriangleVisibleWords2Hi3Lo3Hi(otzOut, record, vertices): vertex numbers = word +8 high half, word +12 low half, word +12 high half */
int32_t gte_native_project_triangle_visible_2hi_3lo_3hi(uint32_t *otz_out, const uint32_t *r, const uint8_t *vertices)
{
    return project_triangle_visible(otz_out, vertices, r[2] >> 16, r[3] & 0xffffu, r[3] >> 16);
}
/* @native gte:80076870   ProjectTriangleVisibleWords4Hi5Lo5Hi: vertex numbers = word +16 high half, word +20 low half, word +20 high half */
int32_t gte_native_project_triangle_visible_4hi_5lo_5hi(uint32_t *otz_out, const uint32_t *r, const uint8_t *vertices)
{
    return project_triangle_visible(otz_out, vertices, r[4] >> 16, r[5] & 0xffffu, r[5] >> 16);
}
/* @native gte:80076974   ProjectTriangleVisibleWords2Hi3Hi4Hi: vertex numbers = high halves of the words at +8, +12, +16 */
int32_t gte_native_project_triangle_visible_2hi_3hi_4hi(uint32_t *otz_out, const uint32_t *r, const uint8_t *vertices)
{
    return project_triangle_visible(otz_out, vertices, r[2] >> 16, r[3] >> 16, r[4] >> 16);
}
/* @native gte:80076a94   ProjectTriangleVisibleWords4Hi5Hi6Hi: vertex numbers = high halves of the words at +16, +20, +24 */
int32_t gte_native_project_triangle_visible_4hi_5hi_6hi(uint32_t *otz_out, const uint32_t *r, const uint8_t *vertices)
{
    return project_triangle_visible(otz_out, vertices, r[4] >> 16, r[5] >> 16, r[6] >> 16);
}

/* ---- triangle packet builders (lit by the GTE, or copied unlit) ----------------------------------------------------------------------- */
/* Common arguments: record (a0: word +4 colour, +8.. normal numbers / texture words), normals (8-byte entries {xy word, z word}), tag (word whose low 24 bits
 * are kept as the ordering-table link), cursor (pointer to the free-packet pointer, advanced past the packet).  The SXY registers already hold the
 * projected triangle.  Guest control words: 0x802e19ac != 0 builds the unlit packet instead, 0x802e19c0 << 25 is OR-ed into the colour word.
 * The `depth_cued` variants run the same code with the depth-cueing GTE commands (NCDS / NCDT).  Each returns the advanced cursor. */
#define CMD_NCDS 0x4ae80413u
#define CMD_NCDT 0x4af80416u
#define LIGHTING_OFF_WORD   0x802e19acu
#define PACKET_FLAGS_WORD   0x802e19c0u

static inline __attribute__((always_inline)) uint32_t guest_control_word(const uint32_t addr) { return *(const uint32_t *)(uintptr_t)loader_guest_to_host(addr); }
static inline __attribute__((always_inline)) const uint32_t *normal_entry(const uint8_t *normals, const uint32_t number) { return (const uint32_t *)(normals + (number & 0xffffu) * 8u); }
static inline __attribute__((always_inline)) void load_normal_slot(const int slot, const uint32_t *n) { gw(R_VXY0 + 2 * slot, n[0]); gw(R_VZ0 + 2 * slot, n[1]); }
static inline __attribute__((always_inline)) uint32_t link_with_length(const uint32_t tag, const uint32_t words) { return (tag & 0xffffffu) | (words << 24); }


/* Diagnostic: a lit textured packet must carry code 0x24 (FT3) / 0x34 (GT3) from RGBC through the GTE colour FIFO.  Logs the first few that do not. */
static void report_lost_code(const char *what, const uint32_t expected_code, const uint32_t got)
{
    static unsigned reports;
    if (((got >> 24) & 0xfcu) == (expected_code & 0xfcu) || reports >= 12) return;
    reports++;
    de_log("[gte] %s: packet colour %08x has code %02x, expected %02x (after the lit command: RGBC=%08x RGB0=%08x RGB1=%08x RGB2=%08x FLAG=%08x)",
           what, (unsigned)got, (unsigned)(got >> 24), (unsigned)expected_code, (unsigned)gr(R_RGBC), (unsigned)gr(R_RGB0), (unsigned)gr(R_RGB1), (unsigned)gr(R_RGB2), (unsigned)gr(R_CFLAG));
}

/* flat triangle (POLY_F3): lit -> colour from NCCS / NCDS of one normal; unlit -> the record colour with code 0x20 */
static inline __attribute__((always_inline)) uint32_t *build_flat_triangle_packet(const uint32_t *r, const uint8_t *normals, const uint32_t tag, uint32_t **cursor, const uint32_t command)
{
    uint32_t *p = *cursor;
    const uint32_t flags = guest_control_word(PACKET_FLAGS_WORD) << 25;
    uint32_t colour;
    if (!guest_control_word(LIGHTING_OFF_WORD)) {
        gw(R_RGBC, r[1]); load_normal_slot(0, normal_entry(normals, r[2]));
        gte_fast_command(command);
        colour = gr(R_RGB2);
    } else colour = (r[1] & 0xffffffu) | 0x20000000u;
    p[0] = link_with_length(tag, 4);
    p[2] = gr(R_SXY0); p[3] = gr(R_SXY1); p[4] = gr(R_SXY2);
    p[1] = colour | flags;
    *cursor = p + 5;
    return p + 5;
}

/* flat textured triangle (POLY_FT3): lit -> RGBC 0x24808080, one normal (word +16), colour from RGB2; unlit -> colour word 0x25808080 */
static inline __attribute__((always_inline)) uint32_t *build_flat_textured_triangle_packet(const uint32_t *r, const uint8_t *normals, const uint32_t tag, uint32_t **cursor, const uint32_t command)
{
    uint32_t *p = *cursor;
    const uint32_t flags = guest_control_word(PACKET_FLAGS_WORD) << 25;
    uint32_t colour;
    if (!guest_control_word(LIGHTING_OFF_WORD)) {
        gw(R_RGBC, 0x24808080u); load_normal_slot(0, normal_entry(normals, r[4]));
        gte_fast_command(command);
        colour = gr(R_RGB2);
        report_lost_code("FT3 builder", 0x24u, colour);
    } else colour = 0x25808080u;
    p[0] = link_with_length(tag, 7);
    p[2] = gr(R_SXY0); p[4] = gr(R_SXY1); p[6] = gr(R_SXY2);
    p[3] = r[1]; p[5] = r[2]; p[7] = r[3];
    p[1] = colour | flags;
    *cursor = p + 8;
    return p + 8;
}

/* Gouraud triangle (POLY_G3): lit -> RGBC = record colour, three normals (words +8..+16), colours RGB0..RGB2 from NCCT / NCDT; unlit -> POLY_F3 */
static inline __attribute__((always_inline)) uint32_t *build_gouraud_triangle_packet(const uint32_t *r, const uint8_t *normals, const uint32_t tag, uint32_t **cursor, const uint32_t command)
{
    uint32_t *p = *cursor;
    const uint32_t flags = guest_control_word(PACKET_FLAGS_WORD) << 25;
    if (!guest_control_word(LIGHTING_OFF_WORD)) {
        gw(R_RGBC, r[1]);
        load_normal_slot(0, normal_entry(normals, r[2])); load_normal_slot(1, normal_entry(normals, r[3])); load_normal_slot(2, normal_entry(normals, r[4]));
        gte_fast_command(command);
        p[0] = link_with_length(tag, 6);
        p[2] = gr(R_SXY0); p[4] = gr(R_SXY1); p[6] = gr(R_SXY2);
        p[1] = gr(R_RGB0) | flags; p[3] = gr(R_RGB1); p[5] = gr(R_RGB2);
        *cursor = p + 7;
        return p + 7;
    }
    p[0] = link_with_length(tag, 4);
    p[2] = gr(R_SXY0); p[3] = gr(R_SXY1); p[4] = gr(R_SXY2);
    p[1] = (r[1] & 0xffffffu) | 0x20000000u | flags;
    *cursor = p + 5;
    return p + 5;
}

/* Gouraud textured triangle (POLY_GT3): lit -> RGBC 0x34808080, three normals (words +16..+24); unlit -> POLY_FT3 with colour word 0x25808080 */
static inline __attribute__((always_inline)) uint32_t *build_gouraud_textured_triangle_packet(const uint32_t *r, const uint8_t *normals, const uint32_t tag, uint32_t **cursor, const uint32_t command)
{
    uint32_t *p = *cursor;
    const uint32_t flags = guest_control_word(PACKET_FLAGS_WORD) << 25;
    if (!guest_control_word(LIGHTING_OFF_WORD)) {
        gw(R_RGBC, 0x34808080u);
        load_normal_slot(0, normal_entry(normals, r[4])); load_normal_slot(1, normal_entry(normals, r[5])); load_normal_slot(2, normal_entry(normals, r[6]));
        gte_fast_command(command);
        report_lost_code("GT3 builder", 0x34u, gr(R_RGB0));
        p[0] = link_with_length(tag, 9);
        p[3] = r[1]; p[6] = r[2]; p[9] = r[3];
        p[2] = gr(R_SXY0); p[5] = gr(R_SXY1); p[8] = gr(R_SXY2);
        p[1] = gr(R_RGB0) | flags; p[4] = gr(R_RGB1); p[7] = gr(R_RGB2);
        *cursor = p + 10;
        return p + 10;
    }
    p[0] = link_with_length(tag, 7);
    p[2] = gr(R_SXY0); p[4] = gr(R_SXY1); p[6] = gr(R_SXY2);
    p[3] = r[1]; p[5] = r[2]; p[7] = r[3];
    p[1] = 0x25808080u | flags;
    *cursor = p + 8;
    return p + 8;
}

/* @native gte:80076bb4   BuildLitFlatTrianglePacket */
uint32_t *gte_native_build_lit_flat_triangle_packet(const uint32_t *r, const uint8_t *n, uint32_t tag, uint32_t **cursor) { return build_flat_triangle_packet(r, n, tag, cursor, CMD_NCCS); }
/* @native gte:80077080   BuildDepthCuedFlatTrianglePacket */
uint32_t *gte_native_build_depth_cued_flat_triangle_packet(const uint32_t *r, const uint8_t *n, uint32_t tag, uint32_t **cursor) { return build_flat_triangle_packet(r, n, tag, cursor, CMD_NCDS); }
/* @native gte:80076cb0   BuildLitFlatTexturedTrianglePacket */
uint32_t *gte_native_build_lit_flat_textured_triangle_packet(const uint32_t *r, const uint8_t *n, uint32_t tag, uint32_t **cursor) { return build_flat_textured_triangle_packet(r, n, tag, cursor, CMD_NCCS); }
/* @native gte:80077174   BuildDepthCuedFlatTexturedTrianglePacket */
uint32_t *gte_native_build_depth_cued_flat_textured_triangle_packet(const uint32_t *r, const uint8_t *n, uint32_t tag, uint32_t **cursor) { return build_flat_textured_triangle_packet(r, n, tag, cursor, CMD_NCDS); }
/* @native gte:80076dd0   BuildLitGouraudTrianglePacket */
uint32_t *gte_native_build_lit_gouraud_triangle_packet(const uint32_t *r, const uint8_t *n, uint32_t tag, uint32_t **cursor) { return build_gouraud_triangle_packet(r, n, tag, cursor, CMD_NCCT); }
/* @native gte:80077294   BuildDepthCuedGouraudTrianglePacket */
uint32_t *gte_native_build_depth_cued_gouraud_triangle_packet(const uint32_t *r, const uint8_t *n, uint32_t tag, uint32_t **cursor) { return build_gouraud_triangle_packet(r, n, tag, cursor, CMD_NCDT); }
/* @native gte:80076f1c   BuildLitGouraudTexturedTrianglePacket */
uint32_t *gte_native_build_lit_gouraud_textured_triangle_packet(const uint32_t *r, const uint8_t *n, uint32_t tag, uint32_t **cursor) { return build_gouraud_textured_triangle_packet(r, n, tag, cursor, CMD_NCCT); }
/* @native gte:800773d4   BuildDepthCuedGouraudTexturedTrianglePacket */
uint32_t *gte_native_build_depth_cued_gouraud_textured_triangle_packet(const uint32_t *r, const uint8_t *n, uint32_t tag, uint32_t **cursor) { return build_gouraud_textured_triangle_packet(r, n, tag, cursor, CMD_NCDT); }

/* ---- geometry state: matrix stack, engine init, colour-matrix read, square root, light helpers ---------------------------------------- */
#define MATRIX_STACK_TOP_WORD  0x800b308cu          /* byte offset of the next free slot */
#define MATRIX_STACK_BASE      0x800b3090u          /* 20 slots of 32 bytes: RT (5 words) + TR (3 words) */

/* @native gte:80073ba8   PushGeometryMatrix: RT and TR (control registers 0..7, 8 words) -> the game's matrix stack; an overflow (offset >= 640) pushes nothing */
void gte_native_push_geometry_matrix(void)
{
    int32_t *top = (int32_t *)(uintptr_t)loader_guest_to_host(MATRIX_STACK_TOP_WORD);
    const int32_t at = *top;
    if (at >= 640) { de_log("[gte] matrix stack overflow"); return; }
    uint32_t *slot = (uint32_t *)((uint8_t *)(uintptr_t)loader_guest_to_host(MATRIX_STACK_BASE) + at);
    for (int i = 0; i < 8; i++) slot[i] = gr(R_CRT0 + i);
    *top = at + 32;
}

/* @native gte:80073c48   PopGeometryMatrix: the top slot of the matrix stack -> RT and TR; an underflow (offset <= 0) pops nothing */
void gte_native_pop_geometry_matrix(void)
{
    int32_t *top = (int32_t *)(uintptr_t)loader_guest_to_host(MATRIX_STACK_TOP_WORD);
    int32_t at = *top;
    if (at <= 0) { de_log("[gte] matrix stack underflow"); return; }
    at -= 32; *top = at;
    const uint32_t *slot = (const uint32_t *)((const uint8_t *)(uintptr_t)loader_guest_to_host(MATRIX_STACK_BASE) + at);
    for (int i = 0; i < 8; i++) gw(R_CRT0 + i, slot[i]);
}

/* @native gte:80073d78   GetColorMatrixAndFarColor(out): the colour matrix (5 words) and far colour (3 words), control registers 16..23 -> out[0..7] */
void gte_native_get_color_matrix_and_far_color(uint32_t *out)
{
    for (int i = 0; i < 8; i++) out[i] = gr(R_CLC0 + i);
}

/* @native gte:80075010   InitGeometryEngine: ZSF3 = 341, ZSF4 = 256, H = 1000, DQA = -4194, DQB = 0x01400000, OFX = OFY = 0.  (The original also sets the
 * coprocessor-2 enable bit of the CPU status register; on this engine the GTE is always on.) */
void gte_native_init_geometry_engine(void)
{
    gw(R_CZSF3, 341); gw(R_CZSF4, 256);
    gw(R_CH, 1000); gw(R_CDQA, (uint32_t)-4194); gw(R_CDQB, 0x01400000u);
    gw(R_COFX, 0); gw(R_COFY, 0);
}

/* @native gte:80075488   SquareRoot(x): LZCS = x; the normalised top bits pick a 16-bit entry of the game's table at 0x800b3c24, which is shifted left
 * by (31 - (lzcr & ~1)) / 2 and then right by 12 (logical).  Returns 0 when x is 0 / -1.  LZCR stays in the GTE like the original. */
uint32_t gte_native_square_root(int32_t x)
{
    const int32_t lead = x ? __builtin_clz((uint32_t)(x ^ (x >> 31))) : 32;
    gw(R_LZCS, (uint32_t)x); gw(R_LZCR, (uint32_t)lead);
    if (lead == 32) return 0;
    const int32_t even = lead & ~1;
    const int32_t shift = even - 24;
    const int32_t top = shift >= 0 ? (int32_t)((uint32_t)x << shift) : x >> (24 - even);
    const int16_t *table = (const int16_t *)(uintptr_t)loader_guest_to_host(0x800b3c24u);
    return ((uint32_t)(int32_t)table[top - 64] << ((31 - even) >> 1)) >> 12;
}

#define CMD_OP12 0x4b78000cu             /* sf = 1 */
/* @native gte:80074c9c   OuterProduct12(diagonal, a, out): OP (sf = 1) of the vector `a` (3 words) with the rotation diagonal replaced by `diagonal` (3 words); RT diagonal restored */
void gte_native_outer_product_12(const uint32_t *diagonal, const uint32_t *a, uint32_t *out)
{
    const uint32_t s0 = gr(R_CRT0), s2 = gr(R_CRT2), s4 = gr(R_CRT4);
    gw(R_CRT0, diagonal[0]); gw(R_CRT2, diagonal[1]); gw(R_CRT4, diagonal[2]);
    gw(R_IR3, sext16(a[2])); gw(R_IR1, sext16(a[0])); gw(R_IR2, sext16(a[1]));
    gte_fast_command(CMD_OP12);
    out[0] = gr(R_MAC1); out[1] = gr(R_MAC2); out[2] = gr(R_MAC3);
    gw(R_CRT0, s0); gw(R_CRT2, s2); gw(R_CRT4, s4);
}

/* @native gte:80074b54   LightColorOfNormal(normal, color, out): NCCS of one normal (2 words) with colour *color -> *out (RGB2) */
void gte_native_light_color_of_normal(const uint32_t *normal, const uint32_t *color, uint32_t *out)
{
    gw(R_VXY0, normal[0]); gw(R_VZ0, normal[1]); gw(R_RGBC, *color);
    gte_fast_command(CMD_NCCS);
    *out = gr(R_RGB2);
}

/* @native gte:80074b74   LightColorsOfNormals(n0, n1, n2, color, out0, out1, out2): NCCT of three normals with colour *color -> RGB0..RGB2 to the three outputs */
void gte_native_light_colors_of_normals(const uint32_t *n0, const uint32_t *n1, const uint32_t *n2, const uint32_t *color,
                                        uint32_t *out0, uint32_t *out1, uint32_t *out2)
{
    gw(R_VXY0, n0[0]); gw(R_VZ0, n0[1]); gw(R_VXY1, n1[0]); gw(R_VZ1, n1[1]); gw(R_VXY2, n2[0]); gw(R_VZ2, n2[1]); gw(R_RGBC, *color);
    gte_fast_command(CMD_NCCT);
    *out0 = gr(R_RGB0); *out1 = gr(R_RGB1); *out2 = gr(R_RGB2);
}
