# OpUndef usage audit, function constants, constexpr sampler bits, MSAA built-ins (round 2 of the air2ir3 comparison), December 2026

Status: host-only analysis plus one small fix with regression tests and one default-OFF diagnostic. Worktree `/tmp/wt-a5c`, branch `agent5c-undef` (from `860884c`), build dir `/tmp/a5c-build`. Nothing was run on Android, Adreno or an Apple GPU; nothing was pushed. "Passes" means "matches the Vulkan / SPIR-V / CPU model"; no Metal result is claimed.

Labels: READ = seen in a file / run in this session (path:line or command). INFER = my deduction. Default product policy is unchanged: non-void unlowered `air.*` calls still degrade to a typed `OpUndef` unless `LAGFX_STRICT_INTRINSICS=1`.

## 0. Provenance of external material

No code from air2ir3 was copied, imported or adapted in this round (no `src/third_party/air2ir3/`, no THIRD_PARTY entry needed). Files of `Snapintosh/air2ir3` at commit `55865cc84c1523d48fa469fff693c2164bf9c1b9` (clone `/tmp/ext/air2ir3`, outside every repo) were only READ, each with its licence line checked in this session:

| file | licence evidence (first SPDX line) | used for |
|---|---|---|
| `src/a8xx_sampler.c` | `SPDX-License-Identifier: MIT`; Mesa-derived, Copyright 2016 Rob Clark, 2018 Google (lines 1-6) | compare-function numbering, border bits (section 3) |
| `src/air2ir3/translator_args.cpp` | `// SPDX-License-Identifier: MIT` | AIR argument tag spellings `air.front_facing`, `air.sample_id`, `air.point_coord` (lines 82, 259-267) (section 4) |
| `src/air2ir3/specialize.cpp`, `fc_ctor_eval.cpp`, `abi_metadata.cpp` | `// SPDX-License-Identifier: MIT` | spelling of function-constant carriers (section 2) |
| `BINDING-ABI.md` (3.7, 4.3, 4.6), `LICENSE` | document without SPDX line, covered by the top-level MIT `LICENSE` ("Copyright (c) 2026 The Snapintosh contributors") | semantics notes |

No Reims-vGPU, apple-silicon-anyos, Hamachi, iDroid, Simbox and no GPL part of Snapintosh was opened. Apple's published MSL specification (PDF, WebFetch, retrieved copy dated 2026-12-11) was read for section 3 only through the normal fetch path.

## 1. OpUndef usage audit (task 1)

### 1.1 Method

- Translator driver: `examples/air-translate` (module path) and `examples/dump-translate` (metallib containers), both with `LAGFX_LOG_UNLOWERED=1`, default and `LAGFX_STRICT_INTRINSICS=1`. Script: `tools/opundef-audit.py <build> <bc dir> --libs <dir of lib_*.bin>` (new, additive).
- New diagnostic (default OFF, only under `LAGFX_LOG_UNLOWERED=1`): per module and callee one line
  `g7-xlate-unlowered-sum: mod=<tag> entry=<function> call=<name> sites=<n> reach=[position,varying,colour,address,control,bufstore | none]`
  (`translate_function.c`, `t_ud` table next to the unlowered ledger; reach = def-use walk of the finished module, the same walker as the helper-degradation report `repl_reach_analyze`). Under the flag each unlowered non-void `air.*`/`llvm.*` call gets its own unshared `OpUndef` so the reach can be attributed to the callee; that is the only difference from the production module, and the flag is off by default. Test `tests/air2spv-unlowered-reach-unit.c`.
- Default behaviour unchanged, checked: the 336 distinct AIR files (below) translate to byte-identical SPIR-V (or the same failure) with the binary before and after the diagnostic change (`cmp` of 336 outputs, 0 differences; done before the `fast_`/`precise_` fix below).
- Reach limits: `none` means "reaches no output, address, control or store" and covers both an unused value and a dead one; the walker is conservative (a may-reach analysis), so `colour` means "may reach", not "does reach".

### 1.2 Inputs

| set | content | count | READ |
|---|---|---|---|
| repo fixtures | `tests/fixtures/**/*.bc`, `examples/**/*.bc`, `a2xghfc-variants/variants.tar.xz` (fs.bc / vs.bc of every variant), `a2xghfc-spec-rt/vs.bc` | 368 files, 336 distinct by sha256 | `/tmp/a5c-work/bc` |
| metallibs in the repo | `default.metallib` (5 functions), `real_vtmts_compute_s23.metallib` (1), `triangle.metallib` (2) | 8 functions | `dump-translate` |
| device exports | `/tmp/tv-x/g7_export_*/dump`: three Y700 (TB320FC, Adreno 730) exports (`20261208-202042`, `20261211-001843`, `20261212-024528`) and one S26 (SM-S948N, Adreno 840) export (`20261208-145711`) | 68 distinct libs, 68 modules (14 vertex, 53 fragment, 1 kernel) | `dump-translate`, `llvm-dis-18` |
| all `lib_*.bin` on this box outside the repos' own copies | the 68 plus copies from other runs and three test-made libs | 96 functions | `dump-translate` |
| `/tmp/air6-out/*.metallib` | Apple-compiler output of the Henge CI job | 12 files of 8 bytes each: stubs, nothing to translate | `ls -la` |

Exports 20261212-090856, 20261213-024144, 20261213-095021 have no `dump/` (GPU dump OFF), so no AIR from them exists here. The third-party corpus of `docs/spec-audit.md` (180 modules) is NOT available in this session; its numbers are quoted below as secondhand.

### 1.3 Result: default vs strict

| set | default | strict | newly failing under strict |
|---|---|---|---|
| 336 distinct `.bc` | 300 translate | 296 translate | 4 (listed below) |
| 8 functions of the 3 metallibs | 8 | 6 | 2: `default.metallib` `BlitInRGB_2P_XR10_A8`, `BlitOutRGB_2P_XR10_A8` (one `air.get_read_sampler` each, reach none) |
| 68 export modules (and the 96 on-disk set) | all translate | all translate | 0 |

The 36 `.bc` that fail in default fail in strict too (negative fixtures for atomics, SIMD, GEP, interface refusal, ...); they are not caused by this audit.

### 1.4 Every non-void `air.*` call that fell to `OpUndef` in the repos / dumps (READ)

| call | where (module / entry) | sites | reaches (conservative) | class |
|---|---|---|---|---|
| `air.get_read_sampler` | `default.metallib` `BlitInRGB_2P_XR10_A8`, `BlitOutRGB_2P_XR10_A8` (real Apple output); fixtures `readtex_run_macos` (`ReadTex`), `readtex_s3s_macos` (`s3s_kernel`), `readtex_blit_macos_f16` (`blit_read_f16`) | 1 each, 5 total | none | **unused**: the value is only the sampler operand of `air.read_texture_2d`, and the lowering of that call takes the coordinate from argument 2 and never reads the sampler (`translate_function.c:8022` comment). Would newly fail under strict, with no loss |
| `air.sample_texture_1d_array.v4f32` | fixture `arr1d_plain` (`Arr`): a 1D-array sample on a *non-array* texture argument | 1 | colour | **undefined-by-AIR / negative fixture**: the lowering exists for a real `texture1d_array` argument (`translate_function.c:7695-7717`); the fixture tests the "keeps typed undef" branch on purpose |
| `air.no_such_intrinsic.f32` | fixture `undefctl_fragment` | 1 | control | **undefined-by-AIR** (a name that does not exist); refused anyway by the undef-control guard unless `LAGFX_ALLOW_UNDEF_CONTROL=1` |
| `air.read_texture_2d.v4f16` | fixture `readtex_badlayout` | 1 | not built | **unclear by design**: refused by the read-texture layout check (`t_readtex_layout`), module not translated, strict irrelevant |

Other degraded calls found, not `air.*` (READ, listed for completeness; outside the `air.*` policy): user helpers `SampH` (4 `cxsh_*` fixtures), `bump`, `bump_twice` (`atomic_helper`, refused), `mk` (2 `struct_ret_unsup_*`) go through the helper-degradation ledger (`g7-xlate-helper-degraded`). `llvm.umul.fix.sat.i32` (`rt_llvm_umulfixsat_fragment`) is refused by name by default. Void calls dropped by design: `llvm.lifetime.start/end` only.

**Device exports: no non-void `air.*` or `llvm.*` call fell to `OpUndef` in any of the 68 export modules (96 on-disk).** Only `llvm.lifetime.start/end.p0i8` (void, dropped) appear (4 + 4). This agrees with the integ7b scan in `docs/spec-audit.md`.

### 1.5 Names seen only in the secondhand corpus scan, re-checked against the current translator

`docs/spec-audit.md` lists 405 modules (180 third-party) and the names below fell to undef at integ7b time. The corpus is not here, so site counts are not re-measured. I re-probed the spellings with hand-written one-call fragments (`/tmp/a5c-work/probe`, not committed) on the current translator:

| call | current state (READ, probe) | class |
|---|---|---|
| `air.pack.unorm4x8.v4f32` | lowered now (no ledger entry) | fixed since the scan |
| `air.get_width_texture_2d`, `air.get_height_texture_2d` (+ `_2d_array`) | still unlowered, probe result reaches colour | **implementable** (`OpImageQuerySizeLod`; operand order INFER) |
| `air.gather_texture_2d.v4f32` / `.v4f16`, `_2d_array` | still unlowered, reaches colour | **implementable** (`OpImageGather`); needs a component and offset decode first |
| `air.read_texture_2d.u.v4i32`, `air.read_texture_2d_array.v4f32` | not re-probed; third-party only | **unclear** (operand layout; the 2d f32 path has two known layouts) |
| `air.imageblock_data`, `air.get_imageblock_width/height` | not re-probed; third-party only (tile shading) | **undefined here by design** (imageblock emulation covers load/store only) |
| `air.get_function_pointer_visible_function_table` | third-party only | **unsupported by design** (visible function tables) |
| `air.fast_rint.v3f32` | **was unlowered; fixed in this round** (section 1.6) | **affects output**, now lowered |

### 1.6 Defect found by the audit and fixed: `air.fast_<op>` / `air.precise_<op>` of the "extended float" rows

- Evidence that the spelling is real: the corpus scan lists `air.fast_rint.v3f32`; every one of the 96 guest modules carries `air.compile.fast_math_enable` (READ: `grep` of the disassembled modules), so Apple's compiler emits the `air.fast_*` spellings; the existing GLSL table already has `air.fast_atan2` marked "REAL Apple name (observed live)" (`translate_function.c:4632`).
- Before: the rows `rint log10 exp10 fmod copysign fdim median3 faceforward length_squared` (`ex_air_float_rows`) accepted only the plain `air.<op>.<ty>` name. A sweep of 57 operations x {plain, `fast_`, `precise_`} (171 one-call probes) left 32 spellings unlowered, 18 of them in these rows, the result a typed undef reaching the colour output (probe `fastrint`: `reach=[colour]`).
- Fix (`translate_function.c`, `ex_float_try_emit`): strip an optional `fast_` / `precise_` prefix before the row lookup; predicate rows (`isnan` ...) are not accepted with a prefix. Fast-math's latitude is a permission, so the exact lowering is a valid result.
- Independent expected values: new probes in the existing CPU-reference oracle (`tests/air2spv-oracle-lavapipe.c`, C references, boundary operands, lavapipe) via `tests/fixtures/gen-oracle-probes.py` family `oracle_fp` -> new modules `oracle_14..16` (the numbering of `oracle_00..13` and their bytes are unchanged); 22 new probes: `air.{fast_,precise_}{rint,log10,exp10,length_squared,fmod,copysign,fdim,median3,faceforward}.f32`, `rint.v4f32`, `rint.f16`.
- Second finding exposed by the new probes: the oracle's C model for `fdim` was `(x > y) ? x - y : 0.0`, which returns 0 for a NaN operand, while C99 `fdim` returns NaN; and the translator computed `max(x - y, 0)` with a NaN test on the *difference*, giving NaN for `fdim(inf, inf)` where C99 gives +0. Both fixed: model -> `fdim(x, y)`; lowering -> `x > y ? x - y : (isnan(x) || isnan(y) ? x - y : 0)`. Plain/`fast_` NaN/inf lanes are skipped by the oracle (undefined in Metal), `precise_` lanes are held to C99.
- Before / after (oracle, lavapipe): before `22 mismatching probe(s)` (all the new `fast_`/`precise_` probes: "got 0 want ..." = typed undef stored as 0), after `0 mismatching probe(s)` of 619, 518804 lane comparisons, 5 known deviations unchanged (lavapipe half acos / fptrunc folding).
- Still unlowered after the fix (probe sweep): `air.{acosh,asinh,atanh}` in all three spellings, `air.precise_atan2`, `air.{fast_,precise_}mix`, `air.{fast_,precise_}dot.v4f32`. All **implementable** (GLSL.std.450 has Asinh / Acosh / Atanh, Atan2; dot / mix are arithmetic), none has a real-AIR sighting in the repos; not changed (no real-guest evidence, no request).

## 2. Function constants (task 2)

Question: does real guest AIR carry unevaluated function constants (`air.function_constants`, `llvm.global_ctors`, specialisation by the pipeline record)?

Spellings used by air2ir3 (READ, MIT): named metadata `air.function_constants`, argument kind `air.function_constant`, global section `air.fc_initializer`, calls `air.is_function_constant_defined` / `air.normalize_function_constant_predicate`, presence predicates `__metal_implicit_fc_pred_N`, static initialiser reachable from `llvm.global_ctors` (`abi_metadata.cpp:93-142`, `fc_ctor_eval.cpp:238-275`, `specialize.cpp:1-10`).

Evidence in this session (READ):

| check | result |
|---|---|
| 68 modules of the four exports (Y700 x3, S26 x1), disassembled with `llvm-dis-18` | `@llvm.global_ctors` is the **empty** array `[0 x { i32, ptr, ptr }]` in all 68; 0 occurrences of `function_constant`, `fc_initializer`, `static_init`, `_GLOBAL__sub_I`, `fc_pred` |
| 96 modules (every `lib_*.bin` on the box) | the same; the only non-empty ctors are the two `triangle` modules (a test fixture, no function constants in it) |
| 336 distinct repo `.bc` (368 files) + 8 metallib functions | `global_ctors` non-empty only in `triangle`; no function-constant string anywhere |
| Henge `docs/research/oss-air-builtins.md` 1.2 (earlier session, two other dumps) | `air.function_constants` has zero occurrences in 80 modules |
| the A2Xghfc uber shader (real, the Adreno -13 shader) | contains no function-constant carrier; it is configured by a constant buffer (`spec_fs` keys the *config bytes*, `air_spec.h`), the helpers are `UberShaderIDhfE...` C++ members, not constant-gated |
| pipeline-descriptor decoder | no field for function-constant values (earlier grep of `arm64_pipeline.c`, `render_decoder.c`; Henge ledger lines 739-750 say the same: "unknown whether the guest sends values") |

The only trace of function-constant AIR is the comment in `translate.c:409-410` ("composite SkyLight shaders carry a static init BEFORE the real entry"), from an earlier dump that is not among the exports available here; those modules (`UberCompositeVertex/Fragment`, `ShadowCompositeFragment`) are present in this session and their `global_ctors` are empty and have no `_GLOBAL__sub_I` function.

**Conclusion (evidence only):** no real guest AIR in the repos or on this box carries an unevaluated function constant; the guest either specialises before delivery or does not use function constants for the shaders seen so far. Therefore no evaluator is designed or implemented in this round (the task asked for a design only if real AIR carries them), and no code from air2ir3's `fc_ctor_eval.cpp` / `specialize.cpp` was imported. Cheap tripwire if the guest ever changes: a module with a non-empty `llvm.global_ctors` or an `air.function_constants` named-metadata node is detectable with `tools/opundef-audit.py`-style greps of `llvm-dis` output (commands in section 2 above); adding a warning in `lagfx_air_module_open` is an open decision (section 6).

If it ever matters, the reference semantics to match (READ, `BINDING-ABI.md` 3.7): constants built in the declared type; unset constant = `undef` with the value-independence rule; presence predicates evaluated from the static initialiser; refusal where an undefined value decides a branch, a store or a returned value. Independent expected-value tests would be generated with a randomized MSL generator on a macOS runner (air2ir3's `tests/fcrand.py` is an MIT example of the idea; not imported).

## 3. constexpr sampler: compare function and border colour (task 3)

Public Apple documentation (READ, WebFetch of the Metal Shading Language Specification PDF, section 2.10, Table 2.7): `compare_func` enumerators in table order `never` (default), `less`, `less_equal`, `greater`, `greater_equal`, `equal`, `not_equal`, `always`; `border_color`: `transparent_black` (default), `opaque_black`, `opaque_white`. The specification says nothing about a binary / AIR encoding of a sampler (searched in the section; the fetch covered characters 100000-200000 of the PDF only, so this is "not found in the part read", not a proof of absence).

Fixtures / dumps (READ): every distinct `@__air_sampler_state` word found has `compare field (bits 16-19) = 8`, `bits 56-62 = 0`, `bit 63 = 1`: 4 distinct words in the exports, 18 in the repo fixtures (22 words, `/tmp/a5c-work/words-*.txt`). No module in the repos calls `air.sample_compare*` or `air.gather_compare*` (0 hits in 336 + 68 modules). `constexpr_sampler.h` already records "observed 8 in every word".

What air2ir3 says (MIT, READ, `a8xx_sampler.c:12-23`): AIR order 1 less, 2 less_equal, 3 greater, 4 greater_equal, 5 equal, 6 not_equal, 7 always, 8 never, and 8 is also what the front end writes for "no compare_func"; border at bits 56-57 (0 transparent, 1 opaque black, 2 opaque white). "PROVEN" on the author's Mac toolchain; I cannot check that claim here.

Decision: **no code change**. Reasons: (a) compare: lagfx has no `air.sample_compare` lowering (`spec-audit.md` E1), so a decoded compare function could not be used; the only value observed (8) is already consistent with air2ir3's "none = never"; (b) border bits: the only independent evidence for the layout is air2ir3's own claim; no fixture has a non-zero bit 56-62, and the public spec gives no encoding, so any mapping I wrote would have an expected value copied from air2ir3 (not independent). Current behaviour stays: a word with bits 56-62 set is "not the known layout" and the default sampler is used with a warning (`constexpr_sampler.c:43`), a compare field other than 8 is decoded and counted as `compare_ignored`.

Cheap independent source (proposal, not done: needs a macOS runner): add one MSL file with `constexpr sampler` variants (each `compare_func` x 8, each `border_color` x 3 with `address::clamp_to_border`) to the Henge `air-compile-compare` job, compile with `xcrun metal -std=metal3.0 -fno-fast-math`, read the `@__air_sampler_state` i64 out of the AIR. That yields the exact word Apple's compiler writes for known source parameters, i.e. an independent expected value, without a GPU.

## 4. MSAA / face / point built-in spellings (task 4)

READ (hand-written fixtures `tests/fixtures/msaa_*_fragment.{ll,air.bc}`, translated with the paired vertex keys of `s3f_vtx_prims_apple`, `tests/air2spv-msaa-builtins-unit.c`):

| AIR tag (fragment argument) | evidence for the spelling | lagfx result today |
|---|---|---|
| `air.point_coord` | **real**: A2Xghfc fragment input `{i32 7, "air.point_coord", "air.arg_type_name", "float2", ...}` (Henge `oss-air-builtins.md` 1.1; air2ir3 `translator_args.cpp:263-267`) | handled: `BuiltIn PointCoord`, no Location input (CHECKed, `translate_function.c:3191-3202`); without the paired keys (`air-translate`) it is treated as a varying, as every keyed argument |
| `air.front_facing` | air2ir3 only; 0 of the 68 export modules and 0 of 80 modules of the earlier dumps | module **refused** (the bool stage-in is not representable): no silent value; `BuiltIn FrontFacing` not produced (KNOWN-GAP line in the test) |
| `air.sample_id` | air2ir3 only; same zero count | translates, but no Input variable is created for the argument: the value is an `OpUndef` (silent). Not a varying. KNOWN-GAP |
| `air.sample_mask` (input) | air2ir3 uses the tag only for the *output* (`FRAG_RESULT_SAMPLE_MASK`); the input spelling is in Henge's list of names with zero occurrences | same as `air.sample_id`: argument unwired, `OpUndef`. KNOWN-GAP |

Why no translator change: no guest shader of the 68 + 80 modules uses them; the spellings are documented by one external source only; `sample_id` needs more than a builtin (Capability `SampleRateShading`, the device feature, `required_caps`, per-sample shading in the pipeline state; `instance.c:855-856` says the MSAA path is "unwired from the guest"). `front_facing` alone would be cheap (BuiltIn 17, bool Input) but would also rest on one external spelling. The test pins today's behaviour as printed KNOWN-GAP lines (not failures), CHECKs point_coord, and CHECKs that none of the three ever becomes a Location varying and that every produced module passes `spirv-val --target-env vulkan1.2`.

## 5. Tests run / not run

Built in `/tmp/a5c-build` (2 jobs, only the targets below; the full suite was NOT run). All rc 0 unless stated:

- new: `air2spv-unlowered-reach-unit` (PASS), `air2spv-msaa-builtins-unit` (PASSED, 0 failures; 3 KNOWN-GAP lines printed), `air2spv-oracle-lavapipe` (lavapipe; before the fix 22 mismatching probes / FAIL, after 0 / PASS)
- neighbours after the change: `air2spv-llvm-unlowered-unit`, `air2spv-air-math-intrinsics-unit`, `air2spv-matrix-unit`, `air2spv-matrix-lavapipe`, `air2spv-extinst-glsl-emit-unit`, `air2spv-dce-unit`
- default-behaviour check: 336 `.bc` translated by the pre- and post-diagnostic binaries, outputs byte-identical (before the `fast_`/`precise_` fix, which intentionally changes 22 spellings from undef to a lowering).

Not run: the full meson suite, CI, any device, Adreno / Apple GPU, the translation of the three non-export exports (no dump), `meson test` itself (binaries were run directly with the worktree as working directory). `spirv-val` was used on the probe outputs and inside the new msaa test.

## 6. Open decisions

1. Default policy for non-void `air.*` calls: the audit supports "strict would refuse nothing in the 68 guest modules" and only newly refuses the two real macOS blit kernels plus 3 fixtures, all through the harmless `air.get_read_sampler`. An option that loses nothing: make `air.get_read_sampler` a lowered no-op (a null sampler placeholder) so that strict could become the default later. Not done (policy unchanged this round).
2. Implement `acosh/asinh/atanh`, `precise_atan2`, `fast_/precise_ mix`, `fast_/precise_ dot`, `get_width/height_texture_*`, `gather_texture_*`? All implementable, none seen in a guest module.
3. `front_facing` / `sample_id` / `sample_mask` input: implement on the strength of one external spelling plus the MSAA feature plumbing, or wait for a guest sighting.
4. Add a warning (or ledger counter) when a module has a non-empty `llvm.global_ctors` or `air.function_constants`, as a tripwire for guest changes.
5. Add the constexpr-sampler MSL probe to the macOS compile-only job (section 3).

See also `docs/air-math-extra-2026-12.md` (get_read_sampler re-checked: no change; static-init skip now warns).

Update 2026-12-15: section 4 above is historical. `air.front_facing`, `air.sample_id` and the `air.sample_mask` input are translated now (see `docs/air-math-extra-2026-12.md`), `air.{,fast_,precise_}{asinh,acosh,atanh}` lower with the repairs listed there; the KNOWN-GAP lines of `air2spv-msaa-builtins-unit` are gone.
