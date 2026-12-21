/* gte_fast.c - every GTE command the game uses, executed directly on the VFPU-resident register file (no register sync).
 * Mirrors the reference model in gte.c (same saturation, rounding and FLAG rules); matrix products come from the inline VFPU kernel.
 * Runs between guest instructions: this file is compiled with every guest scratch register fixed (Makefile GTE_FIXED), so gte_fast_trampoline
 * saves only at/a0/ra/k0/hi/lo.  Consequences: everything is always_inline (no calls with arguments), no libc, no 64-bit division,
 * 64-bit products only as 32x32 (MUL).  The only entry is gte_fast_command(ins) (one argument, a0).
 * @service gte */
#include "gte_fast.h"
#include "gte_matrix_vfpu_inl.h"
#include "gte_regs_vfpu.h"

#define F_MAC1_POS (1u << 30)
#define F_MAC1_NEG (1u << 27)
#define F_IR1 (1u << 24)
#define F_IR3 (1u << 22)
#define F_R (1u << 21)
#define F_G (1u << 20)
#define F_B (1u << 19)
#define F_SZ (1u << 18)
#define F_DIV (1u << 17)
#define F_MAC0_POS (1u << 16)
#define F_MAC0_NEG (1u << 15)
#define F_SX (1u << 14)
#define F_SY (1u << 13)
#define F_IR0 (1u << 12)
#define INLINE static inline __attribute__((always_inline))
#define MUL(a, b) ((int64_t)(int32_t)(a) * (int32_t)(b))     /* 32x32 -> 64: one mult, never a libgcc call */

int gte_fast_handles(uint32_t ins)
{
    if ((ins >> 26) != 0x12 || !(ins & (1u << 25))) return 0;
    switch (ins & 0x3f) {
    case 0x01: case 0x30: case 0x06: case 0x2d: case 0x2e: case 0x12: case 0x0c: case 0x28: case 0x3d: case 0x3e:
    case 0x10: case 0x2a: case 0x11: case 0x1e: case 0x20: case 0x13: case 0x16: case 0x1b: case 0x3f: case 0x1c: case 0x14: case 0x29: return 1;
    }
    return 0;
}

/* ---- register helpers (i = 0..2 selects MAC1..3 / IR1..3) -------------------------------------------------------------------------------- */
INLINE void gw_mac(const int i, const uint32_t v) { if (i == 0) gw(R_MAC1, v); else if (i == 1) gw(R_MAC2, v); else gw(R_MAC3, v); }
INLINE void gw_ir(const int i, const uint32_t v) { if (i == 0) gw(R_IR1, v); else if (i == 1) gw(R_IR2, v); else gw(R_IR3, v); }
INLINE int32_t gr_mac(const int i) { return (int32_t)(i == 0 ? gr(R_MAC1) : i == 1 ? gr(R_MAC2) : gr(R_MAC3)); }
INLINE int32_t gr_ir(const int i) { return (int32_t)(i == 0 ? gr(R_IR1) : i == 1 ? gr(R_IR2) : gr(R_IR3)); }
INLINE int32_t gr_far(const int i) { return (int32_t)(i == 0 ? gr(R_CRFC) : i == 1 ? gr(R_CGFC) : gr(R_CBFC)); }
INLINE int32_t translation(const int cv, const int i)                  /* 0 TR, 1 BK, 2 FC, 3 none */
{
    if (cv == 0) return (int32_t)(i == 0 ? gr(R_CTRX) : i == 1 ? gr(R_CTRY) : gr(R_CTRZ));
    if (cv == 1) return (int32_t)(i == 0 ? gr(R_CRBK) : i == 1 ? gr(R_CGBK) : gr(R_CBBK));
    if (cv == 2) return gr_far(i);
    return 0;
}
INLINE void vertex(const int v, int32_t out[3])                         /* v = 0..2 input vector, 3 = IR1..3 */
{
    if (v == 3) { out[0] = gr_ir(0); out[1] = gr_ir(1); out[2] = gr_ir(2); return; }
    const uint32_t xy = gr(v == 0 ? R_VXY0 : v == 1 ? R_VXY1 : R_VXY2), zz = gr(v == 0 ? R_VZ0 : v == 1 ? R_VZ1 : R_VZ2);
    out[0] = (int16_t)xy; out[1] = (int16_t)(xy >> 16); out[2] = (int16_t)zz;
}

/* ---- accumulators and saturation ---------------------------------------------------------------------------------------------------- */
INLINE int64_t mac_wrap(const int64_t v, const int i, uint32_t *fl)       /* 44-bit MACi: overflow flags, then the sign-extended value */
{
    if (v > 0x7ffffffffffLL) *fl |= F_MAC1_POS >> i; else if (v < -0x80000000000LL) *fl |= F_MAC1_NEG >> i;
    return (v << 20) >> 20;
}
INLINE int32_t mac_store(const int i, const int64_t v, const int shift, uint32_t *fl)
{
    const int32_t r = (int32_t)(mac_wrap(v, i, fl) >> shift);
    gw_mac(i, (uint32_t)r); return r;
}
INLINE int32_t ir_store(const int i, int32_t v, const int lm, uint32_t *fl)
{
    const int32_t lo = lm ? 0 : -0x8000;
    if (v > 0x7fff) { *fl |= F_IR1 >> i; v = 0x7fff; } else if (v < lo) { *fl |= F_IR1 >> i; v = lo; }
    gw_ir(i, (uint32_t)v); return v;
}
INLINE int32_t clamp_ir(int32_t v, const int lm, const uint32_t f, uint32_t *fl)
{
    const int32_t lo = lm ? 0 : -0x8000;
    if (v > 0x7fff) { *fl |= f; return 0x7fff; }
    if (v < lo) { *fl |= f; return lo; }
    return v;
}
INLINE void mac0_store(const int64_t v, uint32_t *fl)
{
    if (v > 0x7fffffffLL) *fl |= F_MAC0_POS; else if (v < -0x80000000LL) *fl |= F_MAC0_NEG;
    gw(R_MAC0, (uint32_t)(int32_t)v);
}
INLINE int32_t clamp_u8(const int32_t v, const uint32_t f, uint32_t *fl) { if (v < 0) { *fl |= f; return 0; } if (v > 255) { *fl |= f; return 255; } return v; }
/* RGB FIFO <- MAC1..3 >> 4 clamped to 0..255 (code byte from RGBC).  Whole stage on the VFPU: MAC1..3 are C121 (S121..S123) and the FIFO is
 * C110 (RGB0..RGB2).  floor(MAC/16) via vi2f scale + vf2id, clamp with vmax/vmin, the three saturation flags come out as one weighted
 * horizontal add (every term and sum is exact in a float), the colour is packed the same way; only the code byte is OR-ed in on the CPU. */
INLINE void push_color(uint32_t *fl)
{
    const uint32_t code = (gr(R_RGBC) >> 24) & 255;
    uint32_t packed, flags;
    __asm__ volatile (
        "vi2f.t  C600, C121, 4\n"              /* MAC / 16 */
        "vf2id.t C600, C600, 0\n"              /* floor = arithmetic shift right 4 */
        "vi2f.t  C600, C600, 0\n"
        "vzero.t C610\n"
        "vfim.s  S623, 255.0\n"
        "vone.t  C620\n"
        "vscl.t  C620, C620, S623\n"
        "vmax.t  C630, C600, C610\n"
        "vmin.t  C630, C630, C620\n"           /* clamped 0..255 */
        "vsub.t  C700, C630, C600\n"
        "vabs.t  C700, C700\n"
        "vone.t  C710\n"
        "vmin.t  C700, C700, C710\n"           /* 1.0 where a channel saturated */
        "vfim.s  S720, 64.0\n"
        "vfim.s  S721, 32.0\n"
        "vfim.s  S722, 16.0\n"
        "vfim.s  S723, 32768.0\n"
        "vscl.t  C720, C720, S723\n"           /* 2^21, 2^20, 2^19 = F_R, F_G, F_B */
        "vmul.t  C700, C700, C720\n"
        "vfad.t  S713, C700\n"
        "vfim.s  S733, 256.0\n"
        "vfim.s  S730, 1.0\n"
        "vfim.s  S731, 256.0\n"
        "vfim.s  S732, 256.0\n"
        "vmul.s  S732, S732, S733\n"           /* 65536 for b: must be scaled BEFORE the weighting multiply */
        "vmul.t  C730, C630, C730\n"           /* r, 256 g, 65536 b */
        "vfad.t  S703, C730\n"                 /* r | g << 8 | b << 16 */
        "vf2iz.s S703, S703, 0\n"
        "vf2iz.s S713, S713, 0\n"
        "mfv     %0, S703\n"
        "mfv     %1, S713\n"
        "vmov.s  S110, S111\n"                 /* RGB0 <- RGB1 */
        "vmov.s  S111, S112\n"                 /* RGB1 <- RGB2 */
        : "=r"(packed), "=r"(flags) : : "memory");
    *fl |= flags;
    gw(R_RGB2, packed | code << 24);
}

/* ---- matrix * vector -------------------------------------------------------------------------------------------------------------- */
INLINE void products(const int slot, const int32_t v0, const int32_t v1, const int32_t v2, gte_mv_products *p)
{
    if (slot == GTE_VM_ROTATION) gte_matrix_sync_inl(slot, gr(R_CRT0), gr(R_CRT1), gr(R_CRT2), gr(R_CRT3), gr(R_CRT4));
    else if (slot == GTE_VM_LIGHT) gte_matrix_sync_inl(slot, gr(R_CL0), gr(R_CL1), gr(R_CL2), gr(R_CL3), gr(R_CL4));
    else if (slot == GTE_VM_LIGHT_COLOR) gte_matrix_sync_inl(slot, gr(R_CLC0), gr(R_CLC1), gr(R_CLC2), gr(R_CLC3), gr(R_CLC4));
    gte_matrix_vector_inl(slot, v0, v1, v2, p);
}
/* MACi from the VFPU products: sf=1 -> T + floor(P/4096); sf=0 -> low 32 bits of the 44-bit (T << 12) + P */
INLINE int32_t mac_from_products(const int i, const int32_t t, const gte_mv_products *p, const int sf, uint32_t *fl)
{
    if (!sf) {
        const int64_t v = ((int64_t)t << 12) + ((int64_t)p->h[i] << 8) + p->l[i];
        if (v > 0x7ffffffffffLL) *fl |= F_MAC1_POS >> i; else if (v < -0x80000000000LL) *fl |= F_MAC1_NEG >> i;
        return (int32_t)((v << 20) >> 20);
    }
    const int64_t s = (int64_t)t + p->k[i];
    if (s > 0x7fffffffLL) *fl |= F_MAC1_POS >> i; else if (s < -0x80000000LL) *fl |= F_MAC1_NEG >> i;
    return (int32_t)s;
}
/* MAC = (T << 12 + M V) >> shift, IR = sat(MAC).  cv = 2 (far colour) has the console's quirk: only the Y/Z terms reach MAC. */
INLINE void matrix_vector(const int slot, const int32_t *v, const int cv, const int sf, const int lm, uint32_t *fl)
{
    gte_mv_products p;
    products(slot, v[0], v[1], v[2], &p);
    if (cv == 2) {
        gte_mv_products q;
        products(slot, 0, v[1], v[2], &q);
        products(slot, v[0], 0, 0, &p);
        for (int i = 0; i < 3; i++) {
            const int64_t t = (int64_t)translation(cv, i) * 0x1000, m0 = ((int64_t)p.h[i] << 8) + p.l[i], m12 = ((int64_t)q.h[i] << 8) + q.l[i];
            mac_wrap(t + m0, i, fl);
            const int32_t m = mac_store(i, m12, sf ? 12 : 0, fl);
            ir_store(i, m, lm, fl);
        }
        return;
    }
    for (int i = 0; i < 3; i++) {
        const int32_t m = mac_from_products(i, translation(cv, i), &p, sf, fl);
        gw_mac(i, (uint32_t)m);
        ir_store(i, m, lm, fl);
    }
}

/* ---- perspective ------------------------------------------------------------------------------------------------------------------- */
INLINE uint32_t divide_h_by_sz3(uint32_t *fl)                    /* (H << 16) / SZ3 rounded, saturated to 0x1ffff (32-bit arithmetic only) */
{
    const uint32_t h = gr(R_CH) & 0xffffu, sz = gr(R_SZ3) & 0xffffu;
    if (sz == 0 || h >= sz * 2u) { *fl |= F_DIV; return 0x1ffff; }
    const uint32_t num = h << 16, q = num / sz, r = num - q * sz;
    uint32_t n = q + ((r * 2u) >= sz);
    if (n > 0x1ffff) { *fl |= F_DIV; n = 0x1ffff; }
    return n;
}
INLINE void rtp_vertex(const int v, const int sf, const int lm, const int last, uint32_t *fl)
{
    int32_t vec[3]; vertex(v, vec);
    gte_mv_products p; products(GTE_VM_ROTATION, vec[0], vec[1], vec[2], &p);
    const int32_t mac1 = mac_from_products(0, (int32_t)gr(R_CTRX), &p, sf, fl), mac2 = mac_from_products(1, (int32_t)gr(R_CTRY), &p, sf, fl),
                  mac3 = mac_from_products(2, (int32_t)gr(R_CTRZ), &p, sf, fl);
    gw(R_MAC1, (uint32_t)mac1); gw(R_MAC2, (uint32_t)mac2); gw(R_MAC3, (uint32_t)mac3);
    const int32_t ir1 = clamp_ir(mac1, lm, F_IR1, fl), ir2 = clamp_ir(mac2, lm, F_IR1 >> 1, fl), ir3 = clamp_ir(mac3, lm, F_IR3, fl);
    gw(R_IR1, (uint32_t)ir1); gw(R_IR2, (uint32_t)ir2); gw(R_IR3, (uint32_t)ir3);
    int32_t z = mac3 >> ((1 - sf) * 12);                                       /* push SZ */
    if (z < 0) { *fl |= F_SZ; z = 0; } else if (z > 0xffff) { *fl |= F_SZ; z = 0xffff; }
    gw(R_SZ0, gr(R_SZ1)); gw(R_SZ1, gr(R_SZ2)); gw(R_SZ2, gr(R_SZ3)); gw(R_SZ3, (uint32_t)z);
    const int32_t n = (int32_t)divide_h_by_sz3(fl);
    mac0_store(MUL(n, ir1) + (int32_t)gr(R_COFX), fl); int32_t px = (int32_t)gr(R_MAC0) >> 16;
    mac0_store(MUL(n, ir2) + (int32_t)gr(R_COFY), fl); int32_t py = (int32_t)gr(R_MAC0) >> 16;
    if (px < -0x400) { *fl |= F_SX; px = -0x400; } else if (px > 0x3ff) { *fl |= F_SX; px = 0x3ff; }
    if (py < -0x400) { *fl |= F_SY; py = -0x400; } else if (py > 0x3ff) { *fl |= F_SY; py = 0x3ff; }
    gw(R_SXY0, gr(R_SXY1)); gw(R_SXY1, gr(R_SXY2)); gw(R_SXY2, ((uint32_t)py << 16) | ((uint32_t)px & 0xffffu));
    if (last) {
        mac0_store(MUL(n, (int16_t)gr(R_CDQA)) + (int32_t)gr(R_CDQB), fl);
        int32_t i0 = (int32_t)gr(R_MAC0) >> 12;
        if (i0 < 0) { *fl |= F_IR0; i0 = 0; } else if (i0 > 0x1000) { *fl |= F_IR0; i0 = 0x1000; }
        gw(R_IR0, (uint32_t)i0);
    }
}
INLINE void average_z(const int count, uint32_t *fl)             /* AVSZ3 (3) / AVSZ4 (4): OTZ = ZSF * sum(SZ) >> 12 */
{
    int32_t sum = (int32_t)((gr(R_SZ1) & 0xffffu) + (gr(R_SZ2) & 0xffffu) + (gr(R_SZ3) & 0xffffu));
    if (count == 4) sum += (int32_t)(gr(R_SZ0) & 0xffffu);
    mac0_store(MUL((int16_t)gr(count == 3 ? R_CZSF3 : R_CZSF4), sum), fl);
    int32_t o = (int32_t)gr(R_MAC0) >> 12;
    if (o < 0) { *fl |= F_SZ; o = 0; } else if (o > 0xffff) { *fl |= F_SZ; o = 0xffff; }
    gw(R_OTZ, (uint32_t)o);
}

/* ---- lighting / colour ------------------------------------------------------------------------------------------------------------- */
INLINE void light_stage(const int v, const int sf, uint32_t *fl)       /* IR = sat(BK + LCM * sat(LLM * V)), both stages clamp at 0 */
{
    int32_t vec[3]; vertex(v, vec);
    matrix_vector(GTE_VM_LIGHT, vec, 3, sf, 1, fl);
    int32_t ir[3] = { gr_ir(0), gr_ir(1), gr_ir(2) };
    matrix_vector(GTE_VM_LIGHT_COLOR, ir, 1, sf, 1, fl);
}
INLINE void interpolate_far(const int sf, const int64_t base[3], uint32_t *fl)       /* MAC = base + (FC - base) * IR0, base in 12 fractional bits */
{
    const int shift = sf ? 12 : 0;
    for (int i = 0; i < 3; i++) {
        const int64_t d = ((int64_t)gr_far(i) << 12) - base[i];
        const int32_t t = (int32_t)(mac_wrap(d, i, fl) >> shift);
        ir_store(i, t, 0, fl);
        mac_store(i, MUL(gr_ir(i), (int32_t)gr(R_IR0)) + base[i], shift, fl);
        ir_store(i, gr_mac(i), 0, fl);
    }
}
INLINE void color_from_ir(const int sf, const int far, uint32_t *fl)
{
    const uint32_t rgbc = gr(R_RGBC);
    int64_t base[3];
    for (int i = 0; i < 3; i++) base[i] = (int64_t)MUL((int32_t)((rgbc >> (8 * i)) & 255), gr_ir(i)) << 4;
    if (far) interpolate_far(sf, base, fl);
    else for (int i = 0; i < 3; i++) { mac_store(i, base[i], sf ? 12 : 0, fl); ir_store(i, gr_mac(i), 1, fl); }
    push_color(fl);
}
INLINE void op_nc(const int v, const int sf, const int mode, uint32_t *fl)   /* mode 0 NCS, 1 NCCS (colour), 2 NCDS (colour + depth cue) */
{
    light_stage(v, sf, fl);
    if (mode == 0) { push_color(fl); return; }
    color_from_ir(sf, mode == 2, fl);
}
INLINE void op_dpcs(const int sf, const uint32_t rgb, uint32_t *fl)       /* depth-cue a colour (DPCS / DPCT) */
{
    int64_t base[3];
    for (int i = 0; i < 3; i++) base[i] = (int64_t)((rgb >> (8 * i)) & 255) << 16;
    interpolate_far(sf, base, fl);
    push_color(fl);
}
INLINE void color_matrix_stage(const int sf, uint32_t *fl)             /* CC / CDP first half: IR = sat(BK + LCM * IR) */
{
    int32_t ir[3] = { gr_ir(0), gr_ir(1), gr_ir(2) };
    matrix_vector(GTE_VM_LIGHT_COLOR, ir, 1, sf, 1, fl);
}

/* ---- MVMVA and the vector helpers --------------------------------------------------------------------------------------------------- */
INLINE int32_t rot_diagonal(const int i)
{
    return i == 0 ? (int16_t)gr(R_CRT0) : i == 1 ? (int16_t)gr(R_CRT2) : (int16_t)gr(R_CRT4);
}
INLINE void mvmva(const uint32_t ins, const int sf, const int lm, uint32_t *fl)
{
    const int mx = (ins >> 17) & 3, v = (ins >> 15) & 3, cv = (ins >> 13) & 3;
    int32_t vec[3]; vertex(v, vec);
    if (mx == 3) {                                                       /* the "garbage matrix": -R<<4, R<<4, IR0, then RT13 / RT22 */
        const int32_t r = (int32_t)(gr(R_RGBC) & 255), rt13 = (int16_t)gr(R_CRT1), rt22 = (int16_t)gr(R_CRT2);
        const int32_t m[9] = { -(r << 4), r << 4, (int32_t)gr(R_IR0), rt13, rt13, rt13, rt22, rt22, rt22 };
        gte_matrix_load_inl(GTE_VM_SCRATCH, m);
        gte_mv_products p;
        gte_matrix_vector_inl(GTE_VM_SCRATCH, vec[0], vec[1], vec[2], &p);
        if (cv == 2) {
            gte_mv_products q;
            gte_matrix_vector_inl(GTE_VM_SCRATCH, 0, vec[1], vec[2], &q);
            gte_matrix_vector_inl(GTE_VM_SCRATCH, vec[0], 0, 0, &p);
            for (int i = 0; i < 3; i++) {
                const int64_t t = (int64_t)translation(cv, i) * 0x1000, m0 = ((int64_t)p.h[i] << 8) + p.l[i], m12 = ((int64_t)q.h[i] << 8) + q.l[i];
                mac_wrap(t + m0, i, fl);
                ir_store(i, mac_store(i, m12, sf ? 12 : 0, fl), lm, fl);
            }
        } else for (int i = 0; i < 3; i++) {
            const int32_t mc = mac_from_products(i, translation(cv, i), &p, sf, fl);
            gw_mac(i, (uint32_t)mc); ir_store(i, mc, lm, fl);
        }
        return;
    }
    matrix_vector(mx == 0 ? GTE_VM_ROTATION : mx == 1 ? GTE_VM_LIGHT : GTE_VM_LIGHT_COLOR, vec, cv, sf, lm, fl);
}

void gte_fast_command(uint32_t ins)
{
    uint32_t fl = 0;
    const int sf = (ins >> 19) & 1, lm = (ins >> 10) & 1, shift = sf ? 12 : 0;
    switch (ins & 0x3f) {
    case 0x01: rtp_vertex(0, sf, lm, 1, &fl); break;                                                   /* RTPS */
    case 0x30: rtp_vertex(0, sf, lm, 0, &fl); rtp_vertex(1, sf, lm, 0, &fl); rtp_vertex(2, sf, lm, 1, &fl); break;   /* RTPT */
    case 0x06: {                                                                                       /* NCLIP */
        const uint32_t a = gr(R_SXY0), b = gr(R_SXY1), c = gr(R_SXY2);
        const int32_t x0 = (int16_t)a, y0 = (int16_t)(a >> 16), x1 = (int16_t)b, y1 = (int16_t)(b >> 16), x2 = (int16_t)c, y2 = (int16_t)(c >> 16);
        mac0_store(MUL(x0, y1) + MUL(x1, y2) + MUL(x2, y0) - MUL(x0, y2) - MUL(x1, y0) - MUL(x2, y1), &fl); break; }
    case 0x2d: average_z(3, &fl); break;                                                                /* AVSZ3 */
    case 0x2e: average_z(4, &fl); break;                                                                /* AVSZ4 */
    case 0x12: mvmva(ins, sf, lm, &fl); break;                                                          /* MVMVA */
    case 0x0c: {                                                                                        /* OP: cross product with the rotation diagonal */
        const int32_t d1 = rot_diagonal(0), d2 = rot_diagonal(1), d3 = rot_diagonal(2), i1 = gr_ir(0), i2 = gr_ir(1), i3 = gr_ir(2);
        mac_store(0, MUL(d2, i3) - MUL(d3, i2), shift, &fl); mac_store(1, MUL(d3, i1) - MUL(d1, i3), shift, &fl); mac_store(2, MUL(d1, i2) - MUL(d2, i1), shift, &fl);
        for (int i = 0; i < 3; i++) ir_store(i, gr_mac(i), lm, &fl);
        break; }
    case 0x28: for (int i = 0; i < 3; i++) { mac_store(i, MUL(gr_ir(i), gr_ir(i)), shift, &fl); ir_store(i, gr_mac(i), lm, &fl); } break;   /* SQR */
    case 0x3d: for (int i = 0; i < 3; i++) { mac_store(i, MUL(gr_ir(i), (int32_t)gr(R_IR0)), shift, &fl); ir_store(i, gr_mac(i), lm, &fl); } push_color(&fl); break;   /* GPF */
    case 0x3e: for (int i = 0; i < 3; i++) { mac_store(i, ((int64_t)gr_mac(i) << shift) + MUL(gr_ir(i), (int32_t)gr(R_IR0)), shift, &fl); ir_store(i, gr_mac(i), lm, &fl); } push_color(&fl); break;   /* GPL */
    case 0x10: op_dpcs(sf, gr(R_RGBC), &fl); break;                                                     /* DPCS */
    case 0x2a: op_dpcs(sf, gr(R_RGB0), &fl); op_dpcs(sf, gr(R_RGB0), &fl); op_dpcs(sf, gr(R_RGB0), &fl); break;   /* DPCT */
    case 0x11: { int64_t base[3]; for (int i = 0; i < 3; i++) base[i] = (int64_t)gr_ir(i) << 12; interpolate_far(sf, base, &fl); push_color(&fl); break; }   /* INTPL */
    case 0x1e: op_nc(0, sf, 0, &fl); break;                                                             /* NCS */
    case 0x20: op_nc(0, sf, 0, &fl); op_nc(1, sf, 0, &fl); op_nc(2, sf, 0, &fl); break;                 /* NCT */
    case 0x13: op_nc(0, sf, 2, &fl); break;                                                             /* NCDS */
    case 0x16: op_nc(0, sf, 2, &fl); op_nc(1, sf, 2, &fl); op_nc(2, sf, 2, &fl); break;                 /* NCDT */
    case 0x1b: op_nc(0, sf, 1, &fl); break;                                                             /* NCCS */
    case 0x3f: op_nc(0, sf, 1, &fl); op_nc(1, sf, 1, &fl); op_nc(2, sf, 1, &fl); break;                 /* NCCT */
    case 0x1c: color_matrix_stage(sf, &fl); color_from_ir(sf, 0, &fl); break;                           /* CC */
    case 0x14: color_matrix_stage(sf, &fl); color_from_ir(sf, 1, &fl); break;                           /* CDP */
    case 0x29: color_from_ir(sf, 1, &fl); break;                                                        /* DCPL */
    }
    if (fl & 0x7f87e000u) fl |= 0x80000000u;
    gw(R_CFLAG, fl);
}
