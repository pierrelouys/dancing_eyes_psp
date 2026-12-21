/* gte_matrix_vfpu_inl.h - the matrix kernel as always_inline code, for gte_fast.c (compiled with the guest scratch registers fixed, so it can
 * make no calls with arguments).  Storage lives in gte_matrix_vfpu.c.  @service gte */
#ifndef GTE_MATRIX_VFPU_INL_H
#define GTE_MATRIX_VFPU_INL_H
#include "gte_matrix_vfpu.h"
#define GTE_INL static inline __attribute__((always_inline))
typedef struct { float hi[12]; float lo[12]; } __attribute__((aligned(16))) gte_split_matrix;
extern gte_split_matrix gte_slot_matrix[GTE_VM_SLOTS];
extern uint32_t gte_slot_cache[3][5];
extern uint8_t gte_slot_cache_valid[3];

GTE_INL void gte_matrix_load_inl(const int slot, const int32_t m[9])
{
    int32_t raw[12] __attribute__((aligned(16)));
    for (int r = 0; r < 3; r++) { raw[r * 4] = m[r * 3]; raw[r * 4 + 1] = m[r * 3 + 1]; raw[r * 4 + 2] = m[r * 3 + 2]; raw[r * 4 + 3] = 0; }
    gte_split_matrix *s = &gte_slot_matrix[slot];
    for (int r = 0; r < 3; r++) {
        __asm__ volatile (
            "lv.q    C400, 0(%0)\n"
            "vi2f.q  C400, C400, 0\n"           /* m */
            "vone.q  C410\n"
            "vfim.s  S420, 128.0\n"
            "vscl.q  C410, C410, S420\n"        /* 128 */
            "vadd.q  C430, C400, C410\n"        /* m + 128 */
            "vfim.s  S421, 0.00390625\n"
            "vscl.q  C430, C430, S421\n"        /* (m + 128) / 256 */
            "vf2id.q C430, C430, 0\n"           /* floor */
            "vi2f.q  C430, C430, 0\n"           /* hi */
            "vfim.s  S422, 256.0\n"
            "vscl.q  C500, C430, S422\n"        /* 256 * hi */
            "vsub.q  C510, C400, C500\n"        /* lo = m - 256 * hi */
            "sv.q    C430, 0(%1)\n"
            "sv.q    C510, 0(%2)\n"
            : : "r"(&raw[r * 4]), "r"(&s->hi[r * 4]), "r"(&s->lo[r * 4]) : "memory");
    }
}
GTE_INL void gte_matrix_sync_inl(const int slot, const uint32_t w0, const uint32_t w1, const uint32_t w2, const uint32_t w3, const uint32_t w4)
{
    if (gte_slot_cache_valid[slot] && w0 == gte_slot_cache[slot][0] && w1 == gte_slot_cache[slot][1] && w2 == gte_slot_cache[slot][2] && w3 == gte_slot_cache[slot][3] && w4 == gte_slot_cache[slot][4]) return;
    const int32_t m[9] = { (int16_t)w0, (int16_t)(w0 >> 16), (int16_t)w1, (int16_t)(w1 >> 16), (int16_t)w2, (int16_t)(w2 >> 16), (int16_t)w3, (int16_t)(w3 >> 16), (int16_t)w4 };
    gte_matrix_load_inl(slot, m);
    gte_slot_cache[slot][0] = w0; gte_slot_cache[slot][1] = w1; gte_slot_cache[slot][2] = w2; gte_slot_cache[slot][3] = w3; gte_slot_cache[slot][4] = w4;
    gte_slot_cache_valid[slot] = 1;
}
GTE_INL void gte_matrix_vector_inl(const int slot, const int32_t v0, const int32_t v1, const int32_t v2, gte_mv_products *out)
{
    int32_t vin[4] __attribute__((aligned(16))) = { v0, v1, v2, 0 };
    const gte_split_matrix *s = &gte_slot_matrix[slot];
    __asm__ volatile (
        "lv.q    C400, 0(%0)\n"                 /* hi rows */
        "lv.q    C410, 16(%0)\n"
        "lv.q    C420, 32(%0)\n"
        "lv.q    C500, 48(%0)\n"                /* lo rows */
        "lv.q    C510, 64(%0)\n"
        "lv.q    C520, 80(%0)\n"
        "lv.q    C600, 0(%1)\n"
        "vi2f.q  C600, C600, 0\n"
        "vdot.t  S700, C400, C600\n"            /* H = hi . v */
        "vdot.t  S701, C410, C600\n"
        "vdot.t  S702, C420, C600\n"
        "vdot.t  S710, C500, C600\n"            /* L = lo . v */
        "vdot.t  S711, C510, C600\n"
        "vdot.t  S712, C520, C600\n"
        "vfim.s  S610, 0.0625\n"                /* 1/16 */
        "vfim.s  S611, 16.0\n"
        "vfim.s  S612, 0.000244140625\n"        /* 1/4096 */
        "vfim.s  S613, 256.0\n"
        "vscl.t  C720, C700, S610\n"            /* H / 16 */
        "vf2id.t C720, C720, 0\n"
        "vi2f.t  C720, C720, 0\n"               /* q = floor(H / 16) */
        "vscl.t  C730, C720, S611\n"
        "vsub.t  C730, C700, C730\n"            /* r = H - 16 q   (0..15) */
        "vscl.t  C730, C730, S613\n"
        "vadd.t  C730, C730, C710\n"            /* 256 r + L      (< 2^24, exact) */
        "vscl.t  C730, C730, S612\n"
        "vf2id.t C730, C730, 0\n"               /* floor((256 r + L) / 4096) */
        "vi2f.t  C730, C730, 0\n"
        "vadd.t  C720, C720, C730\n"            /* k = floor(P / 4096) */
        "vf2iz.t C720, C720, 0\n"
        "vf2iz.t C700, C700, 0\n"
        "vf2iz.t C710, C710, 0\n"
        "sv.q    C700, 0(%2)\n"
        "sv.q    C710, 16(%2)\n"
        "sv.q    C720, 32(%2)\n"
        : : "r"(s), "r"(vin), "r"(out) : "memory");
}
#endif
