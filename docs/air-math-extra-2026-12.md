# AIR math extras, front_facing / sample_id, constexpr sampler coverage (Agent 5b)

Status classes: **properly implemented** (정상 구현), **temporary safety measure** (임시 안전조치), **diagnosis complete** (진단 완료), **not implemented** (미구현).
Host verification below means lavapipe (no GPU, no Apple device). Nothing here has device or guest evidence.

## Status table

| Item | Class | Evidence |
|---|---|---|
| atan2 / precise_atan2 / fast_atan2, f32+f16, scalar+vector | properly implemented (with a fix-up for +-0 operands) | `air2spv-mathx-lavapipe`, libm reference |
| asinh / atanh (plain, fast_, precise_), f32 + f16, scalar + vector | properly implemented since 2026-12-15 (round 5b-2): overflow for large |x| repaired (log|x| + ln2), +-0 sign kept, odd symmetry bit for bit; the accuracy floor near zero (4 u absolute) is a stated tolerance, see below | `air2spv-mathx-lavapipe` (72 probes, 0 element takes a deviation) |
| acosh (plain, fast_, precise_), f32 + f16 | overflow for large x repaired (properly implemented); the x < 1 -> quiet NaN fix-up STAYS a temporary safety measure (lavapipe answers -Inf for large negative x; whether other drivers do is unknown) | same |
| mix (plain, fast_, precise_) | properly implemented as GLSL FMix `x*(1-a)+y*a`: Apple's public MSL specification names this formula as one of the two allowed implementations (see "mix formula"); bit-for-bit equality with Apple hardware not verified | same, Metal spec text (WebFetch) |
| dot / fast_dot / precise_dot, scalar and vector, f16/f32 | properly implemented | same |
| acosh x < 1 | NaN fix-up (temporary safety measure for a driver deviation: lavapipe gives -Inf for large negative x) | same |
| front_facing (BuiltIn FrontFacing), sample_id (BuiltIn SampleId + SampleRateShading) | properly implemented, host-verified on lavapipe | `air2spv-face-sample-lavapipe`, `air2spv-msaa-builtins-unit` |
| sample_mask as fragment INPUT (`air.sample_mask` argument, BuiltIn SampleMask) | properly implemented on the host (shape + rendered meaning on lavapipe 4x MSAA); the INPUT spelling is INFERRED (no guest sighting, air2ir3 only names the output) | `air2spv-msaa-builtins-unit`, `air2spv-face-sample-lavapipe` part C |
| `air.get_read_sampler` | diagnosis complete; behaviour unchanged (typed OpUndef, unused value) | see below |
| constexpr sampler non-default fields | properly implemented decode; border colour and compare semantics not implemented / unverified | `air2spv-constexpr-sampler-unit` part C |
| function constants / global ctors | not implemented; diagnostic warning only | `translate.c` pick_body_fn |
| air2ir3 code reuse | not reused; `air.mix` and the hyperbolic rows read for comparison only | below |

## Tolerances (mathx test)

Reference: libm in double, rounded to the target format. NaN is never hidden by clamping.

* atan2 f32: 512 ULP regression bar. Measured max 347 ULP on lavapipe (Mesa implements atan2 via an approximation with ~4e-5 relative error). The repo oracle allows 4096 ULP for inverse trigonometry (comment in the oracle; the Vulkan spec table could not be re-read in this session, so the 4096 figure is second-hand). f16: 8 ULP (measured 1).
* asinh/acosh/atanh: f32 16 ULP, f16 8 ULP, plus an absolute floor of 4u for small |x| (log(1+small) loses relative accuracy). Measured 1-2 ULP outside the floor.
* mix: 2 ULP plus abs 4u(|x|+|y|), operand a restricted to [0,1] (Metal leaves other a undefined).
* dot: abs n*u*sum|x_i*y_i| + 1 ULP, IEEE NaN/Inf rules, signed zero checked when all products are zero.
* `precise_` spellings are held to C99 on every lane (NaN, Inf, +-0). Plain/fast_ skip non-finite operands.

## Measured driver (lavapipe) deviations and what the translator does about them

Class legend: repaired = the translator output no longer shows it; tolerance = the driver's accuracy, accepted with a stated bound; safety = temporary safety measure for a driver deviation.

| Deviation (lavapipe, GLSL.std.450 lowered by Mesa) | State | Where |
|---|---|---|
| atan2(+-0,+-0) returned +-3pi/4 and lost the sign of a -0 result | repaired (`atan2_zero_fixup`) | `translate_function.c` |
| asinh(+-x) / acosh(x) overflow to +-Inf for |x| > sqrt(max) (f32 1.8e19, f16 255) because x*x overflows | repaired (`hyp_fixup`): for |x| >= T (f32 2^16, f16 64) the result is log|x| + ln 2 (+1/(4x^2) is below half an ULP there); +-Inf operands still give +-Inf; NaN passes the ordered compares unchanged | same |
| asinh(-0), atanh(-0) lost the sign of the zero (log(1) = +0) | repaired: the zero result is the operand itself (ordered `x == 0`) | same |
| asinh / atanh odd symmetry | by construction: the driver is called on |x| and the result negated for `x < 0` (ordered), so f(-x) = -f(x) bit for bit. The test checks this over every pair of lanes whose operands differ by the sign bit | same, test |
| acosh(x < -1), large |x|: -Inf instead of NaN | SAFETY (temporary): `x < 1` (ordered) -> canonical quiet NaN; a NaN operand keeps the driver's NaN. Kept as a workaround of a driver deviation; no other driver was measured | same |
| absolute error ~ u near zero (log(1 + small) rounds 1 + small) | tolerance: floor 4 u absolute plus 16 ULP (f32) / 8 ULP (f16). Measured max outside the floor over the 54,930 compared hyperbolic elements: 1 ULP f32, 2 ULP f16 | test |
Other Vulkan implementations may differ; everything was measured on lavapipe only. Nothing was run on Adreno or Apple hardware.

Tolerance versus Metal's documented bounds (READ through WebFetch, the fetch tool returns a summary of the PDF, not verbatim text; Metal Shading Language Specification, Section 8.4): default single precision `asinh`/`acosh` <= 4 ULP, `atanh` <= 5 ULP, `atan2` <= 6 ULP (Table 8.1); half precision <= 1 ULP for all four (Table 8.3). The test tolerances above are looser (16 / 8 ULP f32 / f16 and the 4 u floor) because they were set from the repo oracle's class before this reading; measured values would meet 4 ULP in f32 outside the floor but NOT 1 ULP in f16 (2 ULP measured). They were not tightened in this round (a tightening would turn the f16 rows red, and the floor near zero has no counterpart in Metal's table). The translator output is therefore NOT claimed to meet Metal's documented half-precision accuracy.

Metal's fast-math table (Table 8.2, same caveat) defines the fast implementations as `asinh = log(x + sqrt(x*x + 1))`, `acosh = log(x + sqrt(x*x - 1))`, `atanh = 0.5 * log((1 + x) / (1 - x))`, i.e. exactly Mesa's formulas, and states that NaN / Inf inputs and outputs are undefined with fast math. So for `fast_` spellings an overflow to Inf for huge |x| is within Metal's own definition; the repair is applied to all spellings (the exact answer is a valid result of a permission, and the precise / default spellings, held to 4 ULP, must not overflow). Zero sign, odd symmetry and NaN for x < 1 are held to C99 (INFER: the specification text read does not state them).

Evidence of the repairs, mutation checks (each mutation applied by `sed` to `translate_function.c`, rebuilt, test run, source restored; results as printed):
* large-|x| path removed: 18 probes fail, first line `MISMATCH air.precise_asinh.f32 ... got inf (0x7f800000) want 89.4159851`; f16 `got inf (0x7c00) want 11.78125`.
* zero select removed: 30 probes fail, `zero sign: got 0 want -0` and `odd symmetry broken ... x=0x0: f(x)=0x0 f(-x)=0x0`.
* negation removed: `got 4.59162855 want -4.59162864`.
* acosh domain fix-up removed: `got inf want NaN` (acosh x < 1).
* ln 2 constant changed to 0.70: `898 ulp > 16`; f32 threshold raised to 1e30: `got inf want 46.7448502` (operand 0x60ad78ec); f16 threshold raised to 0x7800: `got inf (0x7c00) want 7.6015625`.
Existing fixtures whose SPIR-V changed: only `mathx_05`, `mathx_06`, `mathx_07` (the three modules that carry asinh / acosh / atanh; generated by `gen-mathx-probes.py`, no committed SPIR-V golden). All 8 mathx modules and the 354 repository `.bc` files translate; the 354 translate byte-identically to the pre-change binary except the three above (the other 351 contain no hyperbolic call); `spirv-val --target-env vulkan1.2` is clean on `mathx_00..07`.

## mix formula

Public documentation (READ through WebFetch of Apple's Metal Shading Language Specification PDF, Table 6.1 in Section 6.3, retrieved 2026-12-14; the fetch tool summarises, so the wording below is as returned, not a checked verbatim copy): "T mix(T x, T y, T a) Returns the linear blend of x and y implemented as: x + (y - x) * a or: (1 - a) * x + a * y. a needs to be a value in the range 0.0 to 1.0. If a is not in the range 0.0 to 1.0, the return values are undefined." `mix` is not listed in the ULP tables 8.1-8.3 (summary of the fetch).
Consequences: (1) the earlier statement of this document ("Metal documents mix as x + (y - x) * a") was incomplete: the specification names both forms, and GLSL FMix `x*(1-a)+y*a` is the second, so the translator's FMix is one of the two documented implementations, not a deviation. (2) For a outside [0,1] the result is undefined in Metal; the test skips those lanes. (3) The two forms still differ in rounding, in the zero sign of mix(-0,-0,a) and for Inf operands; which one Apple hardware executes, and whether it is bit-identical to FMix, is NOT verified (no Metal run). The test accepts 2 ULP plus an absolute term, computed against the exact `x + (y - x) * a` in double (equal to the other form in exact arithmetic), and skips the zero-sign / Inf cases for that reason.
air2ir3 (MIT) lowers `air.mix` as `x + (y - x) * a` (separate fsub, fmul, fadd): `src/air2ir3/translator_calls.cpp:86`, and `src/part_ops.txt:75` (data file). That is the first documented form, written by the air2ir3 author; it is not evidence of what Apple's compiler or hardware does (it is an implementation choice for Adreno), and the plain `air.mix` spelling only (`base("mix")`; the `fast_` / `precise_` spellings are not matched there). No change to the lowering was made: no independent evidence that FMix is wrong, and the specification allows it. Cheap independent source (not done, needs a macOS runner): compile one MSL `mix` kernel with `xcrun metal` and read which instruction sequence Apple's compiler emits into the AIR (fsub/fmul/fadd versus fmul/fma), then run it on a device.

## front_facing / sample_id

* front_facing: i1 fragment input, BuiltIn FrontFacing (17). sample_id: 32-bit integer input, BuiltIn SampleId (18), Flat, plus OpCapability SampleRateShading. No Location is consumed. A wrong argument width is refused through iface_refuse.
* Device gate: new `LAGFX_VK_CAP_SAMPLE_RATE` (name `sample_rate`, from `sampleRateShading`).
* Test: raw Vulkan on lavapipe, two triangles of opposite signed area under four cull/frontFace cases, and a 4x MSAA resolve (R = mean sample id 1.5, G = mean of squares 3.5) with sampleShadingEnable false and true. Sample positions and Apple's sample numbering are host-unverifiable.

## sample_mask (fragment input)

* AIR: a fragment argument whose stage-in key is `air.sample_mask` (the input list of the `air.fragment` node; the OUTPUT spelling `air.sample_mask` in the output list is still unkeyed and unhandled, translation behaviour of such modules is unchanged). Type uint32 (any other width is refused through `iface_refuse`). The INPUT spelling is INFERRED from the MSL attribute name and from air2ir3's use of the same tag for the output; no guest module of the repos or of the 68 export modules carries it (checked with `llvm-dis` of every export `.bin` and every repository `.bc`: the only hit is the hand-written fixture).
* SPIR-V: BuiltIn SampleMask (20), a variable `Input` of type `uint[1]`, decorated Flat (integer fragment input), element 0 loaded through one `OpAccessChain` with the constant 0 as the argument value. No capability beyond Shader and no new device feature: not SampleRateShading, `LAGFX_VK_CAP_SAMPLE_RATE` is not required (CHECKed through `lagfx_spv_required_caps_ex`: mask 0x2001, no sample_rate bit). A shader that reads the mask still runs per pixel; only `[[sample_id]]` or an explicit pipeline setting turns on per-sample shading.
* Host tests: `air2spv-msaa-builtins-unit` (exactly one SampleMask variable, Flat, no Location, no capability 35, constant index 0, spirv-val vulkan1.2) replaces the former KNOWN-GAP line. `air2spv-face-sample-lavapipe` part C renders 4x RGBA16F with the resolve and the fragment `float(mask)`: without sample shading every pixel resolves to R = 15 (mask 0xF), except the 16 pixels of the diagonal along which the covering triangle is clipped into two triangles (lavapipe split, INFERRED from the values): there the samples are shared between two primitives and the accepted values are the resolves of every split of the four samples (R = (m*|S| + (15-m)*(4-|S|))/4; the measured 7.5 is the 2 + 2 split). With sampleShadingEnable = TRUE every pixel resolves to R = 3.75 (masks 1, 2, 4, 8; the "invocation sees only its own sample's bit" reading is INFERRED from the OpenGL / GLSL text, and lavapipe agrees).
* Mutation checks: SampleMask handling disabled -> unit test `exactly one BuiltIn SampleMask variable (0)` and lavapipe part C `0 of 256 pixels resolve to R = 15` (the argument is then an OpUndef, rendering 0); Flat removed -> `sample_mask (integer Input) is decorated Flat (0)`. A constant index of 1 instead of 0 is NOT caught by lavapipe nor by spirv-val (an out-of-range access of a one-element array); the unit test therefore checks the index constant itself (`1 with another index`).
* Not verified: Apple's sample numbering and the exact bit meaning of Metal's `[[sample_mask]]` input (Metal: coverage mask, bit i = sample i is covered [INFER]); any device. Unaffected shaders: the keyed path only changes for a fragment argument keyed `air.sample_mask`; the other 354 repository `.bc` translate byte-identically (unkeyed `air-translate`), and no export module has such an argument.

## air.get_read_sampler

Placeholder sampler operand of `air.read_texture_*`; texture reads take no sampler. The value is used only as that operand in the 3 repo fixtures and the 2 `default.metallib` blit kernels; lowering never reads it. air2ir3 (MIT) also treats it as no sampler. It occurs in 0 of the 200 functions of the 4 exports that have dumps. The third-party corpus (18 sites in 16 modules per `spec-audit.md`) was not available, so safety there is unproven. Decision: no change (making it a lowered no-op would only matter for a future strict default; `docs/opundef-audit.md` already records this). `LAGFX_STRICT_INTRINSICS` stays opt-in; `LAGFX_LOG_UNLOWERED` unchanged.

## constexpr sampler tests

Added part C (independent builder, all address modes per axis, bicubic/mip filters, pixel coords, compare 0..15, aniso 1..16, LOD clamp halves, every single bit 56..62 rejected, bit 63 required). Not covered: border colour (no decoding exists, bits required 0), the hardware meaning of non-8 compare values, any device-side sampling with them. Masks not loosened.

## Provenance (air2ir3)

No air2ir3 code was copied or imported. Behaviour of `air.get_read_sampler` was read in MIT-licensed files `src/air2ir3/translator_insts.cpp` and `translator.cpp` (commit 55865cc8, SPDX MIT); a grep of the data file `src/part_ops.txt` (no per-file SPDX, covered by the repository MIT LICENSE) showed the same fact.

Round 5b-2 (2026-12-15): additionally read, for the `air.mix` / hyperbolic comparison only and not copied or adapted, `src/air2ir3/translator_calls.cpp` lines 59-97 (SPDX-License-Identifier: MIT in line 1) and `src/part_ops.txt` line 75 (data file, no per-file SPDX, covered by the repository MIT LICENSE, "Copyright (c) 2026 The Snapintosh contributors"), same clone `/tmp/ext/air2ir3` at commit `55865cc84c1523d48fa469fff693c2164bf9c1b9`. A `grep -l mix` over `src/` also opened `src/nirexec.cpp`, `src/parts/tail.cpp` and `src/air2ir3.v0-prototype/translator_calls.cpp` (printing only the file names; their licence lines were not checked and their content was not read). No code was imported, so there is no verbatim-import commit and no adaptation commit and nothing to add to a third-party notice. No GPL / LGPL / AGPL / unknown-licence file and none of Reims-vGPU, apple-silicon-anyos, Hamachi, iDroid, Simbox was opened.
