# AIR math extras, front_facing / sample_id, constexpr sampler coverage (Agent 5b)

Status classes: **properly implemented** (정상 구현), **temporary safety measure** (임시 안전조치), **diagnosis complete** (진단 완료), **not implemented** (미구현).
Host verification below means lavapipe (no GPU, no Apple device). Nothing here has device or guest evidence.

## Status table

| Item | Class | Evidence |
|---|---|---|
| atan2 / precise_atan2 / fast_atan2, f32+f16, scalar+vector | properly implemented (with a fix-up for +-0 operands) | `air2spv-mathx-lavapipe`, libm reference |
| asinh / acosh / atanh (plain, fast_, precise_) | properly implemented; overflow and zero-sign deviations are documented driver behaviour, not fixed | same |
| mix (plain, fast_, precise_) | properly implemented as GLSL FMix; Metal formula equivalence INFERRED | same |
| dot / fast_dot / precise_dot, scalar and vector, f16/f32 | properly implemented | same |
| acosh x < 1 | NaN fix-up (temporary safety measure for a driver deviation: lavapipe gives -Inf for large negative x) | same |
| front_facing (BuiltIn FrontFacing), sample_id (BuiltIn SampleId + SampleRateShading) | properly implemented, host-verified on lavapipe | `air2spv-face-sample-lavapipe`, `air2spv-msaa-builtins-unit` |
| sample_mask as fragment INPUT | not implemented (printed KNOWN-GAP) | `air2spv-msaa-builtins-unit` |
| `air.get_read_sampler` | diagnosis complete; behaviour unchanged (typed OpUndef, unused value) | see below |
| constexpr sampler non-default fields | properly implemented decode; border colour and compare semantics not implemented / unverified | `air2spv-constexpr-sampler-unit` part C |
| function constants / global ctors | not implemented; diagnostic warning only | `translate.c` pick_body_fn |
| air2ir3 code reuse | not reused | below |

## Tolerances (mathx test)

Reference: libm in double, rounded to the target format. NaN is never hidden by clamping.

* atan2 f32: 512 ULP regression bar. Measured max 347 ULP on lavapipe (Mesa implements atan2 via an approximation with ~4e-5 relative error). The repo oracle allows 4096 ULP for inverse trigonometry (comment in the oracle; the Vulkan spec table could not be re-read in this session, so the 4096 figure is second-hand). f16: 8 ULP (measured 1).
* asinh/acosh/atanh: f32 16 ULP, f16 8 ULP, plus an absolute floor of 4u for small |x| (log(1+small) loses relative accuracy). Measured 1-2 ULP outside the floor.
* mix: 2 ULP plus abs 4u(|x|+|y|), operand a restricted to [0,1] (Metal leaves other a undefined).
* dot: abs n*u*sum|x_i*y_i| + 1 ULP, IEEE NaN/Inf rules, signed zero checked when all products are zero.
* `precise_` spellings are held to C99 on every lane (NaN, Inf, +-0). Plain/fast_ skip non-finite operands.

## Measured driver (lavapipe) deviations

* atan2(+-0,+-0) returned +-3pi/4 and lost the sign of a -0 result: fixed in the translator (`atan2_zero_fixup`).
* acosh(x < -1) with large |x| gave -Inf: fixed (`acosh_domain_fixup`, quiet NaN).
* asinh/acosh overflow to +-Inf for |x| > sqrt(max) (f32 1.8e19, f16 255): NOT fixed, counted as stated deviations (result must still be Inf of the right sign).
* asinh/atanh lose the sign of +-0: NOT fixed, counted.
Other Vulkan implementations may differ; these were measured on lavapipe only.

## mix formula

Metal documents mix as x + (y - x) * a. GLSL FMix is x * (1 - a) + y * a. They differ in rounding, in the zero sign of mix(-0,-0), and for Inf operands. The translator emits FMix for every spelling. Whether Apple hardware matches x + (y-x)*a bit for bit is INFERRED (not verified; no Metal run). Not changed.

## front_facing / sample_id

* front_facing: i1 fragment input, BuiltIn FrontFacing (17). sample_id: 32-bit integer input, BuiltIn SampleId (18), Flat, plus OpCapability SampleRateShading. No Location is consumed. A wrong argument width is refused through iface_refuse.
* Device gate: new `LAGFX_VK_CAP_SAMPLE_RATE` (name `sample_rate`, from `sampleRateShading`).
* Test: raw Vulkan on lavapipe, two triangles of opposite signed area under four cull/frontFace cases, and a 4x MSAA resolve (R = mean sample id 1.5, G = mean of squares 3.5) with sampleShadingEnable false and true. Sample positions and Apple's sample numbering are host-unverifiable.

## air.get_read_sampler

Placeholder sampler operand of `air.read_texture_*`; texture reads take no sampler. The value is used only as that operand in the 3 repo fixtures and the 2 `default.metallib` blit kernels; lowering never reads it. air2ir3 (MIT) also treats it as no sampler. It occurs in 0 of the 200 functions of the 4 exports that have dumps. The third-party corpus (18 sites in 16 modules per `spec-audit.md`) was not available, so safety there is unproven. Decision: no change (making it a lowered no-op would only matter for a future strict default; `docs/opundef-audit.md` already records this). `LAGFX_STRICT_INTRINSICS` stays opt-in; `LAGFX_LOG_UNLOWERED` unchanged.

## constexpr sampler tests

Added part C (independent builder, all address modes per axis, bicubic/mip filters, pixel coords, compare 0..15, aniso 1..16, LOD clamp halves, every single bit 56..62 rejected, bit 63 required). Not covered: border colour (no decoding exists, bits required 0), the hardware meaning of non-8 compare values, any device-side sampling with them. Masks not loosened.

## Provenance (air2ir3)

No air2ir3 code was copied or imported. Behaviour of `air.get_read_sampler` was read in MIT-licensed files `src/air2ir3/translator_insts.cpp` and `translator.cpp` (commit 55865cc8, SPDX MIT); a grep of the data file `src/part_ops.txt` (no per-file SPDX, covered by the repository MIT LICENSE) showed the same fact.
