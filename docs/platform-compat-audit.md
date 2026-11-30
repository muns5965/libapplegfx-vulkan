# lagfx platform compatibility notes (agent R)

Base: tree of `origin/main` (shallow, grafted; no merge-base available). 780 files changed: 692 added, 88 modified. This library builds on Linux/Vulkan only; there is no macOS/iOS build of it. Full audit with the Henge side: Henge `docs/research/platform-compat-audit.md` section 8.

* All of `src/` (199 files, +37,665/-1,177) is Vulkan/lagfx-only. New ARM64 behaviour is selected by `protocol_mode == LAGFX_PROTO_ARM64_VMAPPLE` (and `LAGFX_ARM64_EXEC=1`); the x86 default keeps `protocol_mode 0`, `ring_page_shift 0` (= 12).
* `include/libapplegfx-vulkan.h`: binary compatible with the original (origin/main) header for everything an old caller touches (fixed after the first audit, which had found the layout shifted). `lagfx_shell_callbacks_t` and `lagfx_device_descriptor_t` have the original size and offsets; the new settings (`ring_page_shift`, `protocol_mode`, `display_command`, `get_surface_desc`) live in the versioned `lagfx_device_ext_t`, reached through the one pointer `lagfx_device_descriptor_t.ext` (the old `reserved[0]`; NULL = old behaviour). `tests/abi/` (meson tests `ABI: ...`) compares sizeof/offsetof/enums against the vendored original header and runs an old-header caller against the new library. Host-only; no mos-qemu binary was run.
* `src/shaders/glsl/cursor.vert` (+ `.spv`): cursor glyph is no longer flipped vertically; visible to every consumer.
* `lagfx_device_new` rejects, through `ext`, `protocol_mode > 1`, `ring_page_shift` outside {0, 12, 14}, `flags != 0` and an `ext->struct_size` below `LAGFX_DEVICE_EXT_V1_MIN_SIZE`; an `ext` with a larger `struct_size` is accepted and fields it does not cover are not read.
* `src/display.c` (+130/-64) was reorganised on the default path and was not reviewed line by line.
* Host result: `meson setup` + `ninja -j2` (609 targets) + `meson test --num-processes 2` on x86_64 with lavapipe: 227 OK, 0 FAIL, 2 SKIP (tests that skip without `LAGFX_PIPEFAIL_CHECK_DIR` / `LAGFX_DCE_SAMPLE`).
* Not verified: any mos-qemu run, any device.
