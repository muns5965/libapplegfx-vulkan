# lagfx platform compatibility notes (agent R)

Base: tree of `origin/main` (shallow, grafted; no merge-base available). 780 files changed: 692 added, 88 modified. This library builds on Linux/Vulkan only; there is no macOS/iOS build of it. Full audit with the Henge side: Henge `docs/research/platform-compat-audit.md` section 8.

* All of `src/` (199 files, +37,665/-1,177) is Vulkan/lagfx-only. New ARM64 behaviour is selected by `protocol_mode == LAGFX_PROTO_ARM64_VMAPPLE` (and `LAGFX_ARM64_EXEC=1`); the x86 default keeps `protocol_mode 0`, `ring_page_shift 0` (= 12).
* `include/libapplegfx-vulkan.h`: binary compatible with the original (origin/main) header for everything an old caller touches (fixed after the first audit, which had found the layout shifted). `lagfx_shell_callbacks_t` and `lagfx_device_descriptor_t` have the original size and offsets; the new settings (`ring_page_shift`, `protocol_mode`, `display_command`, `get_surface_desc`) live in the versioned `lagfx_device_ext_t`, reached through the one pointer `lagfx_device_descriptor_t.ext` (the old `reserved[0]`; NULL = old behaviour). `tests/abi/` (meson tests `ABI: ...`) compares sizeof/offsetof/enums against the vendored original header and runs an old-header caller against the new library. Host-only; no mos-qemu binary was run.
* `src/shaders/glsl/cursor.vert` (+ `.spv`): cursor glyph is no longer flipped vertically; visible to every consumer.
* `lagfx_device_new` rejects, through `ext`, `protocol_mode > 1`, `ring_page_shift` outside {0, 12, 14}, `flags != 0` and an `ext->struct_size` below `LAGFX_DEVICE_EXT_V1_MIN_SIZE`; an `ext` with a larger `struct_size` is accepted and fields it does not cover are not read.
* `src/display.c` (+130/-64) was reorganised on the default path and was not reviewed line by line.
* Host result: `meson setup` + `ninja -j2` (609 targets) + `meson test --num-processes 2` on x86_64 with lavapipe: 227 OK, 0 FAIL, 2 SKIP (tests that skip without `LAGFX_PIPEFAIL_CHECK_DIR` / `LAGFX_DCE_SAMPLE`).
* Not verified: any mos-qemu run, any device.

## G3 (2026-11-30): dynamicRendering mask seam, fallback report
* `src/vulkan/instance.c`: new test seam `LAGFX_VK_NO_DYNAMIC_RENDERING=1` (default OFF; only the string "1" counts): `dynamicRendering` is masked in `vk_init`, so the feature bit and `VK_KHR_dynamic_rendering` are not enabled on the VkDevice and init is refused unless `LAGFX_VK_LEGACY_RENDERPASS_GPU=1`. With the variable unset the code path is unchanged on every platform (Apple/Linux/Android).
* `src/vulkan/instance.c`: the init-refusal path (no dynamicRendering, no opt-in) now destroys the debug messenger before the instance (it leaked a child object, `VUID-vkDestroyInstance-instance-00629`, only visible with `LAGFX_VK_VALIDATION=1`).
* Tests/tools only otherwise: `tests/vulkan-render-desc-unit.c`, `tests/meson.build`, `tools/caps-verdict.py` (+ test).
