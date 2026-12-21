/* gte_matrix_vfpu.h - GTE 3x3 matrix * vector products on the PSP VFPU (COP2 of the Allegrex).
 * The VFPU is single precision, so the products are made exact by splitting every matrix element m = 256*hi + lo
 * (hi in -128..128, lo in -128..127): each partial dot product stays below 2^24 and is exact in a float.
 * The result row i is  P_i = 256*h[i] + l[i]  (the full integer product sum) and  k[i] = floor(P_i / 4096)  (the sf=1 term). */
#ifndef GTE_MATRIX_VFPU_H
#define GTE_MATRIX_VFPU_H
#include <stdint.h>

enum { GTE_VM_ROTATION, GTE_VM_LIGHT, GTE_VM_LIGHT_COLOR, GTE_VM_SCRATCH, GTE_VM_SLOTS };

typedef struct { int32_t h[4]; int32_t l[4]; int32_t k[4]; } __attribute__((aligned(16))) gte_mv_products;

/* m[9] = row-major 3x3, each element within -32768..32767 */
void gte_vfpu_matrix_load(int slot, const int32_t m[9]);
/* slot 0..2 (rotation, light, light colour): rebuild from the 5 packed control words if they changed since the last call */
void gte_vfpu_matrix_sync(int slot, const uint32_t w[5]);
/* v = 3 components within -32768..32767 */
void gte_vfpu_matrix_vector(int slot, const int32_t v[3], gte_mv_products *out);
#endif
