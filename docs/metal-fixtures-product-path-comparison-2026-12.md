# Apple A17 Pro stage-3 fixtures vs the lagfx product path on lavapipe, December 2026

Status: comparison tests and this document only. No product code (`src/`) was changed. **Lavapipe only (llvmpipe, host Vulkan). No Android, Adreno, Mali or other-driver run was made.**
Apple data: ONE run, iPad16,1 / iPadOS 27.3 (`tests/fixtures/metal-ref/a17pro-ipados27.3/`). 266 manifest cases: 134 documented, 124 observed-hardware, 8 undefined.
Model: this extends the sampling comparison (`tests/metal-ref-sampling-lavapipe.c`, `docs/metal-sampling-border-vs-vulkan-2026-12.md`) to the other categories.

## 1. How a result is read

Three separate columns per case, printed by every test (`A`, `M`, `L`):

* A = the Apple `.bin` bytes (the only measurement).
* M = a CPU model written in the test from the public definitions in the Apple test source (re-implemented, not linked). It must hash to the manifest's `expected_sha256` ("M==manifest"); this was true for every case that has a model (all categories below). Where Apple differs from its own model (ring RGBA16F, 4 cases) that is shown as "M~A differs".
* L = what lagfx produced on lavapipe. The verdict compares L with A under the manifest's own tolerance (exact / lsb:N / ulp:N / abs:X). No tolerance was loosened and there is no fuzzy matching.

Classes: documented differences always fail the test. observed-hardware differences are printed and fail only with `LAGFX_METALREF_STRICT=1`. undefined cases are never read, never compared and never forced (the 8 dontCare load/store cases are not even run).
"Compared" counts cases with an A and an L column. "Same" includes cases within the manifest tolerance; "bit-identical" is shown separately.

## 2. Result table (lavapipe only, one Apple device)

| category | test file | manifest cases | compared | same (bit-identical) | differs | not comparable |
|---|---|---|---|---|---|---|
| t5fbfetch (priority 1) | `metal-ref-fbfetch-lavapipe.c` | 6 | 6 | 6 (6) | 0 (default dynamic backend); 1 with `LAGFX_VK_FORCE_LEGACY_RENDERPASS=1` (documented class, section 4) | 0 |
| t3sample view / read (priority 2) | `metal-ref-views-lavapipe.c` | 27 | 7 | 7 (1; the rest within 6e-8 under abs:1e-6) | 0 | 20 (no lagfx input, section 3) |
| t3sample address / border matrix | `metal-ref-sampling-lavapipe.c` (earlier work) | 50 | 50 | 50 | 0 | 0 |
| t1blend (priority 3) | `metal-ref-blend-lavapipe.c` | 79 (rgba8 36, bgra8 7, rgba16f 36) | 79 | 79 (71; 7 rgba8 cases differ by 1 LSB inside lsb:1) | 0 | 0 |
| t4loadstore (priority 4) | `metal-ref-clearls-lavapipe.c` | 14 | 6 (2 controls, 4 clear / load with store) | 6 (6) | 0 | 8 undefined: not run, not read |
| t4clear (priority 7) | `metal-ref-clearls-lavapipe.c` | 47 | 47 | 47 (43) | 0 | 0 |
| t2bring (priority 5) | `metal-ref-ringcover-lavapipe.c` | 12 | 12 | 8 (8) | 4, all observed-hardware: ring RGBA16F (section 4) | 0 |
| t2acover viewport / scissor (priority 5 / 6) | `metal-ref-ringcover-lavapipe.c` | 31 | 31 | 31 (31) | 0 | 0 |
| total | | 266 | 238 | 234 | 4 observed, 0 documented (default configuration) | 28 (20 not comparable + 8 undefined) |

(79 + 12 + 47 + 14 + 31 + 6 + 77 = 266; 77 = 50 matrix + 27 view/read.) Each test also has a registered mutation test (`should_fail`) proving that it can fail; fbfetch additionally has the forced-legacy known-difference test (`should_fail`).

Run: `LAGFX_METALREF_DIR=tests/fixtures/metal-ref/a17pro-ipados27.3 build/tests/metal-ref-<name>-lavapipe` (name: fbfetch, views, blend, clearls, ringcover), or `meson test` (names start "Apple"). Exit 77 = no Vulkan device (skip).

## 3. Product path versus stand-in, per category

Real lagfx code on every path: the ARM64 executor `src/protocol/arm64_exec_run.c` driven through its real command records (begin pass tag 26, pipeline 116, vertex buffer 125, viewport 130, scissor 117, blend colour 101, texture / sampler bind 114 / 112, draws 1 / 3 / 7), mirror texture and buffer creation, the colour attachment decoder `lagfx_a64_decode_color_att` + `lagfx_a64_blend_to_desc_ex` (`src/protocol/arm64_pipeline.c`; fed with a forged PSO in the real serialized grammar), `lagfx_fmtcap_clear_color`, `lagfx_color_load_op`, the sampler decoder `lagfx_a64_sampler_decode_ex`, and the executor read-back.
NOT real in any category: the shaders. There is no Metal / AIR compiler here, so every MSL function is a hand-written SPIR-V stand-in (`tests/metal-ref-shaders/*.spvasm`, assembled and validated by `tests/gen-metal-ref-shaders.sh`), and the pipeline resolver is a test table (it returns the stand-in modules and the decoded blend state; the real resolver and the AIR translation are therefore not exercised). A pass here says: the executor's state handling, format mapping, blend mapping, clear / load handling, region handling and sampler mapping reproduce Apple's bytes for these inputs. It does not say that the AIR translator emits equivalent shaders.

| category | on the real product path | stand-in / stand-alone |
|---|---|---|
| fbfetch | executor pass, attachment bind, raster-order / local-read backend selection, `fbf_draw_split` (legacy), read-back | fragment modules (`fb_fs_*`), vertex modules, resolver |
| views / read | texture + sampler bind, A8 swizzle (0,0,0,R) mapping, pixel formats, read-back | fragment modules (`view_fs_read`, `view_fs_sample`); the 20 view cases cannot be driven (below) |
| blend | PSO blend decode + mapping (raw factors 0..14, ops 0..4), blend colour tag 101, formats RGBA8 / BGRA8 / RGBA16F | vertex / fragment pass-through modules |
| load / store, clear | begin-pass load / store / clear colour records, `lagfx_color_load_op`, `lagfx_fmtcap_clear_color`, upload of a guest-written texture | col_vs / col_fs for the block draw (the clear cases have no shader at all) |
| ring, coverage | viewport / scissor records (double precision, no truncation), sampler decode (clamp_to_zero, nearest / linear), PSO blend, formats | ring_vs / ring_fs / col_vs / col_fs |

Not comparable (kept as a separate count, never reported as a pass):

* 20 t3sample view cases: swizzled views (rgba8 swz bgra / argb / zero-one-r-a / ones / rrr1 / 000a, r8 rrr1 / 000r; sample and read variants) and BGRA8 / sRGB pixel-format views of an RGBA8 texture. The product has no per-view swizzle or pixel-format-reinterpreting view input: `src/protocol/arm64_resources.c:2905-2907` ("texture-view object types 7/8/0x1b are not decoded", same-format views only); the only swizzle is the fixed A8 mapping at `arm64_resources.c:2840, 2860, 2924`. Their M columns still hash to the manifest. A stand-alone Vulkan test could do these (VkImageViewCreateInfo components, mutable-format views) but it would test Vulkan / lavapipe, not lagfx, so it was not written.
* 8 t4loadstore undefined cases (dontCare load or store): class undefined, never compared or forced. Static facts only: `lagfx_color_load_op` maps DontCare to VK DONT_CARE unless `LAGFX_COLOR_DONTCARE_LOAD` is set (`src/protocol/color_load_op.h`), and the executor always uses storeOp STORE (`arm64_exec_run.c:1850`), so a recorded store action never reaches Vulkan.

## 4. Differences found

1. fbfetch `fbfetch-prims-primitive-id` (documented class), only when the legacy render pass is used (`LAGFX_VK_FORCE_LEGACY_RENDERPASS=1`, i.e. a device without dynamic rendering / local read): all 64 pixels differ, L hash b63e1b81 vs A d49dcaa1. Cause: the legacy framebuffer-fetch path splits the draw into one sub-draw per primitive, and `gl_PrimitiveID` restarts at 0 in each. Responsible code: `src/protocol/arm64_exec_run.c:2138-2139` (the constraint comment: "gl_PrimitiveID restarts at 0 in each ... translator emits no PrimitiveID today") and `:2183` (the per-primitive `vkCmdDraw(cb, nv, 1u, first_vertex + off, fi)`; indexed variant at `:2182`; caller at `:2255`). CORRECTION (verified against the current source, 2026-12): the translator DOES emit `BuiltIn PrimitiveId` now (`src/air2spv/translate_function.c`, `frag_arg_is_primitive_id`; `tests/air2spv-intfb-unit.c` step 5; `metal-ref-airpath-lavapipe` reports "PrimitiveId built-in decorated ... yes -> supported"), and `fbf_split_plan` REFUSES a split for a pipeline whose fragment shader decorates PrimitiveId (`src.fs_primitive_id`, set in `src/protocol/arm64_pipeline.c`; counted `fbf_split_unsupported`, the draw is not run with a wrong id). So the product path is no longer silently wrong and the earlier statement "emits no PrimitiveId, latent, not reachable" is obsolete (the same goes for fix option (c) below: it is implemented; (a) is done; (b), carrying the original id through a push constant, is NOT implemented). What still differs is only this test: its own stand-in resolver (`fb_resolver` in `tests/metal-ref-fbfetch-lavapipe.c`) builds the pipeline source without setting `fs_primitive_id`, so the stand-in bypasses the refusal, is split into 64 sub-draws (`split_draws=1 subdraws=64` in the log) and `gl_PrimitiveID` restarts. The row therefore guards a stand-in-only difference. If the stand-in is made to carry `fs_primitive_id`, or option (b) is implemented, the row becomes an unexpected pass and must be rewritten as a positive check ("refused and counted" or "bit-identical"). Candidate fix design (b) only: in `fbf_draw_split` pass the sub-draw index through a push constant or specialization constant and have the translator add it to `gl_PrimitiveID` for fetch pipelines. On the default dynamic-rendering backend (raster order, local read) the case is bit-identical. Registered as an expected-fail test.
2. ring RGBA16F, 4 cases (`ring-{single,bands}-{nearest,linear}-rgba16f`, observed-hardware, ulp:1): 60 of 4096 elements differ, max 2 ulp, first at element 1056 (Apple 2b1d, model 2b1c, lagfx 2b1b). Apple itself differs from its own model by the same kind of amount (M~A differs), and lagfx differs from both; the half-float blend (ONE / ONE_MINUS_SRC_ALPHA over a half-rounded background) is evaluated by the driver. Class stays observed (per the task rules), report-only; with `LAGFX_METALREF_STRICT=1` these four cases fail. No lagfx code is implicated: the blend state decoded by lagfx is the same as for the passing 8-bit cases, so the likely cause is lavapipe's intermediate rounding [not checked on any other driver].
3. Not a difference, noted because it affects future work: blend rgba8 shows 7 cases at 1 LSB (blend colour factors, e.g. configurations 11 and 12) inside the manifest's lsb:1; all others are bit-identical.

## 5. Not done, not checked

* [not checked] Any Android / Adreno / Mali result. Everything above is llvmpipe; pixel-exactness (blend rounding, tie rules, half-float blend) is driver specific.
* [not checked] The AIR translation of integer framebuffer fetch (`uint4 [[color(n)]]`): `src/air2spv/translate_function.c:3418` hard-codes a float32 SubpassData sampled type, so an integer attachment fetch is probably not translated correctly; the fbfetch test uses SPIR-V stand-ins and cannot show this.
* [not checked] The real pipeline resolver and shader translation for these cases (no Metal / AIR compiler in this environment).
* Coverage tie cases (cover-15, 17, 21-30, observed-hardware): lavapipe agrees with Apple on all of them under the top-left rule the Apple model used; this says nothing about Adreno's tie rule. `tests/corner-boundary-lavapipe.c` (existing) remains the only tie-rule test of the recording function itself.
* The Apple data is one device and one OS; observed-hardware rows are observations, not documentation.
