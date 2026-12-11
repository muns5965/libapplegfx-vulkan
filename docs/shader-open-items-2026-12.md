# Shader / pipeline open items, host findings of 2026-12-10 (PSO 33, Qualcomm -13, skipped AIR-corpus tests)

Scope: host only (lavapipe, spirv-val, spirv-dis, the repo's own tools) on the two device exports already uploaded: `g7_export_20261208-145711-397` (1 bundle) and `g7_export_20261208-202042-381-2` (8 bundles) plus `g7_lagfx_1796728842381.txt` (same run as the second export: Adreno (TM) 730, API 1.1.128, stock driver 0x80267060, translator e61b466cf5f9). Nothing here is device-verified. No product code was changed: no defect or safe workaround that is not already in the tree was found.

## 1. What the 2026-12-08 Adreno 730 run adds (new, from the bundles and the log)
- 11 `vkCreateGraphicsPipelines failed (-13)` lines = 8 distinct bundles. 6 of the 8 bundles are SMALL: vs 1,628 B (`air.vertexFetchFunction`, hash 8644de3a) + fs 1,272 B or 1,524 B (A2Xhfc / A2Xhfcu / A3Xhfc / BclrA3Xhfc). The 2 others are A2Xghfc (fs 286,428 B, vs VfxXgh 7,996 B, no vertex inputs), colour formats 44/97 and 97/97.
- The small fragment shader is trivial (disassembled: load Location 1 as float4, half4 round trip, store Output 0; the unused SSBO at binding 16 stays declared). Its vertex shader declares 4 vertex inputs (Location 0..3) and reads only 0 and 3; Locations 1 and 2 (`lagfx_vin_u`, `lagfx_vin_u_0`) are never loaded.
- The existing default-ON fallback variant 4 (`pipeline-fallback ... BUILT with unread Location inputs removed`, pipeline_build.c, matrix row M22 of the 2026-12-05 run) built 9 of the 11 failures in this run. So the small -13 class is already self-healed on this driver; it costs one failed `vkCreateGraphicsPipelines`, one ERROR log block and one bundle dump per pipeline (8 bundles in this run).
- The residual -13 on this device is only A2Xghfc (2 pipelines). Variant 4 does not apply to it: all 7 FS Input variables and BuiltIns are loaded (1 use each), so `drop_unused_inputs` finds nothing and no retry is made. This matches the Adreno 840 history in `docs/research/uber-13-host-analysis.md` (same module family, same structure facts: 56 functions, 936-block entry, Locations 3 and 5 loaded 2,287 instructions before use, 2 input attachments at binding 41/42, 0 Int64 ALU ops).

## 2. Replay of all 9 bundles on lavapipe with the validation layer (this was the skipped test)
`tools/replay-pipefail-validate.sh /tmp/e-build <dump dirs>`: 9 bundles replayed, 0 with validation errors. The 8 -13 bundles build here ("does NOT reproduce (recorded -13)") with no VUID outside the allow list; the one recorded SUCCESS (Turnip slow-build bundle, fs e4c7202a) reproduces as built. So the -13 is specific to the Adreno stock driver; nothing in the modules violates the Vulkan spec as far as the layer 1.3.275 knows.

## 3. Ruled out / still open
- Ruled out by device or host data: capability support (Float16, Int8, 8/16-bit storage are supported and enabled on this device, g7-vkdev log), spec validity (above), state/layout/format (earlier matrix), module size alone (a 1.2 KB fragment shader failed, but because of the VS inputs, see 1).
- Open, unchanged ranking (uber-13-host-analysis.md section 5): live Location-input loads x body size (CH10/CH11 flip), live range (YSINK), fbfetch (FBKDL), size threshold (XG*). Row order there is still the right one. The Adreno 730 data does not change it, except that the 730 and 840 fail on the same module family, so one fix should cover both.

## 4. Not done on purpose
- Applying variant 4 BEFORE the first attempt on Qualcomm (vendor 0x5143): would save 9 failed compiles, 9 ERROR blocks and 8 bundle dumps per run on this device. It is an optimisation of a path that works, not a defect, and it changes the first-attempt module for a whole vendor without a device check, so it was not made. If wanted: gate by vendorID, keep the failing-path behaviour as the safety net, and count `pipe_fallback_built` to see the effect.
- PSO 33: only defined in the audit as the "pipefail bundle replay reproduction path" gap (docs/audit/TEST_COVERAGE.md). The replay path now ran on real bundles (section 2). There is no other definition of a "PSO 33 mismatch" in the repo's ledger or docs that I could find; the item should be re-stated by the reviewer (which counters disagree) before work on it.

## 5. The 6 skipped tests: what runs now with the real inputs on hand
| test | input | result here |
|---|---|---|
| pipefail bundles replay | `LAGFX_PIPEFAIL_CHECK_DIR` = the export `dump` dirs | RAN: 9 bundles, 0 validation errors |
| uber shader offline translation | `LAGFX_UBER_AIR` = `pipefail_60ad9287fcc05086/fs.bc` (A2Xghfc AIR, 75,600 B) | OK |
| gep chains REAL A2Xghfc | same file | OK |
| DCE module builds a pipeline | `LAGFX_DCE_SAMPLE` = a fragment .spv (e.g. that bundle's fs.spv; a .bc is the wrong kind) | OK |
| path_cubic REAL | `LAGFX_REAL_PATH_CUBIC_AIR` (S26 capture pass 39 draw 108) | cannot run: that capture is not in the exports on hand |
| shader translate (unit) | needs an `llc` with the spirv64 target (host LLVM 18 has none) | environmental, cannot run here |
The four runnable ones are not in CI because the AIR is Apple-derived and is not stored in the repository.

## 6. What a device run must produce next (smallest useful)
1. Rows R0V, CH11, IW1.all, XG354.null, YSINK, FBKDL, LKALL of uber-13-host-analysis.md section 5 on the current APK, one build per row, with the log lines `reduce: row=... result=...` and the final `pipe_fallback_built` / `g7-gpu-pipe` counters.
2. For the small class (optional): the same run with `LAGFX_PIPE_FALLBACK_UNUSED_IN=0` to confirm, from one log, that those -13 come back unhealed (the two outcomes are both already in the 2026-12-05 and 2026-12-08 logs, so this is confirmation only).

## A2Xghfc -13 on Adreno 730: measurements and variant 5 (2026-12-11)

Device data (Y700, run 20261211-001843-269, refs 39 and 43, VS b3ff20df / FS a08c83bf, 286,428-byte FS, 7,996-byte VS, colour formats 44 + 97, 2 colour attachments both written, 30-32 layout bindings with 2 input attachments, driver build 700cfb7ebe / compiler EV031.36.08.30):

- Pipeline matrix: only M11a (real VS + stub FS) and M16 (stub + stub) BUILT. All 25 other rows FAIL, including SPIR-V 1.3, OpUndef rewrites, layout variants (ANGLE-style input-attachment block, separate set, all-stage bindings), legacy render pass + self-dependency, DCE, flatten, splat, M21 chain, M23. So the pipeline STATE and the vertex stage are fine; the fragment BODY is what the driver refuses. M11b (stub VS + real FS) also fails, which is only suggestive (stub VS cannot feed the varyings).
- Descriptor counts are 1 per binding and within the device limits (input attachments 2 <= 8), so no limit violation.
- Recovered refs (30/45/90/140): 1.3-1.6 KB FS, 1 written output; they were rescued by variant 4 (unread VS inputs removed). Failing refs: 286 KB FS, 56 functions, 353 Function variables with 2,211 loads / 1,478 stores and 0 OpPhi, 597 selection merges, 14 loops, 2 OpImageRead of input attachments, 48 ImageQuerySize, SPIR-V 1.4, VariablePointersStorageBuffer + 32 pointer parameters.
- No single feature separates them in the data we have. NOT established which construct the driver rejects.

Variant 5 (default ON, `LAGFX_PIPE_FALLBACK_SSA=0` opts out): after variants 1/4 (and the opt-in ones) failed with -13 and only for a fragment module of at least 64 KiB, the fragment module is rebuilt with `lagfx_spv_ssa_promote(LSSA_DCE | LSSA_MAXPHI(8))` (meaning-preserving). It never changes the first-try path or small modules. Whether Adreno builds the promoted module is UNKNOWN until a device run; the log line `pipeline-fallback: ... SSA-promoted` / `SSA-promoted fragment variant also failed to build` and `pipe_fallback_built` tell. Host test: `pipeline-fallback-draw-lavapipe` block D (fake driver refuses a >=64 KiB fragment module that still has a Function variable; variant 5 builds and draws pixel-identical; opt-out stays failed; a small module is not promoted).

## AIR to SPIR-V translation gaps: ranked, with evidence (2026-12-11, host only, Agent 5)

Question asked: which translation gaps are backed by evidence we already hold and can be implemented without new device data? Answer: none that meets that bar. What was checked, in order:

**Evidence base.** The real A2Xghfc AIR and every other function captured in the Y700 export (`g7_export_20261211-001843-269`, `dump/`): `dump-translate` over all of it translates 46 functions, 0 failed, with `LAGFX_STRICT_REPL_UNDEF=1` and `LAGFX_STRICT_UNLOWERED=1` also giving 0 failures. The undef summary reports 0 modules with a possibly-undefined value in control flow, 0 stores of possibly-undefined values and 149 undef values used; no translator-generated replacement was refused under the strict switch (the 149 are LLVM undef/poison values in the AIR itself, not helper stand-ins). The device log of that run has 0 `arm64 translate: ... not translated` lines and 0 `cannot be narrowed or lowered` lines: every module the guest sent was translated. The run used the Recovery menu only, so it contains no compute kernel and cannot say anything about compute translation.

**The 11 `module not translated: 64-bit data (i64 constant beyond 32 bits ...)` warnings of that log are not failures.** Adreno 730 reports `shaderInt64` unsupported, so the translator first narrows i64 to 32 bits; three constants (`0x807bff0000080092`, `...88000`, `...88a00`, address-like values) are not narrowable, the narrowing attempt is abandoned, and `translate.c` retries with the 64-bit integers lowered to word pairs (`spv_lower_int64.c`). That retry succeeded every time (the A2Xghfc fragment module was built right after the warning). The warning text was misleading; it now says the narrowing attempt was refused and a lowering retry follows (wording only, no behaviour change).

**Ranked gap list** (what the translator still refuses or does not translate; none of these is exercised by a shader captured so far):

| rank | gap | seen in a captured shader? | semantics from documentation alone? | status / what it needs |
|---|---|---|---|---|
| 1 | SIMD active-lane family (`simd_ballot`/`all`/`any`/`is_first`/`active_threads_mask`/`broadcast_first`, `quad_all`/`quad_any`): a compute kernel using one is not built (`lagfx_air2spv_last_unsupported_simd`) | no | no: needs the exact AIR spelling, the active-lane mask width/type and the interaction with divergent control flow of the dispatcher | blocked: an AIR capture of a kernel that uses them (reductions, scans, shuffles, broadcast are translated already) |
| 2 | Imageblock (`air.imageblock` kernel arguments): refused explicitly since lagfx 7263276 | no | no: the memory model and tile layout are not specified | blocked: a macOS 27 glass/blur AIR capture |
| 3 | Argument buffers (tier 2 style): no translation; `gpuResourceID` registry exists with no consumer | no | no | blocked: an AIR capture that dereferences an argument buffer plus the ICB/function-table consumer; `ArgumentBuffersTier` stays 1 |
| 4 | Multisample texture reads / sample builtins: counted by `msaa_air_scan`, not translated (spelling unverified, see `msaa_air_scan.h`) | not counted on this run's data | partly | blocked: an AIR sample that names the real spellings |
| 5 | Atomics the translator declines (float min/max needs `AtomicFloat32MinMaxEXT`, float cmpxchg, odd operand counts): the module is not built, never silently degraded | no | yes for the operation itself, but the capability tracking and a real shader that needs it are missing | not implemented on purpose: no shader asks for it; add when a rejected-module log line names it |
| 6 | Helper functions taking `texture2d_array` / `texture1d_array` are not registered (`translate_function.c` helper registration) | no | yes | not implemented on purpose: no captured helper uses it |
| 7 | Threadgroup arguments not indexed through `air.location_index`, or with element types other than 32/64-bit int/float: kernel refused | no | yes | not implemented on purpose: no captured kernel; refusal is counted and logged |
| 8 | 64-bit data that is genuinely 64-bit (bit-count/mulhi helpers, overflow intrinsics, `i64` reinterpreted as pointer): the narrowing path refuses and the lowering path handles the integer subset (`spv_lower_int64.c` refuses other opcodes) | yes (3 address-like constants; lowering works) | yes | covered for the observed shaders; extending the lowered subset needs a shader that is refused |

Why nothing was implemented: items 1 to 4 need AIR the repository does not have (no semantics may be guessed); items 5 to 8 are documentation-grade but no captured shader needs them, so a translation would have no test input beyond a hand-made one and would only move a documented refusal into untested code. When a device log names a refused module (`arm64 translate: '<name>' ... not translated`, or `compute kernel not translated: ...`), the matching row above becomes the next implementation target; the selective capture option `LAGFX_AIR_CAPTURE_DIR` already writes the rejected AIR as `xlatereject_<hash>.air.bc`.

Open for the A2Xghfc -13 itself (driver rejects the 286 KB fragment module): variant 5 above; nothing in the translator is implicated by the corpus run.
