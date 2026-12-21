# tests/meson.build — header, memory, lifecycle, and optional vulkan smoke.

# assert() GUARD. ~100 of these tests verify through assert(); with NDEBUG defined the check AND any call inside it (assert(vkCreateImage(..) == VK_SUCCESS))
# disappear and the test "passes" having verified nothing. Meson defines NDEBUG for -Db_ndebug=true, and for 'if-release' with a release/minsize buildtype.
# Refuse such a configuration instead of silently running empty tests (the Android build uses -Dtests=false and is not affected).
_nd = get_option('b_ndebug')
_bt = get_option('buildtype')
if _nd == 'true' or (_nd == 'if-release' and (_bt == 'release' or _bt == 'minsize'))
  error('tests/ rely on assert(): configure with -Db_ndebug=false (or -Dtests=false). NDEBUG would turn their checks, and any call inside an assert, into no-ops.')
endif
# Canary: fails when assert() is NOT evaluated in a test binary (a future build-flag change that the guard above does not see).
assert_canary = executable('assert-canary', 'assert-canary.c', build_by_default : true)
test('assert canary (assert() must be evaluated in tests)', assert_canary)

# Header syntax check — always runnable; also smoke-tests version.c
# via libapplegfx_vulkan_dep.
header_deps = [libapplegfx_vulkan_dep]
if vulkan_dep.found()
  header_deps += [vulkan_dep]
endif
header_test = executable('header-syntax-check',
  'header-syntax-check.c',
  include_directories : include_dir,
  dependencies : header_deps,
  build_by_default : true,
)
test('header syntax', header_test)

# Lifecycle smoke — covers device + display + mmio stubs.
if fs.is_file(meson.current_source_dir() / 'lifecycle-smoke.c')
  lifecycle_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    lifecycle_deps += [vulkan_dep]
  endif
  lifecycle_test = executable('lifecycle-smoke',
    'lifecycle-smoke.c',
    include_directories : include_dir,
    dependencies : lifecycle_deps,
    build_by_default : true,
  )
  test('lifecycle smoke', lifecycle_test)
endif

# memory-task test (only built when src/memory has produced task.c AND
# the local test source exists). Runtime memfd/MAP_FIXED behavior is
# Linux-only, so we only register the meson test() on Linux hosts;
# on other hosts we still BUILD it to catch syntax regressions.
if fs.is_file(meson.current_source_dir() / 'memory-task.c') and \
   fs.is_file(meson.project_source_root() / 'src' / 'memory' / 'task.c')
  memory_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    memory_deps += [vulkan_dep]
  endif
  memory_test = executable('memory-task-test',
    'memory-task.c',
    include_directories : include_dir,
    dependencies : memory_deps,
    build_by_default : true,
  )
  if host_machine.system() == 'linux'
    test('memory task', memory_test)
  else
    message('memory-task test built but not run (non-Linux host).')
  endif
endif

# memory-coherence test (Phase 1.C gate for Phase 2 first-pixel).
# Proves lagfx_task_map_host_memory aliases host_ptr's pages into the
# task VA rather than copying them. See docs/memory-coherence-audit.md
# and tests/memory-coherence.c for the full rationale.
#
# Linux-only test() registration: the fix uses mremap() which is Linux-
# specific. On Darwin the library intentionally falls back to copy-on-
# map (dev path only, per audit §4), and the test would correctly fail
# there — so we BUILD on Darwin for syntax coverage but only RUN on
# Linux. The test itself exits 77 (meson SKIP) at runtime if the host
# kernel lacks memfd_create, keeping CI green on very old Linux.
if fs.is_file(meson.current_source_dir() / 'memory-coherence.c') and \
   fs.is_file(meson.project_source_root() / 'src' / 'memory' / 'task.c')
  memory_coherence_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    memory_coherence_deps += [vulkan_dep]
  endif
  memory_coherence_test = executable('memory-coherence',
    'memory-coherence.c',
    include_directories : include_dir,
    dependencies : memory_coherence_deps,
    build_by_default : true,
  )
  if host_machine.system() == 'linux'
    test('memory coherence', memory_coherence_test)
  else
    message('memory-coherence test built but not run (non-Linux host; copy-on-map fallback is expected there).')
  endif
endif

# gpu_cores / thread_count env-plumbing test. Verifies that
# lagfx_device_descriptor_t::thread_count is translated into the
# LP_NUM_THREADS env var by lagfx_device_new, per the spec at
# paravirt-re/gpu-cores-implementation-spec.md.
if fs.is_file(meson.current_source_dir() / 'gpu-cores.c')
  gpu_cores_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    gpu_cores_deps += [vulkan_dep]
  endif
  gpu_cores_test = executable('gpu-cores',
    'gpu-cores.c',
    include_directories : include_dir,
    dependencies : gpu_cores_deps,
    build_by_default : true,
  )
  test('gpu cores', gpu_cores_test)
endif

# Resource registry unit tests (standalone — no Vulkan dependency).
# Tests lagfx_resource_register/lookup/unregister/clear_task directly.
if fs.is_file(meson.current_source_dir() / 'resource-unit.c')
  resource_unit_test = executable('resource-unit',
    'resource-unit.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('resource registry (unit)', resource_unit_test)
endif

# Pipeline descriptor function-ref scan (unit) — red-on-revert for the
# login-composite substitution bug (fragment-ref-first / vertex past 128B).
if fs.is_file(meson.current_source_dir() / 'object-resolver-scan-unit.c')
  objres_scan_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    objres_scan_deps += [vulkan_dep]
  endif
  objres_scan_test = executable('object-resolver-scan-unit',
    'object-resolver-scan-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : objres_scan_deps,
    build_by_default : true,
  )
  test('object-resolver scan (unit)', objres_scan_test)
endif

# Stamp advancement unit tests (standalone — no Vulkan dependency).
# Tests lagfx_advance_stamp_cell monotonicity directly with buffer inputs.
if fs.is_file(meson.current_source_dir() / 'stamp-unit.c')
  stamp_unit_test = executable('stamp-unit',
    'stamp-unit.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('stamp helpers (unit)', stamp_unit_test)
endif

# Deadlock detection tests. Regression suite for ABBA deadlock between
# WindowServer and DisplayPipe. Tests online event timing (must be IMMEDIATE,
# not deferred), stamp ACK latency (<10ms), and device creation timeout (<5s).
if fs.is_file(meson.current_source_dir() / 'deadlock-detect.c')
  deadlock_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    deadlock_deps += [vulkan_dep]
  endif
  deadlock_detect_test = executable('deadlock-detect',
    'deadlock-detect.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : deadlock_deps,
    build_by_default : true,
  )
  test('deadlock detection', deadlock_detect_test)
endif

# Render opcode tests - drawPrimitives family (most used opcodes).
if fs.is_file(meson.current_source_dir() / 'render-opcode-draw.c')
  render_draw_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    render_draw_deps += [vulkan_dep]
  endif
  render_draw_test = executable('render-opcode-draw',
    'render-opcode-draw.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : render_draw_deps,
    build_by_default : true,
  )
  test('render opcode draw', render_draw_test)
endif

# Render opcode tests - pipeline state setup (setPipelineState, blend constants).
if fs.is_file(meson.current_source_dir() / 'render-opcode-pipeline.c')
  render_pipe_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    render_pipe_deps += [vulkan_dep]
  endif
  render_pipeline_test = executable('render-opcode-pipeline',
    'render-opcode-pipeline.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : render_pipe_deps,
    build_by_default : true,
  )
  test('render opcode pipeline', render_pipeline_test)
endif

# ExecIndirect2 outer-payload parser tests. Validates CmdExecIndirect2
# payload parsing (task_id, descriptor_count, resource_count), query mode
# with minimal payloads, and empty completion handling.
if fs.is_file(meson.current_source_dir() / 'cmdexecindirect2-parser.c')
  execind_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    execind_deps += [vulkan_dep]
  endif
  execind_test = executable('cmdexecindirect2-parser',
    'cmdexecindirect2-parser.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : execind_deps,
    build_by_default : true,
  )
  test('execindirect2 parser', execind_test)
endif

# Shader catalog unit tests - LRU eviction and lookup.
if fs.is_file(meson.current_source_dir() / 'm1-shader-catalog.c')
  shader_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    shader_deps += [vulkan_dep]
  endif
  shader_catalog_test = executable('m1-shader-catalog',
    'm1-shader-catalog.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : shader_deps,
    build_by_default : true,
  )
  test('shader catalog', shader_catalog_test)
endif

# Optional lavapipe smoke test — only built when vulkan is present.
if fs.is_file(meson.current_source_dir() / 'lavapipe-smoke.c') \
   and vulkan_dep.found()
  lavapipe_test = executable('lavapipe-smoke',
    'lavapipe-smoke.c',
    include_directories : include_dir,
    dependencies : [vulkan_dep],
    build_by_default : false,  # long-ish; run manually
  )
  # Not wired to `meson test` auto-run — it requires lavapipe ICD on
  # the host which CI may or may not provide. Run with:
  #   meson compile -C build lavapipe-smoke && ./build/tests/lavapipe-smoke
endif

# Phase 1.B: Vulkan init smoke. Only registered when vulkan_dep is
# present at configure time; the test itself emits SKIP at runtime
# if the host has no loadable ICD (typical on a Darwin dev box —
# the library's LAGFX_HAVE_VULKAN path still falls back to the no-op
# stub init, which the test recognises and skips gracefully).
if fs.is_file(meson.current_source_dir() / 'vulkan-init.c') \
   and vulkan_dep.found()
  vulkan_init_test = executable('vulkan-init',
    'vulkan-init.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('vulkan init', vulkan_init_test)
endif

# Phase 1.B.2: Vulkan command pool + empty submit smoke. Same gating
# + runtime SKIP policy as the Phase 1.B init test — depends on the
# vulkan dep at configure time, tolerates the no-loadable-ICD case at
# runtime by emitting SKIP instead of failing.
if fs.is_file(meson.current_source_dir() / 'vulkan-command.c') \
   and vulkan_dep.found()
  vulkan_command_test = executable('vulkan-command',
    'vulkan-command.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('vulkan command', vulkan_command_test)
endif

# Phase 2.B: Vulkan render target + clear + readback smoke. Same gating
# + runtime SKIP policy — the test creates a 64x64 BGRA8 render target,
# clears it to red, reads back, and asserts the centre pixel is red.
if fs.is_file(meson.current_source_dir() / 'vulkan-render.c') \
   and vulkan_dep.found()
  vulkan_render_test = executable('vulkan-render',
    'vulkan-render.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('vulkan render', vulkan_render_test)
endif

# Phase 3.C scaffold: shader catalog lookup smoke. Exercises the
# static catalog table and SPIR-V-magic asserts on every stock
# shader's vertex + fragment blob. Darwin-compatible — does not
# touch Vulkan at runtime (vkCreateShaderModule lands Phase 3.E);
# the gate is only on the test source existing. Reaches into src/
# for shaders/catalog.h, so it needs internal_include_dir.
if fs.is_file(meson.current_source_dir() / 'shader-catalog.c')
  shader_catalog_test = executable('shader-catalog',
    'shader-catalog.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : libapplegfx_vulkan_dep,
    build_by_default : true,
  )
  test('shader catalog', shader_catalog_test)
endif

# Phase 3.C: Stock-shader VkShaderModule round-trip smoke. Complements
# tests/shader-catalog.c — that test only asserts SPIR-V magic on the
# embedded blobs; this one actually feeds each blob through
# vkCreateShaderModule on a live Vulkan device and asserts the loader
# accepts it. Same gating + runtime-SKIP policy as vulkan-render:
# registered only when vulkan_dep was present at configure time, and
# the test itself emits SKIP (exit 0) when no loadable ICD is present.
# Reaches into src/ for vulkan/instance.h + shaders/catalog.h, so
# internal_include_dir is needed.
if fs.is_file(meson.current_source_dir() / 'stock-shaders.c')
  stock_shaders_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    stock_shaders_deps += [vulkan_dep]
  endif
  stock_shaders_test = executable('stock-shaders',
    'stock-shaders.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : stock_shaders_deps,
    build_by_default : true,
  )
  test('stock shaders', stock_shaders_test)
endif

# Phase 3.C.2 M5: Apple-pipeline stock-shader lavapipe load smoke.
# Parallel to stock-shaders above, but exercises the Apple-AIR-sourced
# SPV blobs shipped at src/shaders/spv-apple/ (produced by src/
# shaders/compile_msl.sh). Point of the test is to prove the stock
# shaders ALSO reach lavapipe via the real Apple translation pipeline
# (MSL -> AIR -> metallib -> llc -> sig-xform -> SPIR-V), not just the
# GLSL reference bypass — the M5 full-completeness bar.
#
# Uses LAGFX_APPLE_SPV_BUILD_DIR (compile-time define, populated from
# src/shaders/meson.build's apple_shader_spv_build_dir variable) to
# locate the blobs staged into the build tree via configure_file(
# copy:true). Runtime env LAGFX_APPLE_SPV_DIR overrides.
#
# Declares apple_spv_files as additional sources so meson retriggers
# the test when any apple_*.spv changes — same pattern as
# catalog_embedded for the GLSL path.
if fs.is_file(meson.current_source_dir() / 'apple-stock-shaders.c')
  apple_stock_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    apple_stock_deps += [vulkan_dep]
  endif
  apple_stock_cargs = [
    '-DLAGFX_APPLE_SPV_BUILD_DIR="' + apple_shader_spv_build_dir + '"',
  ]
  apple_stock_test = executable('apple-stock-shaders',
    'apple-stock-shaders.c',
    include_directories : [include_dir],
    dependencies : apple_stock_deps,
    c_args : apple_stock_cargs,
    build_by_default : true,
  )
  # The apple_spv_files are staged at configure time via configure_file(
  # copy:true) — they already exist by the time this test runs, so no
  # explicit test() depends entry is required. A `meson setup
  # --reconfigure` after running src/shaders/compile_msl.sh is enough
  # to pick up refreshed blobs.
  test('apple stock shaders', apple_stock_test)
endif

# Phase 3.A: Metal-to-Vulkan render encoder smoke. The state-
# machine pass runs on every host; the real-Vulkan record path
# self-skips when no loadable ICD is present. When vulkan_dep is
# not present at configure time the test still builds (it exercises
# the LAGFX_ERR_BACKEND stub path) — hence no vulkan_dep gate here.
# Reaches into src/ for translate/render_encoder.h and the vulkan
# helpers, so it needs internal_include_dir.
if fs.is_file(meson.current_source_dir() / 'translate-render.c')
  translate_render_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    translate_render_deps += [vulkan_dep]
  endif
  translate_render_test = executable('translate-render',
    'translate-render.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : translate_render_deps,
    build_by_default : true,
  )
  test('translate render', translate_render_test)
endif

# Phase 3.C.2 E2E: triangle-lavapipe-e2e. Loads SPIR-V blobs produced by
# examples/triangle/build_spirv.sh (MSL -> metallib -> extract -> retarget
# -> llc + GLSL reference pair for the fallback path) and draws a triangle
# via lavapipe. Gated on vulkan_dep + the test source being present; the
# test itself SKIPs at runtime (exit 77) when LAGFX_TRIANGLE_SPV_DIR is
# not populated, which keeps the Mac dev box (no lavapipe ICD, no llc)
# green.
if fs.is_file(meson.current_source_dir() / 'triangle-lavapipe-e2e.c') \
   and vulkan_dep.found()
  triangle_e2e_test = executable('triangle-lavapipe-e2e',
    'triangle-lavapipe-e2e.c',
    include_directories : include_dir,
    dependencies : [vulkan_dep],
    build_by_default : true,
  )
  test('triangle lavapipe e2e', triangle_e2e_test,
  env : {'LAGFX_TRIANGLE_SPV_DIR':
         meson.project_source_root() / 'examples' / 'triangle' / 'out'})
endif

# Phase 3.C.2: air2spirv (metallib extraction + LLVM Bitcode
# target-triple retarget) smoke. In-process test — exercises the
# parser against both synthesised MTLB fixtures AND a real-bytes
# `default.metallib` copy (when fixtures/default.metallib exists at
# configure time). The real fixture ships at tests/fixtures/ so the
# Linux + Darwin test runs can validate that our MTLB walker
# agrees with Apple's actual container layout (u16 tag lengths,
# entry-size-prefixed records, stage enum 0/1/2 = vertex/fragment/
# kernel) — the kind of format details a synthesised fixture would
# never surface.
# Reaches into src/ for air2spirv/*.h, so it needs internal_include_dir.
if fs.is_file(meson.current_source_dir() / 'air2spirv.c')
  air2spirv_args = [
    '-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"',
  ]
  if fs.is_file(meson.current_source_dir() / 'fixtures' / 'default.metallib')
    air2spirv_args += [ '-DLAGFX_HAVE_REAL_METALLIB=1' ]
  endif
  air2spirv_test = executable('air2spirv',
    'air2spirv.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : libapplegfx_vulkan_dep,
    c_args : air2spirv_args,
    build_by_default : true,
  )
  test('air2spirv', air2spirv_test)
endif


# Page-walked translation regression test for commit 3d9cf76.
if fs.is_file(meson.current_source_dir() / 'exec-cmdbuf-translation.c')
  exec_cmdbuf_translation_test = executable('exec-cmdbuf-translation',
    'exec-cmdbuf-translation.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('page-walked translation regression (unit)', exec_cmdbuf_translation_test)
endif

# InfoDecoder reply unit tests. Validates 0x1c2 threadExecutionWidth invariant,
# 0x1c3 NSUInteger long-form fields, and 0x1c6/0x1c7 coordinate pass-through.
if fs.is_file(meson.current_source_dir() / 'info-replies-unit.c')
  info_replies_unit_test = executable('info-replies-unit',
    'info-replies-unit.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('InfoDecoder replies (unit)', info_replies_unit_test)
endif

# Render inner-opcode unit tests. Validates 0x1a DescribeRenderPass parse-and-count,
# 0x65 SetBlendColor float field parsing, and 0x74 SetRenderPipelineState reference resolution.
if fs.is_file(meson.current_source_dir() / 'render-inner-ops-unit.c')
  render_inner_ops_unit_test = executable('render-inner-ops-unit',
    'render-inner-ops-unit.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('Render inner ops (unit)', render_inner_ops_unit_test)
endif

# Blit inner-opcode unit tests. Validates 0x12f CopyFromTextureToTexture parse and
# 0x141 FillTextureWithColor RGBA64 color field parsing.
if fs.is_file(meson.current_source_dir() / 'blit-inner-ops-unit.c')
  blit_inner_ops_unit_test = executable('blit-inner-ops-unit',
    'blit-inner-ops-unit.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('Blit inner ops (unit)', blit_inner_ops_unit_test)
endif

# Phase 3.C.2: shader_translate unit tests. Exercises lagfx_shader_translate_run()
# end-to-end against triangle.metallib fixture. Gated on llc availability at runtime;
# if llc missing, vertex/fragment tests skip (exit 77), other tests still pass.
if fs.is_file(meson.current_source_dir() / 'shader_translate_test.c')
   shader_translate_deps = [libapplegfx_vulkan_dep]
   if vulkan_dep.found()
     shader_translate_deps += [vulkan_dep]
   endif
   shader_translate_test = executable('shader-translate-test',
     'shader_translate_test.c',
     include_directories : [include_dir, internal_include_dir],
     dependencies : shader_translate_deps,
     build_by_default : true,
   )
  test('shader translate (unit)', shader_translate_test,
         workdir : meson.project_source_root())
endif

# Phase 70e: lagfx_pipeline_build unit tests. Exercises pipeline build from
# triangle.metallib shaders via shader_translate -> VkShaderModule -> pipeline.
if fs.is_file(meson.current_source_dir() / 'pipeline_build_test.c')
  pipeline_build_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    pipeline_build_deps += [vulkan_dep]
  endif
  pipeline_build_test = executable('pipeline-build-test',
    'pipeline_build_test.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : pipeline_build_deps,
    build_by_default : true,
  )
  test('pipeline build (unit)', pipeline_build_test,
       workdir : meson.project_source_root())
endif


# Phase 65e: shader_cache unit tests. Exercises LRU eviction, hit/miss stats, and
# stage-distinguishing key generation for the content-addressed SPIR-V cache.
if fs.is_file(meson.current_source_dir() / 'shader_cache_test.c')
    shader_cache_deps = [libapplegfx_vulkan_dep]
    if vulkan_dep.found()
      shader_cache_deps += [vulkan_dep]
    endif
    shader_cache_test = executable('shader-cache-test',
      'shader_cache_test.c',
      include_directories : [include_dir, internal_include_dir],
      dependencies : shader_cache_deps,
      build_by_default : true,
    )
    test('shader cache (unit)', shader_cache_test)
endif

# Phase B object resolver test: empirical validation via LAGFX_PHASE_B_LOOKUP=1
# deploy on phase4 instead of a unit test. The freshman's draft unit test had
# multiple bugs and was removed; the API is correctness-validated by the
# in-vivo MTLB hits documented in phase_b_step5_v2_4_MTLB_CONFIRMED.md.

# Phase 1 clean-room AIR bitcode reader unit tests. Validates wrapper-header
# parsing + invalid-input rejection. Per-block decoder tests land as the
# decoders themselves do (TYPE_BLOCK, PARAMATTR, CONSTANTS, METADATA, etc.).
if fs.is_file(meson.current_source_dir() / 'air-bitcode-reader-unit.c')
  air_reader_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air_reader_deps += [vulkan_dep]
  endif
  air_reader_test = executable('air-bitcode-reader-unit',
    'air-bitcode-reader-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air_reader_deps,
    build_by_default : true,
  )
  test('air bitcode reader (unit)', air_reader_test)
endif

# Phase 3 — METADATA_BLOCK walker. Asserts byte-exact counts +
# specific records against `llvm-bcanalyzer --dump` on triangle.
if fs.is_file(meson.current_source_dir() / 'air-bitcode-reader-metadata-unit.c')
  air_md_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air_md_deps += [vulkan_dep]
  endif
  air_md_test = executable('air-bitcode-reader-metadata-unit',
    'air-bitcode-reader-metadata-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air_md_deps,
    build_by_default : true,
  )
  test('air bitcode reader metadata (unit)', air_md_test)
endif

# Phase 4 reference SPIR-V emitter — air.position output side.
# Validates the spv_builder scaffolding produces a Vulkan-acceptable
# SPIR-V module with a BuiltIn Position output.
if fs.is_file(meson.current_source_dir() / 'air2spv-position-emit-unit.c')
  air2spv_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_test_deps += [vulkan_dep]
  endif
  air2spv_pos_test = executable('air2spv-position-emit-unit',
    'air2spv-position-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_test_deps,
    build_by_default : true,
  )
  test('air2spv position emit (unit)', air2spv_pos_test)
endif

# Phase 4 reference SPIR-V emitter — air.vertex_id input + Position
# output. Validates the input-side builtin pattern + load/convert/
# composite-construct ops.
if fs.is_file(meson.current_source_dir() / 'air2spv-vertex-id-emit-unit.c')
  air2spv_vid_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_vid_test_deps += [vulkan_dep]
  endif
  air2spv_vid_test = executable('air2spv-vertex-id-emit-unit',
    'air2spv-vertex-id-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_vid_test_deps,
    build_by_default : true,
  )
  test('air2spv vertex_id emit (unit)', air2spv_vid_test)
endif

# Phase 4 reference SPIR-V emitter — air.render_target (fragment stage).
# Validates the fragment-stage pattern + OpExecutionMode + Location
# decoration (vs BuiltIn for the other two emitters).
if fs.is_file(meson.current_source_dir() / 'air2spv-render-target-emit-unit.c')
  air2spv_rt_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_rt_test_deps += [vulkan_dep]
  endif
  air2spv_rt_test = executable('air2spv-render-target-emit-unit',
    'air2spv-render-target-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_rt_test_deps,
    build_by_default : true,
  )
  test('air2spv render_target emit (unit)', air2spv_rt_test)
endif

# Phase 4 reference SPIR-V emitter — air.fragment_input (fragment input).
# Validates fragment-stage INPUT variable with Location decoration +
# OpCompositeExtract/OpCompositeConstruct pattern for vec2->vec4 conversion.
if fs.is_file(meson.current_source_dir() / 'air2spv-fragment-input-emit-unit.c')
  air2spv_fi_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_fi_test_deps += [vulkan_dep]
  endif
  air2spv_fi_test = executable('air2spv-fragment-input-emit-unit',
    'air2spv-fragment-input-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_fi_test_deps,
    build_by_default : true,
  )
  test('air2spv fragment_input emit (unit)', air2spv_fi_test)
endif

# Phase 4 reference SPIR-V emitter — Pattern E (Uniform-storage-class
# buffer load). Exercises OpAccessChain + OpLoad on a uniform-buffer
 # variable, OpFMul, OpTypeStruct + DescriptorSet/Binding/Block/Offset
 # decorations.
 if fs.is_file(meson.current_source_dir() / 'air2spv-buffer-load-emit-unit.c')
   air2spv_bl_test_deps = [libapplegfx_vulkan_dep]
   if vulkan_dep.found()
     air2spv_bl_test_deps += [vulkan_dep]
   endif
   air2spv_bl_test = executable('air2spv-buffer-load-emit-unit',
     'air2spv-buffer-load-emit-unit.c',
     include_directories : [include_dir, internal_include_dir],
     dependencies : air2spv_bl_test_deps,
     build_by_default : true,
   )
   test('air2spv buffer_load emit (unit)', air2spv_bl_test)
 endif

 # Phase 4 reference SPIR-V emitter — binary ALU ops (OpFAdd, OpFSub, OpFDiv, OpDot).
 # Exercises chained vec4 arithmetic plus scalar dot product.
 if fs.is_file(meson.current_source_dir() / 'air2spv-alu-binops-emit-unit.c')
   air2spv_ab_test_deps = [libapplegfx_vulkan_dep]
   if vulkan_dep.found()
     air2spv_ab_test_deps += [vulkan_dep]
   endif
   air2spv_ab_test = executable('air2spv-alu-binops-emit-unit',
     'air2spv-alu-binops-emit-unit.c',
     include_directories : [include_dir, internal_include_dir],
     dependencies : air2spv_ab_test_deps,
     build_by_default : true,
   )
   test('air2spv alu_binops emit (unit)', air2spv_ab_test)
 endif

# Phase 4 reference SPIR-V emitter — multi-distinct-float
# OpConstantComposite (clear-color shape).
if fs.is_file(meson.current_source_dir() / 'air2spv-constant-float-emit-unit.c')
  air2spv_cf_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_cf_test_deps += [vulkan_dep]
  endif
  air2spv_cf_test = executable('air2spv-constant-float-emit-unit',
    'air2spv-constant-float-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_cf_test_deps,
    build_by_default : true,
  )
  test('air2spv constant_float emit (unit)', air2spv_cf_test)
endif

# Phase 4 reference SPIR-V emitter — Pattern F (separate image +
# sampler texture-sample). OpTypeImage / OpTypeSampler /
# OpTypeSampledImage / OpSampledImage / OpImageSampleImplicitLod.
if fs.is_file(meson.current_source_dir() / 'air2spv-texture-sample-emit-unit.c')
  air2spv_ts_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_ts_test_deps += [vulkan_dep]
  endif
  air2spv_ts_test = executable('air2spv-texture-sample-emit-unit',
    'air2spv-texture-sample-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_ts_test_deps,
    build_by_default : true,
  )
  test('air2spv texture_sample emit (unit)', air2spv_ts_test)
endif

# Phase 4 reference SPIR-V emitter — Pattern G (OpExtInst GLSL.std.450).
# Single emitter unlocks every air.* math intrinsic family.
if fs.is_file(meson.current_source_dir() / 'air2spv-extinst-glsl-emit-unit.c')
   air2spv_ext_test_deps = [libapplegfx_vulkan_dep]
   if vulkan_dep.found()
     air2spv_ext_test_deps += [vulkan_dep]
   endif
   air2spv_ext_test = executable('air2spv-extinst-glsl-emit-unit',
     'air2spv-extinst-glsl-emit-unit.c',
     include_directories : [include_dir, internal_include_dir],
     dependencies : air2spv_ext_test_deps,
     build_by_default : true,
   )
   test('air2spv extinst_glsl emit (unit)', air2spv_ext_test)
endif

# Phase 4 reference SPIR-V emitter — unary float ops (OpFNegate + OpExtInst FAbs).
# Demonstrates both core SPIR-V unary and GLSL.std.450 ExtInst patterns.
if fs.is_file(meson.current_source_dir() / 'air2spv-unop-emit-unit.c')
   air2spv_unop_test_deps = [libapplegfx_vulkan_dep]
   if vulkan_dep.found()
     air2spv_unop_test_deps += [vulkan_dep]
   endif
   air2spv_unop_test = executable('air2spv-unop-emit-unit',
     'air2spv-unop-emit-unit.c',
     include_directories : [include_dir, internal_include_dir],
     dependencies : air2spv_unop_test_deps,
     build_by_default : true,
   )
   test('air2spv unop emit (unit)', air2spv_unop_test)
endif

# Phase 4 reference SPIR-V emitter — Pattern H (OpVectorShuffle).
if fs.is_file(meson.current_source_dir() / 'air2spv-vector-shuffle-emit-unit.c')
  air2spv_sh_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_sh_test_deps += [vulkan_dep]
  endif
  air2spv_sh_test = executable('air2spv-vector-shuffle-emit-unit',
    'air2spv-vector-shuffle-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_sh_test_deps,
    build_by_default : true,
  )
  test('air2spv vector_shuffle emit (unit)', air2spv_sh_test)
endif

# Phase 4 reference SPIR-V emitter — Pattern I (structured control flow).
# OpSelectionMerge + OpBranchConditional + OpPhi.
if fs.is_file(meson.current_source_dir() / 'air2spv-control-flow-emit-unit.c')
  air2spv_cf2_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_cf2_test_deps += [vulkan_dep]
  endif
  air2spv_cf2_test = executable('air2spv-control-flow-emit-unit',
    'air2spv-control-flow-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_cf2_test_deps,
    build_by_default : true,
  )
  test('air2spv control_flow emit (unit)', air2spv_cf2_test)
endif

# Phase 4 reference SPIR-V emitter — Pattern J (structured loop).
# OpLoopMerge + Function-storage OpVariable.
if fs.is_file(meson.current_source_dir() / 'air2spv-loop-emit-unit.c')
  air2spv_lp_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_lp_test_deps += [vulkan_dep]
  endif
  air2spv_lp_test = executable('air2spv-loop-emit-unit',
    'air2spv-loop-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_lp_test_deps,
    build_by_default : true,
  )
  test('air2spv loop emit (unit)', air2spv_lp_test)
endif

# Phase 5 — AIR module → SPIR-V translator skeleton.
 if fs.is_file(meson.current_source_dir() / 'air2spv-translate-module-unit.c')
   air2spv_xl_test_deps = [libapplegfx_vulkan_dep]
   if vulkan_dep.found()
     air2spv_xl_test_deps += [vulkan_dep]
   endif
   air2spv_xl_test = executable('air2spv-translate-module-unit',
     'air2spv-translate-module-unit.c',
     include_directories : [include_dir, internal_include_dir],
     dependencies : air2spv_xl_test_deps,
     build_by_default : true,
   )
   test('air2spv translate module (unit)', air2spv_xl_test)
 endif

 # Phase 5 — AIR BINOP + UNOP dispatcher unit test.
 if fs.is_file(meson.current_source_dir() / 'air2spv-translate-function-binop-unop-unit.c')
   air2spv_binop_unop_deps = [libapplegfx_vulkan_dep]
   if vulkan_dep.found()
     air2spv_binop_unop_deps += [vulkan_dep]
   endif
   air2spv_binop_unop_test = executable('air2spv-translate-function-binop-unop-unit',
     'air2spv-translate-function-binop-unop-unit.c',
     include_directories : [include_dir, internal_include_dir],
     dependencies : air2spv_binop_unop_deps,
     build_by_default : true,
   )
   test('air2spv translate function binop unop (unit)', air2spv_binop_unop_test)
 endif

# Compile-time opcode pinning — guards the §3.32.15 relational + §3.32.14
# shift/bitwise opcode constants against the canonical SPIR-V numbers.
if fs.is_file(meson.current_source_dir() / 'air2spv-relational-opcodes-unit.c')
  air2spv_relop_test = executable('air2spv-relational-opcodes-unit',
    'air2spv-relational-opcodes-unit.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('air2spv relational opcode pinning (unit)', air2spv_relop_test)
endif

# Blocker A regression: a non-void CALL (texture sample) must be counted
# as a value producer so the downstream FADD resolves float types and
# emits OpFAdd, not OpIAdd. Feeds a real compiled fragment shader fixture
# through the translator and asserts the opcode + spirv-val cleanliness.
if fs.is_file(meson.current_source_dir() / 'air2spv-nonvoid-call-valuenumber-unit.c')
  air2spv_nvcall_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_nvcall_deps += [vulkan_dep]
  endif
  air2spv_nvcall_test = executable('air2spv-nonvoid-call-valuenumber-unit',
    'air2spv-nonvoid-call-valuenumber-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_nvcall_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv non-void CALL value-numbering (unit)', air2spv_nvcall_test,
    workdir : meson.current_source_dir() / '..')
endif

# Structured control flow: a counted for-loop must lower to multi-basic-block
# SPIR-V (OpLoopMerge + OpPhi + OpBranchConditional), not a single linear
# block with the loop body dropped after OpReturn.
if fs.is_file(meson.current_source_dir() / 'air2spv-structured-loop-unit.c')
  air2spv_loop_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_loop_deps += [vulkan_dep]
  endif
  air2spv_loop_test = executable('air2spv-structured-loop-unit',
    'air2spv-structured-loop-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_loop_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv structured loop (unit)', air2spv_loop_test,
    workdir : meson.current_source_dir() / '..')
endif

# Structured control flow, guarded variant: a `while (cond) {...}` (or a
# for-loop with a runtime trip-count guard) lowers to a 4-block guarded
# rotated loop — an ENTRY GUARD (conditional br → {header, merge}) plus
# LOOP-CLOSING PHIs in the merge block. Must emit OpSelectionMerge (guard)
# + OpLoopMerge + the merge-closing OpPhi, not fall to the linear path.
if fs.is_file(meson.current_source_dir() / 'air2spv-guarded-loop-unit.c')
  air2spv_gloop_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_gloop_deps += [vulkan_dep]
  endif
  air2spv_gloop_test = executable('air2spv-guarded-loop-unit',
    'air2spv-guarded-loop-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_gloop_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv guarded loop (unit)', air2spv_gloop_test,
    workdir : meson.current_source_dir() / '..')
endif

# SPIR-V §2.4 section-ordering invariant: no OpType*/OpConstant* may
# follow the first OpFunction. Guards against handlers (CMP/SELECT,
# non-void CALL, …) emitting a stray type/constant mid-body.
if fs.is_file(meson.current_source_dir() / 'air2spv-type-section-ordering-unit.c')
  air2spv_secord_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_secord_deps += [vulkan_dep]
  endif
  air2spv_secord_test = executable('air2spv-type-section-ordering-unit',
    'air2spv-type-section-ordering-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_secord_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv type/constant section ordering (unit)', air2spv_secord_test,
    workdir : meson.current_source_dir() / '..')
endif

# Login-screen SkyLight compositor corpus: the 7 real AIR shaders the
# macOS 15.7.5 login screen submits (captured live, pipelines 0xd/0x14/
# 0x1d/0x20/0x23/0x28/0x2c). Each must translate valid + role-correct —
# texture fragments must keep their OpImageSampleImplicitLod (dropped
# sample = black wallpaper), vertices must keep BuiltIn Position. Guards
# the wallpaper/composite path end-to-end against silent mistranslation.
if fs.is_file(meson.current_source_dir() / 'air2spv-login-corpus-unit.c')
  air2spv_login_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_login_deps += [vulkan_dep]
  endif
  air2spv_login_test = executable('air2spv-login-corpus-unit',
    'air2spv-login-corpus-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_login_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv login-screen shader corpus (unit)', air2spv_login_test,
    workdir : meson.current_source_dir() / '..')
endif

# AIR-type-index-0-vs-unknown sentinel: float (type index 0) was read as
# "unknown", mis-dispatching CMP/SELECT/BINOP. Real compositor shader
# (clear vertex) must emit a typed OpSelect, not drop or mis-type it.
if fs.is_file(meson.current_source_dir() / 'air2spv-local-const-type-unit.c')
  air2spv_lconst_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_lconst_deps += [vulkan_dep]
  endif
  air2spv_lconst_test = executable('air2spv-local-const-type-unit',
    'air2spv-local-const-type-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_lconst_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv local-const operand type (unit)', air2spv_lconst_test,
    workdir : meson.current_source_dir() / '..')
endif

# Vertex-input ABI: stage-in attributes (vec params) must be typed
# Location Input variables, not gl_VertexIndex. Real compositor shader
# (color_fill vertex) feeds an attribute into an OpVectorShuffle.
if fs.is_file(meson.current_source_dir() / 'air2spv-vertex-attribute-input-unit.c')
  air2spv_vattr_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_vattr_deps += [vulkan_dep]
  endif
  air2spv_vattr_test = executable('air2spv-vertex-attribute-input-unit',
    'air2spv-vertex-attribute-input-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_vattr_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv vertex attribute input (unit)', air2spv_vattr_test,
    workdir : meson.current_source_dir() / '..')
endif

# CALL_FMF (fast-math-flags) operand skip + type-index-0 return type. A
# fast-math conversion CALL must propagate its float result type so a
# downstream float multiply dispatches as OpFMul, not OpIMul.
if fs.is_file(meson.current_source_dir() / 'air2spv-call-fmf-unit.c')
  air2spv_fmf_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_fmf_deps += [vulkan_dep]
  endif
  air2spv_fmf_test = executable('air2spv-call-fmf-unit',
    'air2spv-call-fmf-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_fmf_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv CALL_FMF operand skip (unit)', air2spv_fmf_test,
    workdir : meson.current_source_dir() / '..')
endif

# Fragment RET → Location-0 colour-output store regression guard.
if fs.is_file(meson.current_source_dir() / 'air2spv-fragment-color-store-unit.c')
  air2spv_fcs_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_fcs_deps += [vulkan_dep]
  endif
  air2spv_fcs_test = executable('air2spv-fragment-color-store-unit',
    'air2spv-fragment-color-store-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_fcs_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv fragment colour-output store (unit)', air2spv_fcs_test,
    workdir : meson.current_source_dir() / '..')
endif

# air.convert.* numeric-conversion lowering (Stage-80 black-screen guard).
if fs.is_file(meson.current_source_dir() / 'air2spv-air-convert-uitofp-unit.c')
  air2spv_cvt_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_cvt_deps += [vulkan_dep]
  endif
  air2spv_cvt_test = executable('air2spv-air-convert-uitofp-unit',
    'air2spv-air-convert-uitofp-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_cvt_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv air.convert uitofp lowering (unit)', air2spv_cvt_test,
    workdir : meson.current_source_dir() / '..')
endif

# Real-Apple math-intrinsic naming (air.<op>/air.fast_<op>) lowering guard.
if fs.is_file(meson.current_source_dir() / 'air2spv-air-math-intrinsics-unit.c')
  air2spv_math_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_math_deps += [vulkan_dep]
  endif
  air2spv_math_test = executable('air2spv-air-math-intrinsics-unit',
    'air2spv-air-math-intrinsics-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_math_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv real-Apple math intrinsics (unit)', air2spv_math_test,
    workdir : meson.current_source_dir() / '..')
endif

# Vector result-type consistency (composite-extract / shuffle-width / binop-type).
if fs.is_file(meson.current_source_dir() / 'air2spv-vector-typing-unit.c')
  air2spv_vty_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_vty_deps += [vulkan_dep]
  endif
  air2spv_vty_test = executable('air2spv-vector-typing-unit',
    'air2spv-vector-typing-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_vty_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv vector result-type consistency (unit)', air2spv_vty_test,
    workdir : meson.current_source_dir() / '..')
endif

# Fragment stage_in inputs + extractelement element-type-index-0 fix.
if fs.is_file(meson.current_source_dir() / 'air2spv-fragment-stagein-unit.c')
  air2spv_fsi_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_fsi_deps += [vulkan_dep]
  endif
  air2spv_fsi_test = executable('air2spv-fragment-stagein-unit',
    'air2spv-fragment-stagein-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_fsi_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv fragment stage_in inputs (unit)', air2spv_fsi_test,
    workdir : meson.current_source_dir() / '..')
endif

# Fragment stage linker: VS output / FS input type mismatch, missing VS output, unlinked, disabled.
if fs.is_file(meson.current_source_dir() / 'air2spv-stage-link-unit.c')
  air2spv_sl_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_sl_deps += [vulkan_dep]
  endif
  air2spv_sl_test = executable('air2spv-stage-link-unit',
    'air2spv-stage-link-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_sl_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv stage linker (unit)', air2spv_sl_test,
    workdir : meson.current_source_dir() / '..')
endif

# Offline VS-output / FS-input interface audit (tools/spv_iface_audit.py): fixtures are assembled in-process, no GPU or spirv-tools needed.
py3_exe = find_program('python3', required : false)
if py3_exe.found() and fs.is_file(meson.project_source_root() / 'tools' / 'test_spv_iface_audit.py')
  test('spv interface audit (python)', py3_exe,
    args : ['-W', 'ignore', meson.project_source_root() / 'tools' / 'test_spv_iface_audit.py'],
    workdir : meson.project_source_root())
endif

if py3_exe.found() and fs.is_file(meson.project_source_root() / 'tools' / 'test_spv_struct_audit.py')
  test('spv structure audit (python)', py3_exe,
    args : ['-W', 'ignore', meson.project_source_root() / 'tools' / 'test_spv_struct_audit.py'],
    workdir : meson.project_source_root())
endif

# Dump pair derivation shared by tools/check-dump-spirv.sh and tools/check-stage-interfaces.py (reused function refs: the fn lines AFTER a pso define it).
if py3_exe.found() and fs.is_file(meson.project_source_root() / 'tools' / 'test_dump_pairs.py')
  test('dump pso pair derivation (python)', py3_exe,
    args : ['-W', 'ignore', meson.project_source_root() / 'tools' / 'test_dump_pairs.py'],
    workdir : meson.project_source_root())
endif

# Offline VTMTS compute-capture analyzer (tools/vtmts-ccap-analyze.py): committed fixtures written by the real C writer + synthetic scenarios, no GPU.
if py3_exe.found() and fs.is_file(meson.project_source_root() / 'tools' / 'vtmts-ccap-analyze.py')
  test('vtmts ccap analyzer self-test (python)', py3_exe,
    args : ['-I', meson.project_source_root() / 'tools' / 'vtmts-ccap-analyze.py', '--self-test'],
    workdir : meson.project_source_root())
endif

# Integer-consumer write-map tools (tools/int-kernel-write-map.py, tools/ccap-int-writemap.py): CPU model self-test + synthetic-capture regression (requested vs executed, missing files, nonuniform grids, pgm names).
if py3_exe.found() and fs.is_file(meson.project_source_root() / 'tools' / 'ccap-int-writemap-selftest.py')
  test('int kernel write map self-test (python)', py3_exe,
    args : ['-I', meson.project_source_root() / 'tools' / 'int-kernel-write-map.py', '--selftest'], workdir : meson.project_source_root())
  test('ccap int write map regression (python)', py3_exe,
    args : ['-I', meson.project_source_root() / 'tools' / 'ccap-int-writemap-selftest.py'], workdir : meson.project_source_root())
endif

# air.sample_texture_2d -> real OpImageSampleImplicitLod lowering.
if fs.is_file(meson.current_source_dir() / 'air2spv-texture-sample-translate-unit.c')
  air2spv_txs_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_txs_deps += [vulkan_dep]
  endif
  air2spv_txs_test = executable('air2spv-texture-sample-translate-unit',
    'air2spv-texture-sample-translate-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_txs_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv texture sample translate (unit)', air2spv_txs_test,
    workdir : meson.current_source_dir() / '..')
endif

# air.sample_texture_3d -> Dim3D image sampled with a 3-component coordinate (real device module A2Xghfc).
air2spv_t3d_test = executable('air2spv-texture3d-translate-unit',
  'air2spv-texture3d-translate-unit.c',
  include_directories : [include_dir, internal_include_dir],
  dependencies : [libapplegfx_vulkan_dep],
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
  build_by_default : true,
)
test('air2spv texture3d translate (unit)', air2spv_t3d_test, workdir : meson.current_source_dir() / '..')

# [[buffer(n)]] argument -> StorageBuffer Block (std430) lowering.
if fs.is_file(meson.current_source_dir() / 'air2spv-buffer-arg-unit.c')
  air2spv_bua_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_bua_deps += [vulkan_dep]
  endif
  air2spv_bua_test = executable('air2spv-buffer-arg-unit',
    'air2spv-buffer-arg-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_bua_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv buffer arg storage block (unit)', air2spv_bua_test,
    workdir : meson.current_source_dir() / '..')
endif

# Nested Block struct layout — Offset/ArrayStride on transitively-reachable
# aggregates inside a [[buffer(n)]] Block (SkyLight SimpleTextureLightingVertex).
if fs.is_file(meson.current_source_dir() / 'air2spv-nested-block-offset-unit.c')
  air2spv_nbo_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_nbo_deps += [vulkan_dep]
  endif
  air2spv_nbo_test = executable('air2spv-nested-block-offset-unit',
    'air2spv-nested-block-offset-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_nbo_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv nested block offset layout (unit)', air2spv_nbo_test,
    workdir : meson.current_source_dir() / '..')
endif

# Non-struct [[buffer(n)]] storage-class correctness — real macOS-guest
# SkyLight shaders (ViewportToNDC vertex / ColorFill fragment) whose buffer
# pointee is an UNWRAPPED array/vector (device packed_float2* / device float4*).
# Guards against: mis-classifying them as textures, and lowering their
# GEP/load to a Function-class OpAccessChain into a StorageBuffer var.
if fs.is_file(meson.current_source_dir() / 'air2spv-buffer-storage-class-unit.c')
  air2spv_bsc_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_bsc_deps += [vulkan_dep]
  endif
  air2spv_bsc_test = executable('air2spv-buffer-storage-class-unit',
    'air2spv-buffer-storage-class-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_bsc_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv non-struct buffer storage class (unit)', air2spv_bsc_test,
    workdir : meson.current_source_dir() / '..')
endif

# CALL callee value-id base (functions enumerate after globalvars) +
# fragment-output typing from the return type (SkyLight SimpleTextureFragmentUV).
if fs.is_file(meson.current_source_dir() / 'air2spv-call-globalvar-base-unit.c')
  air2spv_cgb_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_cgb_deps += [vulkan_dep]
  endif
  air2spv_cgb_test = executable('air2spv-call-globalvar-base-unit',
    'air2spv-call-globalvar-base-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_cgb_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv call globalvar base + frag output type (unit)', air2spv_cgb_test,
    workdir : meson.current_source_dir() / '..')
endif

# Multi-render-target struct-return fragment (SkyLight ColorFillYCbCr).
if fs.is_file(meson.current_source_dir() / 'air2spv-multi-render-target-unit.c')
  air2spv_mrt_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_mrt_deps += [vulkan_dep]
  endif
  air2spv_mrt_test = executable('air2spv-multi-render-target-unit',
    'air2spv-multi-render-target-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_mrt_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv multi render target (unit)', air2spv_mrt_test,
    workdir : meson.current_source_dir() / '..')
endif

# SPIR-V descriptor-binding reflection (host descriptor-set-layout source).
if fs.is_file(meson.current_source_dir() / 'air2spv-spv-reflect-bindings-unit.c')
  air2spv_refl_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_refl_deps += [vulkan_dep]
  endif
  air2spv_refl_test = executable('air2spv-spv-reflect-bindings-unit',
    'air2spv-spv-reflect-bindings-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_refl_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv spv reflect bindings (unit)', air2spv_refl_test,
    workdir : meson.current_source_dir() / '..')
endif

# Phase 4 reference SPIR-V emitter — Pattern K (storage-image OpImageRead / OpImageWrite).
if fs.is_file(meson.current_source_dir() / 'air2spv-storage-image-emit-unit.c')
  air2spv_si_test_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_si_test_deps += [vulkan_dep]
  endif
  air2spv_si_test = executable('air2spv-storage-image-emit-unit',
    'air2spv-storage-image-emit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_si_test_deps,
    build_by_default : true,
  )
  test('air2spv storage_image emit (unit)', air2spv_si_test)
endif

# --- Coverage-corpus regression guards (2026-05-30, xcrun-metal corpus) ---

# `half` (IEEE-754 binary16) type + half arithmetic lowering guard.
if fs.is_file(meson.current_source_dir() / 'air2spv-half-type-unit.c')
  air2spv_half_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_half_deps += [vulkan_dep]
  endif
  air2spv_half_test = executable('air2spv-half-type-unit',
    'air2spv-half-type-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_half_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv half type (unit)', air2spv_half_test,
    workdir : meson.current_source_dir() / '..')
endif

# bool(i1) -> float convert via OpSelect (step()/comparison-to-float) guard.
if fs.is_file(meson.current_source_dir() / 'air2spv-bool-to-float-unit.c')
  air2spv_b2f_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_b2f_deps += [vulkan_dep]
  endif
  air2spv_b2f_test = executable('air2spv-bool-to-float-unit',
    'air2spv-bool-to-float-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_b2f_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv bool to float (unit)', air2spv_b2f_test,
    workdir : meson.current_source_dir() / '..')
endif

# numeric bitcast (`as_type`) -> real OpBitcast (not silent alias) guard.
if fs.is_file(meson.current_source_dir() / 'air2spv-bitcast-as-type-unit.c')
  air2spv_bc_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    air2spv_bc_deps += [vulkan_dep]
  endif
  air2spv_bc_test = executable('air2spv-bitcast-as-type-unit',
    'air2spv-bitcast-as-type-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : air2spv_bc_deps,
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv bitcast as_type (unit)', air2spv_bc_test,
    workdir : meson.current_source_dir() / '..')
endif



# Ring-wrap header read: a 12-byte header straddling a ring-page boundary
# across NON-contiguous physical pages must resolve each chunk via the
# PFN-array (red-on-revert guard for the flat-read drain-stop fix).
if fs.is_file(meson.current_source_dir() / 'ring-wrap-header-unit.c')
  ring_wrap_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    ring_wrap_deps += [vulkan_dep]
  endif
  ring_wrap_test = executable('ring-wrap-header-unit',
    'ring-wrap-header-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : ring_wrap_deps,
    build_by_default : true,
  )
  test('ring-wrap header read (unit)', ring_wrap_test)
endif

if fs.is_file(meson.current_source_dir() / 'pfn-shift-unit.c')
  pfn_shift_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    pfn_shift_deps += [vulkan_dep]
  endif
  pfn_shift_test = executable('pfn-shift-unit',
    'pfn-shift-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : pfn_shift_deps,
    build_by_default : true,
  )
  test('PFN shift 12/14 (unit)', pfn_shift_test)
endif

if fs.is_file(meson.current_source_dir() / 'task-define-unit.c')
  task_define_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    task_define_deps += [vulkan_dep]
  endif
  task_define_test = executable('task-define-unit',
    'task-define-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : task_define_deps,
    build_by_default : true,
  )
  test('compute task define 0x38/0x44 (unit)', task_define_test)
endif

if fs.is_file(meson.current_source_dir() / 'diag-unit.c')
  diag_deps = [libapplegfx_vulkan_dep, dependency('threads')]
  if vulkan_dep.found()
    diag_deps += [vulkan_dep]
  endif
  diag_test = executable('diag-unit',
    'diag-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : diag_deps,
    build_by_default : true,
  )
  test('command diagnostics (unit)', diag_test)
endif

if fs.is_file(meson.current_source_dir() / 'cfg-capture-unit.c')
  cfg_cap_test = executable('cfg-capture-unit',
    ['cfg-capture-unit.c', '../src/protocol/cfg_capture.c'],
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('fragment config capture budget (unit)', cfg_cap_test)
endif

if fs.is_file(meson.current_source_dir() / 'draw-diag-unit.c')
  draw_diag_test = executable('draw-diag-unit',
    'draw-diag-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : diag_deps,
    build_by_default : true,
  )
  test('bounded per-draw diagnostics (unit)', draw_diag_test)
endif

if fs.is_file(meson.current_source_dir() / 'spv-glsl-std450-numbers-unit.c')
  glsl450_num_test = executable('spv-glsl-std450-numbers-unit',
    'spv-glsl-std450-numbers-unit.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('GLSL.std.450 instruction numbers vs Khronos header (unit)', glsl450_num_test)
endif

if fs.is_file(meson.current_source_dir() / 'air2spv-glsl-intrinsic-table-unit.c')
  glsl_table_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    glsl_table_deps += [vulkan_dep]
  endif
  glsl_table_test = executable('air2spv-glsl-intrinsic-table-unit',
    'air2spv-glsl-intrinsic-table-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : glsl_table_deps,
    build_by_default : true,
  )
  test('air2spv GLSL.std.450 intrinsic table audit (unit)', glsl_table_test)
endif

if fs.is_file(meson.current_source_dir() / 'vertex-format-output-unit.c') and vulkan_dep.found()
  vertex_format_output_test = executable('vertex-format-output-unit',
    'vertex-format-output-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_HAVE_VULKAN'],
    build_by_default : true,
  )
  test('vertex attribute formats deliver real values at stride/offset/first vertex (unit, lavapipe)', vertex_format_output_test)
endif

if fs.is_file(meson.current_source_dir() / 'metal-format-map-unit.c') and vulkan_dep.found()
  metal_fmt_test = executable('metal-format-map-unit',
    'metal-format-map-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('Metal pixel / vertex format tables (unit)', metal_fmt_test)
endif

# Full Metal MTLPixelFormat -> Vulkan table, per-device probe + fallback, unsupported refusals, helpers; device section on lavapipe (self-skips without an ICD).
if fs.is_file(meson.current_source_dir() / 'pixel-format-table-unit.c') and vulkan_dep.found()
  pixfmt_table_test = executable('pixel-format-table-unit',
    'pixel-format-table-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('Metal pixel formats: every row, device probe, fallbacks, refusals, lavapipe round trips (unit)', pixfmt_table_test, timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'vertex-input-unknown-fmt-unit.c') and vulkan_dep.found()
  vtx_unk_fmt_test = executable('vertex-input-unknown-fmt-unit',
    'vertex-input-unknown-fmt-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('vertex input: unknown Metal format is per-attribute (unit)', vtx_unk_fmt_test)
endif

if fs.is_file(meson.current_source_dir() / 'vertex-fetch-offset-pairing-unit.c') and vulkan_dep.found()
  vfetch_pair_test = executable('vertex-fetch-offset-pairing-unit',
    'vertex-fetch-offset-pairing-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('vertex fetch wrapper: source offsets pair stage-in inputs with PSO attributes (unit)', vfetch_pair_test)
endif

if fs.is_file(meson.current_source_dir() / 'arm64-vertex-desc-real-unit.c') and vulkan_dep.found()
  vdesc_real_test = executable('arm64-vertex-desc-real-unit',
    'arm64-vertex-desc-real-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 vertex descriptor: real device-captured PSOs -> attributes / stride / Vulkan input (unit)', vdesc_real_test)
endif

# Vertex float-plausibility scorer: text/poison score ~0, real floats ~100.
if fs.is_file(meson.current_source_dir() / 'vtx-plausibility-unit.c') and vulkan_dep.found()
  vtx_plaus_test = executable('vtx-plausibility-unit',
    'vtx-plausibility-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('vtx float plausibility (unit)', vtx_plaus_test)
endif

# AIR arg-metadata Metal-index map: the authoritative binding→slot map
# (air.location_index per resource arg). Guards the M2v fix — the Metal
# buffer index varies per shader (UberComposite mvp=1, Vfx=2, ViewportToNDC
# 0/1/2), so heuristics can't substitute for this decode.
if fs.is_file(meson.current_source_dir() / 'air2spv-arg-bindings-unit.c')
  air2spv_argbind_test = executable('air2spv-arg-bindings-unit',
    'air2spv-arg-bindings-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv arg-metadata metal-index map (unit)', air2spv_argbind_test,
    workdir : meson.current_source_dir() / '..')
endif

# PGCmdSetBufferOffset (0x6f/0x7e) wire-format: [index:u32@0][offset:u64@4]
# per Apple's decoder disasm. Red-on-revert guard for the swapped-field
# parse that zeroed the Xgc backdrop draws' vertex stream (2026-07-23).
if fs.is_file(meson.current_source_dir() / 'compute-inner-buffer-offset-unit.c')
  buf_off_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    buf_off_deps += [vulkan_dep]
  endif
  buf_off_test = executable('compute-inner-buffer-offset-unit',
    'compute-inner-buffer-offset-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : buf_off_deps,
    build_by_default : true,
  )
  test('PGCmdSetBufferOffset field order (unit)', buf_off_test)
endif

if fs.is_file(meson.current_source_dir() / 'protocol-mode-unit.c')
  pm_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    pm_deps += [vulkan_dep]
  endif
  pm_test = executable('protocol-mode-unit',
    'protocol-mode-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : pm_deps,
    build_by_default : true,
  )
  test('protocol mode x86/arm64 compute semantics (unit)', pm_test)
endif

if fs.is_file(meson.current_source_dir() / 'xlate-guard-unit.c')
  xg_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    xg_deps += [vulkan_dep]
  endif
  xg_test = executable('xlate-guard-unit',
    'xlate-guard-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : xg_deps,
    build_by_default : true,
  )
  test('arm64 legacy translator guard: op 0x37 / root 0x20 rejected, no identity access (unit)', xg_test)
endif

if fs.is_file(meson.current_source_dir() / 'arm64-exec-decode-unit.c')
  ed_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    ed_deps += [vulkan_dep]
  endif
  ed_test = executable('arm64-exec-decode-unit',
    'arm64-exec-decode-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : ed_deps,
    build_by_default : true,
  )
  test('arm64 exec 0x43/0x45 decode (unit)', ed_test)
endif

# ARM64 deferred stamp completion queue (CPU only, mock GPU work) and the compute drain's behaviour with it off / on.
if fs.is_file(meson.current_source_dir() / 'arm64-completion-unit.c')
  ac_deps = [libapplegfx_vulkan_dep, dependency('threads')]
  if vulkan_dep.found()
    ac_deps += [vulkan_dep]
  endif
  ac_test = executable('arm64-completion-unit',
    'arm64-completion-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : ac_deps,
    build_by_default : true,
  )
  test('arm64 deferred stamp completion (unit)', ac_test)
endif

# Stamp completion contract (D1 policy: normal / duplicate / out-of-order / wrap / RMW interleave, completion queue: delayed, failed, DEVICE_LOST, parallel; D4: execution lock vs poll). Host unit test.
if fs.is_file(meson.current_source_dir() / 'stamp-policy-unit.c')
  sp_test = executable('stamp-policy-unit',
    'stamp-policy-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('stamp completion contract (unit)', sp_test)
endif

# Stamp-cell write failure: pins the guest-visible outcome when shell.write_memory refuses the stamp cell (IRQ + pending bit still set, cell unchanged; later stamp publishes). Host unit test.
if fs.is_file(meson.current_source_dir() / 'stamp-write-fail-unit.c')
  swf_test = executable('stamp-write-fail-unit',
    'stamp-write-fail-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('stamp write failure (unit)', swf_test)
endif

# Hold ledger: time spent inside the library per call site (counters, slow-call lines + cap, 10 s summary window, formatter, overhead).
if fs.is_file(meson.current_source_dir() / 'arm64-hold-unit.c')
  hold_test = executable('arm64-hold-unit',
    'arm64-hold-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('arm64 hold ledger (unit)', hold_test)
endif

# Drain sub-phases of the hold ledger: exclusive time, nesting not double counted, sum <= drain, other = drain - sum.
if fs.is_file(meson.current_source_dir() / 'arm64-hold-sub-unit.c')
  hold_sub_test = executable('arm64-hold-sub-unit',
    'arm64-hold-sub-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('arm64 hold ledger drain sub-phases (unit)', hold_sub_test)
endif

# Hold ledger attribution: every call accumulated, exclusive capture-hook sub-phases, entry-point outside-drain time, appended summary fields.
if fs.is_file(meson.current_source_dir() / 'arm64-hold-attrib-unit.c')
  hold_attrib_test = executable('arm64-hold-attrib-unit',
    'arm64-hold-attrib-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('arm64 hold ledger attribution (unit)', hold_attrib_test)
endif

# Asynchronous capture writer: bounded single-worker FIFO (order, saturation drop + count, flush / stop, failure injection). Includes src/protocol/arm64_capq.inc directly.
if fs.is_file(meson.current_source_dir() / 'arm64-capq-unit.c')
  capq_test = executable('arm64-capq-unit',
    'arm64-capq-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [dependency('threads')] + (vulkan_dep.found() ? [vulkan_dep] : []),
    build_by_default : true,
  )
  test('arm64 async capture queue (unit)', capq_test, timeout : 120)
endif

# (F+D) fence-tracked completion + guest-surface writeback on lavapipe (16 KiB page surface, row stride).
if fs.is_file(meson.current_source_dir() / 'arm64-surface-writeback-unit.c')
  sw_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    sw_deps += [vulkan_dep]
  endif
  sw_test = executable('arm64-surface-writeback-unit',
    'arm64-surface-writeback-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : sw_deps,
    build_by_default : true,
  )
  test('arm64 completion fence + guest surface writeback (lavapipe)', sw_test)
endif

# Display diagnostics through lagfx_dd_note_cmd: op 0x0a identity classification, gamma-region task choice (no Vulkan device).
if fs.is_file(meson.current_source_dir() / 'display-diag-gamma-unit.c')
  display_diag_gamma_test = executable('display-diag-gamma-unit',
    'display-diag-gamma-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('display diagnostics: op 0x0a classification + gamma region task (unit)', display_diag_gamma_test)
endif

# LAGFX_WB_VERIFY read-only writeback comparison (no Vulkan: fake guest memory).
if fs.is_file(meson.current_source_dir() / 'arm64-wb-verify-unit.c')
  wbv_test = executable('arm64-wb-verify-unit',
    'arm64-wb-verify-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('arm64 writeback verify diagnostic (unit)', wbv_test)
endif

# ARM64 render-segment execution (LAGFX_ARM64_EXEC=1): (task, ref) object table lifetime + real Vulkan recording read back on lavapipe.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c')
  er_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    er_deps += [vulkan_dep]
  endif
  er_test = executable('arm64-exec-run-unit',
    'arm64-exec-run-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : er_deps,
    build_by_default : true,
  )
  test('arm64 exec render execution (unit, lavapipe)', er_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
  test('arm64 exec render, dynamic fill / depth clip mode on (LAGFX_RASTER_EXT=1, unit, lavapipe + validation)', er_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_RASTER_EXT=1'])
  test('arm64 exec render, local read forced off (unit, lavapipe)', er_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_NO_LOCAL_READ=1', 'LAGFX_VK_AUTO_LEGACY_NO_LOCAL_READ=0'])
  test('arm64 exec render, raster order forced off (unit, lavapipe)', er_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_NO_RASTER_ORDER=1'])
  # The same suite on the legacy VkRenderPass backend (what a device without dynamic rendering uses): colour / MRT (no gaps) / depth / stencil / blend / tile / depth-only; MSAA, framebuffer fetch
  # and empty colour slots are refused there (the test branches on lagfx_vk_render_backend).
  test('arm64 exec render, legacy render pass forced (unit, lavapipe + validation)', er_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
  # A device WITHOUT dynamic rendering (the feature is not enabled at vkCreateDevice: any stray vkCmdBeginRendering is invalid): the closest host stand-in for a Vulkan 1.1 phone GPU. Needs the opt-in.
  test('arm64 exec render, device without dynamic rendering (unit, lavapipe + validation)', er_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_FEATURES=1', 'LAGFX_VK_LEGACY_RENDERPASS_GPU=1'])
  # Depth / stencil / depth-bias PIXEL checks through the Vulkan 1.1 path: simulated 1.1 + legacy VkRenderPass + VK_EXT_extended_dynamic_state (what S8 uses once the EDS1 feature chain reaches the device); validation clean.
  # dynamicRendering feature MASKED (not enabled on the VkDevice; backend comes from the missing feature, not from the force knob): the same pixel checks as the dynamic run.
  test('arm64 exec render, dynamicRendering masked (unit, lavapipe + validation)', er_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_NO_DYNAMIC_RENDERING=1', 'LAGFX_VK_LEGACY_RENDERPASS_GPU=1'])
  test('arm64 exec render depth/stencil, simulated Vulkan 1.1 + legacy render pass + EDS1 (unit, lavapipe + validation)', er_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_TEST_API_MINOR=1', 'LAGFX_VK_LEGACY_RENDERPASS_GPU=1'])
endif

# ARM64 render draw record layouts + serialized sampler decoding (pure, no device).
if fs.is_file(meson.current_source_dir() / 'arm64-draw-decode-unit.c')
  dd_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    dd_deps += [vulkan_dep]
  endif
  dd_test = executable('arm64-draw-decode-unit',
    'arm64-draw-decode-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : dd_deps,
    build_by_default : true,
  )
  test('arm64 draw record + sampler decoding (unit)', dd_test)
endif

# ARM64 render exec extensions (draw variants, indirect, no-op tags, LOD samplers) on lavapipe + validation.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-ext-unit.c') and vulkan_dep.found()
  ee_test = executable('arm64-exec-ext-unit',
    'arm64-exec-ext-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec render extensions (unit, lavapipe)', ee_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# sRGB colour target numeric check (format 81 vs 80 control) on lavapipe + validation.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-gamma-unit.c') and vulkan_dep.found()
  gm_test = executable('arm64-exec-gamma-unit',
    'arm64-exec-gamma-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
    build_by_default : true,
  )
  test('arm64 exec sRGB render target numeric (unit, lavapipe)', gm_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# Vertex fetch / index handling against a CPU model (indexed offsets, base vertex, vertex pulling at gathered offsets, real compositor vertex layout) on lavapipe.
if fs.is_file(meson.current_source_dir() / 'arm64-vertex-index-unit.c') and vulkan_dep.found()
  vi_test = executable('arm64-vertex-index-unit',
    'arm64-vertex-index-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 vertex fetch / index handling vs CPU model (unit, lavapipe)', vi_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# ARM64 Blit / Copy records 300 / 302 / 303 with non-default level / slice / destination level / slice / 3D depth + image pitch (expected bytes computed in the test). Harness: arm64-exec-blit-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-blit-fields-unit.c') and vulkan_dep.found()
  bf_test = executable('arm64-blit-fields-unit',
    'arm64-blit-fields-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 blit / copy records: level, slice, 3D depth / pitches, options (unit, lavapipe + validation)', bf_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# Vertex step function / step rate / stride / instancing of the vertex layout (serialized descriptor -> pipeline -> lavapipe pixels) against an independent CPU model.
if fs.is_file(meson.current_source_dir() / 'arm64-vertex-step-unit.c') and vulkan_dep.found()
  vstep_test = executable('arm64-vertex-step-unit',
    'arm64-vertex-step-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 vertex step / stride / instancing vs CPU model (unit, lavapipe)', vstep_test, env : ['LAGFX_VK_VALIDATION=1'])
  test('arm64 vertex step / stride / instancing vs CPU model, legacy render pass (unit, lavapipe)', vstep_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
  test('arm64 vertex step / stride / instancing vs CPU model, no instance-rate divisor (unit, lavapipe)', vstep_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_NO_VERTEX_DIVISOR=1'])
endif

# Several vertex buffers in one layout (per-vertex stream + per-instance stream): serialized descriptor -> pipeline -> lavapipe pixels against an independent CPU model; refusals and counters.
if fs.is_file(meson.current_source_dir() / 'arm64-vertex-mixed-unit.c') and vulkan_dep.found()
  vmixed_test = executable('arm64-vertex-mixed-unit',
    'arm64-vertex-mixed-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 vertex layouts with several buffers vs CPU model (unit, lavapipe)', vmixed_test, env : ['LAGFX_VK_VALIDATION=1'])
  test('arm64 vertex layouts with several buffers vs CPU model, legacy render pass (unit, lavapipe)', vmixed_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
  test('arm64 vertex layouts with several buffers vs CPU model, no instance-rate divisor (unit, lavapipe)', vmixed_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_NO_VERTEX_DIVISOR=1'])
endif

# Framebuffer-fetch split path (one sub-draw per primitive and instance) against vertex step functions, instance built-ins and base instance / base vertex: CPU model, split vs non-split, both render-pass backends.
if fs.is_file(meson.current_source_dir() / 'arm64-fetch-split-unit.c') and vulkan_dep.found()
  fsplit_test = executable('arm64-fetch-split-unit',
    'arm64-fetch-split-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 fetch split vs instance / step / base values, rasterization order (no split) (unit, lavapipe)', fsplit_test, env : ['LAGFX_VK_VALIDATION=1'])
  test('arm64 fetch split vs instance / step / base values, split, dynamic rendering (unit, lavapipe)', fsplit_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_NO_RASTER_ORDER=1'])
  test('arm64 fetch split vs instance / step / base values, split, legacy render pass (unit, lavapipe)', fsplit_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
  test('arm64 fetch split vs instance / step / base values, split, no instance-rate divisor (unit, lavapipe)', fsplit_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_NO_RASTER_ORDER=1', 'LAGFX_VK_NO_VERTEX_DIVISOR=1'])
  test('arm64 fetch split, instance / base push-constant path OFF (the combinations it covers are refused as before), dynamic rendering (unit, lavapipe)', fsplit_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_NO_RASTER_ORDER=1', 'LAGFX_FBF_NO_INSTBASE=1'])
  test('arm64 fetch split, instance / base push-constant path OFF (the combinations it covers are refused as before), legacy render pass (unit, lavapipe)', fsplit_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1', 'LAGFX_FBF_NO_INSTBASE=1'])
endif

# Compute dispatch field audit (docs/field-audit-compute.md): grid / threadgroup sizes, dispatchThreads, buffer offsets (203 / 207), threadgroup memory (211), indirect: CPU model, hand-written SPIR-V kernels.
if fs.is_file(meson.current_source_dir() / 'arm64-compute-fields-unit.c') and vulkan_dep.found()
  cfields_test = executable('arm64-compute-fields-unit',
    'arm64-compute-fields-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 compute dispatch fields vs CPU model (unit, lavapipe)', cfields_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# P0 coordinate repro (guest matrix buffer -> mirror -> real ViewportToNDC AIR -> lavapipe pixels; late / in-place payload changes).
if fs.is_file(meson.current_source_dir() / 'coord-late-uniform-unit.c') and vulkan_dep.found()
  coord_late_test = executable('coord-late-uniform-unit',
    'coord-late-uniform-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('coord: guest matrix late / in-place payload change -> final pixels (unit, lavapipe)', coord_late_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

if fs.is_file(meson.current_source_dir() / 'arm64-exec-blit-unit.c') and vulkan_dep.found()
  eb_test = executable('arm64-exec-blit-unit',
    'arm64-exec-blit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec blit + resource flags on lavapipe (unit)', eb_test, timeout : 120)
endif

# ARM64 exec integration (Render + Blit in one exec, shared mirror, write-back, PENDING stamp, deferred release) on lavapipe + validation.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-integ-unit.c') and vulkan_dep.found()
  ei_test = executable('arm64-exec-integ-unit',
    'arm64-exec-integ-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('arm64 exec render+blit integration (lavapipe, validation)', ei_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# ARM64 type-11 mapped textures (guest display surfaces through the shell's get_surface_desc) on lavapipe + validation.
if fs.is_file(meson.current_source_dir() / 'arm64-mapped-unit.c') and vulkan_dep.found()
  mp_test = executable('arm64-mapped-unit',
    'arm64-mapped-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('arm64 mapped textures (type 11) over guest surfaces (lavapipe, validation)', mp_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# Display / surface field audit (docs/field-audit-display-surface.md): non-default geometry of type-11 surfaces against expected values computed in the test (lavapipe); default backend and the legacy render pass.
if fs.is_file(meson.current_source_dir() / 'arm64-display-surface-fields-unit.c') and vulkan_dep.found()
  dsf_test = executable('arm64-display-surface-fields-unit',
    'arm64-display-surface-fields-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('display-surface fields - non-default geometry vs model (lavapipe, validation)', dsf_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
  test('display-surface fields - non-default geometry vs model, legacy render pass forced (lavapipe, validation)', dsf_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'], timeout : 120)
endif

# Display surface re-created at another size (docs/field-audit-display-resize-2026-12.md): real op 0x43 / 0x08 / 0x25 commands, expected values from a model in the test (lavapipe); default backend and the legacy render pass.
if fs.is_file(meson.current_source_dir() / 'arm64-display-resize-unit.c') and vulkan_dep.found()
  drz_test = executable('arm64-display-resize-unit',
    'arm64-display-resize-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('display-resize - surface re-made at another size vs model (lavapipe, validation)', drz_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
  test('display-resize - surface re-made at another size vs model, legacy render pass forced (lavapipe, validation)', drz_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'], timeout : 120)
endif

# VBL: lagfx_timer_tick_vblank online-event contract (CPU only; docs/field-audit-display-surface.md)
if fs.is_file(meson.current_source_dir() / 'vbl-online-tick-unit.c')
  vbl_test = executable('vbl-online-tick-unit',
    'vbl-online-tick-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('vbl online tick contract (unit)', vbl_test)
endif

# Dirty-row write-back (LAGFX_WB_DIRTY, docs/writeback-dirty-region.md): randomized exec sequences must give byte-identical guest pages for the switch 0 / 1 / 2, mutation + unseen-writer checks must be detected (lavapipe, validation).
if fs.is_file(meson.current_source_dir() / 'wb-dirty-unit.c') and vulkan_dep.found()
  wbd_test = executable('wb-dirty-unit',
    'wb-dirty-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('wb dirty-row write-back equals the full write-back (lavapipe, validation)', wbd_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

# G1 duplicate write-back elimination (LAGFX_WB_G1, default off): scenarios, G1-on == G1-off randomized equivalence, mutation checks of each safety condition (lavapipe, validation).
if fs.is_file(meson.current_source_dir() / 'wb-g1-unit.c') and vulkan_dep.found()
  wbg1_test = executable('wb-g1-unit',
    'wb-g1-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('wb G1 duplicate write-back elimination (lavapipe, validation)', wbg1_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

# Write-back audit (LAGFX_WB_AUDIT) table + the LAGFX_WB_DIRTY invariants per writer kind (Clear / DontCare / Load / Blit / Compute / Resolve / alias / multiple attachments) + mode-2 predictions (lavapipe, validation).
if fs.is_file(meson.current_source_dir() / 'wb-audit-unit.c') and vulkan_dep.found()
  wba_test = executable('wb-audit-unit',
    'wb-audit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('wb audit table + dirty-row invariants per writer kind (lavapipe, validation)', wba_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

# Cursor afterimage regression: per-swap cursor (blit + render passes) on single / triple-buffered mapped display surfaces, load/store/scissor combos, DontCare modes, BGRA8 / RGBA16F, remap / generation change (lavapipe).
if fs.is_file(meson.current_source_dir() / 'cursor-afterimage-unit.c') and vulkan_dep.found()
  cai_test = executable('cursor-afterimage-unit',
    'cursor-afterimage-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('cursor afterimage: display-surface cursor frames, load/store/scissor, DontCare, rotation (lavapipe, validation)', cai_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

# Re-mapped display surface: the guest's own pixels in the new pages are never overwritten by the old host image (guard pend_hash / ms_pend_untouched), swept over every shell-visible timing + guard-off control (lavapipe).
# The harness is cursor-afterimage-unit.c itself, #included with CAI_NO_MAIN and the shell memory callbacks routed through the injection hooks of remap-guest-write-unit.c (no generated sed copy).
# The test also counts Vulkan object create / destroy through tests/vk-count-shim.h and asserts that nothing outlives the runs.
if fs.is_file(meson.current_source_dir() / 'remap-guest-write-unit.c') and fs.is_file(meson.current_source_dir() / 'cursor-afterimage-unit.c') and vulkan_dep.found()
  rgw_test = executable('remap-guest-write-unit',
    'remap-guest-write-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('.')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads'), dependency('dl', required : false)],
    build_by_default : true,
  )
  test('remap guest write: old host image never overwrites guest pixels in the new pages (lavapipe, validation)', rgw_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 600)
endif

# Repeated create-run-destroy of a device + protocol (the cursor-afterimage harness): Vulkan objects and RSS must not grow per iteration; negative control = the pre-fix harness teardown (mirror only) MUST leak.
if fs.is_file(meson.current_source_dir() / 'vk-leak-unit.c') and vulkan_dep.found()
  vkleak_test = executable('vk-leak-unit',
    'vk-leak-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('.')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads'), dependency('dl', required : false)],
    build_by_default : true,
  )
  test('vk object / RSS growth per create-run-destroy loop is bounded + negative control (lavapipe)', vkleak_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

# F-2 independent GPU readback (LAGFX_WB_VERIFY / LAGFX_GPU_READBACK): pure compare tests + lavapipe integration with validation and negative controls.
if fs.is_file(meson.current_source_dir() / 'gpu-readback-unit.c') and vulkan_dep.found()
  rb_test = executable('gpu-readback-unit',
    'gpu-readback-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('gpu readback A/B/C compare + negative controls (lavapipe, validation)', rb_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# Pipeline-build failure diagnostics (log once per failure key, failing SPIR-V capture) on lavapipe.
if fs.is_file(meson.current_source_dir() / 'arm64-pipefail-unit.c') and vulkan_dep.found()
  pf_test = executable('arm64-pipefail-unit',
    'arm64-pipefail-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('pipeline build failure diagnostics + SPIR-V capture (lavapipe)', pf_test, timeout : 120)
endif

# B3 (Qualcomm stock -13): the translator-output normalisation (spv_normalize.c) and the default-OFF fetch-strip fallback variant, both on lavapipe against a CPU reference.
if fs.is_file(meson.current_source_dir() / 'spv-normalize-lavapipe.c') and vulkan_dep.found()
  spv_norm_test = executable('spv-normalize-lavapipe',
    'spv-normalize-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('spv normalisation + fetch-strip fallback variant vs CPU reference (lavapipe)', spv_norm_test, timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'air-ref-pixels-lavapipe.c') and vulkan_dep.found()
  arp_test = executable('air-ref-pixels-lavapipe',
    'air-ref-pixels-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [vulkan_dep, cc.find_library('m', required : false)],
    build_by_default : true,
  )
  test('specialised A2Xghfc d6 (Texture1/Blend3) vs independent CPU reference (lavapipe)', arp_test, timeout : 120)
  arpf_test = executable('air-ref-pixels-rgba16f-lavapipe',
    'air-ref-pixels-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [vulkan_dep, cc.find_library('m', required : false)],
    c_args : ['-DRT0_FLOAT'],
    build_by_default : true,
  )
  test('specialised A2Xghfc d6 with RGBA16F RT0 + RGBA16F RT1 (PSO38 shape) vs independent CPU reference (lavapipe)', arpf_test, timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'pipeline-fallback-draw-lavapipe.c') and vulkan_dep.found()
  pfd_test = executable('pipeline-fallback-draw-lavapipe',
    'pipeline-fallback-draw-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('fallback pipeline draws pixel-identical to the original (legacy + dynamic rendering, lavapipe)', pfd_test, timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'air2spv-threadgroup-arg-lavapipe.c') and vulkan_dep.found()
  tga_test = executable('air2spv-threadgroup-arg-lavapipe',
    'air2spv-threadgroup-arg-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"', '-D_GNU_SOURCE'],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('threadgroup [[threadgroup(n)]] arguments: translate + execute vs CPU model (lavapipe)', tga_test, timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'air2spv-int64-lower-lavapipe.c') and vulkan_dep.found()
  i64l_test = executable('air2spv-int64-lower-lavapipe',
    'air2spv-int64-lower-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"', '-D_GNU_SOURCE'],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('Int64 lowering (uvec2 words): translate + lower + execute without shaderInt64 vs CPU u64 model (lavapipe)', i64l_test, timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'spv-storage-swizzle-lavapipe.c') and vulkan_dep.found()
  ssw_test = executable('spv-storage-swizzle-lavapipe',
    'spv-storage-swizzle-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('storage image red/blue swizzle (BGRA8 surrogate): shader half, executed on lavapipe', ssw_test, timeout : 60)
endif

# Tile kernel subgroup plan (pure decision table; the Adreno 64..128 range is emulated as logical 32-lane groups in a pinned subgroup).
if fs.is_file(meson.current_source_dir() / 'tile-simd-plan-unit.c') and vulkan_dep.found()
  tsp_test = executable('tile-simd-plan-unit',
    'tile-simd-plan-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('tile subgroup plan: Adreno range emulated + pinned (unit)', tsp_test, timeout : 30)
endif

# Census of compute / information segments (framing assumption, stop reasons, truncation, table overflow, verified deduplicated dumps). No Vulkan needed.
if fs.is_file(meson.current_source_dir() / 'seg-census-unit.c')
  sc_test = executable('seg-census-unit',
    'seg-census-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('segment census: framing, stop reasons, truncation, overflow, dumps (unit)', sc_test, timeout : 30)
endif

# Common Vulkan compute execution base (protocol/compute_exec.c) against a CPU reference on lavapipe; independent of any guest record format.
if fs.is_file(meson.current_source_dir() / 'compute-exec-lavapipe.c') and vulkan_dep.found()
  cx_test = executable('compute-exec-lavapipe',
    'compute-exec-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('common compute base: pipeline, descriptors, dispatch, barriers (lavapipe)', cx_test, timeout : 60)
endif

# ARM64 pipeline resolver + descriptor binding + topology + cache invalidation + real-data capture (lavapipe; honest SKIP without fixtures / ICD).
if fs.is_file(meson.current_source_dir() / 'arm64-pipe-unit.c')
  pu_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    pu_deps += [vulkan_dep]
  endif
  pu_test = executable('arm64-pipe-unit',
    'arm64-pipe-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : pu_deps,
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 pipeline resolver / bindings / invalidation / capture (lavapipe)', pu_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# ARM64 tile shaders (tag 0x33 pipeline, 0x9d / 0xa1 binds, 0x9b / 0xa2 dispatch) on lavapipe: real tile_simd_blur_15, every pixel vs a CPU model.
if fs.is_file(meson.current_source_dir() / 'arm64-tile-unit.c') and vulkan_dep.found()
  tile_unit_test = executable('arm64-tile-unit',
    'arm64-tile-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 tile shader pipeline + dispatch between render pass halves (lavapipe)', tile_unit_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_NO_SPV_DCE=1'])   # golden hash of the raw translation
endif

# ARM64 tile dispatch in a pass whose colour attachment is mip level 1: the imageblock is the pass's level (the tile records carry no level). Harness: arm64-tile-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-tile-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-tile-level-unit.c') and vulkan_dep.found()
  tile_level_test = executable('arm64-tile-level-unit',
    'arm64-tile-level-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 tile dispatch on a level-1 colour attachment (lavapipe)', tile_level_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_NO_SPV_DCE=1'])
endif

# ARM64: tile-path and graphics-path storage-buffer gathers share one exec's 64 scratch slots (under / at / over the cap, reuse across execs) on lavapipe.
if fs.is_file(meson.current_source_dir() / 'arm64-gather-mix-unit.c') and vulkan_dep.found()
  gather_mix_test = executable('arm64-gather-mix-unit',
    'arm64-gather-mix-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 tile + graphics gathers share the exec scratch slots (lavapipe)', gather_mix_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_NO_SPV_DCE=1'])   # golden hash of the raw translation
endif

# ARM64 depth/stencil state object (serialized tag 4) decoder: pure, synthetic records.
if fs.is_file(meson.current_source_dir() / 'arm64-depth-stencil-unit.c')
  ds_test = executable('arm64-depth-stencil-unit',
    'arm64-depth-stencil-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('arm64 depth/stencil state object decoder (unit)', ds_test)
endif

# Compute stage (air.kernel): tile kernel structure, simd-group ops, float math coverage.
if fs.is_file(meson.current_source_dir() / 'air2spv-compute-unit.c')
  air2spv_compute_test = executable('air2spv-compute-unit',
    'air2spv-compute-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv compute stage + simd + f16 math (unit)', air2spv_compute_test,
    workdir : meson.current_source_dir() / '..')
endif

# The translated tile kernel executed on a Vulkan 1.3 device (lavapipe): compares every pixel with a CPU model. Skips (77) without a device / capability.
if fs.is_file(meson.current_source_dir() / 'air2spv-compute-lavapipe.c') and vulkan_dep.found()
  air2spv_compute_vk_test = executable('air2spv-compute-lavapipe',
    'air2spv-compute-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv translated tile kernel on lavapipe', air2spv_compute_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# Metal SIMD-group semantics of translated compute kernels (queries, shuffles, fills; native + logical widths) vs a CPU reference on a Vulkan 1.3 device (lavapipe); the invocation -> subgroup
# mapping is measured; SIMD-group operations without an implementation must fail the translation. Skips (77) without a device / capability.
if fs.is_file(meson.current_source_dir() / 'air2spv-simd-semantics-lavapipe.c') and vulkan_dep.found()
  simd_semantics_test = executable('air2spv-simd-semantics-lavapipe',
    'air2spv-simd-semantics-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv SIMD-group semantics vs Metal reference (lavapipe)', simd_semantics_test,
    workdir : meson.current_source_dir() / '..')
endif

# ARM64 render exec: storage images (shader-written textures), vertex-stage textures / samplers, unnormalized samplers, writable storage buffers.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-res-unit.c') and vulkan_dep.found()
  ex_test = executable('arm64-exec-res-unit',
    'arm64-exec-res-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec storage images + vertex textures + unnormalized samplers (unit, lavapipe)', ex_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# ARM64 render exec: Metal argument-table slots other than 0 (fragment / vertex texture + sampler, fragment buffer) reach the descriptor the shader names. Harness: arm64-exec-res-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-slot-index-unit.c') and vulkan_dep.found()
  slot_test = executable('arm64-exec-slot-index-unit',
    'arm64-exec-slot-index-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec non-zero Metal slot indices (unit, lavapipe)', slot_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# ARM64 render exec: stencil reference front != back and the depth bias clamp (values no other test uses). Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-state-fields-unit.c') and vulkan_dep.found()
  sf_test = executable('arm64-exec-state-fields-unit',
    'arm64-exec-state-fields-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec stencil front/back reference + depth bias clamp (unit, lavapipe)', sf_test, env : ['LAGFX_VK_VALIDATION=1'])
  test('arm64 exec stencil front/back reference + depth bias clamp, legacy render pass (unit, lavapipe)', sf_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
endif

# ARM64 render exec: instance count / base instance of every draw record form, read back through the vertex shader's InstanceIndex. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-instance-unit.c') and vulkan_dep.found()
  inst_test = executable('arm64-exec-instance-unit',
    'arm64-exec-instance-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec instance count / base instance seen by the shader (unit, lavapipe)', inst_test, env : ['LAGFX_VK_VALIDATION=1'])
  test('arm64 exec instance count / base instance, legacy render pass (unit, lavapipe)', inst_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
endif

# ARM64 guest textures through pixfmt: regression oracle of the old k_fmt / k_dfmt tables, block geometry, real lavapipe textures (BC, packed 16, depth / stencil), write-back refusals, injected device refusals.
if fs.is_file(meson.current_source_dir() / 'arm64-texfmt-unit.c') and vulkan_dep.found()
  texfmt_test = executable('arm64-texfmt-unit',
    'arm64-texfmt-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 guest textures via pixfmt: oracle, block geometry, BC / packed / depth-stencil on lavapipe (unit)', texfmt_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 180)
endif

# ARM64 render exec: sampled views over the descriptor's mip chain and array layers (lavapipe + validation, numeric comparison with a CPU model, negative controls).
if fs.is_file(meson.current_source_dir() / 'arm64-exec-texview-unit.c') and vulkan_dep.found()
  tv_test = executable('arm64-exec-texview-unit',
    'arm64-exec-texview-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec sampled views: mip chain + array layers (unit, lavapipe)', tv_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

if fs.is_file(meson.current_source_dir() / 'filter-cubic-unit.c') and vulkan_dep.found()
  fcub_test = executable('filter-cubic-unit', 'filter-cubic-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true)
  test('opt-in cubic filter: decision table + sampler mapping (unit)', fcub_test)
endif

# Pure regression test: framebuffer-fetch binding range (fragment offset) and the shared binding limits.
if fs.is_file(meson.current_source_dir() / 'arm64-fbfetch-check-unit.c')
  fbf_check_test = executable('arm64-fbfetch-check-unit', 'arm64-fbfetch-check-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true)
  test('arm64 framebuffer-fetch binding check', fbf_check_test)
endif

# capture blob dedup key (lagfx_a64_hash64_fast): determinism / sensitivity / length / FNV identity unchanged
if fs.is_file(meson.current_source_dir() / 'capture-hash-fast-unit.c') and vulkan_dep.found()
  chf_test = executable('capture-hash-fast-unit', 'capture-hash-fast-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep], build_by_default : true)
  test('capture blob hash (fast key, FNV identity unchanged)', chf_test)
endif

# the pre-built specialized fragment modules need no Int64 (the Y700 has no shaderInt64: the fallback never ran)
if fs.is_file(meson.current_source_dir() / 'spec-fs-caps-unit.c')
  sfc_test = executable('spec-fs-caps-unit', 'spec-fs-caps-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep], build_by_default : true)
  test('spec_fs modules need no Int64 (unit)', sfc_test)
endif

if fs.is_file(meson.current_source_dir() / 'spec-fs-coverage-unit.c')
  sfv_test = executable('spec-fs-coverage-unit', 'spec-fs-coverage-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep], build_by_default : true)
  test('spec_fs table covers the Y700 configs exactly (unit)', sfv_test)
endif

# runtime config-driven specialization of the A2Xghfc uber fragment function (AIR-level constant propagation of the Buffer0 config; pure CPU on the captured AIR)
if fs.is_file(meson.current_source_dir() / 'air-spec-unit.c')
  asp_test = executable('air-spec-unit', 'air-spec-unit.c',
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep], build_by_default : true)
  test('runtime specialization of A2Xghfc, captured and non-table configs (unit)', asp_test, timeout : 300)
endif
if fs.is_file(meson.current_source_dir() / 'spec-rt-cache-unit.c')
  src_test = executable('spec-rt-cache-unit', 'spec-rt-cache-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, dependency('threads')], build_by_default : true)
  test('runtime specialization cache, mask LRU bounds copies (unit)', src_test)
endif
if fs.is_file(meson.current_source_dir() / 'spec-rt-conform-unit.c')
  src2_test = executable('spec-rt-conform-unit', 'spec-rt-conform-unit.c',
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep], build_by_default : true)
  test('runtime specialization, resource contract of the specialized module (unit)', src2_test)
endif
# pixel equivalence of runtime-specialized modules against the original uber module (lavapipe; needs the examples, python3, a Vulkan device): table config, K-A, K-C, K-B
if fs.is_file(meson.current_source_dir() / 'spec-rt-pixel-equiv.sh') and vulkan_dep.found() and find_program('python3', required : false).found()
  test('runtime specialization, pixel equivalence with the original module (lavapipe)', find_program('sh'),
    args : [files('spec-rt-pixel-equiv.sh'), meson.global_build_root() / 'examples' / 'air-pair-translate', meson.global_build_root() / 'examples' / 'spv-pixel-equiv',
            meson.current_source_dir() / 'fixtures', meson.project_source_root() / 'tools' / 'spec-config' / 'spv-match-ia-bindings.py'],
    timeout : 300)
endif

# capture blob dedup under forced key collisions (bytes are compared, not trusted by the key)
if fs.is_file(meson.current_source_dir() / 'capture-dedup-collision-unit.c') and vulkan_dep.found()
  cdc_test = executable('capture-dedup-collision-unit', 'capture-dedup-collision-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep], build_by_default : true)
  test('capture blob dedup (forced key collisions, earlier-run files, key edges)', cdc_test)
endif

# capture lock-thread cost per blob (sync hash+write / repeat compare vs async memcpy hand-off): a bench, run by hand; built, not registered as a test
if fs.is_file(meson.current_source_dir() / 'capture-lock-cost-bench.c') and vulkan_dep.found()
  executable('capture-lock-cost-bench', 'capture-lock-cost-bench.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep], build_by_default : true)
endif

# ARM64 render replay capture (LAGFX_ARM64_DUMP_DATA=1): format round trip through the loader, filters, caps, on lavapipe.
if fs.is_file(meson.current_source_dir() / 'arm64-capture-unit.c') and vulkan_dep.found()
  cap_test = executable('arm64-capture-unit',
    'arm64-capture-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 render replay capture (unit, lavapipe)', cap_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

if fs.is_file(meson.current_source_dir() / 'gap-capture-priority-unit.c') and vulkan_dep.found()
  gcp_test = executable('gap-capture-priority-unit',
    'gap-capture-priority-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('gap capture priority: essential data + own pass/draw allowance (unit, lavapipe)', gcp_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

if fs.is_file(meson.current_source_dir() / 'arm64-replay-unit.c') and vulkan_dep.found()
  rp_test = executable('arm64-replay-unit',
    'arm64-replay-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
    build_by_default : true,
  )
  test('render-replay self tests (unit; scenes need LAGFX_TEST_DUMP)', rp_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 180)
endif

# i1 / <N x i1> constants and air.any / air.all (fixture i1const_fragment.air.bc), translated and rendered on a Vulkan 1.3 device (lavapipe): every pixel value-checked. Skips (77) without a device.
if fs.is_file(meson.current_source_dir() / 'air2spv-i1-const-lavapipe.c') and vulkan_dep.found()
  air2spv_i1_vk_test = executable('air2spv-i1-const-lavapipe',
    'air2spv-i1-const-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv i1 constants + any/all on lavapipe', air2spv_i1_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# AIR integer intrinsics (census X11): hand-written AIR fixtures translated, per-op opcode check + spirv-val. Skips (77) without spirv-val.
if fs.is_file(meson.current_source_dir() / 'air2spv-int-intrinsics-unit.c')
  air2spv_int_test = executable('air2spv-int-intrinsics-unit',
    'air2spv-int-intrinsics-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv integer intrinsics (unit)', air2spv_int_test,
    env : ['LAGFX_NO_SPV_DCE=1'],   # counts raw emission (the fixtures' results are unused, which the DCE pass would delete)
    workdir : meson.current_source_dir() / '..')
endif

# Unlowered-call ledger + named refusal of unlowered llvm.* calls (integ7b).
if fs.is_file(meson.current_source_dir() / 'air2spv-llvm-unlowered-unit.c')
  air2spv_llvm_unl_test = executable('air2spv-llvm-unlowered-unit',
    'air2spv-llvm-unlowered-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv unlowered calls (unit)', air2spv_llvm_unl_test,
    workdir : meson.current_source_dir() / '..')
endif

# should_fail rows go through tests/mutation-expect.sh: an expected failure is ONLY the intended detection (exit status 1 AND the named message printed). A crash (signal), abort, skip (77),
# timeout, setup error or a different message turns the row into an UNEXPECTEDPASS (= FAIL) with a "MUTATION-HARNESS:" line. See docs/expected-fail-classification.md.
mut_sh = find_program('sh')
mut_wrap = meson.current_source_dir() / 'mutation-expect.sh'

# Struct-returning / struct-taking helper functions, helper-degradation + replacement-undef accounting (hand-written fixtures: fixtures/gen-struct-ret-fixtures.sh). The mutation runs MUST fail:
# 1 = struct support off (old behaviour), 2 = wrong helper return type, 3 = insertvalue of a helper's own return type on the entry-only path, 4 = struct-array detection of the helper buffer parameter off.
if fs.is_file(meson.current_source_dir() / 'air2spv-struct-ret-unit.c')
  air2spv_struct_ret_test = executable('air2spv-struct-ret-unit',
    'air2spv-struct-ret-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv struct-return helpers (unit)', air2spv_struct_ret_test,
    workdir : meson.current_source_dir() / '..')
  # needs LAGFX_REAL_PATH_CUBIC_AIR=<path of the device-captured real_path_cubic_vert_1_lph.air.bc> (Apple-derived, not in the repo); SKIPs (77) with that reason otherwise
  test('air2spv struct-return helpers: REAL captured path_cubic_vert (needs env LAGFX_REAL_PATH_CUBIC_AIR, else SKIP)', air2spv_struct_ret_test,
    args : ['real'], workdir : meson.current_source_dir() / '..')
  struct_ret_unit_expect = {
    '1' : 'translator-generated undef',
    '2' : 'result type is not an OpTypeStruct',
    '3' : 'spirv-val rejected the module',
    '4' : 'struct_ret_arrayidx\\.air\\.bc: translate',
  }
  foreach mut, pat : struct_ret_unit_expect
    test('air2spv struct-return helpers (unit) MUTATION ' + mut + ' must fail', mut_sh,
      args : [mut_wrap, '-e', 'FAIL .*air2spv-struct-ret-unit\\.c:[0-9]+: .*' + pat, '--', air2spv_struct_ret_test],
      env : ['LAGFX_TEST_MUTATION=' + mut], should_fail : true,
      workdir : meson.current_source_dir() / '..')
  endforeach
endif

# The same struct-return fixtures executed on a Vulkan 1.3 device (lavapipe) against an independent expectation. Skips (77) without a suitable device.
if fs.is_file(meson.current_source_dir() / 'air2spv-struct-ret-lavapipe.c') and vulkan_dep.found()
  air2spv_struct_ret_vk_test = executable('air2spv-struct-ret-lavapipe',
    'air2spv-struct-ret-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv struct-return helpers on lavapipe', air2spv_struct_ret_vk_test,
    workdir : meson.current_source_dir() / '..')
  # 2 and 3 produce an invalid module that the driver refuses (VK_ERROR_UNKNOWN); the harness requires the spirv-val reason in the output (the test prints it) so they stay distinguishable.
  struct_ret_vk_expect = {
    '1' : 'FAIL .*air2spv-struct-ret-lavapipe\\.c:[0-9]+: .*float values differ from the independent expectation',
    '2' : 'spirv-val: error: .*OpReturnValue .*does not match OpFunction.s return type',
    '3' : 'spirv-val: error: .*Type Id is 0',
    '4' : 'FAIL .*air2spv-struct-ret-lavapipe\\.c:[0-9]+: struct_ret_arrayidx\\.air\\.bc: translate',
  }
  foreach mut, pat : struct_ret_vk_expect
    test('air2spv struct-return helpers on lavapipe MUTATION ' + mut + ' must fail', mut_sh,
      args : [mut_wrap, '-e', pat, '--', air2spv_struct_ret_vk_test],
      env : ['LAGFX_TEST_MUTATION=' + mut], should_fail : true,
      workdir : meson.current_source_dir() / '..')
  endforeach
endif

# air.sample_texture_{2d,3d} option operands (census X04): bias / explicit level / constant offset / min_lod, checked per call at the SPIR-V level + spirv-val.
if fs.is_file(meson.current_source_dir() / 'air2spv-texture-sample-options-unit.c')
  air2spv_tso_test = executable('air2spv-texture-sample-options-unit',
    'air2spv-texture-sample-options-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv texture sample options (unit)', air2spv_tso_test,
    workdir : meson.current_source_dir() / '..')
endif

# AIR constant-expression casts (census X03): LangRef folding rules (pure) + a fixture with the casts LLVM cannot fold (addrspacecast / ptrtoint of a module global), spirv-val. Skips (77) without spirv-val.
if fs.is_file(meson.current_source_dir() / 'air2spv-ce-cast-unit.c')
  air2spv_cec_test = executable('air2spv-ce-cast-unit',
    'air2spv-ce-cast-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv constant-expression casts (unit)', air2spv_cec_test,
    env : ['LAGFX_NO_SPV_DCE=1'],   # counts raw emission
    workdir : meson.current_source_dir() / '..')
endif

# The same integer intrinsics executed on a Vulkan 1.3 device (lavapipe), every pixel compared with a CPU reference. Skips (77) without a suitable device.
if fs.is_file(meson.current_source_dir() / 'air2spv-int-intrinsics-lavapipe.c') and vulkan_dep.found()
  air2spv_int_vk_test = executable('air2spv-int-intrinsics-lavapipe',
    'air2spv-int-intrinsics-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv integer intrinsics on lavapipe', air2spv_int_vk_test,
    workdir : meson.current_source_dir() / '..')
  # the same fixtures and CPU references translated with Int64 narrowing (S8: no shaderInt64): executed values must match; genuine 64-bit data is refused, never mistranslated
  test('air2spv integer intrinsics on lavapipe, Int64 narrowed', air2spv_int_vk_test,
    env : ['LAGFX_RUN_NARROW=1'], workdir : meson.current_source_dir() / '..')
endif

# AIR atomics (air.atomic.*) translated and executed on a Vulkan 1.3 device (lavapipe) against CPU references, with negative controls and a refusal check. Skips (77) without a device / shaderInt64.
if fs.is_file(meson.current_source_dir() / 'air2spv-atomic-lavapipe.c') and vulkan_dep.found()
  air2spv_atomic_vk_test = executable('air2spv-atomic-lavapipe',
    'air2spv-atomic-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv atomics on lavapipe', air2spv_atomic_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# AIR -> SPIR-V translation matrix (docs/air-translation-matrix.md): the per-family fixtures of fixtures/gen-matrix-probes.py translate with an empty unlowered-call ledger and pass spirv-val; the
# known-missing families still refuse. Skips (77) without spirv-val.
if fs.is_file(meson.current_source_dir() / 'air2spv-matrix-unit.c')
  air2spv_matrix_test = executable('air2spv-matrix-unit',
    'air2spv-matrix-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv translation matrix + spirv-val (unit)', air2spv_matrix_test,
    workdir : meson.current_source_dir() / '..')
endif

# The same matrix fixtures executed on a Vulkan 1.3 device (lavapipe) and compared with outputs of the same LLVM IR compiled natively with clang (fixtures/matrix_golden.txt). Skips (77) without a device.
if fs.is_file(meson.current_source_dir() / 'air2spv-matrix-lavapipe.c') and vulkan_dep.found()
  air2spv_matrix_vk_test = executable('air2spv-matrix-lavapipe',
    'air2spv-matrix-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv translation matrix on lavapipe vs host LLVM', air2spv_matrix_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# AIR atomics: the STRICT operand grammar (only the combinations seen in real Apple modules), the named refusal reasons and counters, LAGFX_ATOMIC_LENIENT. No device. The second entry runs the
# environment switch (LAGFX_ATOMIC_LENIENT=1) in its own process.
if fs.is_file(meson.current_source_dir() / 'air2spv-atomic-strict-unit.c')
  air2spv_atomic_strict_test = executable('air2spv-atomic-strict-unit',
    'air2spv-atomic-strict-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv atomics strict operand grammar (unit)', air2spv_atomic_strict_test,
    workdir : meson.current_source_dir() / '..')
  test('air2spv atomics LAGFX_ATOMIC_LENIENT=1 (unit)', air2spv_atomic_strict_test, args : ['env-lenient'],
    env : {'LAGFX_ATOMIC_LENIENT' : '1'},
    workdir : meson.current_source_dir() / '..')
endif

# AIR atomics: translation MATRIX (space x op x signedness spelling x type, one module per cell, independent oracle). Assembles modules with llvm-as; exits 77 (SKIP) without it.
if fs.is_file(meson.current_source_dir() / 'air2spv-atomic-matrix-unit.c')
  air2spv_atomic_matrix_test = executable('air2spv-atomic-matrix-unit',
    'air2spv-atomic-matrix-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('air2spv atomics translation matrix (unit, llvm-as)', air2spv_atomic_matrix_test,
    workdir : meson.current_source_dir() / '..')
endif

# AIR atomics -> SPIR-V: storage class vs scope, memory model (GLSL450, no Vulkan-memory-model capability), spirv-val on vulkan1.2 / 1.3 and on the VulkanKHR variants. Skips (77) without spirv-val.
if fs.is_file(meson.current_source_dir() / 'air2spv-atomic-spv-unit.c')
  air2spv_atomic_spv_test = executable('air2spv-atomic-spv-unit',
    'air2spv-atomic-spv-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv atomics SPIR-V consistency + spirv-val (unit)', air2spv_atomic_spv_test,
    workdir : meson.current_source_dir() / '..')
endif

if fs.is_file(meson.current_source_dir() / 'air2spv-intfb-unit.c')
  air2spv_intfb_test = executable('air2spv-intfb-unit',
    'air2spv-intfb-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv integer vertex outputs / fragment stage-in / integer fb-fetch of real Apple AIR (unit)', air2spv_intfb_test, timeout : 60)
endif

# air.read_texture_2d operand layouts (iOS: tex, coord, lod, flags / macOS: tex, sampler, coord, offset, lod, flags): hand-written fixtures + the real default.metallib Blit*_A8 kernels translate and validate; an unrecognised layout is refused.
if fs.is_file(meson.current_source_dir() / 'air2spv-readtex-layout-unit.c')
  air2spv_readtex_layout_test = executable('air2spv-readtex-layout-unit',
    'air2spv-readtex-layout-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv read_texture_2d operand layouts (iOS + macOS) translate and validate', air2spv_readtex_layout_test,
    workdir : meson.current_source_dir() / '..')
endif

# The same sampling options executed on a Vulkan 1.3 device (lavapipe): mip-mapped texture, explicit level / bias / constant offset compared with the expected texel. Skips (77) without a device.
if fs.is_file(meson.current_source_dir() / 'air2spv-texture-sample-lavapipe.c') and vulkan_dep.found()
  air2spv_tso_vk_test = executable('air2spv-texture-sample-lavapipe',
    'air2spv-texture-sample-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv texture sample options on lavapipe', air2spv_tso_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# P1 same-input measurement (Apple A17 Pro reference in tests/fixtures/metal-ref): R32_UINT image sampled through hand-written AIR declared texture2d<half>. Prints raw bits; no pass/fail. Skips (77) without a device.
if fs.is_file(meson.current_source_dir() / 'p1-r32uint-half-lavapipe.c') and vulkan_dep.found()
  p1_half_vk_test = executable('p1-r32uint-half-lavapipe',
    'p1-r32uint-half-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('p1 r32uint sampled as half on lavapipe', p1_half_vk_test,
    workdir : meson.current_source_dir() / '..')
  test('p1 r32uint sampled as half: CANDIDATE uint image type + low16-as-half (LAGFX_SAMPLE_UINT_HALF=1), RGBA = Apple observation', p1_half_vk_test,
    env : ['LAGFX_SAMPLE_UINT_HALF=1'], workdir : meson.current_source_dir() / '..')
endif

# S06 robustness: discard in nested loops / around an OpPhi merge / before a buffer store, image store and atomic, kill and demote, executed on a Vulkan 1.3 device (lavapipe) against a CPU reference.
# Skips (77) without a device. Fixtures: tests/fixtures/gen-discard-robust-fixtures.sh, gen-discard-atomic-spv.sh.
if fs.is_file(meson.current_source_dir() / 'air2spv-discard-robust-lavapipe.c') and vulkan_dep.found()
  air2spv_discard_robust_test = executable('air2spv-discard-robust-lavapipe',
    'air2spv-discard-robust-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv discard robustness on lavapipe', air2spv_discard_robust_test,
    workdir : meson.current_source_dir() / '..')
endif

# Sampler state + texture3d on a Vulkan 1.3 device (lavapipe), compared with an independent CPU reference: constexpr samplers (normalized + pixel coordinates), runtime sampler
# descriptors (address modes, filters, unnormalized), Dim3D images. Skips (77) without a device. Fixtures: tests/fixtures/gen-sampler-fixtures.sh.
if fs.is_file(meson.current_source_dir() / 'air2spv-sampler-lavapipe.c') and vulkan_dep.found()
  air2spv_smp_vk_test = executable('air2spv-sampler-lavapipe',
    'air2spv-sampler-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv sampler state + texture3d on lavapipe', air2spv_smp_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# Unnormalized-coordinates samplers converted per OpSampledImage use (spv_unnorm.c): rewrite unit + lavapipe numeric tests with validation negative controls. Skips (77) without a device.
if fs.is_file(meson.current_source_dir() / 'air2spv-unnorm-use-lavapipe.c') and vulkan_dep.found()
  air2spv_unu_vk_test = executable('air2spv-unnorm-use-lavapipe',
    'air2spv-unnorm-use-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
    build_by_default : true,
  )
  test('air2spv unnormalized sampler per-use rewrite on lavapipe', air2spv_unu_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# Sampler accuracy (#14) and 3D textures (#17) against a CPU model of the Vulkan spec (lavapipe + validation). Skips (77) without a device.
if fs.is_file(meson.current_source_dir() / 'texture-compat-lavapipe.c') and vulkan_dep.found()
  texcompat_vk_test = executable('texture-compat-lavapipe',
    'texture-compat-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('texture compat (sampler accuracy + 3D) on lavapipe', texcompat_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# OpUndef usage report + fail-closed translation (fixtures undefctl_fragment / i1const_fragment).
if fs.is_file(meson.current_source_dir() / 'air2spv-undef-report-unit.c')
  air2spv_undef_test = executable('air2spv-undef-report-unit',
    'air2spv-undef-report-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv undef report + fail closed (unit)', air2spv_undef_test,
    workdir : meson.current_source_dir() / '..')
endif

# The hash= of the "pipeline-build-fail:" device log line (FNV-1a 64) + deterministic resolver-order translation of a fixture pair.
pipeline_spv_hash_test = executable('pipeline-spv-hash-unit',
  'pipeline-spv-hash-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
  build_by_default : true,
)
test('pipeline spv hash (unit)', pipeline_spv_hash_test, workdir : meson.current_source_dir() / '..')

# Pipeline failure bundle (LAGFX_PIPEFAIL_BUNDLE_DIR): forced vkCreateGraphicsPipelines failure on lavapipe writes pipefail_<hash>/.
pipeline_bundle_deps = [libapplegfx_vulkan_dep]
if vulkan_dep.found()
  pipeline_bundle_deps += [vulkan_dep]
endif
pipeline_bundle_test = executable('pipeline-bundle-unit',
  'pipeline-bundle-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('pipeline failure bundle (unit, lavapipe)', pipeline_bundle_test)

# Pipeline-layout-level descriptor check (set / binding vs descriptor type / count / stage) that spirv-val cannot do; no Vulkan device. Self test always; with
# LAGFX_PIPEFAIL_CHECK_DIR=<dir with pipefail_* bundles> the second test checks real device bundles (they are not in the repo) and FAILS on a binding collision.
pipeline_layout_check_deps = [libapplegfx_vulkan_dep]
if vulkan_dep.found()
  pipeline_layout_check_deps += [vulkan_dep]
endif
pipeline_layout_check_test = executable('pipeline-layout-check-unit',
  'pipeline-layout-check-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_layout_check_deps,
  build_by_default : true,
)
test('pipeline layout vs SPIR-V descriptor check (unit; with LAGFX_PIPEFAIL_CHECK_DIR also real bundles, which FAIL on a collision)', pipeline_layout_check_test)
sh = find_program('sh', required : false)
if sh.found()
  test('pipefail bundles: pipeline creation replay with validation layers (needs LAGFX_PIPEFAIL_CHECK_DIR; skips otherwise)', sh,
    args : [meson.current_source_dir() / '../tools/replay-pipefail-validate.sh', meson.project_build_root()], timeout : 600)
endif

# DIAGNOSTIC SPIR-V rewrites of the pipeline repro's variant matrix (pure; validated with spirv-val when installed).
spv_variants_test = executable('spv-variants-unit',
  'spv-variants-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('spv diagnostic variants (unit)', spv_variants_test)

# The instance / base push-constant rewrite of the framebuffer-fetch split path (production code in spv_variants.c).
spv_instbase_test = executable('spv-instbase-unit',
  'spv-instbase-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('spv instance / base push-constant rewrite (unit)', spv_instbase_test)

spv_body_variants_test = executable('spv-body-variants-unit',
  'spv-body-variants-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('spv shader-body variants (unit)', spv_body_variants_test)

spv_real_modules_test = executable('spv-real-modules-unit',
  'spv-real-modules-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('spv rewrite chain on real Y700 modules (unit)', spv_real_modules_test, args : [meson.current_source_dir() / 'data/y700-fail-spv'])

spv_feat_test = executable('spv-feat-unit',
  'spv-feat-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('spv structural summary for the pipeline log (unit)', spv_feat_test, args : [meson.current_source_dir() / 'data/y700-fail-spv'])

uber_offline_test = executable('uber-offline-unit',
  'uber-offline-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('uber shader offline translation (unit, needs LAGFX_UBER_AIR)', uber_offline_test)

spv_sink_input_test = executable('spv-sink-input-unit',
  'spv-sink-input-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('spv sink input loads (unit)', spv_sink_input_test)

# lagfx_pipeline_repro_run: forced failure -> bundle -> repro reproduces the same VkResult; UberComposite fixture pair reproduces OK. LAGFX_TEST_DUMP_DIR=<dump> adds the device pairs.
pipeline_repro_test = executable('pipeline-repro-unit',
  'pipeline-repro-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"', '-D_GNU_SOURCE'],
  build_by_default : true,
)
test('pipeline repro (unit, lavapipe)', pipeline_repro_test, workdir : meson.current_source_dir() / '..')


# The VX rows (pipeline-repro --vsx): controlled-variable rewrites of a class S shaped vertex module (Adreno 730 -13) on lavapipe.
pipeline_vsx_test = executable('pipeline-vsx-unit',
  'pipeline-vsx-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-D_GNU_SOURCE'],
  build_by_default : true,
)
test('pipeline vsx rows (unit, lavapipe)', pipeline_vsx_test, timeout : 120)

# The -13 pipeline matrix (opt-in diagnostics) on lavapipe: rows, bounded output, M10 combinations, the LAGFX_PIPELINE_MATRIX production hook.
pipeline_matrix_test = executable('pipeline-matrix-unit',
  'pipeline-matrix-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-D_GNU_SOURCE'],
  build_by_default : true,
)
test('pipeline -13 matrix (unit, lavapipe)', pipeline_matrix_test)

# VK_QCOM_tile_shading opt-in (LAGFX_QCOM_TILE): decision / mask / diagnostic line on injected capability records; lavapipe init: flag off, fail-closed, injected vkCreateDevice refusal -> fallback.
qcom_tile_test = executable('qcom-tile-unit',
  'qcom-tile-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-D_GNU_SOURCE'],
  build_by_default : true,
)
test('VK_QCOM_tile_shading opt-in probe / decision / fallback (unit, lavapipe + injected records)', qcom_tile_test, env : ['LAGFX_VK_VALIDATION=1'])


# The fragment-module reduction ladder (opt-in diagnostics): rows + spirv-val, crash isolation (fork per row), in-process on lavapipe, the LAGFX_PIPELINE_REDUCE hook.
pipeline_reduce_test = executable('pipeline-reduce-unit',
  'pipeline-reduce-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-D_GNU_SOURCE'],
  build_by_default : true,
)
test('pipeline reduction ladder (unit, lavapipe)', pipeline_reduce_test, timeout : 300)

# Cause-isolation SPIR-V rewrites (control-flow reduction, framebuffer-fetch removal) of the pipeline-reduce ladder on the uber_a2xghfc fixture: structure + spirv-val, then the v / w rows on lavapipe.
if vulkan_dep.found()
  spv_cause_test = executable('spv-cause-unit',
    'spv-cause-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-D_GNU_SOURCE', '-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('spv cause isolation rewrites + ladder rows (uber fixture, lavapipe)', spv_cause_test, timeout : 900, env : {'LAGFX_DISPATCH_ACYCLIC': '0'})
endif

# Atomic device capabilities: separate buffer / shared 64-bit caps, per-feature float caps (VK_EXT_shader_atomic_float), the SPIR-V scan attribution, the gate on fake devices (injectable feature struct),
# and lagfx_vk_init with injected features on the available ICD (skips with 77 after the pure parts when there is none).
atomic_caps_test = executable('vulkan-atomic-caps-unit',
  'vulkan-atomic-caps-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
  build_by_default : true,
)
test('atomic device capabilities (unit, injected features, lavapipe)', atomic_caps_test, workdir : meson.current_source_dir() / '..')

# SPIR-V opcode numbers in the Int64 report counter (OpInBoundsPtrAccessChain is 70, OpArrayLength is 68): hand-assembled module, no device.
int64_report_test = executable('spv-int64-report-unit',
  'spv-int64-report-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('Int64 report access-chain index counter: opcode numbers 65/66/67/70 count, 68 does not (unit)', int64_report_test)

# Vulkan < 1.2 feature path (individual per-feature structs, clean refusal without dynamic rendering, BDA entry point): forced on the available ICD; skips (77) without one.
vulkan_legacy_feat_test = executable('vulkan-legacy-feat-unit',
  'vulkan-legacy-feat-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('vulkan < 1.2 feature path (unit, forced on lavapipe)', vulkan_legacy_feat_test)

# General render description (2 colours + depth), triangle through pipeline_build + draw_record, WaitIdle-failure deferral: dynamic and legacy backend on the available ICD; skips (77) without one.
vulkan_render_desc_test = executable('vulkan-render-desc-unit',
  'vulkan-render-desc-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('vulkan render desc + draw path, both backends (unit, lavapipe)', vulkan_render_desc_test)
test('vulkan render desc + draw path, both backends (unit, lavapipe + validation)', vulkan_render_desc_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
# The device WITHOUT the dynamicRendering feature (LAGFX_VK_NO_DYNAMIC_RENDERING=1, the stock Adreno 730 situation) is run inside this test as a third backend: refused without the opt-in, legacy backend with it, same pixel hash as dynamic.
test('vulkan depth/stencil resolve, simulated Vulkan 1.1 legacy path (unit, lavapipe + validation)', vulkan_render_desc_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_TEST_API_MINOR=1', 'LAGFX_REQUIRE_DEMOTE_EXT=1'])

# Read-only device diagnostic g7-vkdev (identity, full extension list, feature summary): structure checks on the available ICD, skip (77) without one.
vkdev_info_test = executable('vkdev-info-unit',
  'vkdev-info-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('device diagnostic g7-vkdev (unit, lavapipe)', vkdev_info_test)

# Constexpr sampler extraction (AIR global -> i64 word -> decoded state).
if fs.is_file(meson.current_source_dir() / 'air2spv-constexpr-sampler-unit.c')
  constexpr_sampler_test = executable('air2spv-constexpr-sampler-unit',
    'air2spv-constexpr-sampler-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('air2spv constexpr sampler (unit)', constexpr_sampler_test,
       workdir : meson.current_source_dir() / '..')
endif

# The descriptor binding allocator / table: sequential allocation, sharing, every incompatibility, growth + overflow, the table key, reflected translator output.
binding_alloc_test = executable('binding-alloc-unit',
  'binding-alloc-unit.c',
  include_directories : [include_dir, internal_include_dir],
  dependencies : [libapplegfx_vulkan_dep],
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
  build_by_default : true,
)
test('descriptor binding allocator (unit)', binding_alloc_test, workdir : meson.current_source_dir() / '..')

# Descriptor bindings of translated modules: no set+binding with two descriptor types (many resources + constexpr samplers + input attachments), growth, VS+FS table.
air2spv_binding_translate_test = executable('air2spv-binding-translate-unit',
  'air2spv-binding-translate-unit.c',
  include_directories : [include_dir, internal_include_dir],
  dependencies : [libapplegfx_vulkan_dep],
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
  build_by_default : true,
)
test('air2spv descriptor bindings (translated modules, unit)', air2spv_binding_translate_test, workdir : meson.current_source_dir() / '..')

# Descriptor binding table at the Vulkan level (lavapipe + Khronos validation layer when installed): collisions are reported, VS+FS sharing keeps one binding, growth, pipeline + descriptor writes of translated pairs.
vk_binding_layout_test = executable('vk-binding-layout-lavapipe',
  'vk-binding-layout-lavapipe.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"', '-D_GNU_SOURCE'],
  build_by_default : true,
)
test('vulkan descriptor binding layout (lavapipe, validation)', vk_binding_layout_test, env : ['LAGFX_VK_VALIDATION=1'], workdir : meson.current_source_dir() / '..', timeout : 120)

# UberCompositeVertex (real AIR fixture, translated) drawn on lavapipe and compared pixel by pixel with a CPU reference: position, uv, 1x/2x RT, viewport, scissor, matrix columns.
uber_vertex_pixels_test = executable('uber-vertex-pixels-lavapipe',
  'uber-vertex-pixels-lavapipe.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"', '-D_GNU_SOURCE'],
  build_by_default : true,
)
test('uber vertex pixels (lavapipe, real AIR)', uber_vertex_pixels_test, workdir : meson.current_source_dir() / '..', timeout : 120)

# The product function lagfx_build_draw_descriptor_set on fake guest memory: which guest buffer becomes the vertex mvp (buffer(1) vs slot 2, offsets, rewritten payload).
draw_desc_slot_test = executable('draw-descriptors-slot-lavapipe',
  'draw-descriptors-slot-lavapipe.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-D_GNU_SOURCE'],
  build_by_default : true,
)
test('draw descriptors slot judgement (lavapipe, product function)', draw_desc_slot_test, workdir : meson.current_source_dir() / '..', timeout : 120)

# VkSampler cache by state (lavapipe): distinct states -> distinct samplers.
if fs.is_file(meson.current_source_dir() / 'vulkan-sampler-cache-unit.c')
  sampler_cache_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    sampler_cache_deps += [vulkan_dep]
  endif
  sampler_cache_test = executable('vulkan-sampler-cache-unit',
    'vulkan-sampler-cache-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : sampler_cache_deps,
    build_by_default : true,
  )
  test('vulkan sampler cache (unit)', sampler_cache_test,
       workdir : meson.current_source_dir() / '..')
endif

# Sampler address / filter / mip mapping + fidelity counters (state level, no device): the one mapper, production vs test-only path, undefined values.
if fs.is_file(meson.current_source_dir() / 'vulkan-sampler-mapping-unit.c')
  sampler_map_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    sampler_map_deps += [vulkan_dep]
  endif
  sampler_map_test = executable('vulkan-sampler-mapping-unit',
    'vulkan-sampler-mapping-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : sampler_map_deps,
    build_by_default : true,
  )
  test('vulkan sampler mapping + fidelity counters (unit)', sampler_map_test,
       workdir : meson.current_source_dir() / '..')
endif

# MTLSamplerDescriptor matrix (docs/sampler-matrix.md): one check per field/value row + vkCreateSampler of the legalised states on a device (the device part self-skips).
if fs.is_file(meson.current_source_dir() / 'vulkan-sampler-matrix-unit.c')
  sampler_matrix_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    sampler_matrix_deps += [vulkan_dep]
  endif
  sampler_matrix_test = executable('vulkan-sampler-matrix-unit',
    'vulkan-sampler-matrix-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : sampler_matrix_deps,
    build_by_default : true,
  )
  test('vulkan sampler descriptor matrix (unit + device)', sampler_matrix_test,
       workdir : meson.current_source_dir() / '..')
endif

# ARM64 runtime sampler decode routed through lagfx_sampler_state_from_mtl: old-vs-new identity (captured words + sweep), reported degradations, lavapipe vkCreateSampler (self-skips).
if fs.is_file(meson.current_source_dir() / 'arm64-sampler-wiring-unit.c')
  a64_samp_wiring_deps = [libapplegfx_vulkan_dep]
  if vulkan_dep.found()
    a64_samp_wiring_deps += [vulkan_dep]
  endif
  a64_samp_wiring_test = executable('arm64-sampler-wiring-unit',
    'arm64-sampler-wiring-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : a64_samp_wiring_deps,
    build_by_default : true,
  )
  test('arm64 sampler decode through the shared mapper (old-vs-new identity + lavapipe)', a64_samp_wiring_test,
       workdir : meson.current_source_dir() / '..')
endif

# Fragment [[position]]: BuiltIn FragCoord only with the pair keys (translate_module_ex), Location fallback without. Hand-written fixture.
if fs.is_file(meson.current_source_dir() / 'air2spv-fragment-position-unit.c')
  air2spv_fpos_test = executable('air2spv-fragment-position-unit',
    'air2spv-fragment-position-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv fragment [[position]] binding (unit)', air2spv_fpos_test,
    workdir : meson.current_source_dir() / '..')
endif

# Display diagnostics helpers (standalone — header-only pure functions: format names, gamma region summarizer, identity check).
if fs.is_file(meson.current_source_dir() / 'display-diag-unit.c')
  display_diag_unit_test = executable('display-diag-unit',
    'display-diag-unit.c',
    include_directories : [include_dir, internal_include_dir],
    build_by_default : true,
  )
  test('display diagnostics helpers (unit)', display_diag_unit_test)
endif

# Gamma-region read: the owner task of the display mapping is asked before the last 0x44 task and before any scan (no Vulkan device).
if fs.is_file(meson.current_source_dir() / 'display-diag-gamma-owner-unit.c')
  display_diag_gamma_owner_test = executable('display-diag-gamma-owner-unit',
    'display-diag-gamma-owner-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('display diagnostics: gamma region read prefers the mapping owner task (unit)', display_diag_gamma_owner_test)
endif

# Gamma descriptor diagnostics: 16 KiB task reads (arm64 geometry) vs the legacy 4 KiB reader, split counters, 257-entry table layout, address-space probes (synthetic page tables, no Vulkan device).
if fs.is_file(meson.current_source_dir() / 'gamma-diag-unit.c')
  gamma_diag_test = executable('gamma-diag-unit',
    'gamma-diag-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('display diagnostics: gamma descriptor 16 KiB reads, counters, layout (unit)', gamma_diag_test)
endif

# Gamma LUT address-space selection (g7-gamma-select): owner mismatch -> other task, owner match, no match (bounded), ambiguity; fake status reader, no Vulkan device.
if fs.is_file(meson.current_source_dir() / 'gamma-select-unit.c')
  gamma_select_test = executable('gamma-select-unit',
    'gamma-select-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('gamma LUT address-space selection (unit)', gamma_select_test)
endif

# g7-pvg-ops clock: its origin is the first command the diagnostics see, not the first tracked op or the first statistics line (links the library, no Vulkan device).
if fs.is_file(meson.current_source_dir() / 'display-diag-clock-unit.c')
  display_diag_clock_test = executable('display-diag-clock-unit',
    'display-diag-clock-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('display diagnostics: the pvg-ops clock starts at the first command (unit)', display_diag_clock_test)
endif

# Format / usage / blend / sample-count capability queries (vkGetPhysicalDeviceFormatProperties2 / ImageFormatProperties2) with injected less-capable devices; real lavapipe sweep skips (B) without an ICD.
format_caps_test = executable('vulkan-format-caps-unit',
  'vulkan-format-caps-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('vulkan format / usage / blend / sample-count capabilities (unit, lavapipe + injected devices)', format_caps_test, env : ['LAGFX_VK_VALIDATION=1'])

# Regression (f99f0aa): a PSO the resolver could not produce still reports the REQUESTED ref (pso=N) in the per-draw diagnostics. Includes arm64-exec-run-unit.c as its harness.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c') and fs.is_file(meson.current_source_dir() / 'pso-ref-preserve-unit.c') and vulkan_dep.found()
  pso_ref_test = executable('pso-ref-preserve-unit',
    'pso-ref-preserve-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('pso ref survives failed PSO resolution (unit, lavapipe)', pso_ref_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
endif

# ARM64 render pass: a colour attachment's mip level / array slice (descriptor +0x08 / +0x0a) is the image region rendered into; the guest's viewport is in that level's pixels. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-exec-rt-level-unit.c') and vulkan_dep.found()
  rt_level_test = executable('arm64-exec-rt-level-unit',
    'arm64-exec-rt-level-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 render pass colour attachment level / slice (unit, lavapipe)', rt_level_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
  test('arm64 render pass colour attachment level / slice, legacy render-pass backend (unit, lavapipe)', rt_level_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
endif

# Render pass descriptor trailer (render_target_width / height / array_length) with non-default values. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-exec-rt-size-unit.c') and vulkan_dep.found()
  rt_size_test = executable('arm64-exec-rt-size-unit',
    'arm64-exec-rt-size-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 render pass render_target size / array length (unit, lavapipe)', rt_size_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
  test('arm64 render pass render_target size / array length, legacy render-pass backend (unit, lavapipe)', rt_size_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
endif

# Depth / stencil / resolve level, slice, plane fields of the render pass descriptor with non-default values. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-exec-ds-fields-unit.c') and vulkan_dep.found()
  ds_fields_test = executable('arm64-exec-ds-fields-unit',
    'arm64-exec-ds-fields-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 render pass depth / stencil / resolve level, slice, plane fields (unit, lavapipe)', ds_fields_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
  test('arm64 render pass depth / stencil / resolve level, slice, plane fields, legacy render-pass backend (unit, lavapipe)', ds_fields_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
endif

# ARM64 tile dispatch (0x9b / 0xa3 with and without an index) in a pass whose colour attachment is array slice 1. Harness: arm64-tile-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-tile-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-tile-slice-unit.c') and vulkan_dep.found()
  tile_slice_test = executable('arm64-tile-slice-unit',
    'arm64-tile-slice-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 tile dispatch on array slice 1, 0xa3 render-target index (lavapipe)', tile_slice_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_NO_SPV_DCE=1'])
endif

# Post-REDEFINE observation on the real executor (lavapipe): census live counts, 0x20 drop split by class, 0x25 train summary, REDEFINE arming through the drain, ON vs OFF same objects. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-robs-census-unit.c') and vulkan_dep.found()
  robs_census_test = executable('arm64-robs-census-unit',
    'arm64-robs-census-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('post-REDEFINE census on the real executor (unit, lavapipe)', robs_census_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
endif

# Compute 0x20 {task slot} drops the task's object cache (Henge pvg_metal.m removeObjectForKey): a re-created task must not be handed the old task's objects. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-task-drop-unit.c') and vulkan_dep.found()
  task_drop_test = executable('arm64-task-drop-unit',
    'arm64-task-drop-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 compute 0x20 drops the task object cache (unit, lavapipe)', task_drop_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
endif

# LAGFX_DROP_TASK_OPERAND: compute 0x20 operand interpretation A/B switch (default slot>>1 unchanged; "task" = the operand is the task id), real executor on lavapipe, REDEFINE scenario. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-drop-operand-unit.c') and vulkan_dep.found()
  drop_operand_test = executable('arm64-drop-operand-unit',
    'arm64-drop-operand-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 compute 0x20 operand switch LAGFX_DROP_TASK_OPERAND (unit, lavapipe)', drop_operand_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
endif

# LAGFX_DROP_TASK_OPERAND x root change (REDEFINE of task 2 onto another root page table): census / rebuilt counters / pixels in both modes, checks ON and OFF. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-run-unit.c') and fs.is_file(meson.current_source_dir() / 'arm64-drop-operand-root-unit.c') and vulkan_dep.found()
  drop_operand_root_test = executable('arm64-drop-operand-root-unit',
    'arm64-drop-operand-root-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 compute 0x20 operand switch x root change (unit, lavapipe)', drop_operand_root_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
endif

if fs.is_file(meson.current_source_dir() / 'arm64-drop-operand-compute-unit.c') and vulkan_dep.found()
  drop_operand_compute_test = executable('arm64-drop-operand-compute-unit',
    'arm64-drop-operand-compute-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('compute 0x20 operand switch, kernel cache of exactly one task (lavapipe)', drop_operand_compute_test, timeout : 300, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
endif

# ARM64 render compatibility: framebuffer-fetch ordering fallback (split draws), format/usage/blend injected-limit cases, MSAA texture refusal counter. Includes arm64-exec-run-unit.c as its harness.
if fs.is_file(meson.current_source_dir() / 'arm64-render-compat-unit.c') and vulkan_dep.found()
  rc_test = executable('arm64-render-compat-unit',
    'arm64-render-compat-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('arm64 render compat (unit, lavapipe)', rc_test, env : ['LAGFX_VK_VALIDATION=1'])
  test('arm64 render compat, legacy render pass forced (unit, lavapipe + validation)', rc_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
  test('arm64 render compat, dynamicRendering masked (unit, lavapipe + validation)', rc_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_NO_DYNAMIC_RENDERING=1', 'LAGFX_VK_LEGACY_RENDERPASS_GPU=1'])
  test('arm64 render compat, raster order forced off (unit, lavapipe)', rc_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_NO_RASTER_ORDER=1'])
endif

# 0x141 FillTextureWithColor: region fill keeps the rest of the image, real layout, level / layer / depth plane, formats, counted refusals; 0x140 counted. Includes the render-compat harness.
if fs.is_file(meson.current_source_dir() / 'blit-fill-texture-unit.c') and vulkan_dep.found()
  blit_fill_test = executable('blit-fill-texture-unit',
    'blit-fill-texture-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('blit fill texture color (0x141) region / layout / level / format (unit, lavapipe + validation)', blit_fill_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# Vulkan multisample colour path (src/vulkan/msaa.c): sample choice, store-action table, 1x/2x/4x render + resolve on lavapipe, injected limited devices. Not wired to the PVG protocol (no capture evidence).
msaa_test = executable('vulkan-msaa-unit',
  'vulkan-msaa-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('vulkan msaa colour path (unit, lavapipe + injected devices)', msaa_test, env : ['LAGFX_VK_VALIDATION=1'])

# Spec-audit regressions (docs/spec-audit.md): srem -> OpSRem, <3 x T> member layout (LLVM alloc size), [[instance_id]] -> InstanceIndex.
if fs.is_file(meson.current_source_dir() / 'air2spv-spec-audit-unit.c')
  air2spv_specaudit_test = executable('air2spv-spec-audit-unit',
    'air2spv-spec-audit-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv spec-audit regressions (unit)', air2spv_specaudit_test,
    workdir : meson.current_source_dir() / '..')
endif

# [[base_vertex]] / [[base_instance]] vertex arguments (docs/external-air2ir3-comparison.md D5): BuiltIn BaseVertex / BaseInstance, not a second VertexIndex.
if fs.is_file(meson.current_source_dir() / 'air2spv-vertex-base-unit.c')
  air2spv_vertexbase_test = executable('air2spv-vertex-base-unit',
    'air2spv-vertex-base-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv vertex base_vertex / base_instance (unit)', air2spv_vertexbase_test,
    workdir : meson.current_source_dir() / '..')
endif

# XR pixel formats in the pixel table: texel sizes (docs/external-air2ir3-comparison.md D8).
if fs.is_file(meson.current_source_dir() / 'pixel-format-xr-unit.c') and vulkan_dep.found()
  pixfmt_xr_test = executable('pixel-format-xr-unit',
    'pixel-format-xr-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('pixel format XR texel sizes (unit)', pixfmt_xr_test)
endif

# Idle-gap diagnostics: gap detector, op 0x0009 line, first swaps / pass / draws after a gap (no device).
if fs.is_file(meson.current_source_dir() / 'gap-diag-unit.c')
  gap_diag_unit_test = executable('gap-diag-unit',
    'gap-diag-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('idle-gap diagnostics (unit)', gap_diag_unit_test)
endif

# Post-REDEFINE observation (full command record after the first REDEFINE with line / byte limits, last-64 ring at gap start / end / final, per-task census, OFF = silent): no device.
if fs.is_file(meson.current_source_dir() / 'redef-obs-unit.c')
  redef_obs_unit_test = executable('redef-obs-unit',
    'redef-obs-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('post-REDEFINE command record + census (unit)', redef_obs_unit_test)
endif

# Post-REDEFINE observation, part 2: 512-entry ring + chunked dumps, pre-redefine dump + g7-prestop-summary, cleanup-burst detector with census before / after, OFF = silent (no device).
if fs.is_file(meson.current_source_dir() / 'redef-obs-burst-unit.c')
  redef_obs_burst_test = executable('redef-obs-burst-unit',
    'redef-obs-burst-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('post-REDEFINE ring 512, pre-redefine dump, cleanup burst (unit)', redef_obs_burst_test)
endif

# LAGFX_DROP_TASK_OPERAND helper + diagnostics consistency (no device).
if fs.is_file(meson.current_source_dir() / 'drop-operand-unit.c')
  drop_operand_pure_test = executable('drop-operand-unit',
    'drop-operand-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('compute 0x20 operand switch, helper + diagnostics consistency (unit)', drop_operand_pure_test)
endif

# Post-REDEFINE observation wired into the protocol: OFF-invariance of host state and of every existing log line, new lines only in the lagfx log file (no device).
if fs.is_file(meson.current_source_dir() / 'redef-obs-integ-unit.c')
  redef_obs_integ_test = executable('redef-obs-integ-unit',
    'redef-obs-integ-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('post-REDEFINE observation wired into the protocol, OFF-invariance (unit)', redef_obs_integ_test)
endif

# Gap watch (default-off host-state sampler while the guest is silent + task re-definition before/after): trigger rules, caps, line contents, OFF = silent (no device).
if fs.is_file(meson.current_source_dir() / 'gapwatch-unit.c')
  gapwatch_unit_test = executable('gapwatch-unit',
    'gapwatch-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('gap watch (unit)', gapwatch_unit_test)
endif

# Gap watch wired into the protocol: same scenario OFF / ON leaves identical host state; only ON prints the sampler and the before/after of the redefinition.
if fs.is_file(meson.current_source_dir() / 'gapwatch-integ-unit.c')
  gapwatch_integ_test = executable('gapwatch-integ-unit',
    'gapwatch-integ-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('gap watch wired into the protocol, OFF-invariance (unit)', gapwatch_integ_test)
endif

# MSAA coverage against a CPU reference (BGRA8 + RGBA16F, 2x/4x where reported), per-sample texel fetch, resolve by store action and by vkCmdResolveImage, injected-caps plan, validation negative control.
msaa_cov_test = executable('vulkan-msaa-coverage-unit',
  'vulkan-msaa-coverage-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('vulkan msaa coverage vs CPU reference (lavapipe + validation)', msaa_cov_test, env : ['LAGFX_VK_VALIDATION=1'])

# ARM64 exec guest-visible MSAA path (texture sample count, store actions, resolve texture, counted refusals, 1x fallback). Includes the render-compat harness.
if fs.is_file(meson.current_source_dir() / 'arm64-msaa-guest-unit.c') and vulkan_dep.found()
  msaa_guest_test = executable('arm64-msaa-guest-unit',
    'arm64-msaa-guest-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],   # integ6: the included render-compat harness (spec-audit validation baseline) reads tests/fixtures via SRCDIR
    build_by_default : true,
  )
  test('arm64 msaa guest path (unit, lavapipe + validation)', msaa_guest_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
  test('arm64 msaa guest path, legacy VkRenderPass (unit, forced legacy + validation required)', msaa_guest_test,
       env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
  # Regression (S8 device log: 'framebuffer cache full (1024)', 749 draws refused): destroyed mirror views must leave the render-pass framebuffer cache. A cache of 6 makes the leak fatal within the run.
  test('arm64 msaa guest path, legacy VkRenderPass with a 6-entry framebuffer cache (views must be forgotten when mirror objects die)', msaa_guest_test,
       env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1', 'LAGFX_VK_LEGACY_RENDERPASS_GPU=1', 'LAGFX_RENDER_CACHE_MAX_FB=6'])
  test('arm64 msaa guest path, dynamicRendering masked (unit, legacy VkRenderPass from the missing feature, validation required)', msaa_guest_test,
       env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_NO_DYNAMIC_RENDERING=1', 'LAGFX_VK_LEGACY_RENDERPASS_GPU=1'])
  test('arm64 msaa guest path, simulated Vulkan 1.1 + VK_EXT_extended_dynamic_state (unit, legacy VkRenderPass, validation required)', msaa_guest_test,
       env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_TEST_API_MINOR=1', 'LAGFX_VK_LEGACY_RENDERPASS_GPU=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
endif

# Host-side multisample machinery (MS texel fetch, SampleId / SampleMask, alpha-to-coverage, depth resolve) vs CPU references. Includes the render-compat harness (validation baseline).
if fs.is_file(meson.current_source_dir() / 'vulkan-msaa-host-unit.c') and vulkan_dep.found()
  msaa_host_test = executable('vulkan-msaa-host-unit',
    'vulkan-msaa-host-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('vulkan msaa host machinery vs CPU reference (lavapipe + validation)', msaa_host_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# VK_QCOM_tile_shading device probe (tools/qcom-tile-probe): CPU selftest, SPIR-V generation + spirv-val of the validatable modules (the tile ones through their
# twin without tile tokens), and a full run. On lavapipe E1-E5 must be UNSUPPORTED, E5's split reference and E6's plain part must equal the CPU model, exit 0.
if vulkan_dep.found()
  py3 = find_program('python3', required : false)
  spirv_val_exe = find_program('spirv-val', required : false)
  if py3.found()
    test('qcom-tile-probe (selftest, spirv-val, lavapipe run: E1-E5 UNSUPPORTED, exit 0)', py3,
      args : ['-I', files('qcom-tile-probe-check.py'), qcom_tile_probe, spirv_val_exe.found() ? spirv_val_exe.full_path() : ''],
      timeout : 120)
  endif
endif

# src/common/lagfx_progress.h: stage timing, heartbeat, resumable journal + blobs for the long host tools; includes a real SIGKILL / resume run.
progress_test = executable('progress-unit',
  'progress-unit.c',
  include_directories : [include_dir, internal_include_dir],
  dependencies : [dependency('threads')],
  c_args : ['-D_GNU_SOURCE'],
  build_by_default : true,
)
test('progress journal / resume (unit)', progress_test, timeout : 60)

# Opt-in SSA promotion of translated SPIR-V (LAGFX_SPV_SSA, src/vulkan/spv_ssa.c): structure + spirv-val checks, and a bit-exact comparison against the unreduced shaders on lavapipe
# (compute stress shader, translated fragment fixtures incl. the A2Xghfc uber shader), with a negative control. Part 2 skips without a Vulkan 1.3 device.
if vulkan_dep.found()
  spv_ssa_test = executable('spv-ssa-lavapipe',
    'spv-ssa-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-D_GNU_SOURCE', '-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('spv ssa promotion (unit + lavapipe equivalence)', spv_ssa_test, timeout : 600,
    env : ['LAGFX_NO_SPV_DCE=1', 'LAGFX_DISPATCH_ACYCLIC=0'],   # pins promotion counters of the raw translation
    workdir : meson.current_source_dir() / '..')
endif

# Standalone mip-chain recorder (generateMipmaps equivalent, not wired to the protocol): chain vs CPU box filter, layout restored, distinct refusal counters. Includes the render-compat harness.
if fs.is_file(meson.current_source_dir() / 'blit-mipgen-unit.c') and vulkan_dep.found()
  blit_mipgen_test = executable('blit-mipgen-unit',
    'blit-mipgen-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('blit mip-chain generation (standalone recorder) vs CPU box filter + refusals (unit, lavapipe + validation)', blit_mipgen_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# Generic Blit recorders (blit_ops.c: buffer<->image with aspects / compressed blocks / 3D / arrays, image copy with level+slice counts, buffer copy/fill, resolve, synchronize, host visibility)
# and the 3D mip chain, standalone on lavapipe with the validation layer (self-skips, exit 77, without a Vulkan device). Host-verified only.
if fs.is_file(meson.current_source_dir() / 'blit-ops-unit.c') and vulkan_dep.found()
  blit_ops_test = executable('blit-ops-unit',
    'blit-ops-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('blit generic ops (buffer/image/aspect/compressed/3D/resolve/mip3D) vs CPU bytes (unit, lavapipe + validation)', blit_ops_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# Barrier ordering of the Render / Compute / Blit / Host dependency planner: asserts srcStage / dstStage / srcAccess / dstAccess of Render->Blit, Blit->Compute, Compute->Render. No device needed.
if fs.is_file(meson.current_source_dir() / 'blit-sync-order-unit.c') and vulkan_dep.found()
  blit_sync_order_test = executable('blit-sync-order-unit',
    'blit-sync-order-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('blit sync matrix: barrier stage/access masks of Render->Blit, Blit->Compute, Compute->Render (unit)', blit_sync_order_test)
endif

# Tier-1 independent runner (scripts/tier1-runner.py): evaluates a recorded device log without running anything (no Vulkan needed).
if py3_exe.found() and sh.found()
  test('tier-1 runner: evaluates a recorded log (A / B reading, absent rows never CRASH)',
    sh, args : ['-c', 'out=$("$0" -I "$1" --from-log "$2") && echo "$out" | grep -q "B consistent: location 4" && echo "$out" | grep -q "A consistent" && echo "$out" | grep -q "RI8 .*absent"',
                py3_exe.full_path(), meson.project_source_root() / 'scripts/tier1-runner.py', meson.current_source_dir() / 'fixtures/tier1-sample.log'])
endif

if fs.is_file(meson.current_source_dir() / 'spv-msfetch-unit.c')
  spv_msfetch_test = executable('spv-msfetch-unit',
    'spv-msfetch-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('spv msfetch rewrite (unit, spirv-val)', spv_msfetch_test)
endif

# lagfx_spv_subgroup_info (caps.c): subgroup operations AND built-ins, legacy / KHR ops, truncation reporting, malformed input; real glslang modules from tools/gpu-compat.
if fs.is_file(meson.current_source_dir() / 'spv-subgroup-info-unit.c')
  spv_subgroup_info_test = executable('spv-subgroup-info-unit',
    'spv-subgroup-info-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('spv subgroup info (unit)', spv_subgroup_info_test)
endif

# Display gamma LUT application (gamma_apply.c): table build, channel order, env gate, end to end through the checksum selection; no Vulkan device.
if fs.is_file(meson.current_source_dir() / 'gamma-apply-unit.c')
  gamma_apply_test = executable('gamma-apply-unit',
    'gamma-apply-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('gamma LUT application (unit)', gamma_apply_test)
endif

# Int64 narrowing sweep over every AIR fixture (devices without shaderInt64): never needs Int64 afterwards, refuses instead of dropping, spirv-val parity when the validator is installed.
air_int64_narrow_test = executable('air-int64-narrow-unit',
  'air-int64-narrow-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '/.."'],
  build_by_default : true,
)
test('air2spv Int64 narrowing sweep (unit, all AIR fixtures, spirv-val)', air_int64_narrow_test, workdir : meson.current_source_dir() / '..', env : {'LAGFX_REQUIRE_SPIRV_VAL' : '1'})

# One AIR module (LAGFX_TEST_NARROW_BC=<fs.bc>, optional real capture) narrowed for a device without shaderInt64; passes when the variable is unset.
air_narrow_bc_test = executable('air-narrow-bc-unit',
  'air-narrow-bc-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('air2spv Int64 narrowing of one given module (unit; optional real capture)', air_narrow_bc_test)

# Cursor composition: glyph upload + draw over a cleared target, read back; hotspot, alpha blend, clipping (lavapipe, both render backends). Test glyph only: Apple's glyph format is still unknown.
cursor_composite_test = executable('cursor-composite-unit',
  'cursor-composite-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('cursor composition over a render target: hotspot, alpha, clipping (unit, lavapipe)', cursor_composite_test)

spv_lower_i64_switch_test = executable('spv-lower-int64-switch-unit',
  'spv-lower-int64-switch-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('Int64 lowering: OpSwitch literals are not operands (unit)', spv_lower_i64_switch_test)

spv_lower_i64_memo_test = executable('spv-lower-int64-guard-memo-unit',
  'spv-lower-int64-guard-memo-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  build_by_default : true,
)
test('Int64 lowering: 64-bit index guard once per source and block (unit)', spv_lower_i64_memo_test)

if vulkan_dep.found()
  planar422_test = executable('planar422-unit',
    'planar422-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : pipeline_bundle_deps,
    c_args : ['-DLAGFX_HAVE_VULKAN=1'],
    build_by_default : true,
  )
  test('422f bi-planar surface mirror: R8 + R8G8 planes, padding-preserving transfers, dirty write-back, remap (lavapipe)', planar422_test)
  planar422_csc_test = executable('planar422-csc-unit',
    'planar422-csc-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : pipeline_bundle_deps,
    c_args : ['-DLAGFX_HAVE_VULKAN=1'],
    link_args : ['-lm'],
    build_by_default : true,
  )
  test('422f explicit consistent layout (== default at 512x512) + BT.601/709 full/video YCbCr->RGB, whole 512x512 surfaces, GPU images (lavapipe)', planar422_csc_test)
endif

# Guest display surfaces at 1080p and 4K (CPU only): decoder limits + page-shuffled row transfer with padding, BGRA8 and RGBA16Float.
surface_4k_test = executable('surface-4k-unit',
  'surface-4k-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('guest surface 1080p / 4K decode + transfer (BGRA8, RGBA16F, padding)', surface_4k_test)

# Design prototype (docs/zero-copy-plan-2026-12.md section 3, NOT product code): write-back destination = imported guest pages must leave the guest's pages byte-identical to the current
# staging + xfer_rows path (lavapipe only; exit 77 = skipped when the device lacks VK_EXT_external_memory_host). Says nothing about Adreno / Turnip.
if vulkan_dep.found()
  extmem_proto_test = executable('extmem-wb-dest-proto-lavapipe',
    'extmem-wb-dest-proto-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('extmem prototype, imported write-back destination == staging path (lavapipe, design only)', extmem_proto_test, timeout : 120)
endif

# x86 shared-state page announces the display's own mode (4K), not a fixed 1920x1080 (CPU only, mock shell).
display_ss_size_test = executable('display-shared-state-size-unit',
  'display-shared-state-size-unit.c',
  include_directories : [include_dir, internal_include_dir],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('display shared-state page: mode size (4K), default, cap', display_ss_size_test)

# '422f' planes as guest-surface transfers (CPU only): plane decode + page-shuffled xfer, plane independence, padding, refusals.
surface_422f_test = executable('surface-422f-unit',
  'surface-422f-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('422f surface planes as guest-surface transfers (CPU)', surface_422f_test)

# ARM64 information segments (CPU only): InfoDecoder replies into the guest buffer object named by buffer_id.
# GPU feature profile (LAGFX_ARM64_GPU_PROFILE): the real CmdGetDeviceInfo2 handler, default byte-identical, only keys 0x17 / 0x18 change.
if fs.is_file(meson.current_source_dir() / 'arm64-gpu-profile-unit.c')
  gpu_profile_test = executable('arm64-gpu-profile-unit',
    'arm64-gpu-profile-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('arm64 GPU feature profile (device-info reply)', gpu_profile_test)
endif

if fs.is_file(meson.current_source_dir() / 'arm64-info-unit.c')
  info_a64_test = executable('arm64-info-unit',
    'arm64-info-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('arm64 information segments (unit)', info_a64_test)
endif

# ARM64 compute segments (type 1): decoder / encoder-state walk on the CPU, then a synthetic segment executed on lavapipe against the guest write-back (ASSUMED layouts, see arm64_compute.h).
if fs.is_file(meson.current_source_dir() / 'arm64-compute-unit.c')
  compute_a64_test = executable('arm64-compute-unit',
    'arm64-compute-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : vulkan_dep.found() ? [libapplegfx_vulkan_dep, vulkan_dep] : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('arm64 compute segments (decoder + lavapipe dispatch)', compute_a64_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# ARM64 compute segments with textures / samplers / storage images (LAGFX_ARM64_COMPUTE_TEX=1): hand-written AIR compute kernel on lavapipe vs a CPU reference + the real tile kernel refused.
if fs.is_file(meson.current_source_dir() / 'arm64-compute-tex-unit.c') and vulkan_dep.found()
  compute_tex_a64_test = executable('arm64-compute-tex-unit',
    'arm64-compute-tex-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 compute segments with textures / samplers / storage images (lavapipe, CPU reference)', compute_tex_a64_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# Compute storage write into a mapped (type 11) surface whose description is smaller than the surface (Y700 RGBA32Uint 960x2160 over BGRA 3840x2160): refused; control unchanged (lavapipe).
if fs.is_file(meson.current_source_dir() / 'arm64-compute-mapped-view-unit.c') and vulkan_dep.found()
  compute_mapped_view_test = executable('arm64-compute-mapped-view-unit',
    'arm64-compute-mapped-view-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 compute storage write into a mapped surface with a smaller description (lavapipe)', compute_mapped_view_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# RGBA32Uint (mtl_format 123) ShaderWrite view of a BGRA8 mapped surface: 16-byte texels, row stride / padding / first offset / page boundary, partial writes, two views, later ShaderRead, redefinition, refusals (lavapipe, independent CPU models)
if fs.is_file(meson.current_source_dir() / 'arm64-compute-mapped-view-rgba32uint-unit.c') and vulkan_dep.found()
  compute_mapped_view_u4_test = executable('arm64-compute-mapped-view-rgba32uint-unit',
    'arm64-compute-mapped-view-rgba32uint-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 compute RGBA32Uint view of a BGRA8 mapped surface (lavapipe, CPU models)', compute_mapped_view_u4_test, env : ['LAGFX_VK_VALIDATION=1'])
endif

# GPU sync guards: bounded fence waits, device-lost handling, blit barrier recipes + layout tracking (lavapipe; SKIPs without an ICD)
if fs.is_file(meson.current_source_dir() / 'sync-guard-unit.c') and vulkan_dep.found()
  sync_guard_test = executable('sync-guard-unit',
    'sync-guard-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('gpu sync guards (bounded waits / device lost / barriers) (unit, lavapipe)', sync_guard_test)
endif

# Pixel conversion (RGhA <-> BGRA8, half <-> u8, exhaustive) + readback sizing: CPU reference, no Vulkan device.
pixel_convert_test = executable('pixel-convert-unit',
  'pixel-convert-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
  build_by_default : true,
)
test('pixel conversion RGhA/BGRA8 + readback sizing (CPU reference)', pixel_convert_test, timeout : 120)

# Real Vulkan render-target readback at 4K / odd sizes vs a CPU reference (lavapipe).
if vulkan_dep.found()
  readback_4k_test = executable('readback-4k-unit',
    'readback-4k-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : pipeline_bundle_deps,
    build_by_default : true,
  )
  test('render target readback 4K / odd extents vs CPU reference (lavapipe)', readback_4k_test, timeout : 300)
endif

# SPIR-V dead-code elimination pass (src/air2spv/spv_dce.c): counts, validity (spirv-val when installed), idempotence, kill switch; LAGFX_DCE_SAMPLE=<file.spv> adds a before/after measurement.
air2spv_dce_test = executable('air2spv-dce-unit',
  'air2spv-dce-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('air2spv SPIR-V dead-code elimination (unit)', air2spv_dce_test)

# Same pass on a captured fragment module (LAGFX_DCE_SAMPLE=<file.spv>): the original and the DCE'd module both build a pipeline on lavapipe (skips without the sample / a device).
air2spv_dce_vk_test = executable('air2spv-dce-lavapipe',
  'air2spv-dce-lavapipe.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-D_GNU_SOURCE'],
  build_by_default : true,
)
test('air2spv DCE module builds a pipeline (lavapipe, needs LAGFX_DCE_SAMPLE)', air2spv_dce_vk_test)

if fs.is_file(meson.current_source_dir() / 'mapdesc-undecoded-unit.c')
  mdu_test = executable('mapdesc-undecoded-unit',
    'mapdesc-undecoded-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('mapped descriptor diagnostic: per kind, counts, 16-kind overflow, threads (unit)', mdu_test)
endif

# Which guest surface descriptor shapes the mapped-texture decoder takes / refuses (mapped_unsupported site 0), table driven, CPU only.
mapdesc_shapes_test = executable('mapdesc-shapes-unit',
  'mapdesc-shapes-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('mapped descriptor shapes: accepted / refused table (CPU)', mapdesc_shapes_test)

# Asynchronous pipeline compile: worker + in-flight table with a fake slow builder (no GPU): non-blocking request, one build per key, failure reported, bounded teardown.
if fs.is_file(meson.current_source_dir() / 'pipeline-async-unit.c') and vulkan_dep.found()
  pa_test = executable('pipeline-async-unit',
    'pipeline-async-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('async pipeline compile worker, fake builder (unit)', pa_test, timeout : 120)
endif

# ARM64 exec with LAGFX_PIPE_ASYNC=1: a draw that needs a still-compiling pipeline defers the command (stays in the ring); VM side not blocked, order kept, one build per key, failure reported, bounded shutdown. Harness: arm64-exec-run-unit.c, slow builder = test hook.
if fs.is_file(meson.current_source_dir() / 'arm64-pipe-async-unit.c') and vulkan_dep.found()
  pae_test = executable('arm64-pipe-async-unit',
    'arm64-pipe-async-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('arm64 exec async pipeline compile: defer, order, failure, shutdown (unit, lavapipe)', pae_test, timeout : 180)
endif

# Async compile: the wait of a deferred command is released on failure / cancel / timeout / shutdown and always bounded; write-back rollback, Render+Info+Compute mix, multi-channel order, worker RSS.
if fs.is_file(meson.current_source_dir() / 'arm64-pipe-async-bound-unit.c') and vulkan_dep.found()
  paeb_test = executable('arm64-pipe-async-bound-unit',
    'arm64-pipe-async-bound-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('arm64 exec async pipeline compile: wait release + bound, rollback, mix, order, RSS (unit, lavapipe)', paeb_test, timeout : 240)
endif

# Async compile with LAGFX_PIPE_CHAN_HOLD=1: only the waiting channel is held; another channel's exec runs during the slow build, a conflicting one waits, default = global hold, bound per channel.
if fs.is_file(meson.current_source_dir() / 'arm64-pipe-chan-hold-unit.c') and vulkan_dep.found()
  pach_test = executable('arm64-pipe-chan-hold-unit',
    'arm64-pipe-chan-hold-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('arm64 exec async pipeline compile: per-channel hold (unit, lavapipe)', pach_test, timeout : 240)
endif

# Who waits while one pipeline compiles: sync stall control, async (+chan hold) no-stall, non-blocking release of a compiling pipeline object, DEVICE_LOST latch / skip / shutdown, drain channel id.
if fs.is_file(meson.current_source_dir() / 'arm64-pipe-stall-unit.c') and vulkan_dep.found()
  pst_test = executable('arm64-pipe-stall-unit',
    'arm64-pipe-stall-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('arm64 exec pipeline compile: stall table, destroy during compile, DEVICE_LOST (unit, lavapipe)', pst_test, timeout : 240)
endif

# Public lagfx_device_perf_snapshot(): sizing / version / valid flags, write-back mode flags, and that it returns while another thread is inside a held drain.
if fs.is_file(meson.current_source_dir() / 'perf-snapshot-unit.c') and vulkan_dep.found()
  perf_snap_test = executable('perf-snapshot-unit',
    'perf-snapshot-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('perf snapshot: sizing, flags, lock-free while a drain is held (unit, lavapipe)', perf_snap_test, timeout : 120)
endif

# Public lagfx_device_gpu_lost(): NULL / fresh device 0, latched 1 (sticky), polled from a second thread.
if vulkan_dep.found()
  gpu_lost_test = executable('gpu-lost-unit',
    'gpu-lost-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('public gpu-lost query lagfx_device_gpu_lost (unit, lavapipe)', gpu_lost_test)
endif

# Learned pipeline quarantine (LAGFX_QUARANTINE_FILE): file format / device key / corrupt + oversized files / 256-line cap (no Vulkan device).
quarantine_unit = executable('quarantine-unit',
  'quarantine-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep, dependency('threads')],
  c_args : ['-D_GNU_SOURCE'],
  build_by_default : true,
)
test('pipeline quarantine file: format round trip, device key, corrupt / oversized, cap (unit)', quarantine_unit)

# ... through the ARM64 exec path: device lost during an exec / a pending exec / a compile records the pipelines in use; the next run skips them; env unset = inert.
if fs.is_file(meson.current_source_dir() / 'arm64-quarantine-unit.c') and vulkan_dep.found()
  quar_exec_test = executable('arm64-quarantine-unit',
    'arm64-quarantine-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('arm64 exec learned pipeline quarantine: record on device lost, skip on the next run (unit, lavapipe)', quar_exec_test, timeout : 240)
endif

# pipeline-repro --draw output judgement (clear-colour comparison per attachment). No GPU.
if fs.is_file(meson.current_source_dir() / 'repro-draw-verdict-unit.c') and vulkan_dep.found()
  rdv_test = executable('repro-draw-verdict-unit',
    'repro-draw-verdict-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('pipeline-repro draw output judgement (unit)', rdv_test, timeout : 60)
endif

# pipeline-repro automatic PASS / FAIL verdict (examples/repro-judge.c): pure parts + an end-to-end lavapipe run (bundle -> repro --draw dump -> judge) with negative controls.
if fs.is_file(meson.current_source_dir() / 'repro-judge-unit.c') and vulkan_dep.found()
  repro_judge_test = executable('repro-judge-unit',
    'repro-judge-unit.c', '../examples/repro-judge.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src'), include_directories('../examples')],
    dependencies : pipeline_bundle_deps,
    c_args : ['-D_GNU_SOURCE'],
    build_by_default : true,
  )
  test('pipeline-repro automatic verdict PASS/FAIL (unit, lavapipe)', repro_judge_test, timeout : 120)
endif

# pipeline-repro --draw input provenance (REAL / SYNTHETIC per input). No GPU.
if fs.is_file(meson.current_source_dir() / 'repro-draw-inputs-unit.c') and vulkan_dep.found()
  rdi_test = executable('repro-draw-inputs-unit',
    'repro-draw-inputs-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('pipeline-repro draw input provenance (unit)', rdi_test, timeout : 60)
endif

# pipeline-repro --draw with REAL inputs restored from a Render Replay capture (host memory + lavapipe draw).
if fs.is_file(meson.current_source_dir() / 'repro-caplist-unit.c') and vulkan_dep.found()
  rcl_test = executable('repro-caplist-unit',
    'repro-caplist-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('pipeline-repro capture draw list (unit)', rcl_test, timeout : 60)
endif

if fs.is_file(meson.current_source_dir() / 'repro-replay-unit.c') and vulkan_dep.found()
  rrp_test = executable('repro-replay-unit',
    'repro-replay-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('pipeline-repro draw with REAL inputs from a replay capture (unit, lavapipe)', rrp_test, timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'run-id-log-unit.c')
  run_id_log_deps = [libapplegfx_vulkan_dep, dependency('threads')]
  if vulkan_dep.found()
    run_id_log_deps += [vulkan_dep]
  endif
  run_id_log_test = executable('run-id-log-unit',
    'run-id-log-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : run_id_log_deps,
    build_by_default : true,
  )
  test('log first line g7-run-id (unit)', run_id_log_test)
endif

# LAGFX_DISPATCH_MAX_ITERS: the diagnostic knob of the block-dispatch termination guard (A2Xghfc: 14 guard loops), structure + spirv-val.
dispatch_cap_test = executable('dispatch-cap-unit',
  'dispatch-cap-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  c_args : ['-D_GNU_SOURCE', '-DSRCDIR="' + meson.current_source_dir() + '"'],
  build_by_default : true,
)
test('dispatch loop guard cap knob (uber fixture, spirv-val)', dispatch_cap_test, timeout : 300, env : {'LAGFX_DISPATCH_ACYCLIC': '0'})

# ABI compatibility with the ORIGINAL public header (tests/abi/upstream_v1.h = git show origin/main:include/libapplegfx-vulkan.h).
abi_incs = [include_dir, internal_include_dir, include_directories('abi')]
abi_deps = [libapplegfx_vulkan_dep]
if vulkan_dep.found()
  abi_deps += [vulkan_dep]
endif
abi_layout_old = executable('abi-layout-old', 'abi/layout_old.c', include_directories : [include_dir, include_directories('abi')], build_by_default : true)
abi_layout_new = executable('abi-layout-new', 'abi/layout_new.c', include_directories : [include_dir, include_directories('abi')], build_by_default : true)
test('ABI: sizeof/offsetof/enums identical to the original header (and ext layout pinned)', find_program('sh'),
  args : [files('abi/run_layout_diff.sh'), abi_layout_old, abi_layout_new])
abi_old_unit = executable('abi-old-caller-unit',
  ['abi/abi-old-caller-unit.c', 'abi/old_caller.c'],
  include_directories : abi_incs, dependencies : abi_deps, build_by_default : true)
test('ABI: caller built against the original header gets protocol x86 default; ext rejection / short / long ext', abi_old_unit)

# Every original symbol called for real by a caller built against the ORIGINAL header only (memset descriptor, partly NULL shell callbacks).
abi_orig_unit = executable('abi-orig-symbols-unit',
  ['abi/orig_symbols_unit.c'],
  include_directories : [include_dir, include_directories('abi')], dependencies : abi_deps, build_by_default : true)
test('ABI: all 20 original symbols called by an original-header-only caller (memset descriptor, partly NULL callbacks)', abi_orig_unit)

abi_v2_unit = executable('abi-v2-edge-unit', ['abi/v2_edge_unit.c'],
  include_directories : abi_incs, dependencies : abi_deps, build_by_default : true)
test('ABI: lagfx_device_new_v2 edge cases (NULL desc / errp, guard page after a minimal ext, flags beyond struct_size, longer ext)', abi_v2_unit)

# Device settings chosen through lagfx_device_ext_t (display_command ops 1/2/8, ring_page_shift 14/12/0, protocol_mode, ext lifetime / NULL / short ext). The same source builds against the pre-restore header.
abi_ext_unit = executable('abi-ext-path-unit',
  ['abi/ext-path-unit.c'],
  include_directories : abi_incs, dependencies : abi_deps, build_by_default : true)
test('ABI: settings through the ext reach the dispatchers (display ops, ring shift, protocol mode, ext lifetime, NULL / short ext)', abi_ext_unit)

# Int64 lowering EXECUTION equivalence: each module run as written (shaderInt64), lowered, and lowered with constant folding off; all outputs bit-identical (lavapipe). Exit 77 without a Vulkan device / spirv-as.
if fs.is_file(meson.current_source_dir() / 'spv-lower-int64-exec-equiv-unit.c') and vulkan_dep.found()
  spv_lower_i64_equiv_test = executable('spv-lower-int64-exec-equiv-unit',
    'spv-lower-int64-exec-equiv-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    c_args : ['-D_GNU_SOURCE'],
    dependencies : pipeline_bundle_deps,
    build_by_default : true,
  )
  test('Int64 lowering: original / lowered / lowered-unfolded modules compute the same (unit, lavapipe)', spv_lower_i64_equiv_test, timeout : 600)
endif

# Int64 lowering RENDER equivalence: vertex + fragment pipelines (64-bit dynamic vector / array indices, 64-bit constant struct member indices and array length, 64-bit position math, flat varying)
# drawn with the original, the lowered and the lowered-unfolded modules; read-back images bit-identical, the original also checked against C models (lavapipe). Exit 77 without a device / spirv-as.
if fs.is_file(meson.current_source_dir() / 'spv-lower-int64-render-equiv-unit.c') and vulkan_dep.found()
  spv_lower_i64_render_test = executable('spv-lower-int64-render-equiv-unit',
    'spv-lower-int64-render-equiv-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    c_args : ['-D_GNU_SOURCE'],
    dependencies : pipeline_bundle_deps,
    build_by_default : true,
  )
  test('Int64 lowering: vertex + fragment pipelines render the same image original / lowered / lowered-unfolded (unit, lavapipe)', spv_lower_i64_render_test, timeout : 600)
endif

# Metal pixel format 541 over a '422f' surface (opt-in LAGFX_422F_RGB541=1; ASSUMED semantics: one RGB texture over both planes). CPU conversion vs a textbook reference + 4K timing;
# then the mapped-texture path on lavapipe: env off = refused as before, env on = image equals the reference, refresh on flag 0x01, GPU writes not written back, bad layouts refused.
planar422_rgb541_test = executable('planar422-rgb541-unit',
  'planar422-rgb541-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  link_args : ['-lm'],
  build_by_default : true,
)
test('422f format 541 (RGB over both planes, assumed): row-wise YCbCr->RGB vs textbook BT.601/709, all triples, odd width + padding, 4K timing (CPU)', planar422_rgb541_test, timeout : 120)

# 541 expected values: what the VTMTS kernel (full-range BT.601 on (g, b-.5, r-.5)) makes of a raw (Cr, Y, Cb) sample vs of the opt-in path's RGB, black / white / out-of-range samples per address mode (CPU model, no Metal oracle).
planar422_541_expected_test = executable('planar422-541-expected-unit',
  'planar422-541-expected-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  link_args : ['-lm'],
  build_by_default : true,
)
test('422f format 541: independent expected values (kernel colour math, raw vs materialised sample, sampler edge modes; CPU model)', planar422_541_expected_test, timeout : 60)
# '422f' descriptor plane fields (0x400 slot, Henge's make_iosurface positions) + raw (Cr, Y, Cb) rows; decoder facts only.
surface_422f_planes_test = executable('surface-422f-planes-unit',
  'surface-422f-planes-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  link_args : ['-lm'],
  build_by_default : true,
)
test('422f descriptor plane fields: 0x400 slot, layout from the descriptor vs 256-byte copy, inconsistent fields keep the assumed layout, raw rows', surface_422f_planes_test, timeout : 60)
guest_hash_test = executable('guest-hash-coverage-unit',
  'guest-hash-coverage-unit.c',
  include_directories : [include_dir, internal_include_dir],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('guest surface hash sees every byte (regression for original Henge d3e3659)', guest_hash_test, timeout : 60)
if fs.is_file(meson.current_source_dir() / 'arm64-mapped-541-unit.c') and vulkan_dep.found()
  mp541_test = executable('arm64-mapped-541-unit',
    'arm64-mapped-541-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    link_args : ['-lm'],
    build_by_default : true,
  )
  test('arm64 mapped texture format 541 over 422f: env off refused / env on RGB mirror, refresh, write use, bad layout, 4K (lavapipe, validation)', mp541_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 180)
endif

# Opt-in -13 pipeline retry ladder (LAGFX_PIPE_RETRY=1) with an injected -13 builder on lavapipe.
if fs.is_file(meson.current_source_dir() / 'pipe-retry-unit.c') and vulkan_dep.found()
  pipe_retry_test = executable('pipe-retry-unit',
    'pipe-retry-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('pipeline -13 retry ladder: order, cache, DEVICE_LOST stop, bounds (lavapipe, injected -13)', pipe_retry_test, timeout : 120)
endif

# Retry-ladder cache key (pr_key) separates every desc field that changes the VkPipeline (host lavapipe, injected -13).
if fs.is_file(meson.current_source_dir() / 'pipe-retry-key-lavapipe.c') and vulkan_dep.found()
  pipe_retry_key_test = executable('pipe-retry-key-lavapipe',
    'pipe-retry-key-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('pipeline retry cache key: blend / mask / samples / A2C / vertex layout (lavapipe, injected -13)', pipe_retry_key_test, timeout : 120)
endif

# Metal colour load action -> Vulkan load op (and the DontCare->Load A/B switch).
if fs.is_file(meson.current_source_dir() / 'color-load-op-unit.c') and vulkan_dep.found()
  color_load_op_test = executable('color-load-op-unit',
    'color-load-op-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [vulkan_dep],
    build_by_default : true,
  )
  test('colour load op mapping (Clear/Load unchanged, DontCare->Load only with the switch)', color_load_op_test, timeout : 30)
endif

# Which colour Locations a fragment shader writes (an unwritten attachment gets colorWriteMask 0).
if fs.is_file(meson.current_source_dir() / 'frag-output-mask-unit.c') and vulkan_dep.found()
  frag_output_mask_test = executable('frag-output-mask-unit',
    'frag-output-mask-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('fragment shader colour output mask (captured pass 28 FS writes Location 0 only)', frag_output_mask_test, timeout : 30)
endif

if fs.is_file(meson.current_source_dir() / 'mrt-unwritten-output-lavapipe.c') and vulkan_dep.found()
  mrt_test = executable('mrt-unwritten-output-lavapipe',
    'mrt-unwritten-output-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('two colour attachments: a fragment shader writing only Location 0 leaves attachment 1 untouched (legacy + dynamic rendering, lavapipe)', mrt_test, timeout : 120)
endif

# A fragment function returning [[color(N)]] must write colour attachment N (translated output Location == the AIR "air.render_target" index); S26 pipe 127 / passes 48 + 53. Skips (77) without a device.
if fs.is_file(meson.current_source_dir() / 'air2spv-fragment-output-rt-index-lavapipe.c') and vulkan_dep.found()
  rt_idx_test = executable('air2spv-fragment-output-rt-index-lavapipe',
    'air2spv-fragment-output-rt-index-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('fragment [[color(N)]] output writes attachment N, translated Location == render_target index (lavapipe)', rt_idx_test, timeout : 120)
endif

foreach t : ['attachment-preserve-lavapipe', 'mixed-format-mrt-lavapipe']
  if fs.is_file(meson.current_source_dir() / (t + '.c')) and vulkan_dep.found()
    px_exe = executable(t, t + '.c',
      include_directories : [include_dir, internal_include_dir],
      dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
      build_by_default : true,
    )
    test(t == 'attachment-preserve-lavapipe' ? 'LOAD/STORE preservation, explicit bytes, BGRA8 + RGBA16Float, legacy vs dynamic (lavapipe)' : 'mixed BGRA8 + RGBA16Float MRT, explicit bytes per slot, legacy vs dynamic (lavapipe)', px_exe, timeout : 120)
  endif
endforeach

# Render backend selection policy (auto legacy on a device with dynamic rendering but no local read).
if fs.is_file(meson.current_source_dir() / 'render-backend-select-unit.c') and vulkan_dep.found()
  render_backend_select_test = executable('render-backend-select-unit',
    'render-backend-select-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('render backend selection (auto legacy only with the opt-in and no local read)', render_backend_select_test, timeout : 30)
endif

# Viewport / scissor defaults (unset = whole target; explicit empty is different).
if fs.is_file(meson.current_source_dir() / 'viewport-default-unit.c') and vulkan_dep.found()
  viewport_default_test = executable('viewport-default-unit',
    'viewport-default-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('viewport / scissor defaults (unset = whole render target, explicit empty differs)', viewport_default_test, timeout : 30)
endif

# Offset / partial / oversize / empty viewport + scissor of the metal region: pixels vs a Metal-definition expectation (host lavapipe).
if fs.is_file(meson.current_source_dir() / 'viewport-scissor-pixels-lavapipe.c') and vulkan_dep.found()
  viewport_scissor_pixels_test = executable('viewport-scissor-pixels-lavapipe',
    'viewport-scissor-pixels-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('offset/partial/oversize/empty viewport + scissor pixels vs Metal-definition expectation (lavapipe)', viewport_scissor_pixels_test, timeout : 60)
endif

# Boundary behaviour near a window corner (sampler outside the image per format vs Metal's documented clamp_to_zero / border values; rasteriser ties; scissor across a barrier).
if fs.is_file(meson.current_source_dir() / 'corner-boundary-lavapipe.c') and vulkan_dep.found()
  corner_boundary_test = executable('corner-boundary-lavapipe',
    'corner-boundary-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('corner boundary: sampler outside the image + raster ties + scissor across a barrier vs Metal definition (lavapipe)', corner_boundary_test, timeout : 60)
endif

# Apple GPU reference data (one iPad16,1 / iPadOS 27.3 run, tests/fixtures/metal-ref) vs the same sampler setup on lavapipe through lagfx's decoder: A8/R8/RG8/R16F/RGBA8 x nearest/linear x
# clampToZero + 3 border colours, 650 sample points. Observed-hardware differences are REPORTED (fail only with LAGFX_METALREF_STRICT=1); a documented-class difference fails. The two
# MUTATION rows (A8 view without its swizzle; border colour field forced to 0) run strict and must fail: they show the comparison is sensitive. Not an Adreno result.
if fs.is_file(meson.current_source_dir() / 'metal-ref-sampling-lavapipe.c') and fs.is_dir(meson.current_source_dir() / 'fixtures/metal-ref/a17pro-ipados27.3/stage3') and vulkan_dep.found()
  metal_ref_sampling_test = executable('metal-ref-sampling-lavapipe',
    'metal-ref-sampling-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  metal_ref_fixture = meson.current_source_dir() / 'fixtures/metal-ref/a17pro-ipados27.3'
  test('Apple A17 Pro reference vs lavapipe through lagfx (sampling, address modes, border colours per format; report-only for observed-hardware)', metal_ref_sampling_test,
    args : [metal_ref_fixture], timeout : 60)
  foreach mut : ['1', '2']
    test('Apple reference sampling vs lavapipe MUTATION ' + mut + ' must fail', mut_sh,
      args : [mut_wrap, '-e', 'FAIL .*metal-ref-sampling-lavapipe\\.c:[0-9]+: (documented-class|STRICT: observed-hardware) case .* differs from the host', '--', metal_ref_sampling_test, metal_ref_fixture], env : ['LAGFX_TEST_MUTATION=' + mut], should_fail : true, timeout : 60)
  endforeach
endif

# Apple A17 Pro reference data vs lagfx's own code on lavapipe, the other categories (docs/metal-fixtures-product-path-comparison-2026-12.md): framebuffer fetch, texture views / reads, blend, clear and
# load/store, ring + coverage (viewport / scissor). Each runs THROUGH lagfx's ARM64 executor / decoders (what is real and what is a stand-in is in each file's header). Documented-class differences
# fail, observed-hardware differences are reported (fail only with LAGFX_METALREF_STRICT=1), undefined cases are never compared. Not an Android / Adreno result.
if fs.is_dir(meson.current_source_dir() / 'fixtures/metal-ref/a17pro-ipados27.3/stage3') and vulkan_dep.found()
  metal_ref_fixture2 = meson.current_source_dir() / 'fixtures/metal-ref/a17pro-ipados27.3'
  foreach mr : ['fbfetch', 'views', 'blend', 'clearls', 'ringcover']
    if fs.is_file(meson.current_source_dir() / 'metal-ref-' + mr + '-lavapipe.c')
      mr_exe = executable('metal-ref-' + mr + '-lavapipe', 'metal-ref-' + mr + '-lavapipe.c',
        include_directories : [include_dir, internal_include_dir],
        dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
        build_by_default : true)
      test('Apple A17 Pro reference vs lagfx executor on lavapipe, ' + mr, mr_exe, args : [metal_ref_fixture2], timeout : 120)
      test('Apple ' + mr + ' reference vs lagfx executor MUTATION 1 must fail', mut_sh, args : [mut_wrap, '-e', 'FAIL .*metal-ref-common\\.h:[0-9]+: (documented-class|STRICT: observed-hardware) case .* differs', '-e', 'FAIL metal-ref-' + mr + '-lavapipe \\([0-9]+ failures?\\)', '--', mr_exe, metal_ref_fixture2], env : ['LAGFX_TEST_MUTATION=1'], should_fail : true, timeout : 120)
      if mr == 'fbfetch'
        # KNOWN DIFFERENCE (docs/metal-fixtures-product-path-comparison-2026-12.md): on a render backend without rasterization order lagfx splits a fetch draw into per-primitive sub-draws and
        # gl_PrimitiveID restarts in each (arm64_exec_run.c fbf_draw_split, constraint comment above fbf_split_plan), so fbfetch-prims-primitive-id differs from Apple. NOTE: the PRODUCT path no longer
        # does this silently: fbf_split_plan REFUSES a split for a pipeline whose fragment shader decorates BuiltIn PrimitiveId (src.fs_primitive_id, set by the real pipeline resolver in arm64_pipeline.c).
        # This test's own stand-in resolver (fb_resolver in metal-ref-fbfetch-lavapipe.c) builds the pipeline source without setting fs_primitive_id, so it still reaches the split and the
        # documented difference: the row guards a stand-in-only difference. should_fail via mutation-expect.sh: expected only with the primitive-id mismatch message; an unexpected pass means the difference
        # is gone (or the stand-in now takes the refusal) and the row must be converted to a positive 'refused' check.
        test('Apple fbfetch reference vs lagfx executor, LEGACY render pass (forced) KNOWN DIFFERENCE fbfetch-prims-primitive-id', mut_sh,
          args : [mut_wrap, '-e', 'documented-class case fbfetch-prims-primitive-id differs between lagfx', '-e', 'FAIL metal-ref-fbfetch-lavapipe \\(1 failures?\\)', '--', mr_exe, metal_ref_fixture2],
          env : ['LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'], should_fail : true, timeout : 120)
      endif
    endif
  endforeach
endif

# PROTOTYPE of the real-AIR-translation comparison path (docs/air-translation-path-comparison-plan-2026-12.md): the load/store block draw of the Apple fixtures through the REAL
# lagfx_a64_pipeline_resolve with hand-written AIR (tests/fixtures/metalref-air) and one Apple-compiled fragment, next to the SPIR-V stand-in; plus the integer fb-fetch translator gap check.
if fs.is_file(meson.current_source_dir() / 'metal-ref-airpath-lavapipe.c') and fs.is_dir(meson.current_source_dir() / 'fixtures/metal-ref/a17pro-ipados27.3/stage3') and vulkan_dep.found()
  mr_air_exe = executable('metal-ref-airpath-lavapipe', 'metal-ref-airpath-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true)
  test('Apple A17 Pro reference vs real AIR translation path on lavapipe, airpath (prototype)', mr_air_exe, args : [meson.current_source_dir() / 'fixtures/metal-ref/a17pro-ipados27.3'], timeout : 120)
  test('Apple airpath reference vs real AIR translation path MUTATION 1 must fail', mut_sh, args : [mut_wrap, '-e', 'FAIL .*metal-ref-common\\.h:[0-9]+: (documented-class|STRICT: observed-hardware) case .* differs', '-e', 'FAIL metal-ref-airpath-lavapipe \\([0-9]+ failures?\\)', '--', mr_air_exe, meson.current_source_dir() / 'fixtures/metal-ref/a17pro-ipados27.3'], env : ['LAGFX_TEST_MUTATION=1'], should_fail : true, timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'auto-legacy-select-unit.c') and vulkan_dep.found()
  auto_legacy_select_test = executable('auto-legacy-select-unit', 'auto-legacy-select-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep], build_by_default : true)
  test('auto legacy selection on a device without local read (lavapipe)', auto_legacy_select_test, timeout : 60)
endif

# A compute dispatch's storage-image write to a mapped surface the wire list did not flag: lagfx_a64_res_tex_written -> owed -> display swap (lavapipe).
if fs.is_file(meson.current_source_dir() / 'compute-surface-visibility-unit.c') and vulkan_dep.found()
  csv_test = executable('compute-surface-visibility-unit',
    'compute-surface-visibility-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('compute-written mapped surface becomes owed and reaches the guest (lavapipe)', csv_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# Display swap (op 0x08) through the dispatcher, =swap write-back: guest memory vs the swap stamp, and a swap after the surface's last object was removed (lavapipe).
if fs.is_file(meson.current_source_dir() / 'swap-stamp-order-unit.c') and vulkan_dep.found()
  sso_test = executable('swap-stamp-order-unit',
    'swap-stamp-order-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('display swap: frame in the guest pages before the swap stamp (lavapipe)', sso_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

if fs.is_file(meson.current_source_dir() / 'air-compute-kernel-unit.c') and vulkan_dep.found()
  air_compute_kernel_test = executable('air-compute-kernel-unit', 'air-compute-kernel-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'], build_by_default : true)
  test('real S23 compute kernel translates and builds a pipeline (lavapipe)', air_compute_kernel_test, workdir : meson.current_source_dir() / '..')
endif

if fs.is_file(meson.current_source_dir() / 'legacy-fetch-accuracy-unit.c') and vulkan_dep.found()
  legacy_fetch_accuracy_test = executable('legacy-fetch-accuracy-unit', 'legacy-fetch-accuracy-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : pipeline_bundle_deps, build_by_default : true)
  test('legacy render pass framebuffer fetch pixel accuracy vs CPU (lavapipe + validation)', legacy_fetch_accuracy_test,
       env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'], timeout : 120)
endif

# In-run PSO suspect bookkeeping (pure logic, no Vulkan): set semantics + the PENDING-only decision.
pso_quar_test = executable('pso-quarantine-unit', 'pso-quarantine-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  build_by_default : true)
test('in-run PSO suspect set and decision (unit)', pso_quar_test)

# Acyclic multi-block AIR functions: straight OpSelectionMerge chain, no OpLoop/OpSwitch/65536 guard; LAGFX_DISPATCH_ACYCLIC=0 keeps the loop form for A/B.
air_cfg_structurize_test = executable('air-cfg-structurize-unit',
  'air-cfg-structurize-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : pipeline_bundle_deps,
  c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
  build_by_default : true,
)
test('air2spv acyclic CFG structurize (unit)', air_cfg_structurize_test,
  workdir : meson.current_source_dir() / '..')

# The REAL S23 compute kernel (VTMTSComputeFunction) executed through the ARM64 compute segment executor on lavapipe, output compared with a CPU reference (see the file header for what is / is not proven).
if fs.is_file(meson.current_source_dir() / 'arm64-compute-real-kernel-unit.c') and vulkan_dep.found()
  compute_real_a64_test = executable('arm64-compute-real-kernel-unit',
    'arm64-compute-real-kernel-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 real S23 compute kernel executed through the segment executor (lavapipe, CPU reference)', compute_real_a64_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# The REAL VTMTSComputeFunction through the RGBA32Uint 4:1 view of a BGRA8 mapped surface (margin outside the extents untouched, with / without a sampler table), CPU model, lavapipe.
if fs.is_file(meson.current_source_dir() / 'arm64-compute-vtmts-margin-unit.c') and vulkan_dep.found()
  compute_vtmts_margin_test = executable('arm64-compute-vtmts-margin-unit',
    'arm64-compute-vtmts-margin-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 real VTMTS kernel through the mapped BGRA8 view: margin untouched (lavapipe, CPU model)', compute_vtmts_margin_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# Independent expected values for the REAL VTMTSComputeFunction's out-of-range samples per sampler address mode (default / clamp_to_edge / repeat / clamp_to_zero / border colours) and the cbuf-0 affine layout (CPU model, lavapipe; no behaviour change).
if fs.is_file(meson.current_source_dir() / 'arm64-compute-vtmts-sampler-edge-unit.c') and vulkan_dep.found()
  compute_vtmts_sampler_edge_test = executable('arm64-compute-vtmts-sampler-edge-unit',
    'arm64-compute-vtmts-sampler-edge-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 real VTMTS kernel out-of-range samples per sampler address mode + cbuf-0 affine layout (lavapipe, CPU model)', compute_vtmts_sampler_edge_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# The REAL VTMTSComputeFunction's YCbCr -> RGB colour math over a (Y, Cb, Cr) grid against an independent BT.601 full-range model, tolerance +-1 (lavapipe, CPU model, not Apple GPU evidence).
if fs.is_file(meson.current_source_dir() / 'arm64-compute-vtmts-ycbcr-grid-unit.c') and vulkan_dep.found()
  compute_vtmts_ycbcr_grid_test = executable('arm64-compute-vtmts-ycbcr-grid-unit',
    'arm64-compute-vtmts-ycbcr-grid-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 real VTMTS kernel YCbCr to RGB grid vs independent BT.601 model, +-1 (lavapipe, CPU model)', compute_vtmts_ycbcr_grid_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

# Replay of two recorded compute dispatches of a real device run (needs LAGFX_REPLAY_CCAP_DIR; skipped otherwise). Diagnostic, prints the comparison with the capture's post snapshot.
if fs.is_file(meson.current_source_dir() / 'arm64-compute-ccap-replay-unit.c') and vulkan_dep.found()
  compute_ccap_replay_test = executable('arm64-compute-ccap-replay-unit',
    'arm64-compute-ccap-replay-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('compute capture replay (needs LAGFX_REPLAY_CCAP_DIR, else skipped)', compute_ccap_replay_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

if fs.is_file(meson.current_source_dir() / 'arm64-compute-vtmts-541-e2e-unit.c') and vulkan_dep.found()
  compute_vtmts_541_e2e_test = executable('arm64-compute-vtmts-541-e2e-unit',
    'arm64-compute-vtmts-541-e2e-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('541 raw (LAGFX_422F_RGB541=raw) -> real VTMTS kernel: direct and via an intermediate, black/white/colours, CbCr order; mode OFF skips (lavapipe)', compute_vtmts_541_e2e_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

if fs.is_file(meson.current_source_dir() / 'arm64-compute-intread-uintview-unit.c') and vulkan_dep.found()
  compute_intread_uintview_test = executable('arm64-compute-intread-uintview-unit',
    'arm64-compute-intread-uintview-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('real integer VTMTS consumer (texture2d<uint, read>) over a Metal-53 BGRA8 surface: R32_UINT view (LAGFX_FMT53_UINTVIEW=1) runs without validation messages (lavapipe)', compute_intread_uintview_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif


if fs.is_file(meson.current_source_dir() / 'arm64-fmt53-auto-unit.c') and vulkan_dep.found()
  fmt53_auto_test = executable('arm64-fmt53-auto-unit',
    'arm64-fmt53-auto-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('LAGFX_FMT53_UINTVIEW=auto: view chosen by the shader image class, per-reason refusals, forced / off unchanged, real float kernel (lavapipe, validation)', fmt53_auto_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

if fs.is_file(meson.current_source_dir() / 'arm64-compute-kcache-refreuse-unit.c') and vulkan_dep.found()
  compute_kcache_refreuse_test = executable('arm64-compute-kcache-refreuse-unit',
    'arm64-compute-kcache-refreuse-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('compute kernel cache vs guest ref reuse: reproduces the stale (task, ref) kernel (lavapipe)', compute_kcache_refreuse_test, timeout : 300, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
endif

# Compute dispatch capture + kernel skip diagnostic on the REAL VTMTSComputeFunction (off-invariance, record round trip, budgets, skip counters, COMPUTE=0, 541 marker).
if fs.is_file(meson.current_source_dir() / 'arm64-compute-ccap-unit.c') and vulkan_dep.found()
  compute_ccap_test = executable('arm64-compute-ccap-unit',
    'arm64-compute-ccap-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE) + LAGFX_ARM64_COMPUTE_SKIP_KERNEL on the real VTMTS kernel (lavapipe)', compute_ccap_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# Struct buffer args with non-zero / dynamic first GEP index + <N x i32> shufflevector (buffer stores, integer texture writes): translated, executed on lavapipe, every element vs a CPU reference. Skips (77) without a device.
if fs.is_file(meson.current_source_dir() / 'air-gep-int-lavapipe-unit.c') and vulkan_dep.found()
  air_gep_int_test = executable('air-gep-int-lavapipe-unit',
    'air-gep-int-lavapipe-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"', '-D_GNU_SOURCE'],
    build_by_default : true,
  )
  test('air2spv struct-buffer GEP first index + int shufflevector vs CPU (lavapipe)', air_gep_int_test,
    workdir : meson.current_source_dir() / '..', timeout : 120)
endif

# The REAL S23 compute kernel with NON-UNIFORM source textures and the tag-204 runtime sampler table applied (coordinate mode, filter, address mode), every output texel compared with a CPU reference derived from the kernel AIR.
if fs.is_file(meson.current_source_dir() / 'arm64-compute-real-kernel-sampler-unit.c') and vulkan_dep.found()
  compute_real_samp_a64_test = executable('arm64-compute-real-kernel-sampler-unit',
    'arm64-compute-real-kernel-sampler-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 real S23 compute kernel, non-uniform textures + sampler table (lavapipe, CPU reference)', compute_real_samp_a64_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

# The REAL Apple Blit*_A8 compute kernels (default.metallib) through the guest -> executor -> resolver -> AIR translation -> lavapipe path, every pixel vs a C model derived from the kernel AIR (model-derived, NOT an Apple GPU measurement).
if fs.is_file(meson.current_source_dir() / 'arm64-blit-a8-pixels-lavapipe.c') and vulkan_dep.found()
  blit_a8_pixels_test = executable('arm64-blit-a8-pixels-lavapipe',
    'arm64-blit-a8-pixels-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('real Apple Blit*_A8 kernels, executor path on lavapipe vs AIR-derived C model', blit_a8_pixels_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
  test('real Apple Blit*_A8 kernels pixel model MUTATION 1 must fail', mut_sh, args : [mut_wrap, '-e', 'FAIL: at least one case differs from the AIR-derived C model', '--', blit_a8_pixels_test], env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_TEST_MUTATION=1'], should_fail : true, timeout : 300)
endif

# Memory visibility / ordering between GPU command classes inside ONE exec: Compute -> Render, Render -> Compute, Compute -> Compute (buffers and textures), lavapipe vs CPU references, each with a negative control. NOT a proof of GPU visibility on a hardware GPU (lavapipe is a CPU).
if fs.is_file(meson.current_source_dir() / 'arm64-compute-sync-lavapipe.c') and vulkan_dep.found()
  compute_sync_a64_test = executable('arm64-compute-sync-lavapipe',
    'arm64-compute-sync-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('arm64 compute / render / compute ordering inside one exec (lavapipe, CPU reference)', compute_sync_a64_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT'], timeout : 120)   # synchronization validation: hazards between the recorded compute / render commands fail the test (lavapipe itself cannot show them)
endif

# Render -> Compute -> Render -> guest write-back in ONE exec, and stamp-after-write-back order (lavapipe, CPU reference; not Adreno).
if fs.is_file(meson.current_source_dir() / 'sync-r2c2r-lavapipe.c') and vulkan_dep.found()
  r2c2r_test = executable('sync-r2c2r-lavapipe',
    'sync-r2c2r-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('render -> compute -> render -> write-back, stamp order (lavapipe, CPU reference)', r2c2r_test, env : ['LAGFX_VK_VALIDATION=1', 'VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT'], timeout : 120)
endif

# UChar4 -> float vertex input on a device without R8G8B8A8_USCALED: UINT attribute + vertex SPIR-V rewrite (OpConvertUToF), native vs fallback vs CPU reference on lavapipe.
if fs.is_file(meson.current_source_dir() / 'vtx-uscaled-fallback-lavapipe.c') and vulkan_dep.found()
  vtx_uscaled_fb_test = executable('vtx-uscaled-fallback-lavapipe',
    'vtx-uscaled-fallback-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('vertex UChar4 -> float without USCALED: shader-side conversion vs native vs CPU (lavapipe)', vtx_uscaled_fb_test, timeout : 120)
endif

# The 4cd952bb stroke pipelines (Adreno 840 run): real shaders, LINE_LIST, Float2 + Half4 at stride 16, guest blend into RGBA16F, vs an independent CPU model (lavapipe).
if fs.is_file(meson.current_source_dir() / 'stroke-line-stride-lavapipe.c') and vulkan_dep.found()
  stroke_line_stride_test = executable('stroke-line-stride-lavapipe',
    'stroke-line-stride-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('stroke pipelines 4cd952bb: line list, Float2+Half4 stride 16, RGBA16F, real shaders vs CPU model (lavapipe)', stroke_line_stride_test, timeout : 120)
endif

# Full Metal MTLVertexFormat -> Vulkan table, integer-by-float class adaptation, explicit refusals (pure, no device).
if fs.is_file(meson.current_source_dir() / 'vertex-format-table-unit.c') and vulkan_dep.found()
  vtx_table_test = executable('vertex-format-table-unit',
    'vertex-format-table-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('vertex: every Metal vertex format -> Vulkan, integer-by-float adaptation and refusals', vtx_table_test)
endif

# ARM64 blit commands 300 / 301 / 302 / 303 / 306 / 319: the dispatcher's OLD logic (copied verbatim into the test) vs the generic recorders reached through src/protocol/arm64_blit_glue.c, recorded
# on independent state, executed on lavapipe, accept / refuse and every destination byte compared; explicit supersets (depth/stencil, copy-compatible formats, compressed blocks). Host-verified only.
if fs.is_file(meson.current_source_dir() / 'arm64-blit-glue-equiv-unit.c') and vulkan_dep.found()
  blit_glue_equiv_test = executable('arm64-blit-glue-equiv-unit',
    'arm64-blit-glue-equiv-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 blit glue: old vs new recorders for tags 300/301/302/303/306/319 (unit, lavapipe + validation)', blit_glue_equiv_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# LAGFX_SYNC_PLANNER: the same render -> compute -> blit -> host stream in the old (ALL_COMMANDS after every blit command) and the planner mode, identical bytes, zero validation errors with the
# Khronos layer's synchronization validation, a negative control, random hazard sequences vs a CPU model. Host-verified only; the default stays off until a device run.
if fs.is_file(meson.current_source_dir() / 'blit-sync-planner-unit.c') and vulkan_dep.found()
  blit_sync_planner_test = executable('blit-sync-planner-unit',
    'blit-sync-planner-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('blit sync planner: conservative vs planner barriers, identical bytes, zero validation errors (unit, lavapipe + validation + sync validation)', blit_sync_planner_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# CPU-reference oracle for the air.* / llvm.* probes whose matrix status was only "validity + smoke": boundary operands from fixtures/oracle/, results compared with C references
# (ULP tolerances stated in the test header). Skips (77) without a Vulkan device.
if fs.is_file(meson.current_source_dir() / 'air2spv-oracle-lavapipe.c') and vulkan_dep.found()
  air2spv_oracle_vk_test = executable('air2spv-oracle-lavapipe',
    'air2spv-oracle-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv oracle: boundary operands vs CPU reference on lavapipe', air2spv_oracle_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# Independent expected-value test of air.atan2 / asinh / acosh / atanh / mix / dot (plain, fast_, precise_; f32 / f16; scalar / vector) on lavapipe, libm double references (docs/air-math-extra-2026-12.md).
if fs.is_file(meson.current_source_dir() / 'air2spv-mathx-lavapipe.c') and vulkan_dep.found()
  air2spv_mathx_vk_test = executable('air2spv-mathx-lavapipe',
    'air2spv-mathx-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv math extras (atan2 / asinh / acosh / atanh / mix / dot) vs libm references on lavapipe', air2spv_mathx_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# Fragment built-in inputs of the MSAA / face / point AIR tags (point_coord checked; front_facing / sample_id / sample_mask pinned as known gaps).
if fs.is_file(meson.current_source_dir() / 'air2spv-msaa-builtins-unit.c')
  air2spv_msaa_bi_test = executable('air2spv-msaa-builtins-unit',
    'air2spv-msaa-builtins-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv MSAA / point / face built-in inputs (unit)', air2spv_msaa_bi_test,
    workdir : meson.current_source_dir() / '..')
endif

# Rendered behaviour of [[front_facing]] (winding x frontFace x cull mode) and [[sample_id]] (4x MSAA resolve of per-sample ids) on lavapipe.
if fs.is_file(meson.current_source_dir() / 'air2spv-face-sample-lavapipe.c') and vulkan_dep.found()
  air2spv_face_sample_test = executable('air2spv-face-sample-lavapipe',
    'air2spv-face-sample-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, meson.get_compiler('c').find_library('m', required : false)],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv front_facing / sample_id rendered on lavapipe', air2spv_face_sample_test,
    workdir : meson.current_source_dir() / '..')
endif

# Per-callee reach of unlowered non-void air.* calls (LAGFX_LOG_UNLOWERED=1 summary line); default output unchanged.
if fs.is_file(meson.current_source_dir() / 'air2spv-unlowered-reach-unit.c')
  air2spv_unl_reach_test = executable('air2spv-unlowered-reach-unit',
    'air2spv-unlowered-reach-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv unlowered-call reach diagnostic (unit)', air2spv_unl_reach_test,
    workdir : meson.current_source_dir() / '..')
endif

# Colour-attachment descriptor decode (offset-table grammar): the six real PSO descriptors the strict decoder missed; legacy decoder embedded as a reference.
pipeline_color_decode_test = executable('pipeline-color-decode-unit',
  'pipeline-color-decode-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('pipeline colour attachment decode (unit)', pipeline_color_decode_test)

# Colour-attachment anchor accepts every colour-renderable MTLPixelFormat (real S26 descriptors, one-variable format sweep).
arm64_color_att_formats_test = executable('arm64-color-att-formats-unit',
  'arm64-color-att-formats-unit.c',
  include_directories : [include_dir, internal_include_dir, include_directories('../src')],
  dependencies : [libapplegfx_vulkan_dep],
  build_by_default : true,
)
test('arm64 colour attachment anchor: all colour pixel formats (unit)', arm64_color_att_formats_test)

# Per-attachment write mask + blend, real draw: the S26 PSO 6_13 condition (RT0 BGRA8 mask 0, RT1 RGBA16F mask 0, RT2 R32F mask R + ONE/ONE blend) and a 4-attachment variant, pre-fix variants as mutation check.
if fs.is_file(meson.current_source_dir() / 'pipeline-mrt-blend-lavapipe.c') and vulkan_dep.found()
  pipeline_mrt_blend_test = executable('pipeline-mrt-blend-lavapipe',
    'pipeline-mrt-blend-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('MRT per-attachment write mask + blend pixel check, PSO 6_13 condition (lavapipe)', pipeline_mrt_blend_test, timeout : 120)
endif

# Track E: D2 (mapped render target write-back visibility per documented mode, expected 0xFF336699) + D3 (identical 12-byte entry re-registration vs changed entry vs 0x25); oracle mutants inside. Host/lavapipe only.
if fs.is_file(meson.current_source_dir() / 'sync-mapped-wb-lavapipe.c') and vulkan_dep.found()
  sync_mapped_wb_test = executable('sync-mapped-wb-lavapipe',
    'sync-mapped-wb-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('sync mapped write-back visibility + identical-entry re-registration (lavapipe)', sync_mapped_wb_test, timeout : 120)
endif

# Track B: END-TO-END PSO 6_13 through the real pipeline_for / blend_for_formats (arm64_exec_run.c) via the arm64-exec-run-unit.c harness; mutations M1/M2, independentBlend=0, fmtcap-injected blend_off_format. Host/lavapipe only.
if fs.is_file(meson.current_source_dir() / 'pipeline-e2e-pso613-lavapipe.c') and vulkan_dep.found()
  pipeline_e2e_pso613_test = executable('pipeline-e2e-pso613-lavapipe',
    'pipeline-e2e-pso613-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('pipeline e2e PSO 6_13 via pipeline_for (lavapipe)', pipeline_e2e_pso613_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# Independent CPU reference for the PRODUCT-table specialised A2Xghfc modules d5 / d6 / d8 (src/protocol/spec_fs_data.c), lavapipe only; BGRA8+RGBA16F (PSO40 shape) and RGBA16F x2 (PSO38 shape).
if fs.is_file(meson.current_source_dir() / 'air-ref-pixels-spec-lavapipe.c') and vulkan_dep.found()
  arps_srcs = ['air-ref-pixels-spec-lavapipe.c', '../src/protocol/spec_fs.c', '../src/protocol/spec_fs_data.c']
  arps_test = executable('air-ref-pixels-spec-lavapipe', arps_srcs,
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [vulkan_dep, cc.find_library('m', required : false)],
    build_by_default : true,
  )
  test('product-table specialised A2Xghfc d5/d6/d8 vs independent CPU reference (BGRA8+RGBA16F, lavapipe)', arps_test, timeout : 120)
  arpsf_test = executable('air-ref-pixels-spec-rgba16f-lavapipe', arps_srcs,
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [vulkan_dep, cc.find_library('m', required : false)],
    c_args : ['-DRT0_FLOAT'],
    build_by_default : true,
  )
  test('product-table specialised A2Xghfc d5/d6/d8 vs independent CPU reference (RGBA16F x2, PSO38 shape, lavapipe)', arpsf_test, timeout : 120)
endif

# Independent CPU reference for the PRODUCT-table modules u3 / u1 / u8 / u4 / d32 (companion of the d5/d6/d8 test above), lavapipe only. The should_fail rows are test-sensitivity
# mutations of the REFERENCE (each must make the comparison FAIL; MUT_NO_SAT only shows in RGBA16F because UNORM8 clamps by itself).
if fs.is_file(meson.current_source_dir() / 'air-ref-pixels-spec2-lavapipe.c') and vulkan_dep.found()
  arps2_srcs = ['air-ref-pixels-spec2-lavapipe.c', '../src/protocol/spec_fs.c', '../src/protocol/spec_fs_data.c']
  arps2_inc = [include_dir, internal_include_dir, include_directories('../src')]
  arps2_dep = [vulkan_dep, cc.find_library('m', required : false)]
  test('product-table specialised A2Xghfc u3/u1/u8/u4/d32 vs independent CPU reference (BGRA8+RGBA16F, lavapipe)',
    executable('air-ref-pixels-spec2-lavapipe', arps2_srcs, include_directories : arps2_inc, dependencies : arps2_dep, build_by_default : true), timeout : 120)
  test('product-table specialised A2Xghfc u3/u1/u8/u4/d32 vs independent CPU reference (RGBA16F x2, PSO38 shape, lavapipe)',
    executable('air-ref-pixels-spec2-rgba16f-lavapipe', arps2_srcs, include_directories : arps2_inc, dependencies : arps2_dep, c_args : ['-DRT0_FLOAT'], build_by_default : true), timeout : 120)
  foreach mut : ['MUT_IGNORE_PREVIOUS', 'MUT_U1_NOSPLAT', 'MUT_U8_NOCLAMP', 'MUT_U3_NOVCOL', 'MUT_U4_SWAP', 'MUT_U4_NOFW', 'MUT_D32_NOSQ', 'MUT_D32_NOSWZ']
    test('mutation ' + mut + ': u3/u1/u8/u4/d32 reference must FAIL (BGRA8, lavapipe)',
      mut_sh, args : [mut_wrap, '-e', 'air-ref-pixels-spec TOTAL: [0-9]+ channel compares, [1-9][0-9]* mismatches', '--',
        executable('air-ref-pixels-spec2-' + mut.to_lower(), arps2_srcs, include_directories : arps2_inc, dependencies : arps2_dep, c_args : ['-D' + mut], build_by_default : true)],
      should_fail : true, timeout : 120)
  endforeach
  test('mutation MUT_NO_SAT: u3/u1/u8/u4/d32 reference must FAIL (RGBA16F x2, lavapipe)',
    mut_sh, args : [mut_wrap, '-e', 'air-ref-pixels-spec TOTAL: [0-9]+ channel compares, [1-9][0-9]* mismatches', '--',
      executable('air-ref-pixels-spec2-mut_no_sat', arps2_srcs, include_directories : arps2_inc, dependencies : arps2_dep, c_args : ['-DRT0_FLOAT', '-DMUT_NO_SAT'], build_by_default : true)],
    should_fail : true, timeout : 120)
endif

# GEP-of-GEP chains (the first index of a GEP on a GEP result was dropped): SPIR-V level (fixtures: fixtures/gen-gep-chain-fixtures.py) + lavapipe execution. Unit: mutation 1 only; lavapipe: mutations 1..3. All MUST fail through their intended check.
if fs.is_file(meson.current_source_dir() / 'air2spv-gep-chain-unit.c')
  air2spv_gep_chain_test = executable('air2spv-gep-chain-unit',
    'air2spv-gep-chain-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv gep chains (unit)', air2spv_gep_chain_test, workdir : meson.current_source_dir() / '..')
  test('air2spv gep chains: REAL A2Xghfc (needs env LAGFX_UBER_AIR, else SKIP)', air2spv_gep_chain_test, args : ['real'], workdir : meson.current_source_dir() / '..')
  foreach mut : ['1']
    test('air2spv gep chains (unit) MUTATION ' + mut + ' must fail', mut_sh,
      args : [mut_wrap, '-e', 'FAIL: gep_chain_[a-z0-9]+\\.air\\.bc translate', '--', air2spv_gep_chain_test],
      env : ['LAGFX_TEST_MUTATION=' + mut], should_fail : true, workdir : meson.current_source_dir() / '..')
  endforeach
endif

if fs.is_file(meson.current_source_dir() / 'air2spv-gep-chain-lavapipe.c') and vulkan_dep.found()
  air2spv_gep_chain_vk_test = executable('air2spv-gep-chain-lavapipe',
    'air2spv-gep-chain-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv gep chains on lavapipe', air2spv_gep_chain_vk_test, workdir : meson.current_source_dir() / '..')
  # 1: translation of the first fixture is refused (translate failed); 2 / 3: the folded offset is wrong, detected by the value comparison (3 additionally overruns the buffer into the guard region).
  gep_vk_expect = {
    '1' : 'FAIL .*air2spv-gep-chain-lavapipe\\.c:[0-9]+: gep_chain_[a-z0-9]+\\.air\\.bc: translate',
    '2' : 'FAIL .*air2spv-gep-chain-lavapipe\\.c:[0-9]+: gg: [0-9]+ of 256 values wrong',
    '3' : 'FAIL .*air2spv-gep-chain-lavapipe\\.c:[0-9]+: gg: [0-9]+ of 256 values wrong',
  }
  foreach mut, pat : gep_vk_expect
    test('air2spv gep chains on lavapipe MUTATION ' + mut + ' must fail', mut_sh,
      args : [mut_wrap, '-e', pat, '--', air2spv_gep_chain_vk_test],
      env : ['LAGFX_TEST_MUTATION=' + mut], should_fail : true, workdir : meson.current_source_dir() / '..')
  endforeach
endif

# Staging-buffer memory type: HOST_CACHED preferred (property tables copied from the real system-driver and Turnip logs). Mutation 1 (old first-match rule) MUST fail.
if fs.is_file(meson.current_source_dir() / 'staging-memtype-unit.c')
  staging_memtype_test = executable('staging-memtype-unit',
    'staging-memtype-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep] + (vulkan_dep.found() ? [vulkan_dep] : []),
    build_by_default : true,
  )
  test('staging memory type prefers HOST_CACHED (unit)', staging_memtype_test)
  test('staging memory type MUTATION 1 must fail', mut_sh, args : [mut_wrap, '-e', 'FAIL .*staging-memtype-unit\\.c:[0-9]+: Turnip staging type 0', '--', staging_memtype_test], env : ['LAGFX_TEST_MUTATION=1'], should_fail : true)
endif

# ARM64 buffer mirror freshness: listed / unlisted guest buffers rewritten between execs, re-created objects, CPU write right before an exec (lavapipe).
if fs.is_file(meson.current_source_dir() / 'arm64-buffer-mirror-unit.c') and vulkan_dep.found()
  bufmirror_test = executable('arm64-buffer-mirror-unit',
    'arm64-buffer-mirror-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('arm64 buffer mirror freshness across execs (unit, lavapipe)', bufmirror_test, timeout : 120)
endif

# macOS 14 object-table fallback: 0x38 without 0x44 reads the object list at task offset 0x4000 when first needed; macOS 15 (0x44) and a late 0x44 are unchanged (lavapipe).
if fs.is_file(meson.current_source_dir() / 'arm64-old-driver-lists-unit.c') and vulkan_dep.found()
  old_driver_lists_test = executable('arm64-old-driver-lists-unit',
    'arm64-old-driver-lists-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('arm64 macOS 14 object table fallback at 0x4000 (unit, lavapipe)', old_driver_lists_test, timeout : 120)
endif

# Draw accounting ledger: deferred-then-rerun-ok vs finally-lost draws per pipeline key with reason (pure unit, no GPU).
if fs.is_file(meson.current_source_dir() / 'pipe-draw-acct-unit.c')
  pipe_draw_acct_test = executable('pipe-draw-acct-unit',
    'pipe-draw-acct-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep],
    build_by_default : true,
  )
  test('draw accounting ledger - deferred re-run ok versus lost per pipeline key (unit)', pipe_draw_acct_test)
endif

# A2Xghfc -13 host report: SPIR-V construct walker, spirv-val, state combinations and the -13 matrix on the real module (lavapipe). Not a device result.
if fs.is_file(meson.current_source_dir() / 'pipe-a2x-state-lavapipe.c') and vulkan_dep.found()
  pipe_a2x_state_test = executable('pipe-a2x-state-lavapipe',
    'pipe-a2x-state-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DSRCDIR="' + meson.project_source_root() + '"', '-D_GNU_SOURCE'],
    build_by_default : true,
  )
  test('A2Xghfc -13 host report - constructs, spirv-val, state combinations, matrix (lavapipe)', pipe_a2x_state_test, timeout : 600)
endif

# Persistent pipeline cache: driver blob header == physical-device identity, one wrong header field at a time is rejected before the driver, host cannot measure a compile-time gain (lavapipe).
if fs.is_file(meson.current_source_dir() / 'pipe-cache-header-lavapipe.c') and vulkan_dep.found()
  pipe_cache_header_test = executable('pipe-cache-header-lavapipe',
    'pipe-cache-header-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('pipeline cache blob header identity edge cases (lavapipe)', pipe_cache_header_test, timeout : 120)
endif

# Cursor path against a mocked Vulkan (no loader, no GPU): include-style test, src/vulkan/cursor.c is compiled into it. Covers fault injection on map / flush / submit / wait / idle, layout recovery and the device-lost latch.
if vulkan_dep.found() and fs.is_file(meson.current_source_dir() / 'android-cursor-mock.c')
  cursor_mock_test = executable('android-cursor-mock',
    'android-cursor-mock.c',
    include_directories : [include_dir, include_directories('../src')],
    dependencies : [vulkan_dep],
    c_args : ['-DLAGFX_HAVE_VULKAN=1'],
    build_by_default : true,
  )
  test('android cursor mock', cursor_mock_test)
endif

# display.c frame preservation under injected submit faults (real clear/overlay paths with a visible cursor; lavapipe).
if fs.is_file(meson.current_source_dir() / 'display-cursor-fault-unit.c') and vulkan_dep.found()
  display_cursor_fault_test = executable('display-cursor-fault-unit',
    'display-cursor-fault-unit.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('display frame under injected submit faults (clear / overlay, cursor visible) (unit, lavapipe)', display_cursor_fault_test)
endif

# Heap texture size / alignment for information tags 451 / 469: descriptor decoders, formula, lavapipe memory requirements.
if fs.is_file(meson.current_source_dir() / 'heap-tex-size-unit.c') and vulkan_dep.found()
  heap_tex_size_test = executable('heap-tex-size-unit',
    'heap-tex-size-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('heap texture size and alignment (unit, lavapipe)', heap_tex_size_test, timeout : 60)
endif

# END-TO-END host test of the runtime-specialization glue (real lagfx_a64_pipeline_resolve -> spec_fs_cb -> pipeline build -> draw), lavapipe only
if fs.is_file(meson.current_source_dir() / 'spec-rt-e2e-lavapipe.c') and vulkan_dep.found()
  spec_rt_e2e_test = executable('spec-rt-e2e-lavapipe',
    'spec-rt-e2e-lavapipe.c',
    include_directories : [include_dir, internal_include_dir, include_directories('../src')],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('runtime specialization end to end: real resolve -> spec_fs_cb -> pipeline -> draw (lavapipe)', spec_rt_e2e_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 300)
endif

# The corner mapping of Apple's s3b_vertex (switch with three cases to one successor + select of two integer module constants + phi with duplicate edges) as a compute kernel on lavapipe.
if fs.is_file(meson.current_source_dir() / 'air2spv-switch-phi-lavapipe.c') and vulkan_dep.found()
  air2spv_switch_phi_vk_test = executable('air2spv-switch-phi-lavapipe',
    'air2spv-switch-phi-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv switch + phi + select(const) corner mapping on lavapipe (Apple s3b_vertex shape)', air2spv_switch_phi_vk_test,
    workdir : meson.current_source_dir() / '..')
endif

# prescan_const_int must look module-level integer constants up at the right index: a struct buffer argument GEP'd with a module-level non-zero first index (`ext[1].a`, `i32 1` shared with the
# module metadata) is a struct array. HAND-WRITTEN AIR (fixtures/gen-prescan-modconst-fixtures.sh). Host SPIR-V level, no device.
if fs.is_file(meson.current_source_dir() / 'air2spv-prescan-modconst-unit.c')
  air2spv_prescan_modconst_test = executable('air2spv-prescan-modconst-unit',
    'air2spv-prescan-modconst-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep],
    c_args : ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    build_by_default : true,
  )
  test('air2spv prescan_const_int: module-level constant first GEP index makes a struct array (unit)', air2spv_prescan_modconst_test, workdir : meson.current_source_dir() / '..')
endif

# Task root re-defined (0x38 on an existing task): do the mirror manager / the object cache return objects built from the OLD address space? Known defects are EXPECTEDFAIL (lavapipe).
if fs.is_file(meson.current_source_dir() / 'arm64-root-redefine-lavapipe.c') and vulkan_dep.found()
  root_redefine_test = executable('arm64-root-redefine-lavapipe',
    'arm64-root-redefine-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('arm64 task root re-define: stale mirror / cache objects (lavapipe, EXPECTEDFAIL documents defects)', root_redefine_test, timeout : 120)
endif

# Same, for TEXTURES (sampled / GPU-written + write-back / render target) through the mirror's real create and write-back paths. EXPECTEDFAIL documents defects (lavapipe).
if fs.is_file(meson.current_source_dir() / 'arm64-root-redefine-tex-lavapipe.c') and vulkan_dep.found()
  root_redefine_tex_test = executable('arm64-root-redefine-tex-lavapipe',
    'arm64-root-redefine-tex-lavapipe.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('arm64 task root re-define: stale mirror textures / write-back (lavapipe, EXPECTEDFAIL documents defects)', root_redefine_tex_test, timeout : 120)
endif

# Render-path caches after a task re-define (0x38): UT-A / UT-C (mirror lookup, same-pfn re-define) and UT-B (render pipeline vs function ref / library change). docs/research/redefine-render-cache-audit.md section 5.
# UT-A / UT-B are ordinary tests now (the fixes are in: LAGFX_RES_LOOKUP_VERIFY_ROOT / LAGFX_RENDER_PIPE_VERIFY_DEP, both default on). The MUTATION rows switch ONE fix off and must reproduce the defect:
# they go through mutation-expect.sh (exit 1 + the named FAIL line = expected; exit 2 (a control failed), a crash or a pass = FAIL).
if fs.is_file(meson.current_source_dir() / 'arm64-render-redefine-stale-unit.c') and vulkan_dep.found()
  render_redefine_stale = executable('arm64-render-redefine-stale-unit',
    'arm64-render-redefine-stale-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('render re-define UT-A: lagfx_a64_res_lookup refuses an object built under the old root after 0x38, A->B->A (lavapipe)', render_redefine_stale, args : ['A'], timeout : 120)
  test('render re-define UT-A MUTATION LAGFX_RES_LOOKUP_VERIFY_ROOT=0 must reproduce the stale lookup (lavapipe)', mut_sh,
    args : [mut_wrap, '-e', 'FAIL UT-A A1 .*built under the OLD root_pfn', '-e', 'FAIL UT-A A2 .*built under the OLD root_pfn', '--', render_redefine_stale, 'A'],
    env : ['LAGFX_RES_LOOKUP_VERIFY_ROOT=0'], should_fail : true, timeout : 120)
  test('render re-define UT-C: same-pfn re-define characterization (lavapipe)', render_redefine_stale, args : ['C'], timeout : 120)
endif
if fs.is_file(meson.current_source_dir() / 'arm64-render-pipeline-stale-unit.c') and vulkan_dep.found()
  render_pipeline_stale = executable('arm64-render-pipeline-stale-unit',
    'arm64-render-pipeline-stale-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    c_args : ['-DLAGFX_TEST_FIXTURE_DIR="' + (meson.current_source_dir() / 'fixtures') + '"'],
    build_by_default : true,
  )
  test('render re-define UT-B: render pipeline follows function ref / library / unresolvable changes, shader hash + pixel vs independent reference (lavapipe)', render_pipeline_stale, timeout : 180)
  test('render re-define UT-B MUTATION LAGFX_RENDER_PIPE_VERIFY_DEP=0 must reproduce the stale pipeline (lavapipe)', mut_sh,
    args : [mut_wrap, '-e', 'FAIL UT-B B2: .*kept the OLD render pipeline', '-e', 'FAIL UT-B B3: .*kept the OLD render pipeline', '-e', 'FAIL UT-B B4: .*kept the OLD render pipeline', '--', render_pipeline_stale],
    env : ['LAGFX_RENDER_PIPE_VERIFY_DEP=0'], should_fail : true, timeout : 180)
endif

# ARM64 exec: Blit 300 (buffer -> texture) followed by a draw that SAMPLES the texture; expected image from a CPU model of the copy (GPU-dirty source, texture reuse, task root change). Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-exec-copy-sample-unit.c') and vulkan_dep.found()
  copy_sample_test = executable('arm64-exec-copy-sample-unit',
    'arm64-exec-copy-sample-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec buffer-to-texture copy then sampling draw (unit, lavapipe)', copy_sample_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
endif

# ARM64 exec: framebuffer fetch + blending on an RGBA16Float target and on two attachments (BGRA8 + RGBA16Float, blend per slot), overlapping primitives, sequential model with half-float rounding; default backend and legacy render pass (split draws).
if fs.is_file(meson.current_source_dir() / 'arm64-exec-fetch-fmt-unit.c') and vulkan_dep.found()
  fetch_fmt_test = executable('arm64-exec-fetch-fmt-unit',
    'arm64-exec-fetch-fmt-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 exec fetch + blend on RGBA16Float / two attachments (unit, lavapipe)', fetch_fmt_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1'])
  test('arm64 exec fetch + blend on RGBA16Float / two attachments, legacy render pass forced (unit, lavapipe)', fetch_fmt_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_REQUIRE_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'])
endif

# ARM64 mapped surfaces, =swap: an owed frame reaches the guest pages when the LAST object over the surface is released (ms_pay_last): two objects over one surface, task root change between render and release. Harness: arm64-mapped-unit.c.
if fs.is_file(meson.current_source_dir() / 'arm64-mapped-pay-last-unit.c') and vulkan_dep.found()
  mp_pay_last_test = executable('arm64-mapped-pay-last-unit',
    'arm64-mapped-pay-last-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('arm64 mapped surfaces: owed frame paid by the last released object (two objects, root change; lavapipe, validation)', mp_pay_last_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# NaN / Inf / >1 census of a half-float image (diagnostic probe helper; header only)
half_census_test = executable('half-census-unit', 'half-census-unit.c', include_directories : [include_dir, internal_include_dir], build_by_default : true)
test('half-float image NaN / Inf / >1 census (unit)', half_census_test)

# LAGFX_ARM64_DUMP_FINAL: ring of the last display-mapped passes written at a swap naming their mapping; size-capped buffer bytes, own budget, default off (lavapipe).
if fs.is_file(meson.current_source_dir() / 'final-dump-unit.c') and vulkan_dep.found()
  fd_test = executable('final-dump-unit',
    'final-dump-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('final display-mapped pass dump (unit, lavapipe)', fd_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
endif

# LAGFX_ARM64_NAN_ATTR (default off): first NaN / Inf attribution per float colour target (created / propagated / uninitialised), observation only. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'nan-attr-unit.c') and vulkan_dep.found()
  nan_attr_test = executable('nan-attr-unit',
    'nan-attr-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 NaN / Inf first-occurrence attribution (unit, lavapipe + validation)', nan_attr_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 120)
  test('arm64 NaN / Inf first-occurrence attribution, legacy render pass forced (unit, lavapipe + validation)', nan_attr_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'], timeout : 120)
endif

# LAGFX_ARM64_NAN_ATTR_DRAWS (default off): per-draw state census inside one pass (before draw 1 / after draw 1 / after draw 2): created vs carried vs from a sampled input. Harness: arm64-exec-run-unit.c.
if fs.is_file(meson.current_source_dir() / 'nan-attr-draws-unit.c') and vulkan_dep.found()
  nan_draws_test = executable('nan-attr-draws-unit',
    'nan-attr-draws-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep],
    build_by_default : true,
  )
  test('arm64 NaN per-draw state census (unit, lavapipe + validation)', nan_draws_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 180)
  test('arm64 NaN per-draw state census, legacy render pass forced (unit, lavapipe + validation)', nan_draws_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'], timeout : 180)
endif

# LAGFX_ARM64_DUMP_FINAL + LAGFX_ARM64_NAN_ATTR (+ DUMP_DATA, CAPTURE_ASYNC) together, through real swaps (lavapipe + validation, default and legacy render pass). Harness: final-dump-unit.c.
if fs.is_file(meson.current_source_dir() / 'final-nan-combined-unit.c') and vulkan_dep.found()
  fnc_test = executable('final-nan-combined-unit',
    'final-nan-combined-unit.c',
    include_directories : [include_dir, internal_include_dir],
    dependencies : [libapplegfx_vulkan_dep, vulkan_dep, dependency('threads')],
    build_by_default : true,
  )
  test('final dump + NaN attribution combined (unit, lavapipe + validation)', fnc_test, env : ['LAGFX_VK_VALIDATION=1'], timeout : 600)
  test('final dump + NaN attribution combined, legacy render pass forced (unit, lavapipe + validation)', fnc_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_VK_FORCE_LEGACY_RENDERPASS=1'], timeout : 600)
endif

# Only in a ThreadSanitizer build (meson -Db_sanitize=thread): the same test with the async capture writer thread under TSan. The validation layer / lavapipe are not instrumented, so their frames are suppressed
# (tests/tsan-lavapipe.supp); a race whose stacks are pure libapplegfx-vulkan code still fails the test (exit code 66).
if get_option('b_sanitize').contains('thread') and fs.is_file(meson.current_source_dir() / 'final-nan-combined-unit.c') and vulkan_dep.found()
  test('final dump + NaN attribution combined under ThreadSanitizer (async capture writer)', fnc_test, env : ['LAGFX_VK_VALIDATION=1', 'LAGFX_COMBO_FRAMES=8', 'TSAN_OPTIONS=halt_on_error=0 history_size=4 detect_deadlocks=0 suppressions=' + meson.current_source_dir() / 'tsan-lavapipe.supp'], timeout : 900)
endif
