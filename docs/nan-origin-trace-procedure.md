# Procedure: tracing the origin of NaN in the Y700 logs (Swap 64, 2,240 pixels, Pass 166, Pipeline 103) once the logs arrive

Status: PROCEDURE ONLY. The Y700 logs that report NaN at Swap 64 (2,240 pixels, Pass 166, Pipeline 103) were not in the workspace when this was written (2026-12-15). Nothing below is a finding; the numbers of that report are quoted from the request, not from a log. No source was changed, and nothing here has been run against such a log.

Related: `docs/final-composite-buffer-dump-design.md` (section "NaN first-occurrence attribution"), `src/protocol/arm64_nanattr.c` (the `g7-nan-first` / `g7-nan-next` lines), `src/protocol/arm64_resources.c` (the `g7-gpu-image-fp` line). Both observers only count; nothing is clamped or replaced, and a NaN must not be hidden while debugging either.

## 0. Preconditions to check first (each yes/no, from the log or the run configuration)

1. `LAGFX_ARM64_NAN_ATTR=1` was set (otherwise no `g7-nan-*` line exists and step 2 is impossible; `g7-gpu-image-fp` comes from the swap probe alone).
2. `LAGFX_ARM64_DUMP` (pipeline dump) and, for step 5, `LAGFX_ARM64_DUMP_FINAL=1` / `LAGFX_ARM64_DUMP_DATA` were set: they decide whether the AIR / SPIR-V and the buffers of Pipeline 103 are available.
3. Which build and which `LAGFX_COLOR_DONTCARE_LOAD` setting were used (the module reports the guest's load action; the Vulkan side keeps DONT_CARE by default).
4. The cap of the observer: 8 logged passes, 512 copies per run, 16 per exec, 2048 MB budget, 64 MiB per target; any `skipped_*` counter (`skipped_budget`, `skipped_irrelevant`, `skipped_format`, `skipped_msaa`) that is non-zero for the pass of interest means the pass may have been seen only partly or not at all.

## 1. Read the census of the swap

From the `g7-gpu-image-fp` line of swap 64: `nan_px`, `sign-bit-set`, `inf_channels`, `gt1_channels`, `first_nan=(x,y)`, `raw=` (the 8 bytes of the first NaN pixel), `nan_bbox`. Questions:
* Does `nan_px` equal 2,240? Is it a clean rectangle (compare `nan_bbox` area with `nan_px`; 2,240 = 40 x 56 = 28 x 80 = 32 x 70 etc., so the bbox says which, if any)? A full bbox suggests one draw or one primitive set, a scattered set suggests data dependence.
* Sign bit and payload of `raw`: a quiet NaN with the canonical payload (RGBA16F 0x7e00, RGBA32F 0x7fc00000) is typical of an arithmetic result (0/0, inf - inf, 0 * inf, sqrt(-x), log(-x) in a driver); a different payload or sign suggests a copied value (texture / buffer content) rather than an operation. Do not conclude from this alone.
* `inf_channels`: Inf next to NaN suggests an overflow or a division by zero upstream.

## 2. Find the attribution lines

`grep -n "g7-nan-first\|g7-nan-next"` in the same run. Take the line whose `pass=` is 166 (and `pipe_ref=103`). Read in this order:
1. `kind=` and what it implies:
   * `created_in_this_pass`: the target had no NaN before, no sampled input had NaN, so the fragment function of this pass (or the clear / blend of it) produced it. Continue with step 3.
   * `propagated_from_input` (`inputs_with_nan` > 0): a sampled input was already NaN; `producer_pass=` names the earlier pass. Repeat step 2 for that pass (it should have its own `g7-nan-*` line, unless it is beyond the 8 logged passes: say so).
   * `present_before_pass_uninitialised`: the "before" copy already held NaN, the load action is Load / DontCare without an earlier recorded write: uninitialised memory. Check `load=`, `written_before=`; this is a resource-management question, not a shader one.
   * `load_without_prior_write_unverified`, `carried_by_load_from_earlier_write`, `created_by_nan_clear_colour`: as the name says; for the clear case check the clear colour that the guest sent.
2. `inputs=`, `inputs_with_nan=`, `inputs_unchecked=`: unchecked inputs mean "created" may in fact be "propagated" through a texture that was not read back. Quote this limit in any conclusion.
3. `fs=` (fragment function name), `fs_spv_hash=`, `pipe_hash=`, `blend=` / `blend_set=` / `write_mask=`, `draws=lo..hi (n=)`, `first_nan_px=`.
4. If `draws=lo..hi` spans many draws, the pass cannot say which draw created it: see step 5.

## 3. Identify the shader of Pipeline 103

1. With `LAGFX_ARM64_DUMP` the pipeline files are under the dump directory (file names carry the pipeline ref / hash; check `pipe_hash` / `fs_spv_hash` against them). If the dump is missing, state "AIR not available" and stop this step; do not reconstruct a shader from the name.
2. Disassemble the fragment AIR (`llvm-dis-18`) and the translated SPIR-V (`spirv-dis`, `examples/air-translate` or the dump's own SPIR-V). Then list, in the fragment function, every operation that can create NaN or Inf from finite input, in this order of suspicion:
   * `air.{fast_,precise_}{asinh,acosh,atanh,atan2,log,log2,log10,pow,powr,sqrt,rsqrt,fmod,normalize,length}`, division (`fdiv`), `air.mix` with `a` outside [0,1] (undefined in Metal), `0 * Inf`, `inf - inf`;
   * for each, the operand range that makes it NaN (acosh x < 1, atanh |x| > 1, log / sqrt of a negative, pow of a negative base, normalize of a zero vector, 0 / 0).
   Cross-check the translation of these against `docs/air-math-extra-2026-12.md`: since 2026-12-15 the translator itself returns NaN for acosh(x < 1) (C99 domain rule) and repairs overflow of asinh / acosh; a NaN that appears with a build older than `92d0722` (hyperbolic repair) may come from the translator's driver deviations. Compare the build id of the log.
3. Check whether the operands come from a texture sample, a buffer or an interpolant: a 2,240-pixel region is more consistent with data (a sampled region, a primitive) than with a global constant.

## 4. Reproduce on the host without changing the shader

1. `LAGFX_LOG_UNLOWERED=1` translation of the fragment AIR: any `g7-xlate-unlowered-sum` line whose `reach` includes `colour` means a non-lowered `air.*` call may feed the colour output (the value is an OpUndef: an undefined value can look like NaN on a device). That is the first thing to rule out.
2. Run the same fragment AIR through `examples/air-translate`, validate (`spirv-val --target-env vulkan1.2`), and run it on lavapipe with operands chosen from step 3 (use the repository's probe harness style: `tests/air2spv-mathx-lavapipe.c`, independent expected values from libm in double). A host result of NaN with the same operands localises it to the translation / the function; a host result that is finite while the device gives NaN points at the device driver (Adreno), at a different operand set, or at an undefined value; in that case say "host cannot reproduce" and do not claim a cause.

## 5. Narrow the draw and the data

* With `LAGFX_ARM64_DUMP_FINAL=1` and `LAGFX_ARM64_DUMP_DATA`, take the buffers and textures bound to the draws `draws=lo..hi` of pass 166 (see the design document for the record format) and look for NaN / Inf / denormal values in the inputs of the first NaN pixel (`first_nan_px`). A NaN already in a buffer is a data problem upstream (a previous pass, an uninitialised allocation).
* If only one draw of the range can touch `first_nan_px`, state which one and why (viewport / scissor / vertex data); otherwise say "not narrowed".

## 6. Report format (what to deliver, no more than the evidence shows)

For each of the questions: Swap 64 census (numbers copied from the log), the `g7-nan-first` / `g7-nan-next` lines for pass 166 (copied), kind and its limit (`inputs_unchecked`), pipeline 103 shader identity (hash, function), candidate operations with the operand range that gives NaN, host reproduction result (reproduced / not reproduced / not attempted), and a separate list of what is unverified. Use the four status classes (properly implemented / temporary safety measure / diagnosis complete / not implemented) only for what the code does, not for the cause of the NaN. Never propose clamping, `isnan` replacement or saturation of the output as a fix for the symptom; a fix must remove the cause or be an explicitly labelled temporary safety measure with its own test.
