# libapplegfx-vulkan — clean-room AIR -> SPIR-V translator (Phase 4+)
# src/air2spv/meson.build
#
# Separate directory from src/air2spirv (the OLD triangle-only
# translator). Phase 4 emitter scaffolding lives here.

air2spv_sources = files(
   'spv_builder.c',
   'emit_position.c',
   'emit_vertex_id.c',
   'emit_render_target.c',
   'emit_fragment_input.c',
   'emit_buffer_load.c',
   'emit_constant_float.c',
   'emit_alu_binops.c',
   'emit_texture_sample.c',
   'emit_extinst_glsl.c',
   'emit_vector_shuffle.c',
  'emit_control_flow.c',
     'emit_loop.c',
     'emit_storage_image.c',
    'emit_unop.c',
    'translate.c',
   'constexpr_sampler.c',
   'ce_cast.c',
    'translate_function.c',
    'air_spec.c',
    'spv_undef_report.c',
    'spv_dce.c',
    'spv_normalize.c',
    'spv_reflect.c',
    'spv_lower_int64.c',
    'spv_storage_swizzle.c',
    'spv_unnorm.c',
    'spv_msfetch.c',
    'msaa_air_scan.c',
    'binding_alloc.c',
    'vertex_fetch.c',
  )
