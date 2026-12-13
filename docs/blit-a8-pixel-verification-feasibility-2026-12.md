# Blit*_A8 kernels: can their pixel output be verified on the host? (2026-12)

Scope: `BlitInRGB_2P_XR10_A8` and `BlitOutRGB_2P_XR10_A8` of `tests/fixtures/default.metallib` (Apple AIR `air64_v28`, macOS 26.3, metal 32023.864). Product code unchanged (only a test and this note). Three results are kept apart and never merged: translation, spirv-val, pixel equivalence.

## 1. Result in one table

| Question | Answer | Class |
|---|---|---|
| Translates (`lagfx_air2spv_translate_module`)? | yes, both (since 2a18abd; `air2spv-readtex-layout-unit`) | `[host]` |
| `spirv-val` clean? | yes, both | `[host]` |
| Apple-measured reference for these kernels in the repo? | NO (section 3) | `[host]` inventory |
| Pixel equivalence with an independent C model derived from the AIR? | YES on lavapipe, through the real guest -> executor -> resolver -> translator path, 6 cases x 128 pixels: 768 of 768 SAME | model-derived, NOT Apple-measured |
| Pixel equivalence with Apple GPU output? | NOT shown, not showable with existing material | open |
| Anything the model cannot say | XR10 decoding, real guest pixel formats, Apple half rounding, A8 vs R8 plane choice | open |

## 2. Kernel semantics, read from the text AIR (llvm-dis-18 of the function bitcode inside the metallib wrapper)

Both are `air.kernel` with `air.thread_position_in_grid` (uint2 `index`). The only `air.*` calls are `air.get_read_sampler` (result used only as the sampler operand of the read; no filtering, `read` is an integer texel fetch), `air.read_texture_2d.v4f16(tex, sampler, <2 x i32> gid, <2 x i32> 0, i32 0 /*lod*/, i32 1)` and `air.write_texture_2d.v4f16(tex, gid, <4 x half>, 0, 2)`. Compile options: `denorms_disable`, `fast_math_enable`.

| | BlitInRGB_2P_XR10_A8 | BlitOutRGB_2P_XR10_A8 |
|---|---|---|
| args | tex0 `srcColor` `texture2d<half,read>`, tex1 `srcAlpha` `texture2d<half,read>`, tex2 `dst` `texture2d<half,write>`, `index`, `size` (`air.arg_unused`) | tex0 `src` `texture2d<half,read>`, tex1 `dstColor` `texture2d<half,write>`, tex2 `dstAlpha` `texture2d<half,write>`, `index` |
| buffers / constants / samplers | none | none |
| grid | one thread per texel, `gid.xy` = texel; no bounds check (the host must dispatch exactly the texture size) | same |
| arithmetic | none. `c = srcColor.read(gid)`, `a = srcAlpha.read(gid)`, result = `shufflevector(c, a, <0,1,2,4>)` = `half4(c.x, c.y, c.z, a.x)` | `s = src.read(gid)`; `dstColor.write(gid, half4(s.x, s.y, s.z, 0))`; `dstAlpha.write(gid, half4(s.w, s.w, s.w, s.w))` |
| colour space / matrix / range | NONE in the kernel | NONE |
| XR10 decode / alpha 8-bit | NOT in the kernel: the AIR only says `half`. "XR10" (10-bit extended range) and "A8" live in the pixel formats of the bound textures, converted by the texture unit on read/write. Which MTLPixelFormats the guest binds is not in the AIR (`[I]`: names suggest 2 colour-plane formats BGR10_XR-like + an 8-bit alpha plane) | same |

Consequence: the "arithmetic" to model is four channel selects plus a literal 0. The model is exact and needs no guesswork, but it also means the interesting part (XR10 decode, A8 semantics) is outside what the AIR can verify.

## 3. What exists as an independent reference

| Searched | Found |
|---|---|
| grep `Blit*_A8`, `XR10`, `A8` in docs/tests | triage doc finding 3, `air2spv-readtex-layout-unit.c`, `air2spirv.c` name list, `metal-ref-airref.h` selfcheck row: all translation / spirv-val only ("Pixels are NOT compared") |
| hand-written SPIR-V / AIR of these kernels | none (the hand-written `readtex_blit_{macos,ios}_f16.ll` are layout reproductions of the read call, not the kernels) |
| Apple fixtures `tests/fixtures/metal-ref/a17pro-ipados27.3/stage3/` (270 files: 266 `.bin`, manifest, capability, hashes, summary, README) | groups t1blend (blend states, rgba8/bgra8), t2acover, t2bring, t3sample, t4clear, t4loadstore, t5fbfetch. NO compute blit, NO XR10 / BGR10 format, NO half4 shuffle kernel. Only A8-related bytes: t3sample `read-a8unorm.bin` and `sample-a8unorm-*` (A8Unorm texture read/sample in a fragment shader). Those measure that Metal reads A8Unorm as (0,0,0,a); they do not run these kernels |
| captured guest input for these kernels (from the macOS guest) | none |
| expected output for these kernels | none |

## 4. The host test

`tests/arm64-blit-a8-pixels-lavapipe.c` (meson test "real Apple Blit*_A8 kernels, executor path on lavapipe vs AIR-derived C model" plus a mutation test that must fail). Path: synthetic guest memory -> set pipeline (208) / texture table (206) / dispatch (200) -> `lagfx_a64_cmp_resolve_default` (metallib extract, AIR translate) -> executor -> lavapipe -> guest pages read back. The resolver translates the FIRST kernel of a library, so for BlitOut the test flips the first `TYPE` stage byte of its guest copy of the metallib (container metadata only, AIR untouched). Grid 16 x 8 (distinct W and H so an x/y swap shows), groups 8 x 8.

Inputs (exactly representable halves): r = (1 + x + 16y)/256, g = (400 - 3(x+16y))/512 (up to 1.5), b = (x-8)(y-4)/32 (negative and > 1), colour alpha 0.75 - y/64 (must be dropped / replaced); alpha plane code = (17x + 3y) & 255 (contains 0 and 255); BlitOut alpha has two out-of-range values (1.5, -0.25) that clamp to 255 / 0 on an unorm store.

| Case | Formats (tex0 / tex1 / tex2) | SAME / 128 | max difference |
|---|---|---|---|
| In 1 | RGBA16F, R8Unorm, RGBA16F | 128 | colour 0 ulp; alpha 1 ulp (58 px) |
| In 2 | RGBA16F, RGBA16F (.r = 0.25 marks which element is taken), RGBA16F | 128 | 0 ulp |
| In 3 (labelled) | RGBA16F, A8Unorm, RGBA16F; model: Metal reads A8 as (0,0,0,a) so alpha 0 | 128 | 0 ulp |
| Out 1 | RGBA16F, RGBA16F, R8Unorm | 128 | colour 0 ulp; alpha 0 codes |
| Out 2 | RGBA16F, RGBA16F, RGBA16F | 128 | 0 ulp |
| Out 3 | RGBA16F, RGBA16F, A8Unorm | 128 | 0 codes |

Tolerance (stated before the run): colour channels bit-exact (half bit pattern, 0 ulp; no arithmetic touches them); alpha that passes through an unorm8 decode and a float -> half conversion at most 1 half ulp (justification below); alpha stored into an unorm8 target exact. Mutation (`LAGFX_TEST_MUTATION=1`: the model takes alpha from the colour plane) makes all In cases DIFFER (up to 14848 ulp), proving the comparison can fail.

Finding (host, lavapipe): in the R8 case the alpha is the float -> half RTZ value, not the RNE value, in 128 of 128 pixels (58 of them one ulp below RNE). The translated module has `OpFConvert` without an `FPRoundingMode` decoration, so the rounding is implementation-defined in Vulkan; lavapipe truncates. Metal converts float -> half round-to-nearest-even (`[I]`, from the Metal language specification, not measured here). Effect: at most 1 half ulp (about 2^-11 relative) on values that come through a float -> half conversion; invisible but not bit-exact. Product change that would pin it (not made, product frozen): decorate half-producing `OpFConvert` with RoundingModeRTE when `shaderRoundingModeRTEFloat16` is available.

## 5. What this proves and does not prove

| Proven (`[host]`, lavapipe) | Not proven |
|---|---|
| Translation, spirv-val, resolver binding map (textures 0..2 in argument order; read / write roles), executor dispatch and read-back produce, texel for texel, what the AIR says the kernels do for the 6 format combinations above | That an Apple GPU produces these bytes; that the model is right about Apple's A8 / R8 choice, XR10 decode, or half rounding; anything about the formats a real guest binds; the A8Unorm rows rest on Metal semantics (partly confirmed by Apple `read-a8unorm.bin` for a fragment read, not for these kernels) |
| The model comes from the same AIR, so this is self-consistency of translator + runtime with Apple's AIR semantics | Any statement about Apple GPU output |

## 6. What would be needed for an Apple-measured verification (no iPad request implied)

| Needed | Why | How it could be obtained |
|---|---|---|
| The MTLPixelFormats and sizes the guest binds for srcColor / srcAlpha / dst (BlitIn) and src / dstColor / dstAlpha (BlitOut) | the AIR is format-agnostic; XR10 decode and the A8 plane live there | existing guest command capture (texture table 206 + texture objects, tag 0x14 format byte) of a run that dispatches these kernels; or the Apple CI artifact / guest log if it already lists them |
| Raw bytes of the input planes at dispatch time (e.g. a small known frame: gradient with out-of-range values, alpha ramp with 0 and 255) | model input | guest memory dump of the texture pages (the executor already uploads them; a dump hook is the missing part, not done here) |
| Raw bytes of the output planes after the dispatch on the macOS guest (real Apple GPU) | expected output | same capture on the guest side, after completion (a macOS-guest Metal run reading back the textures, or the guest's own readback) |
| Optionally a macOS Metal harness that runs the metallib kernels on known XR10 / A8 textures and writes the bytes | would give an Apple-measured fixture without the iPad | needs a macOS machine / CI runner (not available on this host) |
