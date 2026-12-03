# Standalone tools that don't link against lagfx.
# Python scripts don't need build registration; this file exists
# so `subdir('tools')` works from the top level if needed later.

# VK_QCOM_tile_shading device probe (docs/qcom-tile-shading.md section 7): standalone, links only the Vulkan loader and libm; not part of the library.
if vulkan_dep.found()
  qcom_tile_probe = executable('qcom-tile-probe',
    'qcom-tile-probe/qcom_tile_probe.c',
    include_directories : include_directories('qcom-tile-probe'),
    dependencies : [vulkan_dep, cc.find_library('m', required : false)],
    c_args : ['-D_GNU_SOURCE'],
    build_by_default : true,
  )
endif

# Driver-independent end-to-end GPU compat probe (tools/gpu-compat/gpucompat.c): render -> bounded fence wait -> readback -> pixel compare for plain draw, framebuffer fetch
# (render-pass input attachment and dynamic-rendering local read, plus a no-fetch reference), fragment-stage subgroup ops, indexed + instanced draw and 4x MSAA resolve (render pass,
# dynamic rendering, vkCmdResolveImage). No lagfx code is linked, so a failure is the driver. Runs on any ICD (lavapipe here).
if vulkan_dep.found()
  gpucompat = executable('gpucompat',
    'gpu-compat/gpucompat.c',
    dependencies : [vulkan_dep],
    build_by_default : true,
  )
  test('gpu-compat (lavapipe or any ICD)', gpucompat, timeout : 120)
endif
