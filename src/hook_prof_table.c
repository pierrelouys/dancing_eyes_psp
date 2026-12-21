/* hook_prof_table.c - one row per native hook stub that uses GUEST_HOOK / GUEST_HOOK_STACK in guest_call.S (its \name_prof block); read by perf.c. */
#include <stdint.h>
#include "perf.h"
extern uint32_t ops_get_info_hook_prof[4];
extern uint32_t ops_get_status_hook_prof[4];
extern uint32_t ops_reset_hook_prof[4];
extern uint32_t ops_sync_hook_prof[4];
extern uint32_t ops_addque_hook_prof[4];
extern uint32_t ops_addque2_hook_prof[4];
extern uint32_t ops_exeque_hook_prof[4];
extern uint32_t gte_set_rotation_matrix_hook_prof[4];
extern uint32_t gte_set_light_matrix_hook_prof[4];
extern uint32_t gte_set_color_matrix_hook_prof[4];
extern uint32_t gte_set_translation_hook_prof[4];
extern uint32_t gte_set_back_color_hook_prof[4];
extern uint32_t gte_mul_rotation_hook_prof[4];
extern uint32_t gte_compose_matrix_hook_prof[4];
extern uint32_t gte_transform_vertex_triples_hook_prof[4];
extern uint32_t gte_project_fade_by_table_hook_prof[4];
extern uint32_t gte_project_fade_ramp_hook_prof[4];
extern uint32_t gte_light_colors_hook_prof[4];
extern uint32_t gte_light_colors_depth_faded_hook_prof[4];
extern uint32_t gte_light_colors_keyed_hook_prof[4];
extern uint32_t gte_light_color_triples_hook_prof[4];
extern uint32_t gte_light_colors_tinted_hook_prof[4];
extern uint32_t gte_box_outside_screen_hook_prof[4];
extern uint32_t gte_build_primitives_sorted_hook_prof[4];
extern uint32_t gte_build_primitives_fixed_slot_hook_prof[4];
extern uint32_t gte_transform_packed_vertices_hook_prof[4];
extern uint32_t gte_cross_product_hook_prof[4];
extern uint32_t gte_project_three_vertices_hook_prof[4];
extern uint32_t gte_project_vertex_hook_prof[4];
extern uint32_t gte_rotate_vector_hook_prof[4];
extern uint32_t gte_rotate_translate_vector_hook_prof[4];
extern uint32_t gte_depth_cue_color_hook_prof[4];
extern uint32_t gte_depth_cue_color_triple_hook_prof[4];
extern uint32_t gte_count_leading_signs_hook_prof[4];
extern uint32_t gte_set_far_color_hook_prof[4];
extern uint32_t gte_set_geometry_offset_hook_prof[4];
extern uint32_t gte_set_geometry_screen_hook_prof[4];
extern uint32_t gte_quad_facing_depth_keys_hook_prof[4];
extern uint32_t gte_square_root_seed_hook_prof[4];
extern uint32_t gte_multiply_matrix_in_place_hook_prof[4];
extern uint32_t gte_rotate_long_vector_hook_prof[4];
extern uint32_t gte_project_triangle_2hi_3lo_3hi_hook_prof[4];
extern uint32_t gte_project_triangle_4hi_5lo_5hi_hook_prof[4];
extern uint32_t gte_project_triangle_2hi_3hi_4hi_hook_prof[4];
extern uint32_t gte_project_triangle_4hi_5hi_6hi_hook_prof[4];
extern uint32_t gte_build_lit_flat_triangle_packet_hook_prof[4];
extern uint32_t gte_build_depth_cued_flat_triangle_packet_hook_prof[4];
extern uint32_t gte_build_lit_flat_textured_triangle_packet_hook_prof[4];
extern uint32_t gte_build_depth_cued_flat_textured_triangle_packet_hook_prof[4];
extern uint32_t gte_build_lit_gouraud_triangle_packet_hook_prof[4];
extern uint32_t gte_build_depth_cued_gouraud_triangle_packet_hook_prof[4];
extern uint32_t gte_build_lit_gouraud_textured_triangle_packet_hook_prof[4];
extern uint32_t gte_build_depth_cued_gouraud_textured_triangle_packet_hook_prof[4];
extern uint32_t gte_push_geometry_matrix_hook_prof[4];
extern uint32_t gte_pop_geometry_matrix_hook_prof[4];
extern uint32_t gte_get_color_matrix_and_far_color_hook_prof[4];
extern uint32_t gte_init_geometry_engine_hook_prof[4];
extern uint32_t gte_square_root_hook_prof[4];
extern uint32_t gte_outer_product_12_hook_prof[4];
extern uint32_t gte_light_color_of_normal_hook_prof[4];
extern uint32_t gte_light_colors_of_normals_hook_prof[4];
const PerfHookRow g_perf_hook_rows[] = {
    { "ops_get_info", ops_get_info_hook_prof },
    { "ops_get_status", ops_get_status_hook_prof },
    { "ops_reset", ops_reset_hook_prof },
    { "ops_sync", ops_sync_hook_prof },
    { "ops_addque", ops_addque_hook_prof },
    { "ops_addque2", ops_addque2_hook_prof },
    { "ops_exeque", ops_exeque_hook_prof },
    { "gte_set_rotation_matrix", gte_set_rotation_matrix_hook_prof },
    { "gte_set_light_matrix", gte_set_light_matrix_hook_prof },
    { "gte_set_color_matrix", gte_set_color_matrix_hook_prof },
    { "gte_set_translation", gte_set_translation_hook_prof },
    { "gte_set_back_color", gte_set_back_color_hook_prof },
    { "gte_mul_rotation", gte_mul_rotation_hook_prof },
    { "gte_compose_matrix", gte_compose_matrix_hook_prof },
    { "gte_transform_vertex_triples", gte_transform_vertex_triples_hook_prof },
    { "gte_project_fade_by_table", gte_project_fade_by_table_hook_prof },
    { "gte_project_fade_ramp", gte_project_fade_ramp_hook_prof },
    { "gte_light_colors", gte_light_colors_hook_prof },
    { "gte_light_colors_depth_faded", gte_light_colors_depth_faded_hook_prof },
    { "gte_light_colors_keyed", gte_light_colors_keyed_hook_prof },
    { "gte_light_color_triples", gte_light_color_triples_hook_prof },
    { "gte_light_colors_tinted", gte_light_colors_tinted_hook_prof },
    { "gte_box_outside_screen", gte_box_outside_screen_hook_prof },
    { "gte_build_primitives_sorted", gte_build_primitives_sorted_hook_prof },
    { "gte_build_primitives_fixed_slot", gte_build_primitives_fixed_slot_hook_prof },
    { "gte_transform_packed_vertices", gte_transform_packed_vertices_hook_prof },
    { "gte_cross_product", gte_cross_product_hook_prof },
    { "gte_project_three_vertices", gte_project_three_vertices_hook_prof },
    { "gte_project_vertex", gte_project_vertex_hook_prof },
    { "gte_rotate_vector", gte_rotate_vector_hook_prof },
    { "gte_rotate_translate_vector", gte_rotate_translate_vector_hook_prof },
    { "gte_depth_cue_color", gte_depth_cue_color_hook_prof },
    { "gte_depth_cue_color_triple", gte_depth_cue_color_triple_hook_prof },
    { "gte_count_leading_signs", gte_count_leading_signs_hook_prof },
    { "gte_set_far_color", gte_set_far_color_hook_prof },
    { "gte_set_geometry_offset", gte_set_geometry_offset_hook_prof },
    { "gte_set_geometry_screen", gte_set_geometry_screen_hook_prof },
    { "gte_quad_facing_depth_keys", gte_quad_facing_depth_keys_hook_prof },
    { "gte_square_root_seed", gte_square_root_seed_hook_prof },
    { "gte_multiply_matrix_in_place", gte_multiply_matrix_in_place_hook_prof },
    { "gte_rotate_long_vector", gte_rotate_long_vector_hook_prof },
    { "gte_project_triangle_2hi_3lo_3hi", gte_project_triangle_2hi_3lo_3hi_hook_prof },
    { "gte_project_triangle_4hi_5lo_5hi", gte_project_triangle_4hi_5lo_5hi_hook_prof },
    { "gte_project_triangle_2hi_3hi_4hi", gte_project_triangle_2hi_3hi_4hi_hook_prof },
    { "gte_project_triangle_4hi_5hi_6hi", gte_project_triangle_4hi_5hi_6hi_hook_prof },
    { "gte_build_lit_flat_triangle_packet", gte_build_lit_flat_triangle_packet_hook_prof },
    { "gte_build_depth_cued_flat_triangle_packet", gte_build_depth_cued_flat_triangle_packet_hook_prof },
    { "gte_build_lit_flat_textured_triangle_packet", gte_build_lit_flat_textured_triangle_packet_hook_prof },
    { "gte_build_depth_cued_flat_textured_triangle_packet", gte_build_depth_cued_flat_textured_triangle_packet_hook_prof },
    { "gte_build_lit_gouraud_triangle_packet", gte_build_lit_gouraud_triangle_packet_hook_prof },
    { "gte_build_depth_cued_gouraud_triangle_packet", gte_build_depth_cued_gouraud_triangle_packet_hook_prof },
    { "gte_build_lit_gouraud_textured_triangle_packet", gte_build_lit_gouraud_textured_triangle_packet_hook_prof },
    { "gte_build_depth_cued_gouraud_textured_triangle_packet", gte_build_depth_cued_gouraud_textured_triangle_packet_hook_prof },
    { "gte_push_geometry_matrix", gte_push_geometry_matrix_hook_prof },
    { "gte_pop_geometry_matrix", gte_pop_geometry_matrix_hook_prof },
    { "gte_get_color_matrix_and_far_color", gte_get_color_matrix_and_far_color_hook_prof },
    { "gte_init_geometry_engine", gte_init_geometry_engine_hook_prof },
    { "gte_square_root", gte_square_root_hook_prof },
    { "gte_outer_product_12", gte_outer_product_12_hook_prof },
    { "gte_light_color_of_normal", gte_light_color_of_normal_hook_prof },
    { "gte_light_colors_of_normals", gte_light_colors_of_normals_hook_prof },
};
const unsigned g_perf_hook_row_count = 61;
