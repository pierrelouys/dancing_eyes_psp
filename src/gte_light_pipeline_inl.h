/* gte_light_pipeline_inl.h - NCCS (normal -> lit colour) for the lighting hooks, whole chain on the VFPU: IR = sat0(LLM * N), IR = sat0(BK + LCM * IR),
 * MAC = floor(colour * IR / 256), RGB = clamp(MAC / 16, 0..255) packed.  Both matrices (exact hi/lo split, gte_matrix_vfpu_inl.h) stay in VFPU registers
 * for the whole call; one mtv-in / one mfv-out per record, the intermediate clamps never leave the VFPU (every value is exact in a float).
 * Registers (banks 4..7 belong to this kernel): C400..C420 / C500..C520 = LLM hi / lo rows, C600..C620 / C700..C720 = LCM hi / lo rows,
 * C430 C530 C630 C730 = temporaries, element 3 of the matrix columns holds the constants (S403 1/16, S413 16, S423 256, S503 1/4096, S513 1/256,
 * S523 255, S603 32767, S613 S623 S703 = BK r g b).
 * @service gte */
#ifndef GTE_LIGHT_PIPELINE_INL_H
#define GTE_LIGHT_PIPELINE_INL_H
#include "gte_vertex_pipeline_inl.h"

typedef struct { int32_t m[3]; uint32_t fl; } light_state;       /* MAC1..3 (= IR1..3) and FLAG of the last NCCS */

/* k = floor((256 * H + L) / 4096) for the vector in C430 and one matrix (hi rows H0..H2, lo rows L0..L2); result (float) in C730 */
#define LK_STAGE(H0, H1, H2, L0, L1, L2) \
    "vdot.t  S530, " #H0 ", C430\n" "vdot.t  S531, " #H1 ", C430\n" "vdot.t  S532, " #H2 ", C430\n" \
    "vdot.t  S630, " #L0 ", C430\n" "vdot.t  S631, " #L1 ", C430\n" "vdot.t  S632, " #L2 ", C430\n" \
    "vscl.t  C730, C530, S403\n" "vf2id.t C730, C730, 0\n" "vi2f.t  C730, C730, 0\n" \
    "vscl.t  C430, C730, S413\n" "vsub.t  C530, C530, C430\n" "vscl.t  C530, C530, S423\n" "vadd.t  C530, C530, C630\n" \
    "vscl.t  C530, C530, S503\n" "vf2id.t C530, C530, 0\n" "vi2f.t  C530, C530, 0\n" "vadd.t  C730, C730, C530\n"
#define LK_CLAMP_C730 \
    "vzero.t C530\n" "vmax.t  C730, C730, C530\n" "vone.t  C530\n" "vscl.t  C530, C530, S603\n" "vmin.t  C730, C730, C530\n"
#define LK_BETWEEN_STAGES \
    "vzero.t C530\n" "vmax.t  C430, C730, C530\n" "vone.t  C530\n" "vscl.t  C530, C530, S603\n" "vmin.t  C430, C430, C530\n"
#define LK_ADD_BK "vadd.s  S730, S730, S613\n" "vadd.s  S731, S731, S623\n" "vadd.s  S732, S732, S703\n"
#define LK_INPUT "mtv     %1, S430\n" "mtv     %2, S431\n" "mtv     %3, S432\n" "vi2f.t  C430, C430, 0\n"
#define LK_COLOR \
    "mtv     %4, S430\n" "mtv     %5, S431\n" "mtv     %6, S432\n" "vi2f.t  C430, C430, 0\n" \
    "vmul.t  C430, C430, C730\n" "vscl.t  C430, C430, S513\n" "vf2id.t C430, C430, 0\n" "vi2f.t  C430, C430, 0\n"
#define LK_PACK \
    "vscl.t  C530, C430, S403\n" "vf2id.t C530, C530, 0\n" "vi2f.t  C530, C530, 0\n" \
    "vone.t  C730\n" "vscl.t  C730, C730, S523\n" "vmin.t  C530, C530, C730\n" \
    "vfim.s  S630, 1.0\n" "vfim.s  S631, 256.0\n" "vfim.s  S632, 256.0\n" "vmul.s  S632, S632, S631\n" \
    "vmul.t  C530, C530, C630\n" "vfad.t  S530, C530\n" "vf2iz.s S530, S530, 0\n" "mfv     %0, S530\n"

/* park both matrices, the constants and BK in VFPU registers (rebuilds a split matrix only if its control words changed) */
GV_INLINE void light_setup(void)
{
    gte_matrix_sync_inl(GTE_VM_LIGHT, gr(R_CL0), gr(R_CL1), gr(R_CL2), gr(R_CL3), gr(R_CL4));
    gte_matrix_sync_inl(GTE_VM_LIGHT_COLOR, gr(R_CLC0), gr(R_CLC1), gr(R_CLC2), gr(R_CLC3), gr(R_CLC4));
    const gte_split_matrix *l = &gte_slot_matrix[GTE_VM_LIGHT], *c = &gte_slot_matrix[GTE_VM_LIGHT_COLOR];
    const uint32_t bk_r = gr(R_CRBK), bk_g = gr(R_CGBK), bk_b = gr(R_CBBK);
    __asm__ volatile (
        "lv.q    C400, 0(%0)\n" "lv.q    C410, 16(%0)\n" "lv.q    C420, 32(%0)\n"
        "lv.q    C500, 48(%0)\n" "lv.q    C510, 64(%0)\n" "lv.q    C520, 80(%0)\n"
        "lv.q    C600, 0(%1)\n" "lv.q    C610, 16(%1)\n" "lv.q    C620, 32(%1)\n"
        "lv.q    C700, 48(%1)\n" "lv.q    C710, 64(%1)\n" "lv.q    C720, 80(%1)\n"
        "vfim.s  S403, 0.0625\n" "vfim.s  S413, 16.0\n" "vfim.s  S423, 256.0\n"
        "vfim.s  S503, 0.000244140625\n" "vfim.s  S513, 0.00390625\n" "vfim.s  S523, 255.0\n"
        "vfim.s  S603, 32768.0\n" "vfim.s  S430, 1.0\n" "vsub.s  S603, S603, S430\n"
        "mtv     %2, S613\n" "mtv     %3, S623\n" "mtv     %4, S703\n"
        "vi2f.s  S613, S613, 0\n" "vi2f.s  S623, S623, 0\n" "vi2f.s  S703, S703, 0\n"
        : : "r"(l), "r"(c), "r"(bk_r), "r"(bk_g), "r"(bk_b) : "memory");
}

/* One NCCS: normal (xy word, z word), colour word as RGBC (its top byte is the packet code byte).  Returns the lit word (RGB2).  want_state = 1 also
 * returns MAC/IR and the exact FLAG the command raises (stage clamps, colour clamps) in *st - only the last command of a hook needs them. */
GV_INLINE uint32_t light_vertex(const uint32_t nxy, const uint32_t nz, const uint32_t rgbc, const int want_state, light_state *st)
{
    const int32_t x = (int16_t)nxy, y = (int32_t)nxy >> 16, z = (int16_t)nz;
    const int32_t cr = (int32_t)(rgbc & 255u), cg = (int32_t)((rgbc >> 8) & 255u), cb = (int32_t)((rgbc >> 16) & 255u);
    uint32_t packed;
    if (!want_state) {
        __asm__ volatile (
            LK_INPUT
            LK_STAGE(C400, C410, C420, C500, C510, C520)
            LK_BETWEEN_STAGES
            LK_STAGE(C600, C610, C620, C700, C710, C720)
            LK_ADD_BK
            LK_CLAMP_C730
            LK_COLOR
            LK_PACK
            : "=r"(packed) : "r"(x), "r"(y), "r"(z), "r"(cr), "r"(cg), "r"(cb) : "memory");
    } else {
        float dbg[12] __attribute__((aligned(16)));
        __asm__ volatile (
            LK_INPUT
            LK_STAGE(C400, C410, C420, C500, C510, C520)
            "sv.q    C730, 0(%7)\n"                     /* raw stage 1 result */
            LK_BETWEEN_STAGES
            LK_STAGE(C600, C610, C620, C700, C710, C720)
            LK_ADD_BK
            "sv.q    C730, 16(%7)\n"                    /* raw stage 2 result (MAC before the clamp) */
            LK_CLAMP_C730
            LK_COLOR
            "sv.q    C430, 32(%7)\n"                    /* colour MAC */
            LK_PACK
            : "=r"(packed) : "r"(x), "r"(y), "r"(z), "r"(cr), "r"(cg), "r"(cb), "r"(dbg) : "memory");
        uint32_t fl = 0;
        for (int i = 0; i < 3; i++) {
            const int32_t k1 = (int32_t)dbg[i], k2 = (int32_t)dbg[4 + i], m = (int32_t)dbg[8 + i];
            if (k1 < 0 || k1 > 0x7fff) fl |= GV_F_IR1 >> i;
            if (k2 < 0 || k2 > 0x7fff) fl |= GV_F_IR1 >> i;
            if ((m >> 4) < 0 || (m >> 4) > 255) fl |= (1u << 21) >> i;
            st->m[i] = m;
        }
        st->fl = fl;
    }
    return packed | (rgbc & 0xff000000u);
}

/* ---- float lighting: the port's own path for every vertex whose GTE leftovers nothing can see ----
 * colour' = clamp(colour * clamp(BK + LCM * clamp(LLM * N)) / 4096), in plain VFPU floats: no hi/lo split, no intermediate floors, normals and colour
 * loaded straight from the record.  Differs from NCCS by at most 1 step per channel.
 * light_fast_setup() follows light_setup() and overwrites the hi rows with the merged matrices, so run any exact light_vertex() calls FIRST.
 * C400..C420 = LLM, C600..C620 = LCM (rows), C500 = 0, C510 = 255, C520 = 32767, S513 = 255/256. */
GV_INLINE void light_fast_setup(void)
{
    __asm__ volatile (
        "vscl.t  C400, C400, S423\n" "vadd.t  C400, C400, C500\n" "vscl.t  C400, C400, S503\n"
        "vscl.t  C410, C410, S423\n" "vadd.t  C410, C410, C510\n" "vscl.t  C410, C410, S503\n"
        "vscl.t  C420, C420, S423\n" "vadd.t  C420, C420, C520\n" "vscl.t  C420, C420, S503\n"
        "vscl.t  C600, C600, S423\n" "vadd.t  C600, C600, C700\n" "vscl.t  C600, C600, S503\n"
        "vscl.t  C610, C610, S423\n" "vadd.t  C610, C610, C710\n" "vscl.t  C610, C610, S503\n"
        "vscl.t  C620, C620, S423\n" "vadd.t  C620, C620, C720\n" "vscl.t  C620, C620, S503\n"
        "vzero.t C500\n"
        "vone.t  C510\n" "vscl.t  C510, C510, S523\n"
        "vone.t  C520\n" "vscl.t  C520, C520, S603\n"
        "vfim.s  S513, 0.99609375\n"
        : : : "memory");
}
/* rec = {normal xy, normal z, colour | code << 24}; returns the lit word with the code byte */
GV_INLINE uint32_t light_fast(const uint32_t *rec, const uint32_t rgbc)
{
    uint32_t packed;
    __asm__ volatile (
        "lv.s    S530, 0(%1)\n" "lv.s    S531, 4(%1)\n"
        "vs2i.p  C430, C530\n" "vi2f.t  C430, C430, 16\n"
        "vdot.t  S730, C400, C430\n" "vdot.t  S731, C410, C430\n" "vdot.t  S732, C420, C430\n"
        "vmax.t  C730, C730, C500\n" "vmin.t  C730, C730, C520\n"
        "vdot.t  S430, C600, C730\n" "vdot.t  S431, C610, C730\n" "vdot.t  S432, C620, C730\n"
        "vadd.s  S430, S430, S613\n" "vadd.s  S431, S431, S623\n" "vadd.s  S432, S432, S703\n"
        "vmax.t  C430, C430, C500\n" "vmin.t  C430, C430, C520\n"
        "mtv     %2, S730\n" "vuc2ifs.s C530, S730\n" "vi2f.t  C530, C530, 23\n" "vscl.t  C530, C530, S513\n"
        "vmul.t  C530, C530, C430\n" "vscl.t  C530, C530, S503\n" "vmin.t  C530, C530, C510\n"
        "vf2iz.t C530, C530, 23\n" "vi2uc.q S730, C530\n" "mfv     %0, S730\n"
        : "=r"(packed) : "r"(rec), "r"(rgbc) : "memory");
    return (packed & 0x00ffffffu) | (rgbc & 0xff000000u);
}

/* light_fast over `n` consecutive records: the same VFPU operations in one loop.  The colour is loaded and the result stored by the VFPU
 * itself, so the CPU never waits on an mfv for a record.  The code byte rides in element 3: vuc2ifs.s spreads it there, the .t operations
 * leave it alone and vi2uc.q packs it back into the top byte. */
GV_INLINE void light_fast_run(const uint32_t *rec, uint32_t *dst, int32_t n)
{
    if (n <= 0) return;
    __asm__ volatile (
        ".set    push\n"
        ".set    noreorder\n"
        "1:\n"
        "lv.s    S530, 0(%[rec])\n" "lv.s    S531, 4(%[rec])\n"
        "vs2i.p  C430, C530\n" "vi2f.t  C430, C430, 16\n"
        "vdot.t  S730, C400, C430\n" "vdot.t  S731, C410, C430\n" "vdot.t  S732, C420, C430\n"
        "vmax.t  C730, C730, C500\n" "vmin.t  C730, C730, C520\n"
        "vdot.t  S430, C600, C730\n" "vdot.t  S431, C610, C730\n" "vdot.t  S432, C620, C730\n"
        "vadd.s  S430, S430, S613\n" "vadd.s  S431, S431, S623\n" "vadd.s  S432, S432, S703\n"
        "vmax.t  C430, C430, C500\n" "vmin.t  C430, C430, C520\n"
        "lv.s    S730, 8(%[rec])\n" "vuc2ifs.s C530, S730\n" "vi2f.t  C530, C530, 23\n" "vscl.t  C530, C530, S513\n"
        "vmul.t  C530, C530, C430\n" "vscl.t  C530, C530, S503\n" "vmin.t  C530, C530, C510\n"
        "vf2iz.t C530, C530, 23\n" "vi2uc.q S730, C530\n" "sv.s    S730, 0(%[dst])\n"
        "addiu   %[n], %[n], -1\n"
        "addiu   %[rec], %[rec], 12\n"
        "bnez    %[n], 1b\n"
        "addiu   %[dst], %[dst], 4\n"
        ".set    pop\n"
        : [rec] "+r"(rec), [dst] "+r"(dst), [n] "+r"(n) : : "memory");
}

/* leave the registers of the last NCCS behind (the caller sets V0 / RGBC / the RGB FIFO as its loop does) */
GV_INLINE void light_publish_state(const light_state *st)
{
    gw(R_MAC1, (uint32_t)st->m[0]); gw(R_MAC2, (uint32_t)st->m[1]); gw(R_MAC3, (uint32_t)st->m[2]);
    gw(R_IR1, (uint32_t)st->m[0]); gw(R_IR2, (uint32_t)st->m[1]); gw(R_IR3, (uint32_t)st->m[2]);
    uint32_t fl = st->fl;
    if (fl & 0x7f87e000u) fl |= 0x80000000u;
    gw(R_CFLAG, fl);
}
#endif
