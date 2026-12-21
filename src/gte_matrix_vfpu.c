/* gte_matrix_vfpu.c - storage and out-of-line entry points of the exact integer 3x3 matrix * vector kernel on the VFPU (see gte_matrix_vfpu.h for the
 * hi/lo split; the code itself is in gte_matrix_vfpu_inl.h).  VFPU matrices 0..3 hold the GTE register file; the kernel uses matrices 4..7.
 * The game thread owns the VFPU (PSP_THREAD_ATTR_VFPU in main.c).
 * @service gte */
#include "gte_matrix_vfpu_inl.h"

gte_split_matrix gte_slot_matrix[GTE_VM_SLOTS];
uint32_t gte_slot_cache[3][5];
uint8_t gte_slot_cache_valid[3];

void gte_vfpu_matrix_load(int slot, const int32_t m[9]) { gte_matrix_load_inl(slot, m); }
void gte_vfpu_matrix_sync(int slot, const uint32_t w[5]) { gte_matrix_sync_inl(slot, w[0], w[1], w[2], w[3], w[4]); }
void gte_vfpu_matrix_vector(int slot, const int32_t v[3], gte_mv_products *out) { gte_matrix_vector_inl(slot, v[0], v[1], v[2], out); }
