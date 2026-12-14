# Comparing the Apple stage-3 fixtures through lagfx's REAL AIR translation path, plan and prototype, December 2026

Status: investigation + a host-verified harness prototype; section 10 (added later in December 2026) is the tier-R implementation that runs in one CI workflow (macOS compile -> Linux comparison). No product code (`src/`) was changed. Lavapipe (llvmpipe) only; no Android, Adreno or Mali run. No macOS tool was run and nothing was downloaded.
Marks: `[verified]` = run on this host (Linux, llvmpipe, `llvm-as`, `spirv-val`), `[source-says]` = read in code, `[I]` = inferred, `[not checked]` = not run / not read.
Apple data: the one iPad16,1 / iPadOS 27.3 run in `tests/fixtures/metal-ref/a17pro-ipados27.3/`. Background: `docs/metal-fixtures-product-path-comparison-2026-12.md` (section 3: every shader there is a hand-written SPIR-V stand-in).

## 1. Answer in short

* Yes, the comparison can go through the real translator, and the harness piece works on the host today: AIR bitcode -> MTLB container -> guest-memory function objects + forged PSO -> the REAL `lagfx_a64_pipeline_resolve` (metallib extract, `lagfx_air2spv_translate_module_ex` for the vertex stage, then the fragment stage with the vertex keys, binding map, layout) -> the same executor and the same Apple `.bin` comparison as the existing `metal-ref-*` tests. `[verified]` (section 5).
* What is missing is the AIR itself. The only AIR that exists on this host is (a) hand-written (`llvm-as`) and (b) captured Apple output of OTHER shaders. AIR of the actual `s3_*.metal.txt` can only come from the public Apple toolchain on a macOS runner (section 4). Until it exists, "real translation" results are labelled tier H (hand-written AIR) or HA (hand-written vertex + Apple-compiled fragment of a different shader) and are never reported as Apple-compiler results.
* The real path exposes translator gaps that the stand-in tests cannot see (section 6): integer `[[color(n)]]` framebuffer fetch is mis-typed, `[[primitive_id]]` was not translated (HISTORICAL: translated since, see section 6 / `air2spv-intfb-unit`), integer / flat stage-in varyings were not modelled (also addressed since for the fixtures; see the intfb unit test). These affect the priority targets Framebuffer Fetch (all 6 cases) directly.

## 2. How lagfx's translator takes its input (evidence)

| fact | where |
|---|---|
| The translator entry takes a PARSED AIR module, not a metallib: `lagfx_air2spv_translate_module(_ex)(const lagfx_air_module_t *m, [vs_out keys], &blob, &size)` | `src/air2spv/translate.h:84` (`_ex`), `translate.c:512-525` [source-says] |
| The module comes from `lagfx_air_module_open(blob, len, &m)`: raw LLVM bitcode (`BC C0 DE`, as `llvm-as` writes) or the wrapper (0x0B17C0DE); clean-room reader, no libLLVM | `src/air/bitcode_reader.h:287`; repo fixtures `tests/fixtures/*.air.bc` open both ways [verified] |
| A guest metallib (MTLB container) is split per function by `lagfx_metallib_extract_functions` (name, stage byte 0 vertex / 1 fragment / 2 kernel, bitcode pointer + length) | `src/air2spirv/metallib_extract.h:92`, stage map `metallib_extract.c:280-282` |
| The product resolver: the PSO root entries 1 / 2 name two FUNCTION objects; each object = `{u64 va, u32 len}` of a metallib in guest memory; the resolver takes the FIRST vertex-stage function of ref 0's library and the FIRST fragment-stage function of ref 1's library, translates the vertex stage, then the fragment stage with the vertex output keys | `src/protocol/arm64_pipeline.c:412-430` (`lagfx_a64_read_function_lib`), `:744-748` (stage pick), `:755` / `:760` (VS then FS with `vkeys`), resolver at `:708` |
| The fragment's own argument keys (position, `air.render_target:<n>` fetch inputs, ...) are only computed when the vertex keys are supplied: a lone `lagfx_air2spv_translate_module` of a fragment module does NOT recognise a framebuffer-fetch argument | `src/air2spv/translate.c:522` (`xs == FRAGMENT && vs_out && lagfx_air_stage_keys`); `translate_function.c:13347-13350` [source-says]; consequence seen on the host: a single-module translation of the uint4 fetch step left the fetch as an ordinary Input and the tag as OpUndef [verified] |
| Offline drivers: `examples/air-translate.c` (one `.air.bc` -> SPIR-V), `examples/air-pair-translate.c` (vertex + fragment pair as the resolver does it, prints the binding tables) | built and run here [verified] |
| Existing tests that feed real AIR/metallib to the translator | `tests/fixtures/real_vtmts_compute_s23.metallib` (real guest compute kernel; `tests/arm64-compute-real-kernel-*.c`), `default.metallib`, `triangle.metallib`, 7 real login-screen shaders `login_*.air.bc` (commit a73f559), `uber_a2xghfc_231501.air.bc` (real fb-fetch uber fragment), `air2spv-fragment-output-rt-index-lavapipe.c` (hand-written AIR through translator to lavapipe) |
| Full real-resolver test pattern with a forged PSO + metallib in guest memory | `tests/spec-rt-e2e-lavapipe.c:28-60` (`make_metallib`), `:159-190` (function objects at `VA_PAY + 0x1000`, PSO bytes), `:136` (`lagfx_a64_pipeline_resolve` as resolver) |

How the repo's AIR fixtures were generated: two kinds. `*.ll` + `gen-*.sh` = HAND-WRITTEN with `llvm-as`, headers say "HAND-WRITTEN ... NOT Apple output" (e.g. `tests/fixtures/gen-rt-out-fixtures.sh:2`, `gen-discard-fixtures.sh:2`); `login_*`, `uber_a2xghfc_231501`, `*.metallib` = captured from the guest / Apple compiler output (triple `air64-apple-macosx15.7.0`, `air64_v28-apple-macosx26.0.0`, `air.compile.fast_math_enable`) [source-says: file headers, `llvm-dis`]. The captured set does NOT contain any of the `s3_*` shaders.

## 3. What lagfx's AIR needs to look like (form)

LLVM bitcode with Apple's named metadata, in an MTLB container exactly as the guest's metallib. For the harness the container is built by the test (`make_metallib`, two functions, TYPE byte 0 / 1) or, for the CI artifact, the Apple `.metallib` is used as is: the test extracts the wanted functions by NAME and re-packs them (`tests/metal-ref-airpath-lavapipe.c`, tier R code path; `[not checked]` on a real Apple metallib because none is available here). One Apple metallib holds all functions of one source; the real resolver takes the first function of a stage per ref library (`arm64_pipeline.c:744-748`), so a multi-function library must be split per function by the harness (done in the prototype by name). `[not checked]`: how the real guest presents a multi-function library to the resolver.

## 4. Producing AIR for the s3 shaders: CI job design (NOT run; no macOS here)

Facts about the existing Henge CI (read-only) `[source-says]`: `.github/workflows/build-reftest-ipa.yml:28` and `build-reftest-swiftpm.yml:20` use `runs-on: xcode-27`; they build the iPad app with `xcodebuild`; NO step runs `xcrun metal` or `metallib`. The Metal sources are compiled at RUN TIME on the iPad: `ios/RefTest/App/Stage3/S3Harness.swift:80-91` (`makeLibrary(source:options:)` with `fastMathEnabled = false`, `languageVersion = .version3_0`, macro `S3F_PRIMID=1` only for the `s3_fbf` second variant, `S3FbFetch.swift:49`). Whether the `xcode-27` label is a GitHub-hosted or a self-hosted macOS runner, and whether it has the Metal toolchain installed: `[not checked]`.
The Henge source hashes in the fixture manifest (`compiles[]`) equal the current sha256 of the Henge `s3_*.metal.txt` files, so the sources on disk are the ones the device compiled `[verified]`: s3_blend 99972cf1..., s3_sample ebeb6791..., s3_fill c2b87337..., s3_cover 25044836..., s3_fbf b8bfc056....

Proposed job (to live in the Henge repo, where the sources are; the user earlier approved using the public Apple toolchain on a CI runner to read AIR text):

```
build-reftest-air:   runs-on: xcode-27   (macOS, Xcode with the Metal toolchain)
  for each S in s3_blend s3_cover s3_fbf s3_fill s3_sample:
     cp ios/RefTest/App/Shaders/$S.metal.txt $W/$S.metal ; sha256sum -> must equal the manifest's source_sha256 (fail the job if not)
     for T in macos ios:
        macos: xcrun -sdk macosx   metal -c -std=metal3.0 -fno-fast-math  $W/$S.metal -o $W/$S.macos.air   (+ optional -mmacosx-version-min=14.0)
        ios  : xcrun -sdk iphoneos metal -c -std=metal3.0 -fno-fast-math  -mios-version-min=17.0 $W/$S.metal -o $W/$S.ios.air
        xcrun -sdk <sdk> metallib $W/$S.$T.air -o $W/$S.$T.metallib
  extra variant: s3_fbf with -DS3F_PRIMID=1 -> s3_fbf_primid.{macos,ios}.{air,metallib}   (one macro, as the harness does)
  record: xcrun metal --version, xcodebuild -version, sw_vers, the exact command lines
  disassembly text for review: llvm-dis can read Apple bitcode on this host (verified on the repo's captured .air.bc incl. air64_v28); the Apple disassembler spelling (metal-objdump / metallib -dump) is [not checked]
  sha256sum *.air *.metallib *.metal > SHA256SUMS ; actions/upload-artifact (name includes the Henge sha and the Xcode version)
```

Option mapping, all `[not checked]` on a runner (this host cannot run the tools): `fastMathEnabled=false` <-> `-fno-fast-math` (newer toolchains also have a math-mode switch); `languageVersion 3.0` <-> `-std=metal3.0`. Captured macOS AIR carries `air.compile.fast_math_enable` (`tests/fixtures/login_colorfill_frag.air.bc` metadata !13), so the job must check that the produced AIR does NOT carry it (that is the proof the option took effect).
Which target matters: the Apple run was a runtime compile for an iPad GPU (iOS target), while lagfx receives guest AIR with `air64-apple-macosx*` triples. The translator keys on metadata, not the triple (`bitcode_retarget` rewrites it) `[source-says]`, so BOTH targets are cheap to build and the job should keep both and diff the function bodies: a difference between `.macos` and `.ios` AIR for the same source is itself a finding. `[not checked]`: whether `[[color(n)]]` fetch and `[[primitive_id]]` compile with the macOS target flags (Apple-silicon macOS supports programmable blending, but the CLI flag that sets `air.compile.framebuffer_fetch_enable`, seen in captured macOS AIR, is unknown to me); build `s3_fbf` for both targets and record failures as results, not as job errors.
Licensing: Henge is GPL-2 with AGPL stage-1/2 shaders; the `s3_*` files carry `SPDX MIT` headers. The sources must not be copied into lagfx; only the compiled artifact is consumed. Whether the artifact may be committed as a fixture: `[not checked]` (owner decision).

What the lagfx test then loads (prototype code exists): `LAGFX_AIRREF_DIR=<artifact dir>` with `s3_fill.macos.metallib` (the prototype also accepts a plain `s3_fill.metallib`) -> extract by name -> tier R rows next to S / H / HA in the same table. A `SHA256SUMS` check at load time makes the artifact's identity part of the output.

## 5. Prototype: `tests/metal-ref-airpath-lavapipe.c` (host-verified)

Files: `tests/metal-ref-airpath-lavapipe.c`, `tests/fixtures/metalref-air/{s3fill_vertex,s3fill_fragment,s3f_vtx_prims,s3f_step,s3f_step_pid}.{ll,air.bc}` + `gen-metalref-air.sh` (hand-written, headers say so), `tests/meson.build` (two tests: normal, and `LAGFX_TEST_MUTATION=1` must fail).
Columns, never merged:

| col | shader source | resolver | what a SAME means |
|---|---|---|---|
| S | SPIR-V stand-in `col_vs/col_fs` | test table | executor state handling only (the existing method) |
| H | hand-written AIR of `s3fill_vertex` / `s3fill_fragment` (buffer-fetch shaders like the Apple test) | REAL `lagfx_a64_pipeline_resolve` | translator + resolver + binding + executor chain reproduces Apple's bytes for fill shaders; NOT an Apple-compiler result |
| HA | H vertex + Apple-compiled `ColorFill` fragment (`login_colorfill_frag.air.bc`, macOS 15.7 build, fast-math ON, other options) | REAL | same, with one real Apple-compiled fragment |
| R | Apple-compiled `s3_fill` from the CI artifact | REAL | the real comparison; NOT RUN here (printed as not-compared) |

Cases: the four t4loadstore cases that draw the block (load clear / load, store, pattern 0 / 1), compared with the Apple `.bin` under the manifest's tolerance.
Results `[verified]`, llvmpipe: S 4/4, H 4/4, HA 4/4 bit-identical to Apple (documented class); R 0 run (4 not-compared). Each H / HA row prints `resolver: REAL lagfx_a64_pipeline_resolve: resolved=1 resolve_failed=0 air2spv_translations=2` (vertex + fragment translated). Mutation 1: 12 differences, exit 1 (registered as should_fail). All 14 other `Apple ...` meson tests still pass (7 OK + 9 expected-fail incl. the new one). Hand-written pair translates to valid SPIR-V (`spirv-val` OK on `air-pair-translate` output); so does the Apple-compiled ColorFill fragment. Not exercised: fragment texture / sampler bindings, vertex-attribute (stage_in) pipelines, instance draws, blend in the resolver path (the PSO blend record is decoded as in the existing tests but only blend OFF is used here).
Transferring the harness to the other categories needs only shader AIR plus the same forged-PSO setup: t1blend (`s3b_*`), t3sample (compute path: `src/protocol/arm64_compute.c`, not the render executor; tests `arm64-compute-real-kernel-sampler-unit.c` show the pattern) and t5fbfetch (`s3f_*`).

## 6. Translator facts for the priority targets

1. PrimitiveId: SUPERSEDED. When this plan was written the translator did not emit PrimitiveId (no `BuiltIn PrimitiveId`, no `Geometry` capability, no `air.primitive_id` key, argument OpUndef). Current code (verified 2026-12): `[[primitive_id]]` is mapped to `BuiltIn PrimitiveId` (Flat, `Capability Geometry`) in `src/air2spv/translate_function.c` (`frag_arg_is_primitive_id`), tested in `tests/air2spv-intfb-unit.c` step 5, and the hand-written `s3f_step_pid` analogue is decorated in `metal-ref-airpath-lavapipe`. The legacy split path refuses such a pipeline (`fs_primitive_id`). `fbfetch-prims-primitive-id` from a real AIR `[[primitive_id]]` is therefore no longer blocked by the translator; the node shape `air.primitive_id` is `[I]` [still not checked against Apple-compiled AIR]. See `metal-fixtures-product-path-comparison-2026-12.md` section 4 item 1.
2. Integer `[[color(n)]]` fb-fetch: `src/air2spv/translate_function.c:3418` declares the SubpassData image with `emit_type_float32`; the read at `:3647-3655` is `OpImageRead %v4float` (`emit_type_vec4_f`) followed by `iface_narrow` (float4 -> half4 only). A `uint4` fetch argument therefore feeds a float vector into integer arithmetic. Host evidence [verified]: translated hand-written `s3f_step`: `OpTypeImage %float SubpassData`, `OpImageRead %v4float`, `OpVectorExtractDynamic %uint %40` -> `spirv-val`: "Expected Vector component type to be equal to Result Type". The test detects the float SubpassData image for a uint4 argument and prints KNOWN GAP (default exit 0). The Output side already supports `v4uint` (`OpVariable Output v4uint` seen). Fetch recognition itself works for index n < 8 (`translate_function.c:2305-2312`, 2 attachments fine) but only in pair translation (section 2).
3. Integer / flat stage-in: `translate_function.c:1620-1623`: a fragment integer argument is `LAGFX_VARG_SKIP` ("a fragment integer input would need a Flat-decorated Location input (not modelled yet)"). Host [verified]: the `uint tag [[flat]]` argument of `s3f_step` became OpUndef (the tag would always be undefined), and the vertex output `uint tag` of `s3f_vtx_prims` was emitted as a `v4float` Output at Location 1 with `OpCompositeExtract %v4float` from a uint struct member (`spirv-val`: result type mismatch). `air.flat` is read nowhere in `src/air2spv` (grep), no `Flat` decoration is added for float varyings either: `s3b_vertex`'s `float4 col [[flat]]` would be interpolated (identical vertex values; exactness on a given driver `[not checked]`). The node shapes of my hand-written flat varyings are `[I]` (no real flat-varying AIR in the repo), so a real Apple AIR may differ.
4. Sampling: `air.sample_texture_2d` (and `_3d`, `_1d_array`, `_2d_array`) -> `OpImageSampleImplicitLod`, or `ExplicitLod` when `lod_is_level` / in the vertex or compute stage (`translate_function.c:7560-7564`, `:7760-7764`); `level(0)` is therefore expressible; constant offsets only; `min_lod` ignored with a warning (`:7728-7740`). `air.read_texture_2d` -> `OpImageFetch`, Lod fixed to 0 (`:7881-7890`). NO gather (`grep gather` finds no handler), no `air.get_width/height` query handlers, no `sample_compare` handler by name (`air.sample_compare` not found) `[source-says]`; none are used by `s3_sample`. Compute kernels use the thread builtin keys (`air.thread_position_in_grid`, `translate_function.c:2444`) and run through `arm64_compute.c`.
5. Texture views (swizzle / pixel-format views): not a shader matter; the 20 view cases are blocked by the missing view decode `src/protocol/arm64_resources.c:2905-2907` (see the earlier doc section 3). Real AIR does not change that count.
6. Blend: the blend state is decoded from the PSO, not from AIR (already real in every existing test). Real AIR adds only the shaders `s3b_vertex` (vertex_id, two buffers, uint `%` and `/`, select chains, uitofp, flat float4 out) and `s3b_fragment` (returns the stage-in), plus the ring pair with `t.sample`.

## 7. The s3 shaders and what each needs from the translator

Source: Henge `ios/RefTest/App/Shaders/s3_*.metal.txt` (read-only). Status column: `H` = a hand-written AIR analogue exists in this commit, `-` = none yet; "gap" = see section 6.

| source | function | stage | needs | status |
|---|---|---|---|---|
| s3_fill | `s3fill_vertex` | V | vertex_id, `constant float2 *` buffer 0 | H; translated + drawn [verified] |
| s3_fill | `s3fill_fragment` | F | `constant float4 &` buffer 0, colour out | H + Apple-compiled shape (HA) [verified] |
| s3_cover | `s3c_vertex`, `s3c_fragment` | V, F | same shape as s3_fill, constant 1.0 out | - (expected to follow s3_fill) [I] |
| s3_blend | `s3b_vertex` | V | vertex_id, buffers 0 / 1 (`float4 *`, `uint &`), uint `%` `/`, nested select, uitofp, flat float4 out | - (flat gap: no `Flat`) |
| s3_blend | `s3b_fragment` | F | stage-in flat float4 -> out | - |
| s3_blend | `s3r_vertex`, `s3r_fragment` | V, F | float4 buffers, `mix`, float2 varying; texture2d + sampler, implicit-LOD sample | - (sampler mapping covered by `metal-ref-ringcover`) |
| s3_sample | `s3s_kernel` | K | texture2d + sampler, buffers 0..2, `thread_position_in_grid`, early return, `sample(..., level(0))` (ExplicitLod), `read(uint2)` (ImageFetch) | - (compute path; code supports the intrinsics) |
| s3_fbf | `s3f_vtx_prims`, `s3f_vtx_inst` | V | vertex_id / instance_id, buffer 0 (`uint &`), uint math, FLAT UINT out | H for prims: translated, INVALID output (gap 3) |
| s3_fbf | `s3f_init` | F | stage-in (unused), `uint4` out | - (uint4 output type exists) |
| s3_fbf | `s3f_step` | F | `uint4 [[color(0)]]` fetch, flat uint stage-in, uint4 out | H: gap 2 + gap 3 |
| s3_fbf | `s3f_init2`, `s3f_step_mrt` | F | two uint4 outputs / two `[[color(n)]]` fetch args | - (gap 2) |
| s3_fbf (S3F_PRIMID) | `s3f_step_pid` | F | fetch + `[[primitive_id]]` | H: gap 1 + 2 |

## 8. Feasibility per priority target

| priority | real-AIR path feasible now? | blocker / next step |
|---|---|---|
| 1 Framebuffer Fetch (6 cases, all integer, documented) | Harness yes; result NO: a translated `s3f_step` is invalid SPIR-V and the tag input is undefined | needs translator work first: typed SubpassData image (`translate_function.c:3418`, `:3647`), Flat integer varyings (`:1620`, VS output typing), PrimitiveId. This is a product-code change, out of scope here. The real-AIR run would then be the first test of those fixes against Apple |
| 2 Texture sampling | Feasible after AIR exists: compute path, intrinsics present | CI artifact `s3_sample`; a kernel harness on `arm64_compute.c` (not prototyped) |
| 2 Texture view / read | Shader part feasible; the 20 view cases stay blocked by the missing view decode (not AIR related); the 7 comparable cases only need the same kernel harness | artifact + kernel harness |
| 3 Blend | Feasible once `s3_blend` AIR exists (decode of blend state already real); flat float4 varying is the one translator risk | artifact `s3_blend`; then run all 79 cases in H / R columns |
| load/store, clear, coverage, ring | fill / cover shapes feasible now (shown for load/store) | artifact for the rest |

## 9. Not checked / blockers

* [not checked] Any Apple toolchain command, flag spelling, the `xcode-27` runner's nature and Metal toolchain availability, the AIR the Apple compiler emits for `s3_*` (all of the tier-R column), the macOS-vs-iOS AIR difference, the `air.flat` / `air.primitive_id` / fetch-argument node spellings for integer types (the hand-written ones are `[I]`).
* [not checked] Whether the real guest hands the resolver one library per function; the harness assumes the first function per stage per ref library (`arm64_pipeline.c:744-748`).
* [not checked] Any other driver than llvmpipe; any Android run.
* Blockers: no macOS runner access from here (AIR for the real shaders); translator gaps 1-3 (product code, not touched); Henge licensing for committing the artifact.
* Cleanup: the scratch build directory `/tmp/air6-build` and `/tmp/air6-scratch` were created for this work and removed at the end.

## 10. Tier R implementation: macOS compile and Linux comparison in ONE workflow run (December 2026)

Why one run: the person who reads the result cannot download CI artifacts, so the Apple-compiled metallibs are handed from a macOS job to a Linux job inside the same run (`actions/upload-artifact` + `actions/download-artifact`) and the Linux job prints the complete result (`gh run view --log`). Nothing compiled is committed to either repository.

Pieces `[source-says]`, written and host-checked here, NOT run on macOS:

| piece | where | what |
|---|---|---|
| macOS job | Henge `.github/workflows/air-compile-compare.yml` job `compile`, script `tools/air-compile-compare.sh` | records `sw_vers`, `xcodebuild -version`, SDK versions, `xcrun --find metal`, `xcrun metal --version` (macosx and, if installed, iphoneos); for each MIT-headed `s3_*.metal.txt`: sha256 must equal `source_sha256` of the fixture manifest (else not compiled), then `xcrun -sdk macosx metal -c -std=metal3.0 -fno-fast-math` (+ `-DS3F_PRIMID=1` for `s3_fbf_primid`, the one macro the harness sets, `S3Harness.swift:49`), text AIR (`metal -S -emit-llvm`, fallback `llvm-dis`), `metallib`; an iphoneos variant with `-mios-version-min` when the SDK exists. A shader that does not compile is a row in `status.tsv`, not a failed job. The five stock shaders (other licence header) are never read. If `s3_fbf` fails (integer `[[color(n)]]` input under the macOS target is itself a result) a PROBE copy without the `[[color(n)]]`-input functions is compiled as `probe_s3_fbf` (labelled, not the Apple source) so the remaining functions still reach the translator. |
| fast-math check | `air-fastmath.txt` | flags on floating-point instructions, `@air.fast_*` intrinsics, `air.compile.fast_math*` metadata, per file; verdict `FAST-MATH-IN-AIR yes/no` (the captured macOS fixture of section 4 carries `fast_math_enable`) |
| Linux job | same workflow, job `compare` (`needs: compile`) | clones lagfx at input `lagfx_sha` (must contain `tests/metal-ref-airref.h`), apt deps of `ci.yml`, builds only the `metal-ref-*-lavapipe` targets, runs them with `LAGFX_AIRREF_DIR=<downloaded artifact>`, prints the table, runs the mutation check, uploads `air-compare-results` |
| harness | `tests/metal-ref-airref.h`, included by `tests/metal-ref-airpath-lavapipe.c` | below |

### 10.1 What the test does with the artifact

`LAGFX_AIRREF_DIR` = directory with `<variant>.<macos|ios>.metallib` (variants `s3_fill s3_cover s3_blend s3_sample s3_fbf s3_fbf_primid probe_s3_fbf`). Not set: every R row is `NOT-RUN`, the exit stays 0, local runs and the two registered meson tests are unchanged in behaviour.

1. Inventory (translator level, no device state): per function of every metallib: container extract (`lagfx_metallib_extract_functions`), bitcode open, the REAL `lagfx_air2spv_translate_module_ex` (fragment functions with the vertex keys of their partner function), `spirv-val --target-env vulkan1.3`, a SPIR-V scan (SubpassData with float / integer sampled type, PrimitiveId, Flat decorations, OpUndef reach). The first translator line (from lagfx's own log, captured through `LAGFX_LOG_FILE`) or the first `spirv-val` line is printed.
2. Pixel runs for the functions that translated AND validated, through the REAL `lagfx_a64_pipeline_resolve` + executor, compared with the Apple `.bin` under the manifest tolerance by the same `mr_case` code (documented / observed-hardware / undefined as in the other `metal-ref-*` tests; undefined cases are never read): `t4loadstore` (4 cases, `s3_fill`), `t1blend` (79 cases, `s3_blend`: `s3b_vertex` + `s3b_fragment`, two pipelines, blend colour, vertex buffers 0 and 1), `t5fbfetch` (6 cases, `s3_fbf`, `s3_fbf_primid`). The resolver takes the first function of each stage of a library, so a two-function MTLB is made of the REAL Apple bitcode of the two named functions (the bitcode is untouched).
3. Sampling and texture view/read (`s3s_kernel`, `s3r_fragment`): inventory only. The Apple t3sample data comes from a compute dispatch; the render executor of this test has no kernel dispatch (`arm64_compute.c` is a separate path), so no pixel / buffer comparison is claimed.
4. Loader self-check without any artifact: `tests/fixtures/{default,triangle,real_vtmts_compute_s23}.metallib` are genuinely Apple-produced; extract + bitcode open must succeed for every function (else the test FAILS), translation of them is reported as information (`INFO-REFUSED`, not a gap of the s3 comparison).

Columns stay separate in every row: S (SPIR-V stand-in), H (hand-written AIR), HA (hand VS + Apple-compiled FS capture), R (Apple-compiled AIR of the real `s3_*` sources). The Linux job also prints the S-column results of the existing `metal-ref-blend / fbfetch / sampling / views / clearls / ringcover` tests next to it; there is no H column for blend, sampling or views (no hand-written AIR exists for them).

Verdicts of a row: `SAME` / `DIFFERS-documented` / `DIFFERS-observed` / `NOT-COMPARED-undefined` (pixel rows), `OK` / `KNOWN-GAP` (translation rows), `NOT-RUN` (artifact or function absent), `FAIL` (harness error). `KNOWN-GAP` = the translator, validator or resolver refuses a real Apple function; the line carries the first error. Default: exit 0. `LAGFX_AIRPATH_REQUIRE=1`: every KNOWN-GAP row and every R pixel difference fails the run. An R pixel DIFFERENCE is reported as a finding (`R finding` line, `DIFFERS-*` row) and fails only with that variable or under mutation. Tolerances are the manifest's, never loosened. The old `LAGFX_AIRPATH_REQUIRE_INT_FBF=1` (hand-written AIR gap check) is kept.

Output: the log ends with `TABLE|col|category|case|verdict|detail` rows (one line per case), a `TABLE-SUMMARY` line, and the same rows go to `LAGFX_AIRPATH_TABLE_FILE` (the workflow uploads it). Further env: `LAGFX_SPIRV_VAL` (validator binary), `LAGFX_LOG_FILE` (where the translator log goes; a per-pid file under `/tmp` by default).

Sensitivity: `LAGFX_TEST_MUTATION=1` changes the block colour (loadstore), the source factor of blend configuration 4, and drops the last triangle of the fbfetch prims draw; every column that ran must then differ, the exit must be 1. The workflow asserts the exit and that no R `t4loadstore` row still matches. A fault injected into the Apple AIR itself was not attempted (bitcode editing is not available on the host).

### 10.2 Verified on this host `[verified]` (Linux, llvmpipe, spirv-val; no macOS)

* Builds with the repo's meson setup; skip mode (no artifact): PASS, exit 0; the two registered tests pass / expected-fail as before; mutation exit 1.
* Loader self-check on the three Apple-produced fixtures: default.metallib 5 functions, triangle.metallib 2, real_vtmts_compute_s23.metallib 1 all extracted and opened; of their 8 functions 6 translate and validate, the two `Blit*_A8` kernels are rejected by spirv-val ("Expected Coordinate to be int scalar or vector"), which is an unrelated translator finding printed as `INFO-REFUSED`.
* The artifact code path (inventory, gating, rewrap, resolver, executor, comparison, table, mutation) was exercised with a FAKE artifact made on the host from the hand-written AIR (`s3_fill` from `s3fill_*`, `s3_fbf` from `s3f_*`, a `s3_blend` made from the fill shaders): the `s3_fill` R rows are SAME (4/4) and the mutation makes them DIFFERS; the `s3_fbf` functions are reported `KNOWN-GAP` with the spirv-val line (the same gaps as section 6); the fake `s3_blend` reaches the resolver and the executor and the case is reported `KNOWN-GAP` with the counters (the fill shaders do not match the blend draw) and the remaining cases `NOT-RUN`. The workflow's Linux step was run locally against that fake directory.
* The macOS script was run against a fake `xcrun` shim (logic only: sha check, per-SDK loop, failure rows, probe, fast-math scan, never exits non-zero). This says nothing about Apple's tools.

### 10.3 Only CI can verify `[not checked]`

Every Apple toolchain command and flag on the runner, whether the `xcode-27` runner has the Metal toolchain / iphoneos SDK, the real AIR of the `s3_*` sources and what the translator makes of it (all R rows except `s3_fill`'s shape), the real blend and fbfetch pixel runs (the code was only exercised with the fake artifact above: vertex buffer binding at index 1, flat float4 stage-in, integer attachments), whether fast-math is absent from the produced AIR, the macOS-vs-iOS AIR difference. If a pixel run does not complete, the row says so with the resolver counters and the first WARN/ERR line of lagfx's log and the later cases of that category are `NOT-RUN` (same cause); fixing that is the next iteration, not a silent skip.
