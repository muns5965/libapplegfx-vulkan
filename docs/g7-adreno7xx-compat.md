# S8 (Adreno 730) / Y700 (Adreno 725?) GPU compatibility inventory (task #21)

Offline: source read of lagfx 3cba2b8 (+ Henge `research/g7-integ-apk` read-only) and web sources. No device. Companion: `docs/s8-compat-matrix.md` (S8 behaviour rows).
Tags: **[S]** source; **[D-S8]** from an S8 device log as quoted in Henge's ledger (not re-verified here); **[W]** web source; **[U]** unknown / must be measured.

## 0. Identity caveats
- The probe cannot tell the models apart by name: lagfx has **no Adreno-model branches** (grep `Adreno` in `src/` finds only comments); everything is capability driven [S].
- Y700: web sources say the Lenovo Legion Y700 **2023** is Snapdragon 8+ Gen 1 with **Adreno 730** (Notebookcheck, https://www.notebookcheck.net/Lenovo-Legion-Y700-2023.751972.0.html), the 2025 model a Snapdragon 8 Elite class part. "Adreno 725" for the Y700 is therefore **unconfirmed** [U]; the first device log's `g7-vkdev` / `g7-probe` device name decides. Mesa treats both as one chip id: `FD725` 0x07030002 is commented "named as Adreno730v3 or Adreno725v1" next to `FD730` 0x07030001 (freedreno_devices.py, https://android.googlesource.com/platform/external/mesa3d/+/cb15b34295c/src/freedreno/common/freedreno_devices.py) [W]. So Turnip treats 725 and 730 as the same A7xx family.
- No Y700 GPU log exists in the ledger (the Y700 logs there are about IPSW restore / USB) [U].

## 1. What lagfx demands (instance.c, `vk_init`)

| Class | Item | Source | If missing |
|---|---|---|---|
| HARD | a physical device with a graphics queue; `vkCreateDevice` succeeds; command pool | `instance.c:380-384, 930-951, 1105` | init refuses -> host falls back |
| HARD (unless env) | feature `dynamicRendering` (core 1.3 or `VK_KHR_dynamic_rendering`) | `instance.c:1075-1095` | refuses init **unless `LAGFX_VK_LEGACY_RENDERPASS_GPU=1`**, then legacy VkRenderPass path (`render_pass.c`) is used. Stock Adreno 730 needs this env |
| capability-gated (enabled only if reported; shaders needing it are refused, counted) | shaderInt64 (+ atomic64 buf/shared), shaderInt16, shaderInt8, shaderFloat16, 8/16-bit storage, variablePointers(+StorageBuffer), shaderDemoteToHelperInvocation, subgroup basic/shuffle/shuffle-relative (compute), SPIR-V 1.4 | `caps.h/.c`, `instance.c:640-760` | per-pipeline `stub_missing_cap_*`; Int64 has a narrowing fallback (`t_narrow64`) |
| optional, used when present | bufferDeviceAddress (M2 arg-buffer flattening), descriptorIndexing/runtimeDescriptorArray/NonUniform sampled-image arrays, timelineSemaphore, synchronization2, samplerMirrorClampToEdge, independentBlend (diag), VK_EXT_shader_object, VK_EXT_extended_dynamic_state3, VK_EXT_extended_dynamic_state (below 1.3: static depth/stencil/cull state), depth_stencil_resolve + create_renderpass2, VK_EXT_shader_atomic_float, VK_EXT_filter_cubic / IMG_filter_cubic (opt-in) | `instance.c:421-470, 600-640, 880-890` | warn + feature off |
| optional, framebuffer fetch / tile | dynamicRenderingLocalRead (core 1.4 or `VK_KHR_dynamic_rendering_local_read`), rasterizationOrderColorAttachmentAccess (EXT/ARM), VK_EXT_subgroup_size_control (+computeFullSubgroups) to pin 32 lanes, VK_QCOM_tile_shading/tile_properties (opt-in) | `instance.c:836-880, 700-726, 914-930` | fetch pipelines refused (`no_local_read`) or split per primitive (`fbf_split_plan`, cap 16384); tile kernels emulated/skipped (`arm64_tile.c`) |
| format caps | B8G8R8A8 / R16G16B16A16_SFLOAT colour attachment + sampled + transfer; BGRA8 storage image (else R8G8B8A8 view of the same memory, `arm64_resources.c:531`) | `format_caps.c` | usage trimmed (`fmt.dropped[]`) |
| diagnostics | `g7-probe:`, `g7-vkdev:`, `g7-gpu-feat:` x2 (local read / raster order / independentBlend; subgroup size/min/max/via/subgroupSizeControl/requiredSubgroupSizeStages/computeFullSubgroups/pin32) | `instance.c:647, 896, 995`, `devinfo.c:72` | - |
| probe app (no lagfx) | `G7GpuCompat` -> `libg7gpucompat[_tu].so` (`tools/gpu-compat/gpucompat.c`): cases `basic`, `fbfetch_rp` (input attachment), `fbfetch_lr` (dynamic-rendering local read), `sg_fs`, `sg_fs_pin32`; each: submit, 5 s fence wait, readback, pixel compare; driver 0 = system, 1 = Turnip A6/A7 (`libvulkan_freedreno.so`), 2 = Turnip A8 (`libvulkan_freedreno_a8.so`) | Henge `G7GpuCompat.java`, `G7CloneBoot.java:34` | verdict PASS/FAIL/FENCE_TIMEOUT/DEVICE_LOST/UNSUPPORTED |

## 2. Required feature vs Adreno 730/725

| Feature / extension | Stock driver, Adreno 730 (S8, Vulkan 1.1.128) | Turnip A6/A7 build on Adreno 730 (S8) | Turnip A8xx build |
|---|---|---|---|
| API version | 1.1.128 [D-S8]. Qualcomm staff: Adreno 730 "unlikely to see VK 1.3 even with updated drivers"; before Android 13 the OS layers blocked 1.3 exposure (https://developer.qualcomm.com/comment/20500) [W]. Newer OEM drivers may differ [U] | 1.4.335, `driverID 18`, "Mesa 26.0.0 (git-c10cba7efa)", 144 extensions, 105/105 entry points [D-S8, ledger l.654] | S26 (Adreno 840): 1.4.368 Mesa 27.0.0-devel [D, ledger l.697]; **not meant for 730/725** (Banners page: A8xx = 810/812/825/829/830/840, https://github.com/The412Banner/Banners-Turnip/releases) |
| dynamicRendering | **absent** -> init refused without `LAGFX_VK_LEGACY_RENDERPASS_GPU=1`; legacy path device-verified (`legacy_renderpass active; images non-black`) [D-S8, s8-compat-matrix] | 1 [D-S8] | 1 [D, S26] |
| dynamicRenderingLocalRead | absent (no ext, no core 1.4) [D-S8: `g7-gpu-feat`, `fbfetch` via legacy input attachments] | feature 1 via core 1.4; **extension list printed `VK_KHR_dynamic_rendering_local_read=0`** (inconsistent with the feature; the code handles it: `ext_lr || lr_core`) [D-S8] | ext=1 core=1 [D, S26] |
| rasterizationOrderColorAttachmentAccess | not seen in S8 logs [U] | [U] | enabled on 840 [D, ledger l.42] |
| shaderInt64 | **not advertised** (-> Int64 narrowing; 19 -> 0 refusals) [D-S8, ledger l.345-349]; atomic64 gated off | 1 [D-S8] | [U] (840: enabled in logs?) [U] |
| shaderFloat16 / Int8 | caps list printed `missing=[int64,...]`; f16/i8 status per S8 caps line [U exact] | 1/1 [D-S8] | [U] |
| shaderDemoteToHelperInvocation | via `VK_EXT_shader_demote_to_helper_invocation` (enabled, `caps enabled` includes demote) [D-S8 ledger l.411] | [U] | [U] |
| synchronization2 / timelineSemaphore | [U] (code tolerates absence) | sync2=1 [D-S8] | [U] |
| bufferDeviceAddress | [U] | [U] | [U] |
| VK_EXT_extended_dynamic_state (below 1.3) | exposed on S8 [D-S8 ledger l.385, 411]; active use unconfirmed | n/a (1.4 core) | n/a |
| VK_EXT_subgroup_size_control | present; size 64, min 64, max 128, subgroupSizeControl 1, stages COMPUTE (0x20), computeFullSubgroups supported -> **32 lanes cannot be pinned** [D-S8 ledger l.410]; tile kernels run via 64/wide emulation or skip | [U] | A840: 32..? [U] |
| BGRA8 storage image | refused for B8G8R8A8 (Adreno 730 "the only storage format the S8 logs lost"; R8G8B8A8 surrogate view, `arm64_resources.c:531`) [D-S8] | formats 44/9/16/97 all storage+sampled+color_att [D-S8] | [U] |
| VK_QCOM_tile_shading | not exposed on 730 [U: unconfirmed for stock]; record exists for 840 only (`qcom_tile.c`) | [U] | n/a |
| Pipeline compile time | 17-34 s for some fragment modules on the S8 (stock, Adreno 730) before a never-signalled fence [D-S8, `arm64_exec_run.c:659`] | [U] | 26-54 s on 840 [D] |
| Device lost / fence never signals | seen on Adreno stock drivers (`command.c:483`, `arm64_completion.c:72` 30 s default) | [U] | S26 DEVICE_LOST [D, ledger l.697] |

Reference points that are NOT Adreno 730 (do not reuse): the public gist https://gist.github.com/woachk/36d2c7ffd3e7b08c38800cbfcea044ea is an **Adreno 8cx Gen 3** (Windows, Vulkan 1.1.276, no dynamicRendering, shaderInt64 false, no EDS3 / shader_object / QCOM tile_shading) - consistent in spirit with the S8 numbers, but a different chip. The other woachk gist is an OpenCL dump for Adreno 730 (no Vulkan data).

## 3. Turnip A7xx vs A8xx (what differs for us)
- A6/A7 build (`libvulkan_freedreno.so`): generic Mesa; Banners Standard ZIP "Adreno 6xx / 7xx (8 Gen 3 and older)", automated, "checked by CI, not tested on a device"; Adreno 725/730 not named explicitly (Banners page), but both are in Mesa's a7xx table (above) [W]. Running on the S8 (KGSL, One UI policy) was shown to work once [D-S8 ledger l.654]; stability over a 15 min run [U].
- A8 build (`libvulkan_freedreno_a8.so`, Henge CI `android-turnip-a8xx-build.yml`): Mesa main + community A8xx stack (`a8xx_gen8.patch`, `a825_entry`, `a8xx_shared_mem`, `a8xx_no_double_threadsize`); experimental; Banners notes conformance failures above 32 KiB shared memory on 830 and suggests `TU_DEBUG=sysmem` / `deck_emu` as workarounds [W]. Not applicable to 725/730; selecting it there would be a mistake: keep driver choice 2 for 8xx only. Henge UI offers it independent of the GPU [S, `G7CloneBoot.VK_DRIVER_FILES`] - a guard in the launcher (Henge side, not done) would prevent it.
- lagfx must treat the two the same way: all gating above is by capability, none by driver name, so no lagfx change differs between them.

## 4. Gating / fallback review (result)
Nothing host-side was found that is clearly missing for A7xx: init, Int64, demote, subgroup, EDS1, local-read-by-core-1.4, legacy render pass and BGRA8 storage fallbacks all exist and are covered by lavapipe tests (simulated 1.1 via `LAGFX_VK_TEST_API_MINOR=1`, `LAGFX_VK_CAPS_OFF`, forced legacy). Observations, not changed:
1. **Legacy render pass is opt-in** (`LAGFX_VK_LEGACY_RENDERPASS_GPU=1`); without it a 730/725 with stock driver refuses init. Henge's launcher sets it by option; making it automatic below 1.3 is a policy change (the code comment still says "verified on lavapipe only", but S8 logs have since verified it) - Henge/owner decision.
2. `wanted_dev_exts[24]` (`instance.c:~419`) is filled partly without a bound check (spirv14 pair, atomic_float, local_read, raster-order). Worst case counted by hand: 23 entries, so it fits today; one more unguarded extension would overflow. Worth a static assert / guard when the next extension is added.
3. Turnip reports `VK_KHR_dynamic_rendering_local_read` absent while the feature is 1 (core 1.4): handled (`ext_lr || lr_core`); keep that logic.

## 5. Device-test checklist (S8, Y700; do each on system driver, Turnip A6/A7, never A8 on 7xx)
1. `G7GpuCompat` run (driver 0, then 1): record the 5 case verdicts; expectation on stock 1.1: `basic` PASS, `fbfetch_lr` UNSUPPORTED, `sg_fs_pin32` UNSUPPORTED/FAIL. Any FENCE_TIMEOUT/DEVICE_LOST here is the driver (no lagfx code involved).
2. Save the full `g7-probe` / `g7-vkdev` / both `g7-gpu-feat` lines for each driver; fill every [U] cell above (API version, shaderInt64/Int8/Float16, BDA, sync2, timeline, raster-order, demote, QCOM tile exts, extension list).
3. Confirm the Y700's real GPU name/chip (Adreno 725 vs 730) and Android/driver version.
4. Boot with `LAGFX_VK_LEGACY_RENDERPASS_GPU=1`: `legacy_renderpass active`, `no_target` 0, `submit_failed` 0, framebuffer cache not full (fixed in 103f38d).
5. 15 min run each: count `g7-gpu-pending` WARN, `vk wait timeout`, `DEVICE_LOST`, pipeline compile times (`g7-pipe-slow`).
6. Turnip A6/A7 vs stock on the same inputs: diff the `g7-gpu-feat` lines and pixel hashes (`g7-gpu-image`).
7. Subgroup: on 64..128 devices confirm `tile-simd-plan` choice (emulated width vs skip) and 0 `no_sg32`.

## 6. Host check tool and the 725-vs-730 evidence (2026-11-30; host only, no device)
- `tools/caps-verdict.py <profile.json>` or `--from-log g7_lagfx_N.txt` (`--dump-profile` prints the profile) judges a device against lagfx's one hard requirement and lists the capability-gated consequences. Verdicts: NATIVE / LEGACY_ONLY (needs `LAGFX_VK_LEGACY_RENDERPASS_GPU=1`) / UNSUPPORTED (no queue, or nothing to decide from). A feature that is not in the profile is printed UNKNOWN, never guessed. Test: `tools/caps-verdict-test.sh` (8 cases). Profiles made from real device logs: `tools/caps-profiles/*.json` (S8 stock 730 api 1.1.128 -> LEGACY_ONLY; Turnip 730, Turnip "725", A840 stock -> NATIVE).
- Evidence for the Y700 question, from the uploaded logs (not from any host-model line; none of the Adreno 725 logs has an export-info.txt): the logs that print `Turnip Adreno (TM) 725` (runs 1795950205359 / 1795950764794 / 1795951220809) have `device=0x7030002`; the S8-class Adreno 730 logs (stock and Turnip) have `device=0x7030001`. So the physical GPU of those 725 runs is a different Mesa chip id than the S8's. Mesa comments 0x07030002 as "Adreno730v3 or Adreno725v1" (section 0), i.e. the name Turnip prints is Mesa's label for that id and does not by itself say 725 vs 730 marketing. Those 725 runs also show swap_max 0 MiB and available RAM >= 4 GiB (S8 / S26 runs: swap 0.2-2.1 GiB, available ~0.9-1.4 GiB). Which tablet produced them is NOT recorded: Y700 is a likely but unproven attribution.
- New in the app (Henge `G7GpuIdentity`): export-info.txt now carries `gpu_name`, `gpu_device_id` (+ note), `gpu_vulkan_api`, driver name/version/id/info, `gpu_probe`, `gpu_lagfx_hard_requirement_dynamicRendering`, the sorted extension list with a count check, and `device=` gains device/board/hardware/SoC model. One ZIP from the Y700 with a stock-driver run therefore shows chip id, marketing name, API level and extensions at once. A run with GPU execution OFF has no library log: the lines say UNKNOWN and name the GPU compatibility check.
