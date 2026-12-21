/* gte.c - GTE register file, register/memory moves and the geometry/colour operations the game uses.
 * Fixed-point, bit-exact to the console where the game can see it (MAC/IR saturation, FLAG bits, colour FIFO).  Every matrix * vector
 * product (RTPS/RTPT, MVMVA, the NCxx/CC/CDP light stages) runs on the VFPU (gte_matrix_vfpu.c); the ALU only does flags and registers.
 * @service gte */
#include "gte.h"
#include "gte_matrix_vfpu.h"
#include "de_log.h"
#include "trace.h"
#include <string.h>

enum { VXY0, VZ0, VXY1, VZ1, VXY2, VZ2, RGBC, OTZ, IR0, IR1, IR2, IR3, SXY0, SXY1, SXY2, SXYP, SZ0, SZ1, SZ2, SZ3, RGB0, RGB1, RGB2, RES1,
       MAC0, MAC1, MAC2, MAC3, IRGB, ORGB, LZCS, LZCR };
enum { RT_0, RT_1, RT_2, RT_3, RT_4, TRX, TRY, TRZ, L_0, L_1, L_2, L_3, L_4, RBK, GBK, BBK, LC_0, LC_1, LC_2, LC_3, LC_4, RFC, GFC, BFC,
       OFX, OFY, HREG, DQA, DQB, ZSF3, ZSF4, FLAG };

static struct { int32_t d[32]; int32_t c[32]; } g __attribute__((aligned(16)));
static uint32_t g_ops;

#define F_MAC1_POS (1u << 30)
#define F_MAC2_POS (1u << 29)
#define F_MAC3_POS (1u << 28)
#define F_MAC1_NEG (1u << 27)
#define F_MAC2_NEG (1u << 26)
#define F_MAC3_NEG (1u << 25)
#define F_IR1 (1u << 24)
#define F_IR2 (1u << 23)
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

/* ---- the register file lives in VFPU matrices 0..3: register n (data 0..31, control 32..63) is single S[m=n>>4][c=(n>>2)&3][r=n&3].
 * Plain moves/loads/stores run natively on it (gte_native_word, patched at load); the C model below works on the copy g, synced around every trap. */
static void sync_in(void)
{
    int32_t t[64] __attribute__((aligned(16)));
    __asm__ volatile (
        "sv.q C000, 0(%0)\n sv.q C010, 16(%0)\n sv.q C020, 32(%0)\n sv.q C030, 48(%0)\n"
        "sv.q C100, 64(%0)\n sv.q C110, 80(%0)\n sv.q C120, 96(%0)\n sv.q C130, 112(%0)\n"
        "sv.q C200, 128(%0)\n sv.q C210, 144(%0)\n sv.q C220, 160(%0)\n sv.q C230, 176(%0)\n"
        "sv.q C300, 192(%0)\n sv.q C310, 208(%0)\n sv.q C320, 224(%0)\n sv.q C330, 240(%0)\n" : : "r"(t) : "memory");
    memcpy(&g, t, sizeof g);
    g.d[SXYP] = g.d[SXY2];
}
static void sync_out(void)
{
    __asm__ volatile (
        "lv.q C000, 0(%0)\n lv.q C010, 16(%0)\n lv.q C020, 32(%0)\n lv.q C030, 48(%0)\n"
        "lv.q C100, 64(%0)\n lv.q C110, 80(%0)\n lv.q C120, 96(%0)\n lv.q C130, 112(%0)\n"
        "lv.q C200, 128(%0)\n lv.q C210, 144(%0)\n lv.q C220, 160(%0)\n lv.q C230, 176(%0)\n"
        "lv.q C300, 192(%0)\n lv.q C310, 208(%0)\n lv.q C320, 224(%0)\n lv.q C330, 240(%0)\n" : : "r"(&g) : "memory");
}
void gte_reset(void) { memset(&g, 0, sizeof g); g_ops = 0; sync_out(); }

/* VFPU register field of GTE register n (VFPU single: row*32 + matrix*4 + column) */
static uint32_t vfpu_idx(uint32_t n) { return (n & 3) * 32 + (n >> 4) * 4 + ((n >> 2) & 3); }
/* Which registers the game may touch natively.  Reads: everything whose stored value is already what the game must see (the C model keeps
 * IR/SZ/OTZ/control values canonical, and only writes through the trap can be non-canonical).  Writes: raw 32-bit stores are exact except for
 * the registers the GTE sign-extends / ignores / derives (IR, SZ, OTZ, SXYP, IRGB, ORGB, LZCR; control: 16-bit matrix/H/DQA/ZSF words, FLAG). */
#define BIT(n) (1u << (n))
static int data_read_native(uint32_t n) { return !((BIT(VZ0) | BIT(VZ1) | BIT(VZ2) | BIT(SXYP) | BIT(IRGB) | BIT(ORGB) | BIT(LZCR)) >> n & 1); }
static int data_write_native(uint32_t n) { return !((BIT(OTZ) | BIT(IR0) | BIT(IR1) | BIT(IR2) | BIT(IR3) | BIT(SXYP) | BIT(SZ0) | BIT(SZ1) | BIT(SZ2) | BIT(SZ3) | BIT(IRGB) | BIT(ORGB) | BIT(LZCR)) >> n & 1); }
static int ctrl_write_native(uint32_t n) { return !((BIT(RT_4) | BIT(L_4) | BIT(LC_4) | BIT(HREG) | BIT(DQA) | BIT(ZSF3) | BIT(ZSF4) | BIT(FLAG)) >> n & 1); }

/* Load-time rewrite of one cop2 instruction into its single VFPU equivalent (same word position).  0 = keep it trapped (commands, special regs). */
uint32_t gte_native_word(uint32_t ins)
{
    const uint32_t op = ins >> 26, rs = (ins >> 21) & 31, rt = (ins >> 16) & 31, rd = (ins >> 11) & 31;
    if (op == 0x32 || op == 0x3a) {                                                            /* lwc2 -> lv.s, swc2 -> sv.s (offset is a multiple of 4) */
        if ((ins & 3) || !(op == 0x32 ? data_write_native(rt) : data_read_native(rt))) return 0;
        const uint32_t idx = vfpu_idx(rt);
        return (op == 0x32 ? 0xc8000000u : 0xe8000000u) | (ins & 0x03e00000u) | ((idx & 31) << 16) | (ins & 0xfffcu) | (idx >> 5);
    }
    if (op != 0x12 || (ins & (1u << 25))) return 0;
    switch (rs) {
    case 0: return rt == 0 ? 0x00000000u : data_read_native(rd) ? 0x48600000u | rt << 16 | vfpu_idx(rd) : 0;               /* mfc2 -> mfv */
    case 2: return rt == 0 ? 0x00000000u : 0x48600000u | rt << 16 | vfpu_idx(32 + rd);                                     /* cfc2 -> mfv */
    case 4: return data_write_native(rd) ? 0x48e00000u | rt << 16 | vfpu_idx(rd) : 0;                                      /* mtc2 -> mtv */
    case 6: return ctrl_write_native(rd) ? 0x48e00000u | rt << 16 | vfpu_idx(32 + rd) : 0;                                 /* ctc2 -> mtv */
    }
    return 0;
}

/* ---- inline stubs: the cop2 moves that need a 16-bit extend / mask / FIFO push stay off the trap.  The patch stub holds these words directly
 * (hwtrap.c emit_call), using k0/k1 as scratch, so no register save and no C call is involved.  Returns the word count, 0 = keep trapped. */
#define K0 26
#define K1 27
#define MFV(rt, n)   (0x48600000u | (uint32_t)(rt) << 16 | vfpu_idx(n))
#define MTV(rt, n)   (0x48e00000u | (uint32_t)(rt) << 16 | vfpu_idx(n))
#define SEH(rd, rt)  (0x7c000620u | (uint32_t)(rt) << 16 | (uint32_t)(rd) << 11)
#define ANDI(rt, rs, i) (0x30000000u | (uint32_t)(rs) << 21 | (uint32_t)(rt) << 16 | ((i) & 0xffffu))
#define SRA(rd, rt, sa) (0x00000003u | (uint32_t)(rt) << 16 | (uint32_t)(rd) << 11 | (uint32_t)(sa) << 6)
#define SLL(rd, rt, sa) (0x00000000u | (uint32_t)(rt) << 16 | (uint32_t)(rd) << 11 | (uint32_t)(sa) << 6)
#define ALU(fn, rd, rs, rt) ((uint32_t)(rs) << 21 | (uint32_t)(rt) << 16 | (uint32_t)(rd) << 11 | (fn))
#define CLZ(rd, rs)  ((uint32_t)(rs) << 21 | (uint32_t)(rd) << 11 | 0x16u)
#define LUI(rt, i)   (0x3c000000u | (uint32_t)(rt) << 16 | ((i) & 0xffffu))
#define ORI(rt, rs, i) (0x34000000u | (uint32_t)(rs) << 21 | (uint32_t)(rt) << 16 | ((i) & 0xffffu))

static int inline_read(uint32_t n, uint32_t dst, uint32_t *w)          /* GTE data register n -> CPU register dst, exactly data_read() */
{
    if (n == VZ0 || n == VZ1 || n == VZ2) { w[0] = MFV(dst, n); w[1] = SEH(dst, dst); return 2; }
    if (n == SXYP) { w[0] = MFV(dst, SXY2); return 1; }
    if (n == LZCR) { w[0] = MFV(dst, LZCS); w[1] = SRA(K1, dst, 31); w[2] = ALU(0x26, dst, dst, K1); w[3] = CLZ(dst, dst); return 4; }   /* clz of (x ^ sign) = clz or clo */
    return 0;
}
static int inline_write(uint32_t n, uint32_t val, uint32_t *w)         /* CPU register val -> GTE data register n, exactly data_write() */
{
    if (n == IR0 || n == IR1 || n == IR2 || n == IR3) { w[0] = SEH(K0, val); w[1] = MTV(K0, n); return 2; }
    if (n == OTZ || n == SZ0 || n == SZ1 || n == SZ2 || n == SZ3) { w[0] = ANDI(K0, val, 0xffff); w[1] = MTV(K0, n); return 2; }
    if (n == SXYP) { w[0] = MFV(K0, SXY1); w[1] = MTV(K0, SXY0); w[2] = MFV(K0, SXY2); w[3] = MTV(K0, SXY1); w[4] = MTV(val, SXY2); return 5; }
    if (n == ORGB || n == LZCR) { w[0] = 0; return 1; }                                     /* read-only registers: the write is ignored */
    return 0;
}
static int inline_ctrl_write(uint32_t n, uint32_t val, uint32_t *w)    /* ctc2 into the 16-bit and FLAG control registers, exactly ctrl_write() */
{
    if (n == RT_4 || n == L_4 || n == LC_4 || n == HREG || n == DQA || n == ZSF3 || n == ZSF4) { w[0] = SEH(K0, val); w[1] = MTV(K0, 32 + n); return 2; }
    if (n == FLAG) {
        w[0] = LUI(K0, 0x7fff); w[1] = ORI(K0, K0, 0xf000); w[2] = ALU(0x24, K0, val, K0);
        w[3] = LUI(K1, 0x7f87); w[4] = ORI(K1, K1, 0xe000); w[5] = ALU(0x24, K1, K1, K0);
        w[6] = ALU(0x2b, K1, 0, K1); w[7] = SLL(K1, K1, 31); w[8] = ALU(0x25, K0, K0, K1); w[9] = MTV(K0, 32 + n); return 10;
    }
    return 0;
}
int gte_inline_words(uint32_t ins, uint32_t *w)
{
    const uint32_t op = ins >> 26, rs = (ins >> 21) & 31, rt = (ins >> 16) & 31, rd = (ins >> 11) & 31;
    const uint32_t base = rs, imm = ins & 0xffffu;
    int n;
    if (op == 0x32) {                                                                        /* lwc2 rt, imm(base): load, then the write rule of register rt */
        w[0] = 0x8c000000u | base << 21 | K1 << 16 | imm;
        n = inline_write(rt, K1, w + 1); return n ? n + 1 : 0;
    }
    if (op == 0x3a) {                                                                        /* swc2 rt, imm(base): the read rule of register rt, then store */
        n = inline_read(rt, K0, w); if (!n) return 0;
        w[n] = 0xac000000u | base << 21 | K0 << 16 | imm; return n + 1;
    }
    if (op != 0x12 || (ins & (1u << 25))) return 0;
    switch (rs) {
    case 0: return rt ? inline_read(rd, rt, w) : 0;                                         /* mfc2 */
    case 4: return inline_write(rd, rt, w);                                                 /* mtc2 */
    case 6: return inline_ctrl_write(rd, rt, w);                                            /* ctc2 */
    }
    return 0;
}
uint32_t gte_op_count(void) { return g_ops; }

static inline int32_t sext16(int32_t v) { return (int16_t)v; }
static inline uint32_t flag_get(void) { return (uint32_t)g.c[FLAG]; }
static inline void flag_set(uint32_t f) { g.c[FLAG] |= (int32_t)f; }

/* 44-bit MAC1..3: overflow flags, then the sign-extended 44-bit value */
static int64_t mac_check(int64_t v, uint32_t pos, uint32_t neg)
{
    if (v > 0x7ffffffffffLL) flag_set(pos); else if (v < -0x80000000000LL) flag_set(neg);
    return (v << 20) >> 20;
}
static inline int32_t mac_store(int i, int64_t v, int shift)         /* i = 1..3 */
{
    static const uint32_t P[4] = { 0, F_MAC1_POS, F_MAC2_POS, F_MAC3_POS }, N[4] = { 0, F_MAC1_NEG, F_MAC2_NEG, F_MAC3_NEG };
    const int32_t r = (int32_t)(mac_check(v, P[i], N[i]) >> shift);
    g.d[MAC0 + i] = r; return r;
}
static inline int32_t ir_store(int i, int32_t v, int lm)             /* i = 1..3 */
{
    static const uint32_t F[4] = { 0, F_IR1, F_IR2, F_IR3 };
    const int32_t lo = lm ? 0 : -0x8000;
    if (v > 0x7fff) { flag_set(F[i]); v = 0x7fff; } else if (v < lo) { flag_set(F[i]); v = lo; }
    g.d[IR0 + i] = v; return v;
}
static inline void mac0_store(int64_t v)
{
    if (v > 0x7fffffffLL) flag_set(F_MAC0_POS); else if (v < -0x80000000LL) flag_set(F_MAC0_NEG);
    g.d[MAC0] = (int32_t)v;
}
static inline int32_t clamp_u8(int32_t v, uint32_t f) { if (v < 0) { flag_set(f); return 0; } if (v > 255) { flag_set(f); return 255; } return v; }

static void push_color(void)
{
    const uint32_t code = ((uint32_t)g.d[RGBC] >> 24) & 255;
    const int32_t r = clamp_u8(g.d[MAC1] >> 4, F_R), gg = clamp_u8(g.d[MAC2] >> 4, F_G), b = clamp_u8(g.d[MAC3] >> 4, F_B);
    g.d[RGB0] = g.d[RGB1]; g.d[RGB1] = g.d[RGB2];
    g.d[RGB2] = (int32_t)((uint32_t)r | (uint32_t)gg << 8 | (uint32_t)b << 16 | code << 24);
}
static void push_sz(int32_t v)
{
    if (v < 0) { flag_set(F_SZ); v = 0; } else if (v > 0xffff) { flag_set(F_SZ); v = 0xffff; }
    g.d[SZ0] = g.d[SZ1]; g.d[SZ1] = g.d[SZ2]; g.d[SZ2] = g.d[SZ3]; g.d[SZ3] = v;
}
static void push_sxy(int32_t x, int32_t y)
{
    if (x < -0x400) { flag_set(F_SX); x = -0x400; } else if (x > 0x3ff) { flag_set(F_SX); x = 0x3ff; }
    if (y < -0x400) { flag_set(F_SY); y = -0x400; } else if (y > 0x3ff) { flag_set(F_SY); y = 0x3ff; }
    g.d[SXY0] = g.d[SXY1]; g.d[SXY1] = g.d[SXY2];
    g.d[SXY2] = (int32_t)(((uint32_t)y << 16) | ((uint32_t)x & 0xffffu)); g.d[SXYP] = g.d[SXY2];
}

/* ---- matrices / vectors ------------------------------------------------------------------------------------------------------------ */
static inline int32_t cm(int base, int row, int col)               /* 3x3 matrix packed two s16 per control word, row-major */
{
    const int idx = row * 3 + col; const uint32_t w = (uint32_t)g.c[base + (idx >> 1)];
    return (idx & 1) ? (int16_t)(w >> 16) : (int16_t)w;
}
static inline int32_t vec_get(int v, int axis)
{
    if (v == 3) return g.d[IR1 + axis];
    const uint32_t xy = (uint32_t)g.d[VXY0 + v * 2];
    return axis == 0 ? (int16_t)xy : axis == 1 ? (int16_t)(xy >> 16) : (int16_t)g.d[VZ0 + v * 2];
}
static inline int32_t tr_get(int cv, int axis) { return cv == 0 ? g.c[TRX + axis] : cv == 1 ? g.c[RBK + axis] : cv == 2 ? g.c[RFC + axis] : 0; }

static int slot_of(int mbase) { return mbase == RT_0 ? GTE_VM_ROTATION : mbase == L_0 ? GTE_VM_LIGHT : GTE_VM_LIGHT_COLOR; }
static void matrix_sync(int mbase) { gte_vfpu_matrix_sync(slot_of(mbase), (const uint32_t *)&g.c[mbase]); }   /* rebuilds only when the control words changed */
static void products(int mbase, const int32_t v[3], gte_mv_products *p) { matrix_sync(mbase); gte_vfpu_matrix_vector(slot_of(mbase), v, p); }

/* MACi = (T_i << 12 + P_i) >> shift with P_i from the VFPU: sf=1 uses k = floor(P/4096) (MAC = T + k, wraps/flags like the 44-bit accumulator),
 * sf=0 keeps the exact 44-bit value (T << 12) + 256 h + l. */
static int32_t mac_store_products(int i, int32_t t, const gte_mv_products *p, int sf)
{
    if (!sf) return mac_store(i + 1, ((int64_t)t << 12) + ((int64_t)p->h[i] << 8) + p->l[i], 0);
    const int64_t s = (int64_t)t + p->k[i];
    if (s > 0x7fffffffLL) flag_set(F_MAC1_POS >> i); else if (s < -0x80000000LL) flag_set(F_MAC1_NEG >> i);
    return g.d[MAC1 + i] = (int32_t)s;
}

/* MACi = (T_i << 12 + M_i . V) >> shift   (cv = 2, the far colour, has the console's known quirk: only the Y/Z terms reach MAC) */
static void matrix_vector_products(const gte_mv_products *p, const gte_mv_products *quirk, int cv, int sf, int lm)
{
    const int shift = sf ? 12 : 0;
    for (int i = 0; i < 3; i++) {
        if (cv == 2) {                                                /* p = column 0 term only, quirk = columns 1 and 2 */
            const int64_t t = (int64_t)tr_get(cv, i) * 0x1000, m0 = ((int64_t)p->h[i] << 8) + p->l[i], m12 = ((int64_t)quirk->h[i] << 8) + quirk->l[i];
            mac_check(t + m0, F_MAC1_POS >> i, F_MAC1_NEG >> i);
            mac_store(i + 1, m12, shift);
        } else mac_store_products(i, tr_get(cv, i), p, sf);
        ir_store(i + 1, g.d[MAC1 + i], lm);
    }
    (void)shift;
}
static void matrix_vector(int mbase, const int32_t v[3], int cv, int sf, int lm)
{
    gte_mv_products p, q = {{0}};
    if (cv == 2) {
        const int32_t a[3] = { v[0], 0, 0 }, b[3] = { 0, v[1], v[2] };
        products(mbase, a, &p); products(mbase, b, &q);
    } else products(mbase, v, &p);
    matrix_vector_products(&p, &q, cv, sf, lm);
}

/* ---- perspective ------------------------------------------------------------------------------------------------------------------- */
static int32_t divide_hz(void)                                       /* (H << 16) / SZ3, saturated to 0x1ffff */
{
    const uint32_t h = (uint16_t)g.c[HREG], sz = (uint16_t)g.d[SZ3];
    if (sz == 0 || h >= sz * 2u) { flag_set(F_DIV); return 0x1ffff; }
    uint32_t n = (uint32_t)((((uint64_t)h << 17) / sz + 1) / 2);
    if (n > 0x1ffff) { flag_set(F_DIV); n = 0x1ffff; }
    return (int32_t)n;
}
static void rtp_vertex(int v, int sf, int lm, int last)
{
    int32_t vec[3] = { vec_get(v, 0), vec_get(v, 1), vec_get(v, 2) };
    gte_mv_products p; products(RT_0, vec, &p);
    for (int i = 0; i < 3; i++) mac_store_products(i, g.c[TRX + i], &p, sf);
    ir_store(1, g.d[MAC1], lm); ir_store(2, g.d[MAC2], lm);
    {   /* IR3 saturates against the unshifted value for the flag, but the register takes the shifted one */
        const int32_t m3 = g.d[MAC3]; const int32_t lo = lm ? 0 : -0x8000;
        if (m3 > 0x7fff) { flag_set(F_IR3); g.d[IR3] = 0x7fff; } else if (m3 < lo) { flag_set(F_IR3); g.d[IR3] = lo; } else g.d[IR3] = m3;
    }
    push_sz(g.d[MAC3] >> ((1 - sf) * 12));
    const int64_t n = divide_hz();
    const int64_t sx = n * g.d[IR1] + g.c[OFX], sy = n * g.d[IR2] + g.c[OFY];
    mac0_store(sx); const int32_t px = g.d[MAC0] >> 16;
    mac0_store(sy); const int32_t py = g.d[MAC0] >> 16;
    push_sxy(px, py);
    if (last) {
        const int64_t d = n * g.c[DQA] + g.c[DQB]; mac0_store(d);
        int32_t ir0 = g.d[MAC0] >> 12; if (ir0 < 0) { flag_set(F_IR0); ir0 = 0; } else if (ir0 > 0x1000) { flag_set(F_IR0); ir0 = 0x1000; }
        g.d[IR0] = ir0;
    }
}

/* ---- lighting / colour ------------------------------------------------------------------------------------------------------------- */
static void light_stage(int v, int sf)                                /* IR = sat(BK + LCM * sat(LLM * V)), both stages clamp at 0 */
{
    const int32_t vec[3] = { vec_get(v, 0), vec_get(v, 1), vec_get(v, 2) };
    matrix_vector(L_0, vec, 3, sf, 1);
    const int32_t ir[3] = { g.d[IR1], g.d[IR2], g.d[IR3] };
    matrix_vector(LC_0, ir, 1, sf, 1);
}
static void interpolate_far(int sf, int64_t base[3])                  /* MAC = base + (FC - base) * IR0, base in 12 fractional bits */
{
    const int shift = sf ? 12 : 0;
    for (int i = 0; i < 3; i++) {
        const int64_t d = ((int64_t)g.c[RFC + i] << 12) - base[i];
        const int32_t t = (int32_t)(mac_check(d, i == 0 ? F_MAC1_POS : i == 1 ? F_MAC2_POS : F_MAC3_POS, i == 0 ? F_MAC1_NEG : i == 1 ? F_MAC2_NEG : F_MAC3_NEG) >> shift);
        ir_store(i + 1, t, 0);
        mac_store(i + 1, (int64_t)g.d[IR1 + i] * g.d[IR0] + base[i], shift);
        ir_store(i + 1, g.d[MAC1 + i], 0);
    }
}
static void color_from_ir(int sf, int far, int dcpl_like)
{
    (void)dcpl_like;
    const uint32_t rgbc = (uint32_t)g.d[RGBC];
    const int32_t col[3] = { (int32_t)(rgbc & 255), (int32_t)((rgbc >> 8) & 255), (int32_t)((rgbc >> 16) & 255) };
    int64_t base[3];
    for (int i = 0; i < 3; i++) base[i] = ((int64_t)col[i] * g.d[IR1 + i]) << 4;
    if (far) interpolate_far(sf, base);
    else { const int shift = sf ? 12 : 0; for (int i = 0; i < 3; i++) { mac_store(i + 1, base[i], shift); ir_store(i + 1, g.d[MAC1 + i], 1); } }
    push_color();
}
static void op_nc(int v, int sf, int mode)                            /* mode 0 NCS, 1 NCCS (colour), 2 NCDS (colour + depth cue) */
{
    light_stage(v, sf);
    if (mode == 0) { push_color(); return; }
    color_from_ir(sf, mode == 2, 0);
}

static void op_dpcs(int sf, uint32_t rgb)                             /* depth-cue a colour (DPCS / DPCT) */
{
    const int shift = sf ? 12 : 0; int64_t base[3];
    const uint32_t code = (uint32_t)g.d[RGBC] & 0xff000000u;
    for (int i = 0; i < 3; i++) base[i] = (int64_t)((rgb >> (8 * i)) & 255) << 16;
    (void)shift;
    interpolate_far(sf, base);
    const uint32_t keep = (uint32_t)g.d[RGBC]; g.d[RGBC] = (int32_t)((keep & 0xffffffu) | code);
    push_color();
}

/* ---- command dispatch -------------------------------------------------------------------------------------------------------------- */
static void gte_command(uint32_t cmd)
{
    g_ops++;
    const int sf = (cmd >> 19) & 1, lm = (cmd >> 10) & 1, fn = (int)(cmd & 0x3f);
    const int shift = sf ? 12 : 0;
    g.c[FLAG] = 0;
    switch (fn) {
    case 0x01: rtp_vertex(0, sf, lm, 1); break;                                                 /* RTPS */
    case 0x30: rtp_vertex(0, sf, lm, 0); rtp_vertex(1, sf, lm, 0); rtp_vertex(2, sf, lm, 1); break;   /* RTPT */
    case 0x06: {                                                                                /* NCLIP */
        const int32_t x0 = (int16_t)g.d[SXY0], y0 = (int16_t)((uint32_t)g.d[SXY0] >> 16), x1 = (int16_t)g.d[SXY1], y1 = (int16_t)((uint32_t)g.d[SXY1] >> 16),
                      x2 = (int16_t)g.d[SXY2], y2 = (int16_t)((uint32_t)g.d[SXY2] >> 16);
        mac0_store((int64_t)x0 * y1 + (int64_t)x1 * y2 + (int64_t)x2 * y0 - (int64_t)x0 * y2 - (int64_t)x1 * y0 - (int64_t)x2 * y1); break; }
    case 0x2d: mac0_store((int64_t)(int16_t)g.c[ZSF3] * ((uint16_t)g.d[SZ1] + (uint16_t)g.d[SZ2] + (uint16_t)g.d[SZ3])); goto otz;   /* AVSZ3 */
    case 0x2e: mac0_store((int64_t)(int16_t)g.c[ZSF4] * ((uint16_t)g.d[SZ0] + (uint16_t)g.d[SZ1] + (uint16_t)g.d[SZ2] + (uint16_t)g.d[SZ3]));   /* AVSZ4 */
    otz: { int32_t o = g.d[MAC0] >> 12; if (o < 0) { flag_set(F_SZ); o = 0; } else if (o > 0xffff) { flag_set(F_SZ); o = 0xffff; } g.d[OTZ] = o; break; }
    case 0x12: {                                                                                /* MVMVA */
        const int mx = (cmd >> 17) & 3, v = (cmd >> 15) & 3, cv = (cmd >> 13) & 3;
        const int32_t vec[3] = { vec_get(v, 0), vec_get(v, 1), vec_get(v, 2) };
        if (mx == 3) {                                                                          /* the "garbage matrix": -R<<4, R<<4, IR0, then RT13/RT22 */
            const int32_t r = (int32_t)((uint32_t)g.d[RGBC] & 255);
            const int32_t m[9] = { -(r << 4), r << 4, g.d[IR0], cm(RT_0, 0, 2), cm(RT_0, 0, 2), cm(RT_0, 0, 2), cm(RT_0, 1, 1), cm(RT_0, 1, 1), cm(RT_0, 1, 1) };
            gte_mv_products p, q = {{0}}; gte_vfpu_matrix_load(GTE_VM_SCRATCH, m);
            if (cv == 2) { const int32_t a[3] = { vec[0], 0, 0 }, b[3] = { 0, vec[1], vec[2] }; gte_vfpu_matrix_vector(GTE_VM_SCRATCH, a, &p); gte_vfpu_matrix_vector(GTE_VM_SCRATCH, b, &q); }
            else gte_vfpu_matrix_vector(GTE_VM_SCRATCH, vec, &p);
            matrix_vector_products(&p, &q, cv, sf, lm);
        } else matrix_vector(mx == 0 ? RT_0 : mx == 1 ? L_0 : LC_0, vec, cv, sf, lm);
        break; }
    case 0x0c: {                                                                                /* OP: cross product with the rotation diagonal */
        const int32_t d1 = cm(RT_0, 0, 0), d2 = cm(RT_0, 1, 1), d3 = cm(RT_0, 2, 2), i1 = g.d[IR1], i2 = g.d[IR2], i3 = g.d[IR3];
        mac_store(1, (int64_t)d2 * i3 - (int64_t)d3 * i2, shift); mac_store(2, (int64_t)d3 * i1 - (int64_t)d1 * i3, shift); mac_store(3, (int64_t)d1 * i2 - (int64_t)d2 * i1, shift);
        for (int i = 0; i < 3; i++) ir_store(i + 1, g.d[MAC1 + i], lm); break; }
    case 0x28: for (int i = 0; i < 3; i++) { mac_store(i + 1, (int64_t)g.d[IR1 + i] * g.d[IR1 + i], shift); ir_store(i + 1, g.d[MAC1 + i], lm); } break;   /* SQR */
    case 0x3d: for (int i = 0; i < 3; i++) { mac_store(i + 1, (int64_t)g.d[IR1 + i] * g.d[IR0], shift); ir_store(i + 1, g.d[MAC1 + i], lm); } push_color(); break;   /* GPF */
    case 0x3e: for (int i = 0; i < 3; i++) { mac_store(i + 1, ((int64_t)g.d[MAC1 + i] << shift) + (int64_t)g.d[IR1 + i] * g.d[IR0], shift); ir_store(i + 1, g.d[MAC1 + i], lm); } push_color(); break;   /* GPL */
    case 0x10: op_dpcs(sf, (uint32_t)g.d[RGBC]); break;                                         /* DPCS */
    case 0x2a: { const uint32_t c0 = (uint32_t)g.d[RGB0]; op_dpcs(sf, c0); op_dpcs(sf, (uint32_t)g.d[RGB0]); op_dpcs(sf, (uint32_t)g.d[RGB0]); break; }   /* DPCT */
    case 0x11: { int64_t base[3]; for (int i = 0; i < 3; i++) base[i] = (int64_t)g.d[IR1 + i] << 12; interpolate_far(sf, base); push_color(); break; }   /* INTPL */
    case 0x1e: op_nc(0, sf, 0); break;                                                          /* NCS */
    case 0x20: op_nc(0, sf, 0); op_nc(1, sf, 0); op_nc(2, sf, 0); break;                        /* NCT */
    case 0x13: op_nc(0, sf, 2); break;                                                          /* NCDS */
    case 0x16: op_nc(0, sf, 2); op_nc(1, sf, 2); op_nc(2, sf, 2); break;                        /* NCDT */
    case 0x1b: op_nc(0, sf, 1); break;                                                          /* NCCS */
    case 0x3f: op_nc(0, sf, 1); op_nc(1, sf, 1); op_nc(2, sf, 1); break;                        /* NCCT */
    case 0x1c: { const int32_t ir[3] = { g.d[IR1], g.d[IR2], g.d[IR3] }; matrix_vector(LC_0, ir, 1, sf, 1); color_from_ir(sf, 0, 0); break; }   /* CC */
    case 0x14: { const int32_t ir[3] = { g.d[IR1], g.d[IR2], g.d[IR3] }; matrix_vector(LC_0, ir, 1, sf, 1); color_from_ir(sf, 1, 0); break; }   /* CDP */
    case 0x29: color_from_ir(sf, 1, 1); break;                                                  /* DCPL */
    default: de_log("[gte] unimplemented GTE command %08x (function %02x)", (unsigned)cmd, (unsigned)fn); { static uint32_t none[32]; trace_fatal("unimplemented GTE command", none, 0, 0); }
    }
    if (g.c[FLAG] & 0x7f87e000) g.c[FLAG] |= (int32_t)0x80000000u;
}

/* ---- register moves ---------------------------------------------------------------------------------------------------------------- */
static int32_t lzcr_of(int32_t v) { uint32_t u = (uint32_t)(v < 0 ? ~v : v); int n = 0; for (uint32_t m = 0x80000000u; m && !(u & m); m >>= 1) n++; return n == 0 ? 1 : n; }
static uint32_t orgb_of(void)
{
    int32_t r = g.d[IR1] >> 7, gg = g.d[IR2] >> 7, b = g.d[IR3] >> 7;
    r = r < 0 ? 0 : r > 31 ? 31 : r; gg = gg < 0 ? 0 : gg > 31 ? 31 : gg; b = b < 0 ? 0 : b > 31 ? 31 : b;
    return (uint32_t)(r | gg << 5 | b << 10);
}
static uint32_t data_read(int r)
{
    switch (r) {
    case VZ0: case VZ1: case VZ2: case IR0: case IR1: case IR2: case IR3: return (uint32_t)sext16(g.d[r]);
    case OTZ: case SZ0: case SZ1: case SZ2: case SZ3: return (uint32_t)(uint16_t)g.d[r];
    case SXYP: return (uint32_t)g.d[SXY2];
    case IRGB: case ORGB: return orgb_of();
    case LZCR: return (uint32_t)lzcr_of(g.d[LZCS]);
    default: return (uint32_t)g.d[r];
    }
}
static void data_write(int r, uint32_t v)
{
    switch (r) {
    case SXYP: g.d[SXY0] = g.d[SXY1]; g.d[SXY1] = g.d[SXY2]; g.d[SXY2] = (int32_t)v; g.d[SXYP] = (int32_t)v; break;
    case IRGB: g.d[IRGB] = (int32_t)v; g.d[IR1] = (int32_t)(v & 31) << 7; g.d[IR2] = (int32_t)((v >> 5) & 31) << 7; g.d[IR3] = (int32_t)((v >> 10) & 31) << 7; break;
    case ORGB: case LZCR: break;
    case LZCS: g.d[LZCS] = (int32_t)v; break;
    default: g.d[r] = (int32_t)v;
    }
}
static uint32_t ctrl_read(int r)
{
    switch (r) {
    case RT_4: case L_4: case LC_4: case HREG: case DQA: case ZSF3: case ZSF4: return (uint32_t)sext16(g.c[r]);
    case FLAG: return (uint32_t)g.c[FLAG];
    default: return (uint32_t)g.c[r];
    }
}
static void ctrl_write(int r, uint32_t v)
{
    switch (r) {
    case RT_4: case L_4: case LC_4: case HREG: case DQA: case ZSF3: case ZSF4: g.c[r] = sext16((int32_t)v); break;
    case FLAG: g.c[FLAG] = (int32_t)(v & 0x7ffff000u); if (v & 0x7f87e000u) g.c[FLAG] |= (int32_t)0x80000000u; break;
    default: g.c[r] = (int32_t)v;
    }
}

static void gte_exec_site_model(uint32_t ins, uint32_t *regs);
void gte_exec_site(uint32_t ins, uint32_t *regs)
{
    sync_in(); gte_exec_site_model(ins, regs); sync_out();
}
static void gte_exec_site_model(uint32_t ins, uint32_t *regs)
{
    const uint32_t op = ins >> 26, rs = (ins >> 21) & 31, rt = (ins >> 16) & 31, rd = (ins >> 11) & 31;
    if (op == 0x32) { g.d[rt] = 0; data_write((int)rt, *(const uint32_t *)(uintptr_t)(regs[rs] + (int32_t)(int16_t)ins)); return; }   /* lwc2 */
    if (op == 0x3a) { *(uint32_t *)(uintptr_t)(regs[rs] + (int32_t)(int16_t)ins) = data_read((int)rt); return; }                   /* swc2 */
    if (ins & (1u << 25)) { gte_command(ins & 0x1ffffffu); return; }
    switch (rs) {
    case 0: if (rt) regs[rt] = data_read((int)rd); break;                                         /* mfc2 */
    case 2: if (rt) regs[rt] = ctrl_read((int)rd); break;                                         /* cfc2 */
    case 4: data_write((int)rd, regs[rt]); break;                                                 /* mtc2 */
    case 6: ctrl_write((int)rd, regs[rt]); break;                                                 /* ctc2 */
    default: de_log("[gte] unknown cop2 form %08x", (unsigned)ins); trace_fatal("unknown cop2 instruction form", regs, 0, regs[29]);
    }
}
