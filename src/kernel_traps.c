/* kernel_traps.c - the privileged R3000 instructions of the game code that have no meaning on the PSP (docs/LOADER.md).
 * There are no interrupts or exceptions on the PSP side (vblank and the GPU are driven by the engine), so the critical-section
 * syscalls (a flag that holds off the vblank interrupt, see devices.c) and the COP0 status accesses become plain register moves.  Each patch is a single in-place word, checked against the
 * word the ROM must hold there.  All four sites are at image offset >= 0x8000, i.e. patched before the crt0 copies the image.
 *
 * @shim sys:0    EnterCriticalSection / ExitCriticalSection (syscall with a0 = 1 / 2)
 * @shim rcnt     GetRCnt / ResetRCnt (native, devices.c: root counters driven by PSP system time)
 * @shim cop0     mfc0/mtc0 of the status register (the game only sets the GTE-enable bit)
 * (the other syscall/break/COPX entries of the coverage list are string data after 0x8007e090, not code)
 */
#include "kernel_traps.h"
#include "de_log.h"
#include "loader.h"

#define NOP         0x00000000u
#define MOVE_V0_0   0x00001025u         /* or    v0, zero, zero   (status reads as 0) */
extern void pacing_wait_hook(void), critical_enter(void), critical_exit(void), vsync_wait_hook(void), getrcnt_hook(void), resetrcnt_hook(void), lz_decompress_hook(void), load_image_hook(void), store_image_hook(void), clear_image_hook(void), move_image_hook(void), draw_otag_hook(void), draw_env_send_hook(void), ops_gpu_cw_hook(void), ops_send_words_hook(void), ops_start_otag_hook(void), ops_clear_otag_hook(void), ops_get_info_hook(void), ops_get_status_hook(void), ops_reset_hook(void), ops_sync_hook(void), ops_addque_hook(void), ops_addque2_hook(void), ops_exeque_hook(void), gte_set_rotation_matrix_hook(void), gte_set_light_matrix_hook(void), gte_set_color_matrix_hook(void), gte_set_translation_hook(void), gte_set_back_color_hook(void), gte_mul_rotation_hook(void), gte_compose_matrix_hook(void), gte_transform_vertex_triples_hook(void), gte_project_fade_by_table_hook(void), gte_project_fade_ramp_hook(void), gte_transform_packed_vertices_hook(void), gte_cross_product_hook(void), gte_project_three_vertices_hook(void), gte_project_vertex_hook(void), gte_rotate_vector_hook(void), gte_rotate_translate_vector_hook(void), gte_depth_cue_color_hook(void), gte_depth_cue_color_triple_hook(void), gte_count_leading_signs_hook(void), gte_set_far_color_hook(void), gte_set_geometry_offset_hook(void), gte_set_geometry_screen_hook(void), gte_build_primitives_sorted_hook(void), gte_build_primitives_fixed_slot_hook(void), gte_box_outside_screen_hook(void), gte_light_colors_hook(void), gte_light_colors_depth_faded_hook(void), gte_light_colors_keyed_hook(void), gte_light_color_triples_hook(void), gte_light_colors_tinted_hook(void), gte_quad_facing_depth_keys_hook(void), gte_square_root_seed_hook(void), gte_multiply_matrix_in_place_hook(void), gte_rotate_long_vector_hook(void), gte_project_triangle_2hi_3lo_3hi_hook(void), gte_project_triangle_4hi_5lo_5hi_hook(void), gte_project_triangle_2hi_3hi_4hi_hook(void), gte_project_triangle_4hi_5hi_6hi_hook(void), gte_build_lit_flat_triangle_packet_hook(void), gte_build_depth_cued_flat_triangle_packet_hook(void), gte_build_lit_flat_textured_triangle_packet_hook(void), gte_build_depth_cued_flat_textured_triangle_packet_hook(void), gte_build_lit_gouraud_triangle_packet_hook(void), gte_build_depth_cued_gouraud_triangle_packet_hook(void), gte_build_lit_gouraud_textured_triangle_packet_hook(void), gte_build_depth_cued_gouraud_textured_triangle_packet_hook(void), gte_push_geometry_matrix_hook(void), gte_pop_geometry_matrix_hook(void), gte_get_color_matrix_and_far_color_hook(void), gte_init_geometry_engine_hook(void), gte_square_root_hook(void), gte_outer_product_12_hook(void), gte_light_color_of_normal_hook(void), gte_light_colors_of_normals_hook(void);          /* guest_call.S: set / clear g_irq_masked */
#define JAL_HOST(f) (0x0c000000u | ((((uint32_t)(uintptr_t)(f)) >> 2) & 0x03ffffffu))
#define J_HOST(f)   (0x08000000u | ((((uint32_t)(uintptr_t)(f)) >> 2) & 0x03ffffffu))
static struct { uint32_t guest, was, now; } patches[] = {
    { 0x80075014u, 0x40026000u, MOVE_V0_0 },    /* mfc0 v0,SR */
    { 0x80075020u, 0x40826000u, NOP },          /* mtc0 v0,SR */
    { 0x8007dbb0u, 0x24040001u, 0 },            /* EnterCriticalSection: li a0,1  ->  j critical_enter  (filled in at install) */
    { 0x8007dbb4u, 0x0000000cu, NOP },          /*                       syscall  ->  nop (delay slot) */
    { 0x8007cdf4u, 0x27bdffe0u, 0 },            /* libapi VSync wait loop (addiu sp,sp,-32)  ->  j vsync_wait_hook (native C, devices.c) */
    { 0x8007dbe0u, 0x24040002u, 0 },            /* ExitCriticalSection:  li a0,2  ->  j critical_exit */
    { 0x8007dbe4u, 0x0000000cu, NOP },          /*                       syscall  ->  nop (delay slot) */
    { 0x8007da8cu, 0x3083ffffu, 0 },            /* libapi GetRCnt (andi v1,a0,0xffff)  ->  j getrcnt_hook (native C, devices.c) */
    { 0x8007db28u, 0x3083ffffu, 0 },            /* libapi ResetRCnt (andi v1,a0,0xffff)  ->  j resetrcnt_hook */
    { 0x8001961cu, 0x27bdffc8u, 0 },            /* LZ unpacker (addiu sp,sp,-56)  ->  j lz_decompress_hook (native C, data_rom.c) */
    { 0x80019620u, 0xafb20020u, NOP },          /*                       sw s2,32(sp) (delay slot, sp not yet adjusted: it would overwrite the CALLER's saved ra at sp+32)  ->  nop */
    { 0x80077f18u, 0x27bdffe0u, 0 },            /* libgpu LoadImage (addiu sp,sp,-32)  ->  j load_image_hook (native C, gpu_libgpu.c) */
    { 0x80077f1cu, 0xafb00010u, NOP },          /*                       sw s0,16(sp) (delay slot, sp not yet adjusted: it would overwrite the caller's frame)  ->  nop */
    { 0x80077f74u, 0x27bdffe0u, 0 },            /* libgpu StoreImage -> j store_image_hook */
    { 0x80077f78u, 0xafb00010u, NOP },          /*   delay slot sw s0,16(sp) -> nop */
    { 0x80077e8cu, 0x27bdffd8u, 0 },            /* libgpu ClearImage -> j clear_image_hook */
    { 0x80077e90u, 0xafb3001cu, NOP },          /*   delay slot sw s3,28(sp) -> nop */
    { 0x80077fd0u, 0x27bdffc8u, 0 },            /* libgpu MoveImage -> j move_image_hook */
    { 0x80077fd4u, 0xafb20030u, NOP },          /*   delay slot sw s2,48(sp) -> nop */
    { 0x800781f4u, 0x27bdffe8u, 0 },            /* libgpu DrawOTag (after its verbosity load; entry lui is relocated) -> j draw_otag_hook (walks the table natively) */
    { 0x800781f8u, 0xafb00010u, NOP },          /*   delay slot sw s0,16(sp) -> nop */
    { 0x800782d8u, 0x0040f809u, 0 },            /* libgpu PutDrawEnv: jalr (DMA-send of the DR_ENV packet in a1) -> jal draw_env_send_hook (walks the packet natively, no DMA2 write) */
};

/* libgpu driver routines (ops table at guest 0x800b8730): every one that touched GP0/GP1/DMA is replaced at its ENTRY by `j native; nop`, so
 * both table calls and direct jals reach the native routine and no guest code reads or writes a GPU register.  `op` is the class of the
 * original first word (relocated lui, or addiu sp), checked before patching. */
enum { OP_LUI = 0x0f, OP_ADDIU = 0x09 };
static struct { uint32_t guest; uint32_t op; void (*hook)(void); const char *what; } const driver_entries[] = {
    { 0x80078fa8u, OP_LUI,   ops_get_status_hook, "GetGPUstat" },
    { 0x80078fc0u, OP_ADDIU, ops_clear_otag_hook, "ClearOTag core" },
    { 0x80079790u, OP_LUI,   ops_gpu_cw_hook,     "GP1 write" },
    { 0x800797c4u, OP_LUI,   ops_send_words_hook, "GP0 word array" },
    { 0x80079810u, OP_LUI,   ops_start_otag_hook, "start ordering table" },
    { 0x80079854u, OP_LUI,   ops_get_info_hook,   "GetGPUinfo" },
    { 0x80079884u, OP_ADDIU, ops_addque2_hook,    "queue (no data)" },
    { 0x800798a8u, OP_ADDIU, ops_addque_hook,     "queue" },
    { 0x80079b0cu, OP_ADDIU, ops_exeque_hook,     "queue executor" },
    { 0x80079dacu, OP_ADDIU, ops_reset_hook,      "reset" },
    { 0x80079f64u, OP_ADDIU, ops_sync_hook,       "DrawSync" },
    { 0x800794f0u, OP_ADDIU, store_image_hook,    "StoreImage body" },
    { 0x800792a0u, OP_ADDIU, load_image_hook,     "LoadImage body" },
};
/* every place the game linked a packet into the ordering table */
uint32_t g_link_ret_a, g_link_ret_b;
extern void link_slot_hook(void), link_two_slots_hook(void), add_prim_hook(void), add_prims_hook(void), link_inline_a_hook(void), link_inline_b_hook(void);
static int link_sites_install(uint8_t *image, size_t len)
{
    static const struct { uint32_t guest, was; void (*hook)(void); uint32_t *resume; } sites[] = {
        { 0x800674d4u, 0x20021000u, link_slot_hook, 0 },
        { 0x8006752cu, 0x20081000u, link_two_slots_hook, 0 },
        { 0x800675acu, 0x888e0002u, add_prim_hook, 0 },
        { 0x8007b090u, 0x8ca30000u, add_prim_hook, 0 },               /* libgpu AddPrim */
        { 0x8007b0ccu, 0x8cc30000u, add_prims_hook, 0 },              /* libgpu AddPrims */
        { 0x80070a3cu, 0xaca20000u, link_inline_a_hook, &g_link_ret_a },   /* sw v0,0(a1); the delay slot stays */
        { 0x80070dc0u, 0xaca20000u, link_inline_b_hook, &g_link_ret_b },
    };
    for (unsigned i = 0; i < sizeof sites / sizeof sites[0]; i++) {
        const uint32_t off = sites[i].guest - 0x80008000u;
        if (off + 8 > len) return -7;
        uint32_t *w = (uint32_t *)(image + off);
        if (w[0] != sites[i].was) { de_log("[traps] link site %08x holds %08x, expected %08x", sites[i].guest, w[0], sites[i].was); return -8; }
        w[0] = J_HOST(sites[i].hook);
        if (sites[i].resume) *sites[i].resume = (uint32_t)(uintptr_t)(w + 2);
        else w[1] = NOP;
    }
    return 0;
}
static int driver_entries_install(uint8_t *image, size_t len)
{
    for (unsigned i = 0; i < sizeof driver_entries / sizeof driver_entries[0]; i++) {
        const uint32_t off = driver_entries[i].guest - 0x80008000u;
        if (off + 8 > len) return -3;
        uint32_t *w = (uint32_t *)(image + off);
        if ((w[0] >> 26) != driver_entries[i].op) { de_log("[traps] driver entry %08x (%s) holds %08x: unexpected opcode", driver_entries[i].guest, driver_entries[i].what, w[0]); return -4; }
        w[0] = J_HOST(driver_entries[i].hook); w[1] = NOP;
        de_log("[traps] libgpu %s %08x -> native", driver_entries[i].what, driver_entries[i].guest);
    }
    return 0;
}

/* game routines that used the GTE, replaced at their ENTRY by native C (gte_native.c).  `was` = the routine's first word, checked before patching;
 * the second word (a GTE-free instruction in all of these) becomes the delay-slot nop. */
static struct { uint32_t guest, was; void (*hook)(void); const char *what; } const native_entries[] = {
    { 0x80073af8u, 0x8c880000u, gte_set_rotation_matrix_hook, "SetRotMatrix" },
    { 0x80073b28u, 0x8c880000u, gte_set_light_matrix_hook,    "SetLightMatrix" },
    { 0x80073b58u, 0x8c880000u, gte_set_color_matrix_hook,    "SetColorMatrix" },
    { 0x80073b88u, 0x8c880014u, gte_set_translation_hook,     "SetTransMatrix" },
    { 0x80074e00u, 0x00042100u, gte_set_back_color_hook,      "SetBackColor" },
    { 0x8007315cu, 0x94880000u, gte_mul_rotation_hook,        "MulRotMatrix" },
    { 0x80072ef0u, 0x8c880000u, gte_compose_matrix_hook,      "CompMatrix" },
    { 0x80067800u, 0x18c0001au, gte_transform_vertex_triples_hook, "TransformVertexTriples" },
    { 0x80067874u, 0x18c00027u, gte_project_fade_by_table_hook, "ProjectFadeByTable" },
    { 0x80067a98u, 0x3c068022u, gte_light_colors_hook, "LightColors" },
    { 0x80067ae0u, 0x18a00026u, gte_light_colors_depth_faded_hook, "LightColorsDepthFaded" },
    { 0x80067c1cu, 0x3c088022u, gte_light_colors_keyed_hook, "LightColorsKeyed" },
    { 0x80067ca4u, 0x3c078022u, gte_light_color_triples_hook, "LightColorTriples" },
    { 0x80067d14u, 0x3c078022u, gte_light_colors_tinted_hook, "LightColorsTinted" },
    { 0x800675c0u, 0xc8800000u, gte_box_outside_screen_hook, "BoxOutsideScreen" },
    { 0x80067e2cu, 0x2092007cu, gte_build_primitives_sorted_hook, "BuildModelPrimitivesSorted" },
    { 0x800688b4u, 0x2092007cu, gte_build_primitives_fixed_slot_hook, "BuildModelPrimitivesFixedSlot" },
    { 0x800679c4u, 0x18c00032u, gte_transform_packed_vertices_hook, "TransformPackedVertices" },
    { 0x80074cf4u, 0x484d0000u, gte_cross_product_hook, "CrossProduct" },
    { 0x800748acu, 0xc8800000u, gte_project_three_vertices_hook, "ProjectThreeVertices" },
    { 0x80074880u, 0xc8800000u, gte_project_vertex_hook, "ProjectVertex" },
    { 0x80073650u, 0x8c880000u, gte_rotate_vector_hook, "RotateVector" },
    { 0x80074900u, 0xc8800000u, gte_rotate_translate_vector_hook, "RotateTranslateVector" },
    { 0x800749c4u, 0xc8860000u, gte_depth_cue_color_hook, "DepthCueColor" },
    { 0x800749e0u, 0xc8940000u, gte_depth_cue_color_triple_hook, "DepthCueColorTriple" },
    { 0x80074d4cu, 0x4884f000u, gte_count_leading_signs_hook, "CountLeadingSigns" },
    { 0x80074e20u, 0x00042100u, gte_set_far_color_hook, "SetFarColor" },
    { 0x80074eb4u, 0x00042400u, gte_set_geometry_offset_hook, "SetGeometryOffset" },
    { 0x80074eccu, 0x48c4d000u, gte_set_geometry_screen_hook, "SetGeometryScreen" },
    { 0x8006791cu, 0x18c00027u, gte_project_fade_ramp_hook,   "ProjectFadeRamp" },
    { 0x80067274u, 0x3c01fc00u, gte_quad_facing_depth_keys_hook, "QuadFacingDepthKeys" },
    { 0x800755a0u, 0x4884f000u, gte_square_root_seed_hook, "SquareRootSeed" },
    { 0x80073240u, 0x8c880000u, gte_multiply_matrix_in_place_hook, "MultiplyMatrixInPlace" },
    { 0x800736fcu, 0x8c880000u, gte_rotate_long_vector_hook, "RotateLongVector" },
    { 0x80076754u, 0x8cab0008u, gte_project_triangle_2hi_3lo_3hi_hook, "ProjectTriangleVisible2Hi3Lo3Hi" },
    { 0x80076870u, 0x94ab0012u, gte_project_triangle_4hi_5lo_5hi_hook, "ProjectTriangleVisible4Hi5Lo5Hi" },
    { 0x80076974u, 0x8cab0008u, gte_project_triangle_2hi_3hi_4hi_hook, "ProjectTriangleVisible2Hi3Hi4Hi" },
    { 0x80076a94u, 0x8cab0010u, gte_project_triangle_4hi_5hi_6hi_hook, "ProjectTriangleVisible4Hi5Hi6Hi" },
    { 0x80076bb4u, 0x3c18802eu, gte_build_lit_flat_triangle_packet_hook, "BuildLitFlatTrianglePacket" },
    { 0x80077080u, 0x3c18802eu, gte_build_depth_cued_flat_triangle_packet_hook, "BuildDepthCuedFlatTrianglePacket" },
    { 0x80076cb0u, 0x3c18802eu, gte_build_lit_flat_textured_triangle_packet_hook, "BuildLitFlatTexturedTrianglePacket" },
    { 0x80077174u, 0x3c18802eu, gte_build_depth_cued_flat_textured_triangle_packet_hook, "BuildDepthCuedFlatTexturedTrianglePacket" },
    { 0x80076dd0u, 0x3c18802eu, gte_build_lit_gouraud_triangle_packet_hook, "BuildLitGouraudTrianglePacket" },
    { 0x80077294u, 0x3c18802eu, gte_build_depth_cued_gouraud_triangle_packet_hook, "BuildDepthCuedGouraudTrianglePacket" },
    { 0x80076f1cu, 0x3c18802eu, gte_build_lit_gouraud_textured_triangle_packet_hook, "BuildLitGouraudTexturedTrianglePacket" },
    { 0x800773d4u, 0x3c18802eu, gte_build_depth_cued_gouraud_textured_triangle_packet_hook, "BuildDepthCuedGouraudTexturedTrianglePacket" },
    { 0x80073ba8u, 0x3c0e800bu, gte_push_geometry_matrix_hook, "PushGeometryMatrix" },
    { 0x80073c48u, 0x3c0e800bu, gte_pop_geometry_matrix_hook, "PopGeometryMatrix" },
    { 0x80073d78u, 0x48488000u, gte_get_color_matrix_and_far_color_hook, "GetColorMatrixAndFarColor" },
    { 0x80075010u, 0x00000000u, gte_init_geometry_engine_hook, "InitGeometryEngine" },
    { 0x80075488u, 0x4884f000u, gte_square_root_hook, "SquareRoot" },
    { 0x80074c9cu, 0x484d0000u, gte_outer_product_12_hook, "OuterProduct12" },
    { 0x80074b54u, 0xc8800000u, gte_light_color_of_normal_hook, "LightColorOfNormal" },
    { 0x80074b74u, 0xc8800000u, gte_light_colors_of_normals_hook, "LightColorsOfNormals" },
};
static int native_entries_install(uint8_t *image, size_t len)
{
    for (unsigned i = 0; i < sizeof native_entries / sizeof native_entries[0]; i++) {
        const uint32_t off = native_entries[i].guest - 0x80008000u;
        if (off + 8 > len) return -5;
        uint32_t *w = (uint32_t *)(image + off);
        const uint32_t was = native_entries[i].was;
        /* a `lui` at the entry is a data-pointer site: load-time relocation already rewrote its 16-bit immediate, so only opcode + register must match */
        if (w[0] != was && !((was >> 26) == 0x0fu && (w[0] & 0xffff0000u) == (was & 0xffff0000u))) { de_log("[traps] native entry %08x (%s) holds %08x, expected %08x", native_entries[i].guest, native_entries[i].what, w[0], native_entries[i].was); return -6; }
        w[0] = J_HOST(native_entries[i].hook); w[1] = NOP;
        de_log("[traps] GTE %s %08x -> native", native_entries[i].what, native_entries[i].guest);
    }
    return 0;
}

/* frame-pacing loops (see devices.c guest_wait_pacing): heads at 0x80010174 / 0x800101c0 (lui a0,0xf200), each followed by jal GetRCnt (its target
 * is load-time relocated, so only the opcode is checked).  Head -> j pacing_wait_hook, jal -> nop; both loops exit to 0x800101f4. */
uint32_t g_pacing_exit;
static int pacing_install(uint8_t *image, size_t len)
{
    static const uint32_t heads[2] = { 0x80010174u, 0x800101c0u };
    if (0x800101f8u - 0x80008000u > len) return -8;
    for (int i = 0; i < 2; i++) {
        uint32_t *w = (uint32_t *)(image + (heads[i] - 0x80008000u));
        if ((w[0] >> 16) != 0x3c04u || (w[1] >> 26) != 3u || (w[1] & 0xffff0000u) == 0xffff0000u) { de_log("[traps] pacing loop %08x holds %08x %08x: unexpected", heads[i], w[0], w[1]); return -9; }
        w[0] = J_HOST(pacing_wait_hook); w[1] = NOP;
        de_log("[traps] frame-pacing loop %08x -> native wait", heads[i]);
    }
    g_pacing_exit = (uint32_t)(uintptr_t)(image + (0x800101f4u - 0x80008000u));
    return 0;
}

/* Japan-only NOTICE screen: boot code at 0x800698a8 calls ShowNoticeScreen (0x8006c490, 360 frames of "THIS GAME IS FOR USE EXCLUSIVELY IN JAPAN").
 * The call site (jal, target load-time relocated: only the opcode is checked) becomes a nop so boot goes straight on to the title sequence. */
static int notice_skip_install(uint8_t *image, size_t len)
{
    const uint32_t site = 0x800698a8u;
    if (site - 0x80008000u + 8 > len) return -10;
    uint32_t *w = (uint32_t *)(image + (site - 0x80008000u));
    if ((w[0] >> 26) != 3u || w[1] != NOP) { de_log("[traps] notice call %08x holds %08x %08x: unexpected", site, w[0], w[1]); return -11; }
    w[0] = NOP;
    de_log("[traps] Japan-only notice screen call %08x removed", site);
    return 0;
}

/* the GAME task handler reports itself to the pause menu (pause.c): its first two words -> j pause_game_task_hook ; nop */
uint32_t g_game_task_resume;
extern void pause_game_task_hook(void);
static int game_task_install(uint8_t *image, size_t len)
{
    const uint32_t off = 0x8001c204u - 0x80008000u;
    if (off + 8 > len) return -10;
    uint32_t *w = (uint32_t *)(image + off);
    if (w[0] != 0x27bdff90u || w[1] != 0xafb10064u) { de_log("[traps] GAME task handler holds %08x %08x: unexpected", w[0], w[1]); return -10; }
    w[0] = J_HOST(pause_game_task_hook); w[1] = NOP;
    g_game_task_resume = (uint32_t)(uintptr_t)(w + 2);
    de_log("[traps] GAME task handler reports to the pause menu");
    return 0;
}

/* EXIT GAME (pause.c): the SEQUENCE task handler's first two words -> j sequence_task_hook ; nop */
uint32_t g_sequence_task_resume, g_kill_children;
extern void sequence_task_hook(void);
static int sequence_task_install(uint8_t *image, size_t len)
{
    const uint32_t off = 0x8005d4d0u - 0x80008000u;
    if (off + 8 > len) return -11;
    uint32_t *w = (uint32_t *)(image + off);
    if (w[0] != 0x27bdffd8u || w[1] != 0xafb00010u) { de_log("[traps] SEQUENCE task handler holds %08x %08x: unexpected", w[0], w[1]); return -11; }
    w[0] = J_HOST(sequence_task_hook); w[1] = NOP;
    g_sequence_task_resume = (uint32_t)(uintptr_t)(w + 2);
    g_kill_children = (uint32_t)(uintptr_t)(image + (0x800127c4u - 0x80008000u));
    return 0;
}

/* Girl viewing (camera task, distance at task+252, farthest at task+256): the original zooms in while the one button is held and out while it
 * is not.  Only that choice is replaced (view_zoom_hook, guest_call.S): the game's own zoom-in, zoom-out and limit code still runs.
 * Found by its instructions (jumps match on opcode only).  Not found: the original controls stay and the game still boots. */
extern void view_zoom_hook(void);
uint32_t g_view_zoom_in, g_view_zoom_out, g_view_zoom_hold, g_view_input_on;
static void view_zoom_install(uint8_t *image, size_t len)
{
    static const uint32_t code[28] = {
        0x32220080u, 0xa6030030u, 0x1040000du, 0x02002025u, 0x8e020104u, 0x00000000u, 0x14400015u,
        0x00000000u, 0xffffffffu, 0x24050300u, 0x8e0300fcu, 0x00021400u, 0x00021403u, 0x00621823u,
        0xffffffffu, 0xae0300fcu, 0xffffffffu, 0x24050600u, 0x8e0300fcu, 0x00021400u, 0x00021403u,
        0x8e040100u, 0x00431021u, 0xae0200fcu, 0x0082102au, 0x10400002u, 0x00000000u, 0xae0400fcu,
    };
    uint32_t *w = (uint32_t *)image, *site = NULL, *flag = NULL;
    unsigned found = 0;
    for (size_t at = 0; at + 28 <= len / 4; at++) {
        unsigned i = 0;
        while (i < 28 && (code[i] != 0xffffffffu ? w[at + i] == code[i] : (w[at + i] >> 27) == 1u /* j or jal */)) i++;
        if (i == 28) { site = w + at; found++; }
    }
    /* the routine's "input allowed" flag, read earlier: lui v0; lhu v0; nop; beqz v0; move s1,zero */
    for (uint32_t *p = site; found == 1 && !flag && p > w + 3 && p > site - 256; p--)
        if (p[0] == 0x00008825u && (p[-4] >> 16) == 0x3c02u && (p[-3] >> 16) == 0x9442u) flag = p;
    if (!flag) { de_log("[traps] view zoom code not found (%u matches): left as the original", found); return; }
    g_view_input_on  = (flag[-4] << 16) + (uint32_t)(int32_t)(int16_t)flag[-3];
    g_view_zoom_in   = (uint32_t)(uintptr_t)(site + 4);
    g_view_zoom_out  = (uint32_t)(uintptr_t)(site + 16);
    g_view_zoom_hold = (uint32_t)(uintptr_t)(site + 28);
    site[0] = J_HOST(view_zoom_hook);       /* its delay slot (sh v1,48(s0)) stays */
    de_log("[traps] view zoom %08x -> native", (unsigned)(0x80008000u + (uint32_t)((uint8_t *)site - image)));
}

int kernel_traps_install(uint8_t *image, size_t len)
{
    patches[2].now = J_HOST(critical_enter); patches[4].now = J_HOST(vsync_wait_hook); patches[5].now = J_HOST(critical_exit);
    patches[7].now = J_HOST(getrcnt_hook); patches[8].now = J_HOST(resetrcnt_hook); patches[9].now = J_HOST(lz_decompress_hook); patches[11].now = J_HOST(load_image_hook); patches[13].now = J_HOST(store_image_hook); patches[15].now = J_HOST(clear_image_hook); patches[17].now = J_HOST(move_image_hook); patches[19].now = J_HOST(draw_otag_hook); patches[21].now = JAL_HOST(draw_env_send_hook);
    for (unsigned i = 0; i < sizeof patches / sizeof patches[0]; i++) {
        const uint32_t off = patches[i].guest - 0x80008000u;
        if (off + 4 > len) return -1;
        uint32_t *w = (uint32_t *)(image + off);
        if (*w != patches[i].was) { de_log("[traps] site %08x holds %08x, expected %08x", patches[i].guest, *w, patches[i].was); return -2; }
        de_log("[traps] guest %08x: %08x -> %08x", (unsigned)patches[i].guest, (unsigned)*w, (unsigned)patches[i].now);
        *w = patches[i].now;
    }
    const int ls = link_sites_install(image, len);
    if (ls) return ls;
    const int d = driver_entries_install(image, len);
    if (d) return d;
    const int pc = pacing_install(image, len);
    if (pc) return pc;
    const int gt = game_task_install(image, len);
    if (gt) return gt;
    const int sq = sequence_task_install(image, len);
    if (sq) return sq;
    view_zoom_install(image, len);
    const int ns = notice_skip_install(image, len);
    return ns ? ns : native_entries_install(image, len);
}
