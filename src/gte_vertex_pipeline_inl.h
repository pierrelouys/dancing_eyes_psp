/* gte_vertex_pipeline_inl.h - batched RTPS/RTPT replacement: rotation matrix loaded into VFPU registers ONCE per call, then one vertex per
 * iteration.  The exact hi/lo split kernel of gte_matrix_vfpu_inl.h (k = floor(P / 4096)) runs for vertex i+1 on the VFPU while the integer
 * half (translation add, clamps, perspective divide, screen xy) of vertex i runs on the ALU.  No per-vertex GTE register traffic, no 64-bit
 * maths, no FLAG work except for the vertices whose registers the original leaves behind (the tail of the call).
 * Banks 4..7 of the VFPU belong to this kernel (C400..C520 matrix rows, C600 vertex, C700..C730 temporaries, S610..S613 constants).
 * @service gte */
#ifndef GTE_VERTEX_PIPELINE_INL_H
#define GTE_VERTEX_PIPELINE_INL_H
#include <stdint.h>
#include "gte_matrix_vfpu_inl.h"
#include "gte_regs_vfpu.h"

#define GV_INLINE static inline __attribute__((always_inline))
#define GV_F_MAC1_POS (1u << 30)
#define GV_F_MAC1_NEG (1u << 27)
#define GV_F_IR1 (1u << 24)
#define GV_F_SZ (1u << 18)
#define GV_F_DIV (1u << 17)
#define GV_F_MAC0_POS (1u << 16)
#define GV_F_MAC0_NEG (1u << 15)
#define GV_F_SX (1u << 14)
#define GV_F_SY (1u << 13)
#define GV_F_IR0 (1u << 12)

typedef struct { int32_t tr[3]; int32_t ofx, ofy; uint32_t h; int32_t dqa, dqb; } projection_setup;
typedef struct { uint32_t sxy, z; int32_t n, mac[3], ir[3]; uint32_t fl; } projected_vertex;

GV_INLINE int32_t gv_clamp(const int32_t v, const int32_t lo, const int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

/* read the projection controls, rebuild the rotation split matrix if it changed, park it in VFPU registers */
GV_INLINE void projection_setup_load(projection_setup *s)
{
    gte_matrix_sync_inl(GTE_VM_ROTATION, gr(R_CRT0), gr(R_CRT1), gr(R_CRT2), gr(R_CRT3), gr(R_CRT4));
    s->tr[0] = (int32_t)gr(R_CTRX); s->tr[1] = (int32_t)gr(R_CTRY); s->tr[2] = (int32_t)gr(R_CTRZ);
    s->ofx = (int32_t)gr(R_COFX); s->ofy = (int32_t)gr(R_COFY);
    s->h = gr(R_CH) & 0xffffu; s->dqa = (int16_t)gr(R_CDQA); s->dqb = (int32_t)gr(R_CDQB);
    const gte_split_matrix *m = &gte_slot_matrix[GTE_VM_ROTATION];
    __asm__ volatile (
        "lv.q    C400, 0(%0)\n"
        "lv.q    C410, 16(%0)\n"
        "lv.q    C420, 32(%0)\n"
        "lv.q    C500, 48(%0)\n"
        "lv.q    C510, 64(%0)\n"
        "lv.q    C520, 80(%0)\n"
        "vfim.s  S610, 0.0625\n"
        "vfim.s  S611, 16.0\n"
        "vfim.s  S612, 0.000244140625\n"
        "vfim.s  S613, 256.0\n"
        : : "r"(m) : "memory");
}

/* issue the matrix product of one vertex (xy word: x low half, y high half; z word: low half) - runs while the ALU works on the previous one */
GV_INLINE void vertex_products_start(const uint32_t xy, const uint32_t zw)
{
    const int32_t x = (int16_t)xy, y = (int32_t)xy >> 16, z = (int16_t)zw;
    __asm__ volatile (
        "mtv     %0, S600\n"
        "mtv     %1, S601\n"
        "mtv     %2, S602\n"
        "vi2f.t  C600, C600, 0\n"
        "vdot.t  S700, C400, C600\n"
        "vdot.t  S701, C410, C600\n"
        "vdot.t  S702, C420, C600\n"
        "vdot.t  S710, C500, C600\n"
        "vdot.t  S711, C510, C600\n"
        "vdot.t  S712, C520, C600\n"
        "vscl.t  C720, C700, S610\n"
        "vf2id.t C720, C720, 0\n"
        "vi2f.t  C720, C720, 0\n"
        "vscl.t  C730, C720, S611\n"
        "vsub.t  C730, C700, C730\n"
        "vscl.t  C730, C730, S613\n"
        "vadd.t  C730, C730, C710\n"
        "vscl.t  C730, C730, S612\n"
        "vf2id.t C730, C730, 0\n"
        "vi2f.t  C730, C730, 0\n"
        "vadd.t  C720, C720, C730\n"
        "vf2iz.t C720, C720, 0\n"
        : : "r"(x), "r"(y), "r"(z));
}
GV_INLINE void vertex_products_finish(int32_t k[3])
{
    uint32_t a, b, c;
    __asm__ volatile ("mfv %0, S720\n mfv %1, S721\n mfv %2, S722\n" : "=r"(a), "=r"(b), "=r"(c));
    k[0] = (int32_t)a; k[1] = (int32_t)b; k[2] = (int32_t)c;
}

/* depth cue of the last projected vertex: MAC0 = n * DQA + DQB, IR0 = MAC0 >> 12 clamped 0..0x1000.  Returns IR0, MAC0 in *mac0. */
GV_INLINE int32_t depth_cue(const int32_t n, const projection_setup *s, int32_t *mac0, uint32_t *fl)
{
    const int64_t v = (int64_t)n * s->dqa + s->dqb;
    if (v > 0x7fffffffLL) *fl |= GV_F_MAC0_POS; else if (v < -0x80000000LL) *fl |= GV_F_MAC0_NEG;
    *mac0 = (int32_t)(uint32_t)v;
    int32_t i0 = *mac0 >> 12;
    if (i0 < 0) { *fl |= GV_F_IR0; i0 = 0; } else if (i0 > 0x1000) { *fl |= GV_F_IR0; i0 = 0x1000; }
    return i0;
}

/* integer half of RTPS for one vertex given its floor(P / 4096) terms.  want_flags = 0 is the hot path (outputs only). */
GV_INLINE void project_vertex(const int32_t k[3], const projection_setup *s, const int want_flags, projected_vertex *o)
{
    const int32_t mac1 = (int32_t)((uint32_t)s->tr[0] + (uint32_t)k[0]), mac2 = (int32_t)((uint32_t)s->tr[1] + (uint32_t)k[1]),
                  mac3 = (int32_t)((uint32_t)s->tr[2] + (uint32_t)k[2]);
    const int32_t ir1 = gv_clamp(mac1, -0x8000, 0x7fff), ir2 = gv_clamp(mac2, -0x8000, 0x7fff);
    const int32_t z = gv_clamp(mac3, 0, 0xffff);
    uint32_t n;
    uint32_t divflag = 0;
    if (s->h >= (uint32_t)z * 2u) { n = 0x1ffffu; divflag = 1; }
    else {
        const uint32_t sz = (uint32_t)z, num = s->h << 16, q = num / sz, r = num - q * sz;
        n = q + ((r * 2u) >= sz);
        if (n > 0x1ffffu) { n = 0x1ffffu; divflag = 1; }
    }
    int32_t px = (int32_t)((uint32_t)n * (uint32_t)ir1 + (uint32_t)s->ofx) >> 16;
    int32_t py = (int32_t)((uint32_t)n * (uint32_t)ir2 + (uint32_t)s->ofy) >> 16;
    const int32_t pxc = gv_clamp(px, -0x400, 0x3ff), pyc = gv_clamp(py, -0x400, 0x3ff);
    o->sxy = ((uint32_t)pyc << 16) | ((uint32_t)pxc & 0xffffu);
    o->z = (uint32_t)z; o->n = (int32_t)n;
    o->mac[0] = mac1; o->mac[1] = mac2; o->mac[2] = mac3;
    o->ir[0] = ir1; o->ir[1] = ir2; o->ir[2] = gv_clamp(mac3, -0x8000, 0x7fff);
    if (!want_flags) { o->fl = 0; return; }
    uint32_t fl = 0;
    for (int i = 0; i < 3; i++) {
        const int64_t t = (int64_t)s->tr[i] + k[i];
        if (t > 0x7fffffffLL) fl |= GV_F_MAC1_POS >> i; else if (t < -0x80000000LL) fl |= GV_F_MAC1_NEG >> i;
        if (o->ir[i] != o->mac[i]) fl |= GV_F_IR1 >> i;
    }
    if (z != mac3) fl |= GV_F_SZ;
    if (divflag) fl |= GV_F_DIV;
    const int64_t vx = (int64_t)n * ir1 + s->ofx, vy = (int64_t)n * ir2 + s->ofy;
    if (vx > 0x7fffffffLL) fl |= GV_F_MAC0_POS; else if (vx < -0x80000000LL) fl |= GV_F_MAC0_NEG;
    if (vy > 0x7fffffffLL) fl |= GV_F_MAC0_POS; else if (vy < -0x80000000LL) fl |= GV_F_MAC0_NEG;
    if (px != pxc) fl |= GV_F_SX;
    if (py != pyc) fl |= GV_F_SY;
    o->fl = fl;
}
#endif
