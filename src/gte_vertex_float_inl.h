/* gte_vertex_float_inl.h - the whole per-vertex projection (and colour fade) on the VFPU: vertex words in by lv.s, results out by sv.s, no divide,
 * clamp or register traffic on the integer ALU.  Float: a result can differ by one step from the integer GTE at a rounding boundary, so callers
 * run the tail of every call (whose values the game reads back from GTE registers) through the exact kernel of gte_vertex_pipeline_inl.h.
 * VFPU banks 4..7; call float_setup_load() again after the exact kernel has run.  @service gte */
#ifndef GTE_VERTEX_FLOAT_INL_H
#define GTE_VERTEX_FLOAT_INL_H
#include "gte_vertex_pipeline_inl.h"

GV_INLINE void float_setup_load(void)
{
    const uint32_t r0 = gr(R_CRT0), r1 = gr(R_CRT1), r2 = gr(R_CRT2), r3 = gr(R_CRT3), r4 = gr(R_CRT4);
    const float k = 1.0f / 4096.0f, q = 1.0f / 65536.0f, ofx = (float)(int32_t)gr(R_COFX) * q, ofy = (float)(int32_t)gr(R_COFY) * q;
    const float c[40] __attribute__((aligned(16))) = {
        (int16_t)r0 * k, (int16_t)(r0 >> 16) * k, (int16_t)r1 * k, 0.0f,                  /* C400..C420: rotation rows */
        (int16_t)(r1 >> 16) * k, (int16_t)r2 * k, (int16_t)(r2 >> 16) * k, 0.0f,
        (int16_t)r3 * k, (int16_t)(r3 >> 16) * k, (int16_t)r4 * k, 0.0f,
        (float)(int32_t)gr(R_CTRX), (float)(int32_t)gr(R_CTRY), (float)(int32_t)gr(R_CTRZ), 0.0f,   /* C430: translation */
        -32768.0f, -32768.0f, 0.0f, 0.0f,                                                 /* C500 / C510: IR1, IR2, SZ limits */
        32767.0f, 32767.0f, 65535.0f, 0.0f,
        (float)(gr(R_CH) & 0xffffu), 0.0f, 0.0f, 131071.0f / 65536.0f,                    /* C520: H, -, -, largest quotient */
        ofx, ofy, 0.0f, 0.0f,                                                             /* C530: screen offset */
        -32768.0f, -32768.0f, -32768.0f, 32768.0f,                                        /* C610: int16 low, 32768 */
        32767.0f, 32767.0f, 32767.0f, 65536.0f };                                         /* C630: int16 high, 65536 */
    const float s[4] __attribute__((aligned(16))) = { -1024.0f, -1024.0f, 1023.0f, 1023.0f };   /* C720: screen limits */
    __asm__ volatile (
        "lv.q C400, 0(%0)\n lv.q C410, 16(%0)\n lv.q C420, 32(%0)\n lv.q C430, 48(%0)\n lv.q C500, 64(%0)\n lv.q C510, 80(%0)\n"
        "lv.q C520, 96(%0)\n lv.q C530, 112(%0)\n lv.q C610, 128(%0)\n lv.q C630, 144(%0)\n lv.q C720, 0(%1)\n"
        : : "r"(c), "r"(s), "m"(c), "m"(s));
}

/* one vertex (xy word, z word) -> C600.p = screen x, y (clamped, unrounded), S702 = depth */
#define GV_FLOAT_PROJECT \
    "lv.s    S600, 0(%[src])\n lv.s S601, 4(%[src])\n" \
    "vs2i.p  C620, C600\n" \
    "vi2f.t  C620, C620, 16\n" \
    "vdot.t  S700, C400, C620\n vdot.t S701, C410, C620\n vdot.t S702, C420, C620\n" \
    "vf2id.t C700, C700, 0\n vi2f.t C700, C700, 0\n" \
    "vadd.t  C700, C700, C430\n vmax.t C700, C700, C500\n vmin.t C700, C700, C510\n" \
    "vrcp.s  S710, S702\n vmul.s S710, S710, S520\n vmin.s S710, S710, S523\n" \
    "vscl.p  C600, C700, S710\n vadd.p C600, C600, C530\n" \
    "vmax.p  C600, C600, C720\n vmin.p C600, C600, C722\n"

GV_INLINE void float_transform(const uint32_t *src, uint32_t *sxy, uint32_t *z)
{
    __asm__ volatile (
        GV_FLOAT_PROJECT
        "vf2id.p C730, C600, 16\n vi2s.p S713, C730\n sv.s S713, 0(%[sxy])\n"
        "vf2iz.s S710, S702, 0\n sv.s S710, 0(%[z])\n"
        : : [src] "r"(src), [sxy] "r"(sxy), [z] "r"(z) : "memory");
}
/* projection followed by INTPL of (screen x, y, depth) towards (sp_col[0], sp_col[1], out[0]) by i0 / 4096 */
GV_INLINE void float_project_fade(const uint32_t *src, int16_t *sp_col, int16_t *out, const int32_t i0)
{
    int32_t third;
    __asm__ volatile (
        GV_FLOAT_PROJECT
        "vf2id.p C600, C600, 0\n vi2f.p C600, C600, 0\n"
        "vsge.s  S710, S702, S613\n vmul.s S710, S710, S633\n vsub.s S602, S702, S710\n"     /* depth as int16 */
        "lv.s    S730, 0(%[col])\n mtv %[cur], S731\n vs2i.p C620, C730\n vi2f.t C620, C620, 16\n"
        "vsub.t  C700, C620, C600\n vmax.t C700, C700, C610\n vmin.t C700, C700, C630\n"
        "mtv     %[i0], S710\n vi2f.s S710, S710, 12\n"
        "vscl.t  C700, C700, S710\n vf2id.t C700, C700, 0\n vi2f.t C700, C700, 0\n"
        "vadd.t  C700, C700, C600\n vmax.t C700, C700, C610\n vmin.t C700, C700, C630\n"
        "vf2iz.t C700, C700, 16\n vi2s.p S730, C700\n sv.s S730, 0(%[col])\n mfv %[third], S702\n"
        : [third] "=r"(third) : [src] "r"(src), [col] "r"(sp_col), [cur] "r"((uint32_t)(uint16_t)out[0]), [i0] "r"(i0) : "memory");
    out[0] = (int16_t)(third >> 16);
}
#endif
