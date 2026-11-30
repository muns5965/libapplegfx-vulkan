# 3840x2160 audit: hard-coded sizes and limits (task #23)

Offline source audit (lagfx `research/g7-integration` 3cba2b8 + this branch; Henge `research/g7-integ-apk`, read-only). Default resolution is NOT changed.
Arithmetic: 4K BGRA = 33,177,600 B (31.6 MiB); 4K RGhA (RGBA16F) = 66,355,200 B (63.28 MiB) with row 30720; 1080p RGBA16F = 15.8 MiB.
Status: **FIXED** (this branch, host test) / **OK** (verified fine at 4K) / **BREAKS** (not changed; reason) / **UNKNOWN**.
Line numbers are for this branch's HEAD after the fix unless prefixed `henge:`.

## A. Breaks or is wrong at 4K

| Where | What | Status |
|---|---|---|
| `src/handlers/display/display.c` `lagfx_display_vchan_setup_shared_state` (~l.360-430) | x86-guest shared-state page always announced `"1920x1080"`, width/height 1920/1080, `fb_len = 1920*1080*4`, format record 1920x1080, while the render target (`src/display.c` `display_rt_create`) already followed `modes[0]`: a 4K mode gave a 4K target announced to the guest as 1080p | **FIXED**: new `lagfx_display_scanout_size()` (`src/display.c:80`, `src/display.h`) is the single source for both; mode 1..4096 per side, else default. Test `tests/display-shared-state-size-unit.c` (3840x2160, 2560x1440, 4096x4096, 5120x2880 -> default, zero mode, no modes, no display) |
| `henge:host/frame_shm.h:27` `HV_SHM_PIXEL_BYTES = 16 MiB`; `henge:host/frame_shm.c:129` | a frame larger than 16 MiB is refused and counted (`rejected++`): 4K BGRA (31.6 MiB) never reaches the ring or `g7_frame.bin`; 2560x1440 (14.7 MiB) still fits | **BREAKS** (Henge, read-only): needs >= 32 MiB (and the `henge:host/ui_runner_vm_clone.c:224` copy buffer, which uses the same constant, grows with it) |
| `src/display.c:83-84` mode cap `<= 4096` | a mode above 4096 (5K/8K) silently falls back to 1080p (now consistently for target and shared-state page) | by design, documented; raise only with the render-target memory budget in mind |

## B. Limits that are tight but hold at 4K

| Where | Limit | 4K value | Status |
|---|---|---|---|
| `src/vulkan/surface_writeback.c:34,202` (mirrors `henge:devices/pvg_lite.c:359-365`) | w,h <= 8192; row <= 0x10000; alloc <= 64 MiB; pages <= 4096 (16 KiB each) | RGhA row 30720: alloc 63.28 MiB, 4050 pages (+1 with a first-page offset); BGRA row 15360 | **OK, tight**: a 4K RGhA row padded to 32 KiB (67.5 MiB) is refused - pinned by `tests/surface-4k-unit.c`. Changing it needs the same change in Henge's `decode_surface` (they must agree) |
| `src/vulkan/gpu_readback.c:52` | extent bytes <= 256 MiB (64-bit math) | 63.3 MiB | OK |
| `src/protocol/arm64_resources.h:60` `LAGFX_A64_MAX_OBJ_BYTES` 256 MiB; `arm64_resources.c:897` dims <= 16384 | 63.3 MiB (mips add 1/3) | OK |
| `src/vulkan/render_target.c:612` readback fence timeout | 1 s + 1 s per 64 MiB | OK (already scaled; comment cites 4K RGBA16F) |
| `henge:devices/pvg_lite.c:389,437,648` stack/static row buffers `8192*4`, `bar_row[8192]` | width <= 8192 | OK |
| `henge:host/vm.c:492` initial live buffer 1080p*4 | grows via `need_out` (`vm.c:502-507`) | OK |
| `src/vulkan/pipeline_*`/ vertex gather `arm64_exec_run.c:80,86` (8 / 64 MiB) | per-draw vertex data, not resolution | OK |

## C. Time / memory budget at 4K (not a size limit; UNMEASURED on device)

- `src/protocol/arm64_resources.c:178` `wait_ns()` default 2000 ms (`LAGFX_GPU_WAIT_MS`) bounds the swap write-back copy (`lagfx_a64_res_display_swap`) and sync copies. A 63 MiB GPU->staging->guest copy through 4050 page chunks of `shell.write_memory` is expected well under that on a phone, but **no 4K timing exists** [U]. On timeout the surface stays owed (`swap_deferred`), the frame shows one swap late; not corruption.
- Memory per mirrored 4K RGhA surface: device image 63 MiB + host staging 63 MiB (`arm64_resources.c:113`, tight rows) + Henge `live_scratch` 63 MiB + `pvg_live_buf` 31.6 MiB (+ shm 16 MiB): ~220 MiB on a tablet that also hosts the VM RAM. [U] whether the Android runner survives it.
- `g7-gpu-image` probe (`arm64_resources.c:2285`) mallocs a full image per probe (swaps 1,2,4,8,...): 63 MiB transient.
- Henge `live_surface_in_lock` holds the device lock for a plain memcpy of the surface (9-20 ms at 1080p [L, Henge comment]) and converts after unlock: expect ~4x (RGhA 4K). [U]

## D. x86-path leftovers (not used by the ARM64 G7 guest; listed for completeness)

| Where | What | Status |
|---|---|---|
| `src/handlers/iosurface/iosurface.c:262` | `LAGFX_M2_GLOBALSURF` auto-backing is 1920x1080 BGRA (env-gated test path) | not changed: wrong size would need a surface size the guest does not give; UNKNOWN right value |
| `src/handlers/compute/draw_emit.c:966-969` | per-pass RT fallback 1920x1080 when neither render area nor scissor is known | not changed (heuristic fallback of the legacy x86 path) |
| `src/handlers/compute/draw_emit.c:424-425, 541-542` | vertex-position signature / bbox filter `< 4096.0f` | 3840 passes; a 2x-Retina 7680 layout would be discarded. Not changed |
| `src/handlers/compute/draw_resources.c:341-346` (128 MiB), `:643-645` (8 MiB), `:459` | texture/backing size caps; 128 MiB covers the 66,355,200 B login backdrop (the comment records it) | OK; 8 MiB at :643 applies to a different upload, UNKNOWN relevance |
| `src/protocol/gamma_diag.c:39` | gamma select buffers `3*4096*4` | gamma table count, not resolution |

## E. Ledger l.692 "Vertex Input offset / 4K read"
Two separate items: (1) "Vertex Input offset unknown" is a refusal diagnostic (`g7-vin-evidence`), not a size limit; the vertex path has no 1080p assumption. (2) "4K read" = the 4K surface read-back / compare, already host-covered by `surface-4k-unit` (decode + page-shuffled transfer, BGRA and RGhA with padding) and the 64-bit readback sizing (merge 15d2f2a); the real-Vulkan 4K read-back and pixel compare on a device are still open [L ledger l.830].

## F. Device checklist (4K)
- [ ] Host runner: 4K surface published (needs the Henge shm fix) - `frames published` > 0, `shm_errors`/`rejected` 0.
- [ ] `g7-gpu-display`: `swap_deferred` stays ~0 for the 4K surface; log timing of one swap copy.
- [ ] Peak RSS of the runner with the 4K surface mirrored (`majflt`, low-memory kills).
- [ ] `g7-gpu-image` for the 3840x2160 mapping (ledger l.657: first seen near swap 1416, never read).
