# Expected-fail and skipped tests: classification

Scope: read-only analysis of `tests/meson.build` at commit b7a80f9 (branch fix-strip-restart) plus the existing log of the last full run (`/tmp/e-build/meson-logs/testlog.json`: Ok 399, Expected Fail 32, Fail 0, Skipped 6). No test was re-run for this document. "Expected Fail" is meson's name for a test registered with `should_fail : true` that exited non-zero.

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

Note: lavapipe mutations 2 and 3 are detected only as a pipeline-creation error (VK_ERROR_UNKNOWN), not as a wrong value, and have the same signature. They prove the test notices a rejected module; they do not distinguish the two defects. The unit-level rows 2 and 3 do distinguish them.

### Gep chains and staging memory (5 tests)

| # | Test | Target | Breaks / guards | Observed failure |
|---|---|---|---|---|
| 9 | air2spv gep chains (unit) MUTATION 1 | air2spv-gep-chain-unit | reinstates "first index of a GEP on a GEP result is dropped"; guards GEP-of-GEP offsets | translate failed |
| 10 | gep chains on lavapipe MUTATION 1 | air2spv-gep-chain-lavapipe | same | translate failed |
| 11 | gep chains on lavapipe MUTATION 2 | same | corrupts the folded offset | 189/256, 448/512 ... values wrong |
| 12 | gep chains on lavapipe MUTATION 3 | same | corrupts the folded offset (second form) | **exit -11 (SIGSEGV)**, no FAIL message |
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

1. **Test 32 is a known difference, and its documentation is partly stale.** The follow-up commit 5637a78 / current source shows: `src/protocol/arm64_exec_run.c` now refuses a split for any pipeline whose fragment shader reads PrimitiveId (`r->pipe->src.fs_primitive_id`, counted as `fbf_split_unsupported`), and the translator now emits BuiltIn PrimitiveId (`src/air2spv/translate_function.c`, `frag_arg_is_primitive_id`). `docs/metal-fixtures-product-path-comparison-2026-12.md` (item 1) still says the translator emits no PrimitiveId, is "latent, not reachable", and quotes hashes b63e1b81 / d49dcaa1, while the log shows add7d6d7 / e4fad321. The test itself still differs because the fixture draws through a stand-in SPIR-V pipeline (not verified whether that bypasses the refusal). Consequence: the product path no longer renders wrong ids silently (it refuses), so this test now guards a stand-in-only difference; if the refusal is ever extended to the stand-in, the test becomes an unexpected pass and must be converted to a positive "refused" check. Recommend updating that doc and the test comment.
2. **Crash counted as success (test 12).** gep lavapipe MUTATION 3 exits with -11 (SIGSEGV). Meson treats any non-zero status as the expected failure, so a crash passes. It proves the mutation changes behaviour but not that the test's assertions detect it. Same weakness applies to every mutation row: any non-zero exit (missing fixture, ICD error, crash) is an "expected fail". Exit 77 is reported as SKIP, not xfail, so a missing device does not hide behind them.
3. **Comment vs registration mismatch.** `air2spv-gep-chain-unit.c` header says mutations 1/2/3 apply to the unit test; meson registers only mutation 1 there (the meson comment says "Mutations 1..3", the loop is `['1']`). Mutations 2 and 3 are covered only by lavapipe rows. Likewise the `air2spv-struct-ret-lavapipe.c` header mentions 1/2/3 while 4 mutations are registered (meson is right).
4. **Mutations 6 and 7 are indistinguishable** (see above).
5. **Mutation rows in the Apple group fail in documented-class cases** (and mutation 1/2 of sampling also in STRICT observed-hardware cases), so they are sensitive. The Blit*_A8 and spec2 rows do not print their reason in the log.
6. **No test is registered as expected-fail because of an environment limitation or an unsupported feature.** No mutation test is stale (the mutation seams `lagfx_air2spv_test_gep_chain_mode`, `lagfx_air2spv_test_helper_struct_mode` and the `-DMUT_*` blocks are still present in the sources).
7. Mutation rows are guarded by `fs.is_file`/`vulkan_dep.found()`; if lavapipe is not available the lavapipe rows would be absent from the list (and the Expected Fail count would drop below 32) rather than fail. Count 32 is therefore itself a signal worth watching in CI.

## Does "Expected Fail" mean the product is incomplete?

Verified claim: **No, not in general.** 31 of 32 are mutation-sensitivity checks that must fail by design; the product is correct when they fail. Exactly one (test 32) records a real, documented difference from Apple behaviour, restricted to the forced legacy render pass on a device or flag combination without rasterization-order access, and the default dynamic-rendering path is bit-identical on the fixture. Two qualifications: that test is a known limitation (now handled on the product path by refusal, see flag 1), and "Expected Fail" also does not tell how strong each check is (flag 2). Also, none of this says anything about Adreno / Turnip or a real Apple GPU; the lavapipe tests are host-only.

## Skipped tests (exit 77): 6 in the last full run

| Test | Reason (from the recorded output) | Kind |
|---|---|---|
| shader translate (unit) | `llc` has no spirv64 target (needs LLVM 20 with the SPIR-V backend; /usr/bin/llc present); smoke and corrupted_bitcode parts not run, negative tests passed | missing tool capability |
| air2spv struct-return helpers: REAL captured path_cubic_vert | env `LAGFX_REAL_PATH_CUBIC_AIR` not set (device-captured, non-redistributable AIR) | missing external input |
| pipefail bundles: pipeline creation replay | no bundle dir (argument or `LAGFX_PIPEFAIL_CHECK_DIR`) | missing external input |
| uber shader offline translation (unit, needs LAGFX_UBER_AIR) | no AIR given | missing external input |
| air2spv DCE module builds a pipeline (needs LAGFX_DCE_SAMPLE) | `LAGFX_DCE_SAMPLE` not set | missing external input |
| air2spv gep chains: REAL A2Xghfc (needs LAGFX_UBER_AIR) | `LAGFX_UBER_AIR` (captured A2Xghfc fragment AIR, module 35024e60e414abf4) not set | missing external input |

Five skips need Apple-derived captured modules that are not in the repository; one needs a better `llc`. No skip is for a missing GPU: lavapipe ran. Risk: the real-module coverage (path_cubic_vert, A2Xghfc, DCE sample, pipefail bundles) is not exercised in this environment, so a regression visible only on those modules would not be caught here. Note `spirv-val` was reported unavailable in some earlier lines of `testlog.txt` (a stale or differently-configured run); it is present now, and the struct-return mutation 3 relies on it.

## Not verified

- No test was executed; all data come from the existing log and sources. The log's timestamp (testlog.txt) is not tied to HEAD b7a80f9 beyond the test names matching.
- Whether the fbfetch fixture's stand-in pipeline bypasses the PrimitiveId refusal.
- The exact assertion that fails in the nine spec2 mutation rows and in Blit*_A8 (not logged), and the cause of the SIGSEGV in gep MUTATION 3.
- That each sibling positive test currently passes (the run says Fail: 0, so it did at that time).
