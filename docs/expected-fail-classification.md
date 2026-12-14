# Expected-fail and skipped tests: classification

Scope: the original analysis was read-only on `tests/meson.build` at commit b7a80f9 (log of that run: Ok 399, Expected Fail 32, Fail 0, Skipped 6). It was revised on branch `a7d-mut` (base 259fe90) after the tests were re-run in a private build dir: Ok 406, Expected Fail 32, Fail 0, Skipped 6 (the Ok count grew with unrelated tests added between b7a80f9 and 259fe90; the Expected Fail count is unchanged). Per-row "observed failure" text below is the message the harness now REQUIRES.

## How an expected failure is recognised now (tests/mutation-expect.sh)

meson's `should_fail : true` accepts ANY non-zero exit, so a crash, an abort, a sanitizer stop, a missing fixture or a driver error used to count as a successful mutation. Every `should_fail` row now runs through `tests/mutation-expect.sh` (`mut_sh` / `mut_wrap` in `tests/meson.build`). The row is an expected failure only when the program exits with exactly status 1 (the test's own FAIL path) AND prints the row's expected message (grep -E). Everything else makes the wrapper exit 0, which meson reports as UNEXPECTEDPASS (= a failing test) together with a `MUTATION-HARNESS:` line:

| program result | wrapper result | meson |
|---|---|---|
| status 1 + expected message | exit 1 | EXPECTEDFAIL (counted) |
| status 0 (mutation / difference not detected) | exit 0, "NOT DETECTED" | FAIL (unexpected pass) |
| killed by a signal (SIGSEGV, SIGABRT from a sanitizer or glibc heap check ...) | exit 0, "killed by signal N" | FAIL |
| status 77 (skip / setup problem) or any other status | exit 0, "exit status N" | FAIL |
| status 1 but the expected message is absent (wrong reason) | exit 0 | FAIL |
| timeout | meson kills the wrapper | TIMEOUT (FAIL) |

Self-check of the wrapper (run by hand): exit 1 + message -> 1; SIGSEGV, wrong message, exit 0, exit 77 -> 0.

### Rows that were crash-only or setup-only before

| Row | Before | Now |
|---|---|---|
| gep chains on lavapipe MUTATION 3 (#12) | Recorded run: exit -11 (SIGSEGV), no FAIL message. In the re-run in this tree it exited 1 in 1 of 1 runs, but with random `MALLOC_PERTURB_` values (as meson sets) it crashed with SIGSEGV in roughly one of four direct runs (about 10 of 40). Cause: mutation 3 adds one element to every folded offset, so the highest threads load / store past the end of the buffer; the test's buffers were exactly the logical size in a host-visible allocation, so the out-of-range store hit the allocator's neighbouring memory (SIGSEGV or silent heap corruption, depending on the heap state). The comparison that should detect it either did not run or ran on corrupted state. | Fixed in the harness: every buffer gets a 64 KiB canary guard region after its logical size (`GUARD_BYTES`, `guard_ok`). The out-of-range store lands in the guard, the value comparison still runs, and the guard check prints `guard byte N past the end overwritten (out-of-bounds store)` (also a FAIL for an unmutated run, so it is an added check, not a weaker one). 60 of 60 random-`MALLOC_PERTURB_` runs now exit 1 with the value-mismatch message; the unmutated test still passes. The row requires `gg: N of 256 values wrong`. Residual risk: threadgroup memory (`tg` case) is read past the end under mutation 3 and is not guarded (no crash seen). |
| struct-return on lavapipe MUTATION 2 and 3 (#6, #7) | Both only "detected" as `vkCreateComputePipelines = -13` (driver refusal of an invalid module), identical signature, no reason. WEAK. | The test now writes the rejected module to a temp file and prints the spirv-val reason when the driver refuses it (spirv-val must be installed; without it the message is absent and the row FAILS the harness, not hides). Row 6 requires `OpReturnValue ... does not match OpFunction's return type`, row 7 requires `Type Id is 0`, so the two are distinguishable. Still a "driver refuses an invalid module" detection, not a wrong-value one: classified weak (module validity), not hidden. |
| spec2 `MUT_*` rows (#23-#31) | Exit 1, no message recorded. | Verified (re-run): each prints `air-ref-pixels-spec TOTAL: N channel compares, M mismatches` with M > 0 (68 to 1244 mismatches); the row requires M >= 1 (`[1-9][0-9]*`). |
| Blit*_A8 (#22), Apple reference rows (#14-#21) | Exit 1, reason not recorded. | Row now requires the specific FAIL line (`documented-class` / `STRICT: observed-hardware case ... differs`, the failure summary line, or `FAIL: at least one case differs from the AIR-derived C model`). |

No other row was found to detect through a signal, abort or timeout in the re-run (all 32 exit with status 1 and the messages above). That is a statement about this host (lavapipe, debug build, no sanitizers); a different driver or sanitizer build could still turn a row into a harness FAIL, which is the intended behaviour.

### Weak mutations (kept, not hidden)

* struct-return lavapipe M2 / M3: detected by driver rejection of an invalid module (distinguished by the spirv-val reason; module validity only, no wrong value is computed).
* gep chains lavapipe M1 and unit M1: detected by a translate refusal (the old behaviour made the translator fail), not by a wrong value.
* struct-return unit/lavapipe M4: detected by a translate failure.
* The Apple reference mutation rows pass through "documented-class difference" lines; under `LAGFX_METALREF_STRICT` rows 9 and 10 also fail on observed-hardware differences (the mutation makes the host differ from Apple, so these are sensitive but depend on the Apple fixture).
 "Expected Fail" is meson's name for a test registered with `should_fail : true` that exited non-zero.

## Summary

| Category | Count |
|---|---|
| A. Mutation-sensitivity check (a deliberately broken code path or reference must make the test fail) | 31 |
| B. Known defect / known difference awaiting a fix | 1 (see C1: it is a documented difference, not a product bug awaiting a fix on the default path) |
| C. Known unsupported feature | 0 |
| D. Environment-dependent | 0 |
| Total | 32 |

All 14 `should_fail` registrations in `tests/meson.build` expand to these 32 tests (no other meson.build file in the tree uses `should_fail`). Each of the 31 mutation tests has a sibling positive test (same executable, no mutation env) that is expected to pass, so the mutation row only means something while the sibling passes.

## The 32 tests

Mechanism for category A: the executable reads `LAGFX_TEST_MUTATION` (or is compiled with `-DMUT_*`), deliberately breaks either the code under test (translator seam) or the test's own reference, and the test must then report a mismatch. Failure reasons below are taken from the recorded run.

### Air2spv struct-return helpers (8 tests, meson.build:2410-2447)

| # | Test | Target | What the mutation breaks / what it guards | Observed failure |
|---|---|---|---|---|
| 1 | air2spv struct-return helpers (unit) MUTATION 1 | air2spv-struct-ret-unit | struct support off (old behaviour); guards struct-returning helper functions being translated instead of degraded to undef | "translator-generated undef(s)" |
| 2 | ... (unit) MUTATION 2 | same | wrong helper return type; guards OpFunctionCall result type is a struct | "result type is not an OpTypeStruct" |
| 3 | ... (unit) MUTATION 3 | same | insertvalue of helper's own return type on entry-only path; guards SPIR-V validity | spirv-val rejected |
| 4 | ... (unit) MUTATION 4 | same | struct-array detection of helper buffer parameter off; guards struct_ret_arrayidx | translate failed |
| 5 | ... on lavapipe MUTATION 1 | air2spv-struct-ret-lavapipe | as 1, executed; guards results vs an independent expectation | 640 of 640 floats differ |
| 6 | ... on lavapipe MUTATION 2 | same | as 2 | vkCreateComputePipelines = -13 |
| 7 | ... on lavapipe MUTATION 3 | same | as 3 | vkCreateComputePipelines = -13 |
| 8 | ... on lavapipe MUTATION 4 | same | as 4 | translate failed |

Note: lavapipe mutations 2 and 3 are detected only as a pipeline-creation error (VK_ERROR_UNKNOWN), not as a wrong value. They prove the test notices a rejected module. They used to have the same signature; the test now prints the spirv-val reason, which the harness requires (see the harness section). The unit-level rows 2 and 3 distinguish them by SPIR-V inspection.

### Gep chains and staging memory (5 tests)

| # | Test | Target | Breaks / guards | Observed failure |
|---|---|---|---|---|
| 9 | air2spv gep chains (unit) MUTATION 1 | air2spv-gep-chain-unit | reinstates "first index of a GEP on a GEP result is dropped"; guards GEP-of-GEP offsets | translate failed |
| 10 | gep chains on lavapipe MUTATION 1 | air2spv-gep-chain-lavapipe | same | translate failed |
| 11 | gep chains on lavapipe MUTATION 2 | same | the folded offset replaces the base's last index instead of being added | 189/256, 448/512 ... values wrong |
| 12 | gep chains on lavapipe MUTATION 3 | same | folded offset one too large (addresses past the end of the buffer) | was: exit -11 (SIGSEGV), no FAIL message (flaky). Now: `gg: N of 256 values wrong` plus the guard-overwritten line (see harness section) |
| 13 | staging memory type MUTATION 1 | staging-memtype-unit | old first-match memory type rule; guards HOST_CACHED preference (Turnip table) | "Turnip staging type 0 (want 1)" |

### Apple reference comparisons (9 tests, meson.build:3975-4033, 4143)

All use the A17 Pro / iPadOS 27.3 fixtures in `tests/fixtures/metal-ref/` on lavapipe. Mutation 1 / 2 each make the comparison deliberately wrong so a documented-class difference (or, under strict mode, an observed-hardware difference) appears.

| # | Test | Target | Mutation / guards |
|---|---|---|---|
| 14 | Apple reference sampling vs lavapipe MUTATION 1 | metal-ref-sampling-lavapipe | A8 view without its swizzle; guards sampling vs Apple |
| 15 | ... MUTATION 2 | same | border colour field forced to 0 |
| 16 | Apple fbfetch reference vs lagfx executor MUTATION 1 | metal-ref-fbfetch-lavapipe | prims draw loses last triangle (189 of 192 vertices); guards framebuffer-fetch step order / count |
| 17 | Apple views ... MUTATION 1 | metal-ref-views-lavapipe | A8 texture created as R8Unorm |
| 18 | Apple blend ... MUTATION 1 | metal-ref-blend-lavapipe | blend path broken (lagfx output 00 vs Apple ff) |
| 19 | Apple clearls ... MUTATION 1 | metal-ref-clearls-lavapipe | clear / load-store |
| 20 | Apple ringcover ... MUTATION 1 | metal-ref-ringcover-lavapipe | ring + coverage (viewport / scissor) |
| 21 | Apple airpath ... MUTATION 1 | metal-ref-airpath-lavapipe | real AIR translation path load/store draw |
| 22 | real Apple Blit*_A8 kernels pixel model MUTATION 1 | arm64-blit-a8-pixels-lavapipe | C model differs from the AIR-derived kernel |

### Independent CPU reference mutations (9 tests, meson.build:4298-4320)

Each compiles `air-ref-pixels-spec2-lavapipe.c` with one `-DMUT_*` that breaks the test's own CPU reference; the comparison against the product-table specialised shaders (u3/u1/u8/u4/d32) must then fail.

| # | Test | Reference defect injected |
|---|---|---|
| 23 | MUT_IGNORE_PREVIOUS | ignores previous colour |
| 24 | MUT_U1_NOSPLAT | u1 without splat |
| 25 | MUT_U8_NOCLAMP | u8 without clamp |
| 26 | MUT_U3_NOVCOL | u3 without vertex colour |
| 27 | MUT_U4_SWAP | u4 swapped |
| 28 | MUT_U4_NOFW | u4 without forward |
| 29 | MUT_D32_NOSQ | d32 without squaring |
| 30 | MUT_D32_NOSWZ | d32 without swizzle |
| 31 | MUT_NO_SAT (RGBA16F x2) | no saturate; only visible in RGBA16F because UNORM8 clamps by itself |

These run with exit 1 and print no FAIL text in the recorded log, so the log does not show which assertion fired.

### Known-difference test (1 test) - category B

| # | Test | Target | Why it is expected to fail |
|---|---|---|---|
| 32 | Apple fbfetch reference vs lagfx executor, LEGACY render pass (forced) KNOWN DIFFERENCE fbfetch-prims-primitive-id | metal-ref-fbfetch-lavapipe with `LAGFX_VK_FORCE_LEGACY_RENDERPASS=1` | Not a mutation. Without rasterization-order access the executor splits a fetch draw into per-primitive sub-draws and `gl_PrimitiveID` restarts in each (`src/protocol/arm64_exec_run.c`, `fbf_draw_split` / `fbf_split_plan`). Recorded: L=add7d6d7 vs Apple e4fad321, 64/64 elements differ. This is the only expected-fail that is a documented defect/limitation rather than a sensitivity check. The meson comment says it turns into an "unexpected pass" when fixed. |

## Flags

1. **Test 32 is a known difference; its documentation was stale and is corrected.** Verified against the current source: the translator emits BuiltIn PrimitiveId (`src/air2spv/translate_function.c` `frag_arg_is_primitive_id`; `tests/air2spv-intfb-unit.c` step 5; `metal-ref-airpath-lavapipe` prints "PrimitiveId built-in decorated ... yes"), and `fbf_split_plan` (`src/protocol/arm64_exec_run.c`, `fs_primitive_id`) REFUSES a split for such a pipeline (counted `fbf_split_unsupported`). `src.fs_primitive_id` is set only by the real resolver (`src/protocol/arm64_pipeline.c`); the fixture's own `fb_resolver` (`tests/metal-ref-fbfetch-lavapipe.c`) does not set it, which is why the stand-in still reaches the split (`split_draws=1 subdraws=64` in the log) and `gl_PrimitiveID` restarts: this row now guards a stand-in-only difference, not a product defect on the real path. The older statements "translator emits no PrimitiveId / latent, not reachable" in `docs/metal-fixtures-product-path-comparison-2026-12.md` (item 1) and `docs/air-translation-path-comparison-plan-2026-12.md` (section 5.1) were corrected, and the stale comment in `tests/metal-ref-airpath-lavapipe.c` and the meson comment were updated. Unresolved: the hashes in older docs (b63e1b81 / d49dcaa1) are from earlier runs; the current run prints L=b63e1b81 vs Apple d49dcaa1 for this row (and add7d6d7 vs e4fad321 in the recorded log); not investigated which fixture revision explains the difference. If the stand-in is changed to carry `fs_primitive_id`, the row becomes an unexpected pass and must be rewritten as a positive "refused" check.
2. **Crash counted as success (test 12) - FIXED.** See "How an expected failure is recognised now": a signal, abort, skip or wrong-message exit is now a harness FAIL for every mutation row, and mutation 3's crash source (buffer overrun) is removed from the test.
3. **Comment vs registration mismatch - FIXED (comments only).** The `air2spv-gep-chain-unit.c` header claimed mutations 1/2/3 for the unit test while only 1 is registered (2 / 3 are covered by the lavapipe rows; mode 4 is driven inside the unit test); the `air2spv-struct-ret-lavapipe.c` header mentioned 1/2/3 while 4 are registered; the gep-chain-lavapipe header now explains the guard region. Not changed (another agent owns `src/air2spv/translate*.c`): the seam comment above `lagfx_air2spv_test_gep_chain_mode` in `translate_function.c` still lists modes 1-3 only, although mode 4 ("every fold behaves as if its offset were unresolved") exists in the code.
4. **Mutations 6 and 7 were indistinguishable** (see above); they are now distinguished by the spirv-val reason the test prints, but remain weak (module validity).
5. **Mutation rows in the Apple group fail in documented-class cases** (and mutation 1/2 of sampling also in STRICT observed-hardware cases), so they are sensitive. The Blit*_A8 and spec2 rows do not print their reason in the log.
6. **No test is registered as expected-fail because of an environment limitation or an unsupported feature.** No mutation test is stale (the mutation seams `lagfx_air2spv_test_gep_chain_mode`, `lagfx_air2spv_test_helper_struct_mode` and the `-DMUT_*` blocks are still present in the sources).
7. (Unchanged) Mutation rows are guarded by `fs.is_file`/`vulkan_dep.found()`; if lavapipe is not available the lavapipe rows would be absent from the list (and the Expected Fail count would drop below 32) rather than fail. Count 32 is therefore itself a signal worth watching in CI.

## Does "Expected Fail" mean the product is incomplete?

Verified claim: **No, not in general.** 31 of 32 are mutation-sensitivity checks that must fail by design; the product is correct when they fail. Exactly one (test 32) records a real, documented difference from Apple behaviour, restricted to the forced legacy render pass on a device or flag combination without rasterization-order access, and the default dynamic-rendering path is bit-identical on the fixture. Two qualifications: that test is a known limitation (now handled on the product path by refusal, see flag 1), and "Expected Fail" also does not tell how strong each check is (flag 2). Also, none of this says anything about Adreno / Turnip or a real Apple GPU; the lavapipe tests are host-only.

## Skipped tests (exit 77): 6 in the last full run

All six skip with exit 77 (meson SKIP) and none is a missing GPU: lavapipe runs. Only the last row needs a tool; the other five need captured Apple-derived inputs that are not in the repository (non-redistributable device captures). The input types are different, do not mix them up:

| Test (meson name) | Needs | How to enable |
|---|---|---|
| shader translate (unit) | an `llc` with the `spirv64` target (LLVM 20 with the SPIR-V backend). Here `/usr/bin/llc` is LLVM 18.1.3 without it, so smoke_translate_vertex / fragment and corrupted_bitcode are not run (negative tests do run and pass). The test searches `/opt/homebrew/opt/llvm@20/bin/llc`, `/opt/homebrew/opt/llvm/bin/llc`, `/usr/lib/llvm-20/bin/llc`, `/usr/bin/llc` in that order (same order as `find_llc_binary()` in `src/air2spirv/shader_translate.c`). | Install LLVM 20 (e.g. `llvm-20` so that `/usr/lib/llvm-20/bin/llc` exists and `llc --version` lists `spirv64`). Set `LAGFX_REQUIRE_LLC_SPIRV=1` (CI, prepared hosts) to make a missing target a FAIL instead of a SKIP. Not possible in this sandbox (no package installs tried). |
| air2spv struct-return helpers: REAL captured path_cubic_vert | env `LAGFX_REAL_PATH_CUBIC_AIR=<file>`: the device-captured AIR module `real_path_cubic_vert_1_lph.air.bc` (S26 capture pass 39 draw 108, pipe 16). Not in the repo and not in the exports available on the dev host. | `LAGFX_REAL_PATH_CUBIC_AIR=/path/real_path_cubic_vert_1_lph.air.bc meson test "air2spv struct-return helpers: REAL captured path_cubic_vert*"` (the unreadable path is a FAIL, not a skip). |
| pipefail bundles: pipeline creation replay | A directory of device-written bundles `pipefail_<hash>/{state,vs.spv,fs.spv}` (written on a device with `LAGFX_PIPEFAIL_BUNDLE_DIR` / the arm64 dump), passed as argument 2.. of `tools/replay-pipefail-validate.sh` or via env `LAGFX_PIPEFAIL_CHECK_DIR`; needs the built `examples/pipeline-repro` and, for a meaningful run, the Khronos validation layer. | `LAGFX_PIPEFAIL_CHECK_DIR=<dir containing pipefail_*> meson test "pipefail bundles*"`. The same variable also makes `tests/pipeline-layout-check-unit.c` check the real bundles (it FAILS on a binding collision). |
| uber shader offline translation (unit, needs LAGFX_UBER_AIR) | a fragment AIR bitcode file (`fs.bc`, e.g. the A2Xghfc module from a pipefail bundle, ~75,600 B), env `LAGFX_UBER_AIR` or argv[1]. | `LAGFX_UBER_AIR=<bundle>/fs.bc meson test "uber shader offline translation*"` |
| air2spv DCE module builds a pipeline (needs LAGFX_DCE_SAMPLE) | a SPIR-V binary of a captured fragment shader (`fs.spv`; a `.bc` is the wrong kind), env `LAGFX_DCE_SAMPLE`; also needs a Vulkan device (lavapipe). `air2spv-dce-unit` also reads this variable for an extra measurement but does not skip without it. | `LAGFX_DCE_SAMPLE=<bundle>/fs.spv meson test "air2spv DCE module*"` |
| air2spv gep chains: REAL A2Xghfc (needs LAGFX_UBER_AIR) | the captured A2Xghfc fragment AIR (module 35024e60e414abf4), same env `LAGFX_UBER_AIR` as the uber test; a different module is not what the test's expectations (12 loads at offsets 0..11) were written for. | `LAGFX_UBER_AIR=<bundle>/fs.bc meson test "air2spv gep chains: REAL A2Xghfc*"` |

Meson passes the environment of the `meson test` invocation through, so exporting the variables once enables all of them. `docs/shader-open-items-2026-12.md` section 5 records that the pipefail replay (9 bundles, 0 validation errors), uber offline, gep REAL and DCE ran OK with the real pipefail bundle exports in an earlier session; the path_cubic capture and the LLVM 20 llc were not available then either. In this session none of the inputs was available, so these six tests were NOT run with their inputs.

Risk: the real-module coverage (path_cubic_vert, A2Xghfc, DCE sample, pipefail bundles) and the llc/spirv64 smoke tests are not exercised on a host without these inputs, so a regression visible only there would not be caught. `spirv-val` is installed on this host (`/usr/bin/spirv-val`); the struct-return mutation 3 and the lavapipe rejection explanation rely on it.

## Not verified

- (Revision) The 32 mutation rows and the full suite were re-run on branch a7d-mut; the text of the original analysis below this line refers to the earlier log.
- (Resolved by code reading, not by an extra run) the fbfetch fixture's stand-in resolver bypasses the PrimitiveId refusal: only `arm64_pipeline.c` sets `fs_primitive_id`; the log shows `split_draws=1 subdraws=64`.
- (Resolved) the failing assertion of the spec2 rows (mismatch totals) and Blit*_A8 (`at least one case differs`); the cause of the gep MUTATION 3 SIGSEGV (buffer overrun, see harness section) was inferred from the mutation's code (+1 element in the folded offset) and from the disappearance of the crash with a guard region (0 of 60 runs vs roughly 10 of 40 before); the faulting instruction was not located with a debugger.
- That each sibling positive test currently passes (the run says Fail: 0, so it did at that time).
