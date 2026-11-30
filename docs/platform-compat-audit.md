# lagfx platform compatibility notes (agent R)

Base: tree of `origin/main` (shallow, grafted; no merge-base available). 780 files changed: 692 added, 88 modified. This library builds on Linux/Vulkan only; there is no macOS/iOS build of it. Full audit with the Henge side: Henge `docs/research/platform-compat-audit.md` section 8.

* All of `src/` (199 files, +37,665/-1,177) is Vulkan/lagfx-only. New ARM64 behaviour is selected by `protocol_mode == LAGFX_PROTO_ARM64_VMAPPLE` (and `LAGFX_ARM64_EXEC=1`); the x86 default keeps `protocol_mode 0`, `ring_page_shift 0` (= 12).
* `include/libapplegfx-vulkan.h`: source compatible, **not binary compatible**. `display_command` and `get_surface_desc` were added to `lagfx_shell_callbacks_t`, which is the first member (`shell`) of `lagfx_device_descriptor_t`, so `mmio_region_size` and every later field move. A `mos-qemu` built against the old header must be rebuilt, or the callbacks moved to the end of the descriptor.
* `src/shaders/glsl/cursor.vert` (+ `.spv`): cursor glyph is no longer flipped vertically; visible to every consumer.
* `lagfx_device_new` rejects `protocol_mode > 1` and `ring_page_shift` outside {0, 12, 14}.
* `src/display.c` (+130/-64) was reorganised on the default path and was not reviewed line by line.
* Host result: `meson setup` + `ninja -j2` (609 targets) + `meson test --num-processes 2` on x86_64 with lavapipe: 227 OK, 0 FAIL, 2 SKIP (tests that skip without `LAGFX_PIPEFAIL_CHECK_DIR` / `LAGFX_DCE_SAMPLE`).
* Not verified: any mos-qemu run, any device.
