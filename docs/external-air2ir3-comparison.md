# Comparison with the external project air2ir3 (Snapintosh), December 2026

Status: analysis + two small fixes with regression tests, worktree `/tmp/wt-a5b`, branch `agent5b-air2ir3` (from `ceefd0b`). Host only (llvm/lavapipe-free unit tests). Nothing was run on Android, Adreno or an Apple GPU. Nothing was pushed.

Labels: `(file:line)` = read in a file in this session. `INFER` = my inference, not shown by a source. `[not read]` = deliberately not opened. Line numbers of lagfx files are those of the worktree HEAD (after the fix commits); of air2ir3 those of commit `55865cc84c1523d48fa469fff693c2164bf9c1b9`.

Rules followed (user decision of this session): external sources are read only where a permissive licence is confirmed per file; **no external code was copied into lagfx**; tests and fixes were written from Metal / Vulkan / SPIR-V semantics with independent expected values. "Passes" below means "matches the Vulkan / CPU model"; no Metal result is claimed.

## 1. Licence table

Clone: `git clone https://github.com/Snapintosh/air2ir3` into `/tmp/ext/air2ir3` (outside every repo) succeeded; default branch `main`; `HEAD` = `55865cc84c1523d48fa469fff693c2164bf9c1b9`, i.e. the pinned commit (`git rev-parse HEAD`). No submodules (`.gitmodules` absent). Mesa and LLVM are fetched at build time and are not in the repository (`THIRD_PARTY_NOTICES.md:3`).

| Group | Files (count) | Licence evidence | May read? | Read? |
|---|---|---|---|---|
| Top level | `LICENSE` | MIT, "Copyright (c) 2026 The Snapintosh contributors" (`LICENSE:1-3`) | yes | yes |
| Third-party notice | `THIRD_PARTY_NOTICES.md` | states air2ir3 is MIT, patched Mesa files keep Mesa's MIT, LLVM Apache-2.0 WITH LLVM-exception, neither redistributed (`:3-9`) | yes | yes |
| Documentation | `README.md`, `BINDING-ABI.md`, `CACHE-FORMAT.md`, `FORMATS.md`, `COVERAGE.md`, `CHANGES.md`, `patches/README.md` (7) | no per-file header; covered by `LICENSE` and the README "Licence" section ("air2ir3's own sources are MIT") | yes (documentation is always allowed; not per-file confirmed) | yes |
| Compiler sources | `src/air2ir3.cpp`-family: `src/air2ir3/*.cpp` (12), `src/parts/*.cpp` (4), `src/air2ir3_api.h`, `src/air2ir3.h`, `src/ir3_program_export.h`, `src/nirexec.cpp`, `src/nirdiff.cpp`, `src/spvnir.{cpp,h}`, `src/air2ir3.v0-prototype*` (5), `src/build.sh` | each has `SPDX-License-Identifier: MIT` in its first lines (checked with `head -15`) | yes | partly (see section 2) |
| Mesa-derived | `src/a8xx_sampler.{c,h}` | `SPDX-License-Identifier: MIT`; header names Mesa `fd6_texture.cc`, Copyright 2016 Rob Clark, 2018 Google (`src/a8xx_sampler.c:1-6`) | yes (MIT) | yes (head + decode part) |
| Mesa patches | `patches/0000..0003-*.patch`, `patches/ir3_parse_stub.c`, `patches/ir3_parser.h` | `.c/.h`: MIT SPDX; patches: licence of the patched Mesa file, all MIT (`patches/README.md:6-14`) | yes | no (not relevant) |
| Tools / tests / vtools | `tools/*.py,*.sh,*.swift,*.txt`, `tests/*.py,*.c,*.sh`, `tests/fixtures/**`, `vtools/*` (~125) | 160 files in the whole tree carry an SPDX MIT line (45 `# `, 73 `/* */`, 41 `// ` plus 1 block form; `grep -rIn SPDX-License`); data files (`*.cases`, `*.json`, `src/part_*.txt`, `tools/mesa-options.txt`) have none | yes where an SPDX line exists; data files: top-level `LICENSE` only | headers/first lines of `tests/pipelinekeys.py`, `tests/fcrand.py`, `tools/exec.py`, `vtools/mtlrefl.swift`; greps of `tools/mtlgold.swift`, `tests/fixtures/fcrand.swift`, `src/build.sh`, `tools/mesa-setup.sh` |
| Scene descriptions | `scenes/`, `vscenes/`, `xrscenes/`, `xr5scenes/` (1410 JSON) | no header; README says they "name Apple metallib functions, they contain no Apple code" (`README.md` Layout table) | covered by `LICENSE` only | one file's first 600 bytes |
| Shader sources `tests/nirdiff/*.frag,*.vert` (10), `tests/fixtures/*.metal` | MIT SPDX header, **but** the names (`SimpleVertex`, `AlphaTextureFragment`, ...) are WindowServer / SkyLight function names; provenance of the bodies is not stated | header says MIT | **not read** (provenance doubt, not needed) | no |
| GPL / LGPL / AGPL / proprietary | none found: `grep -rIl -i 'GPL|LGPL|AGPL|all rights reserved|proprietary'` over the tree returns nothing | n/a | n/a | n/a |
| Parent monorepo | README links `../../README.md`, `../../docs/ARCHITECTURE.md` (Snapintosh monorepo) | not in the clone; may contain GPL parts | no | not fetched |

Not touched at all: Reims-vGPU, apple-silicon-anyos, Hamachi, iDroid, Simbox, the GPL parts of Snapintosh (`compat/adreno-ib-tables.h` and its generator, QEMU SPTM patches). No other Snapintosh repository was accessed.

Residual licence risks (INFER): (a) the repository says "no Apple code", but `tests/nirdiff/*` and `tests/fixtures/*.metal` carry names of Apple shaders; anyone reusing those files should check provenance first; (b) `a8xx_sampler.c` is Mesa-derived: reuse would also carry Mesa's notice; (c) the documentation files have no per-file SPDX line.

## 2. Source evidence (what was read)

Documents: `README.md`, `BINDING-ABI.md` (all), `FORMATS.md` (all), `CACHE-FORMAT.md` (sections 1-3 start), `COVERAGE.md` (all), `CHANGES.md` (first 60 lines), `patches/README.md`. Sources: `src/air2ir3/translator_calls.cpp:80-200`, `src/air2ir3/translator_args.cpp` (greps for sysvals, fb-fetch, dual-source), `src/air2ir3/translator_rt.cpp` (greps), `src/air2ir3/frontend.cpp:114-116`, `src/air2ir3/specialize.cpp:1-45,252` and `fc_ctor_eval.cpp:1-190` (headers and structure), `src/a8xx_sampler.c:1-95`. Test/tool heads: `tests/pipelinekeys.py:1-80`, `tests/fcrand.py:1-25`, `tools/exec.py:1-20`, `vtools/mtlrefl.swift:1-15`, `src/build.sh`, `tools/mesa-setup.sh` (greps). Not read: `src/air2ir3/library.cpp` (beyond greps), `unset_body.cpp`, `translator_insts.cpp`, `translator_rt.cpp` bodies, `CACHE-FORMAT.md` section 3 onward, all `tests/fixtures`, all scenes.

What air2ir3 is (`README.md:3`): the shader compiler of Snapintosh's own Adreno X2-90 (a8xx) Metal driver: AIR -> Mesa NIR -> Mesa ir3 machine code, with a binding ABI and an offline cache. lagfx is AIR -> SPIR-V -> Vulkan driver. Hence many ABI items (UBO slots, driver tables, constlen, private memory, bindless fb-fetch) have no lagfx counterpart by construction and are listed only where they reveal a semantic question.

## 3. Differences

Class: **DEFECT** = lagfx gives a wrong result by Metal / Vulkan semantics (reproduced); **GAP** = lagfx lacks or approximates a documented Metal behaviour; **DESIGN** = deliberately different architecture; **SAME** = both do the same; **UNKNOWN** = cannot be decided from sources in hand.

| ID | Area | air2ir3 (file:line) | lagfx (file:line) | Class |
|---|---|---|---|---|
| D1 | Function-constant evaluation / specialisation | Constants canonicalised in declared type (`fc_ctor_eval.cpp:11-30`); the static initialiser (`llvm.global_ctors`) is evaluated with a value-independence model, unset constants are refused where they decide the body, presence predicates `__metal_implicit_fc_pred_N` are evaluated (`specialize.cpp:1-45,252`, `BINDING-ABI.md:91-102`); randomized differential against Metal reported in `COVERAGE.md` section 5 (not re-run) | No evaluator: the only trace is that static-init functions are skipped when picking the entry (`translate.c:402-418`, comment `:408-410` says composite SkyLight shaders carry a function-constant init before the entry); no function-constant values were found in the pipeline-descriptor decoder (grep of `src/protocol/arm64_pipeline.c`, `render_decoder.c`) | UNKNOWN / GAP. Depends on whether the guest delivers already-specialised AIR (INFER: the guest compiler specialises per pipeline; nothing in the repo shows it). `a2xghfc` is specialised on a config buffer instead (`src/air2spv/air_spec.h:1-30`), which is a different mechanism |
| D2 | Framebuffer fetch | `[[color(n)]]` input read through a bindless descriptor (set 4, index 55+n); layer in the coordinate, VS without layer needs INTERP_ZERO (`BINDING-ABI.md:86-89`); integer attachment refused only for XR lowering (`translator_rt.cpp:21`); sysmem-only, GMEM needs extra work (`BINDING-ABI.md:88`) | Input attachment (`OpTypeImage SubpassData`, `InputAttachmentIndex n`, class-typed float/uint/sint) (`translate_function.c:336-341,3503-3525,3735-3745`); integer stage-in / SubpassData handled after "defect C" per `followup-ledger.md` 504 | DESIGN (Vulkan input attachments vs Adreno bindless read). Semantics equal; no defect found |
| D3 | Vertex / instance ids | `air.vertex_id`->`load_vertex_id`, `air.instance_id`->`load_instance_id`, `air.base_vertex`, `air.base_instance` separate sysvals (`translator_args.cpp:259-262`); "vertex_id includes vertexStart/baseVertex"; "whether instance_id includes baseInstance is unverified" (`BINDING-ABI.md:149-151`) | `air.vertex_id`->VertexIndex, `air.instance_id`->InstanceIndex (`translate_function.c:3011-3020`, `spec-audit.md` S03) | SAME for id / instance; whether Metal's `instance_id` includes `baseInstance` is UNKNOWN in both |
| D5 | `[[base_vertex]]` / `[[base_instance]]` arguments | separate sysvals (`translator_args.cpp:261-262`) | before this work: every integer scalar VS argument except `air.instance_id` was a VertexIndex (`translate_function.c` VID loop; `spec-audit.md` E8 already listed it as open: "needs DrawParameters capability + feature") | **DEFECT, reproduced and fixed** (section 4) |
| D6 | constexpr sampler: compare function | MSL enum order, all 9 values "PROVEN" on the author's Mac; 8 = none = never; translated to the Adreno order; `sample_compare` through a no-compare sampler returns 0 (`a8xx_sampler.c:12-23,44-51`) | field decoded (`constexpr_sampler.c:55`) but **ignored** when the sampler state is built: counted as `compare_ignored` (`sampler_cache.c:129,145,163`); no `Dref` lowering of `air.sample_compare*` exists (`spec-audit.md` E1 lists `sample_compare` as unlowered) | GAP (not a regression; compare sampling is absent as a whole). Fix would need AIR `sample_compare` lowering first |
| D7 | constexpr sampler: border colour | bits 56-57 decoded: 0 transparent, 1 opaque black, 2 opaque white; mapped to the three fast borders (`a8xx_sampler.c:53,74,101-105`) | any word with bits 56..62 non-zero is declared "not the known layout" (`constexpr_sampler.c:43`) and the sample then uses the default sampler with a warning (`translate_function.c:1793`) | GAP, UNKNOWN whether Metal sets those bits as air2ir3 says (INFER from their "PROVEN" claim; I could not verify). No change made: expected value would not be independent |
| D8 | Texel size of XR pixel formats | 554 `BGR10_XR` is one 32-bit word (`FORMATS.md:36`); 552 is four 16-bit words | table had 8 bytes for 554 and 555 (`pixfmt.c:83-84`); the rows are refused (UNSUPPORTED, no Vulkan format) so no size was used | **DEFECT (latent data error), reproduced and fixed** (section 4) |
| D9 | Unsupported pixel formats | 550/551 two-plane XR, 508/510 packed YCbCr: classes 3/4/5, refused with reason, conversion-blit design (`FORMATS.md:14-19,54-58`, `CACHE-FORMAT.md` 2.2) | 552-555 are UNSUPPORTED rows with a reason (`pixfmt.c:83-84`); 550, 551, 508, 510 have **no row** in `pixfmt.c` (grep for the numbers finds none), so they fall under "unknown format" (`arm64_resources.c:425`) | DESIGN / minor gap: both refuse; lagfx reports "unknown" instead of "no Vulkan equivalent" (INFER; not run) |
| D10 | XR lowering (shader encode/decode) | full lowering design, measured against Metal on a Mac (`FORMATS.md:32-52`) | none: XR formats refused | DESIGN (Apple GPU formats are iOS-only per `pixfmt.c:83`; SDR WindowServer path does not need them, `FORMATS.md:21`) |
| D11 | Texture / sampler binding | API T#/S# slot n = Metal index, NTEX/NSAMP counts, constexpr samplers in the lowest free S#, 16+16 limit (`BINDING-ABI.md:59-84`) | one allocator decides (set, binding) for every resource, conflicts counted and refused (`binding_alloc.h:1-30`); constexpr samplers named `lagfx.cxs.<word>` | DESIGN. No semantic difference found; read_texture AIR 2.2 vs 2.9 operand layouts both handled in both (`translator_calls.cpp:200-210`; ledger 504 "defect B") |
| D12 | FP16 arithmetic / conversion | `dsx/dsy` of 16-bit values taken at 32 bits and narrowed because the X2-90 returned derivatives tens of times too large (`CHANGES.md` 2026-10-16 entry); float->char/short truncation toward zero; integer `clamp` and integer `air.convert` fixed (`translator_calls.cpp:80-94,102-121`) | derivatives of half: widened, differentiated, narrowed (`translate_function.c:8121-8165`); int->int convert extends by SOURCE signedness (`:7005-7060`, `spec-audit.md` S07); integer clamp is in the oracle-tested matrix (`air-translation-matrix.md`); float->half has no FPRounding decoration (`spec-audit.md` G1) | SAME for the three items air2ir3 fixed; G1 (rounding mode) remains a known open point in lagfx |
| D13 | Argument buffers / tile memory | refused: `air.indirect_buffer`, visible function tables, imageblocks, `read_write` textures (`frontend.cpp:114-116`, `translator_args.cpp:250`, `BINDING-ABI.md:41`) | argument-buffer pointer members are flattened to device addresses (`instance.c:586-594`, `pipeline.c:214-224`); imageblock is emulated with storage images (`translate_function.c:7621`) | DESIGN (lagfx supports more, air2ir3 refuses by policy) |
| D14 | Pipeline cache key | key = SHA-256 of cache/ABI version, chip, AIR hash, stage, entry, every function constant (type, defined flag, value bytes), attachment format classes, blend of lowered attachments, texture classes of declared T#, `safe_constlen`; compiler id kept outside the key and the whole cache discarded when it differs (`CACHE-FORMAT.md` 2, 2.3); real descriptors checked by `tests/pipelinekeys.py:1-30` | pipeline identity = hash of the full pipeline description + SPIR-V hash + `ident_extra` (layout key, variant masks) (`arm64_exec_run.c:1005-1010`); on-disk Vulkan pipeline cache with magic, checksum and device id (vendor, device, UUID) (`pipeline_cache.c:13-33`) | DESIGN. Translator changes change the SPIR-V and so the key (INFER); no lagfx version number is in the file header |
| D15 | Unsupported-instruction handling | everything it cannot reproduce exactly is refused with `air2ir3: UNSUPPORTED/ERROR`, "no silent fallback" (`README.md:13`, `COVERAGE.md` 2.1) | unlowered non-void `llvm.*` call: refused by name (default); unlowered non-void `air.*` call: typed `OpUndef` plus ledger count, refusal only with `LAGFX_STRICT_INTRINSICS=1` (`translate_function.c:13609-13617`); replacement undefs: refusal only with `LAGFX_STRICT_REPL_UNDEF` (`:13620-13650`) | DESIGN, with a known risk: default lagfx degrades non-void `air.*` calls silently (`spec-audit.md` E1). Not changed (no new refusal without a reproduced wrong result) |
| D16 | Per-sample shading on MSAA | fragment shader runs per sample when it reads `sample_id`, has sample-interpolated varyings or reads a colour attachment (`BINDING-ABI.md:176-178`) | AIR MSAA spellings are not translated; only counted (`msaa_air_scan.h:1-14`); sample shading enabled only for the fetch variant with SampleId (`arm64_exec_run.c:932`) | GAP / UNKNOWN. air2ir3 names the arg kinds `air.sample_id`, `air.sample_mask`, `air.front_facing`, `air.point_coord` (`translator_args.cpp:82,263-267`): possible documentation evidence for the spellings lagfx says it lacks |

(D4 is intentionally unused; numbering follows the order in which differences were found.)

## 4. Defects found

### 4.1 D5: `[[base_vertex]]` / `[[base_instance]]` read the vertex index

- Before: `lagfx_air2spv_translate_module_ex` of a vertex function with four `uint` arguments tagged `air.vertex_id`, `air.instance_id`, `air.base_vertex`, `air.base_instance` produced **3 `BuiltIn VertexIndex`, 0 `BaseVertex`, 0 `BaseInstance`** (test `tests/air2spv-vertex-base-unit.c`, commit `de9387d`, FAIL). The two base values therefore read the vertex index; the duplicate VertexIndex variables also violate VUID-StandaloneSpirv-OpEntryPoint-09658, which `spec-audit.md` S03 records as rejected by a stock driver.
- Fix (commit `18b77c3`, 4 small edits): `translate.c:352` recognises the two keys; `translate_function.c:3017` decorates them `BaseVertex` (4424) / `BaseInstance` (4425); `caps.c` (`lagfx_spv_declare_used_caps`) declares `Capability DrawParameters` (4427) and, below SPIR-V 1.3, `SPV_KHR_shader_draw_parameters`; `instance.c:640-645` enables `shaderDrawParameters` when the driver advertises it.
- After: PASS; `spirv-val --target-env vulkan1.2` clean on the produced module; neighbouring tests unchanged (section 5).
- Not shown: any real guest shader that uses these attributes (none is known; `spec-audit.md` E8 says the same). Behaviour on a device without `shaderDrawParameters` (INFER: pipeline creation fails and takes the existing failure / quarantine path; not run). `required_caps` has no bit for DrawParameters, so a device lacking it is not gated up front (INFER from `caps.c` `lagfx_spv_required_caps_ex`).
- Expected values come from the SPIR-V / Vulkan builtin definitions, not from air2ir3 output. The metadata names `air.base_vertex` / `air.base_instance` are those documented in air2ir3 (`translator_args.cpp:261-262`); the fixture is hand-written.

### 4.2 D8: BGR10_XR / BGR10_XR_sRGB texel size

- Before: `tests/pixel-format-xr-unit.c` (commit `68bbbf2`) FAIL ("BGR10_XR: 8 bytes per texel, want 4", same for the sRGB row).
- Fix (commit `b4badf3`): two table values 8 -> 4 in `pixfmt.c:84`.
- After: PASS; `pixel-format-table-unit` PASS (2616 checks).
- Expected size: the public Metal definitions (BGR10_XR 32-bit, BGRA10_XR 64-bit). The Apple page could not be fetched (WebFetch permission request unanswered), so this rests on my recollection of the Metal headers plus `FORMATS.md:36` of air2ir3 (their measurement); label INFER. No behavioural impact today (rows are refused).

### 4.3 Possible defects not reproduced (no test, no change)

- D1 function constants: needs knowledge of what the guest sends (open question 1).
- D6/D7 constexpr compare / border: need real AIR words from Apple's compiler (open question 3); both need translator features that do not exist (`sample_compare`).
- D15: policy decision for the owner.

## 5. Tests

Added (worktree `/tmp/wt-a5b`, build dir `/tmp/a5b-build`, 2 cores, only the targets below; the full suite was **not** run):

| Test | Purpose | Before | After |
|---|---|---|---|
| `tests/air2spv-vertex-base-unit.c` + `tests/fixtures/spec_base_vertex.{ll,air.bc}` (hand-written IR, `llvm-as` 18) | base_vertex / base_instance builtins, DrawParameters capability | FAIL (3 / 0 / 0) | PASS |
| `tests/pixel-format-xr-unit.c` | texel sizes of 552-555 | FAIL (2) | PASS |

Run after the fixes, all rc 0: `air2spv-vertex-base-unit`, `pixel-format-xr-unit`, `air2spv-spec-audit-unit`, `air2spv-vertex-id-emit-unit`, `air2spv-vertex-attribute-input-unit`, `arm64-pipe-unit`, `spec-fs-caps-unit`, `vulkan-atomic-caps-unit`, `pixel-format-table-unit`, `arm64-exec-instance-unit`, `arm64-vertex-index-unit`, `vulkan-sampler-matrix-unit` (lavapipe). The `instance.c` change is only exercised by the tests that create a Vulkan device on lavapipe, which advertise `shaderDrawParameters` (INFER; not printed).

Not run: the full meson suite, any CI, any Android / Adreno device, spirv-val on the `a2xghfc` modules, the lagfx-side tests of the Apple-AIR comparison workflow.

## 6. Reuse candidates (NOT reused; recorded only)

All MIT, commit `55865cc`; nothing was copied. Each would need a separate user decision.

| What | File | Licence | Why it could help |
|---|---|---|---|
| AIR argument-kind spellings (`air.sample_id`, `air.sample_mask`, `air.front_facing`, `air.point_coord`, `air.base_vertex`, `air.base_instance`, `air.fragment_input`) | `src/air2ir3/translator_args.cpp:71-82,259-267`, `BINDING-ABI.md:145-155` | MIT (SPDX) | lagfx lists these spellings as unverified (`msaa_air_scan.h:6-12`) |
| Constexpr sampler word layout (compare order, border bits 56-57, pixel-coords bit) | `src/a8xx_sampler.c:12-23,44-74` (Mesa-derived file, MIT) | MIT | D6/D7; would still need confirmation from real Apple AIR |
| Function-constant semantics (undef handling, presence predicates, `requires_no_attachment`) | `src/air2ir3/specialize.cpp`, `fc_ctor_eval.cpp`, `BINDING-ABI.md:91-102` | MIT | only if D1 turns out to matter |
| Random differential generators for function constants | `tests/fcrand.py`, `fcv4.py`, `fcv5.py`, `fc6.py`, `tests/fixtures/fcrand.swift` | MIT | produce MSL + Metal results on macOS; usable as inputs, not as lagfx tests |
| AIR 2.2 vs 2.9 `read_texture` operand layout description | `translator_calls.cpp:200-210`, `CHANGES.md` 2026-10-20 | MIT | lagfx already handles both (ledger 504 "defect B") |

## 7. Metal reference inventory (no new tests requested)

What exists (all [read] in this session unless marked):

1. **Apple A17 Pro, iPadOS 27.3, one run (2026-12-13), 266 cases, 271 files**: `tests/fixtures/metal-ref/a17pro-ipados27.3/stage3/` (`manifest.json`, `capability.json`, `hashes.txt`, 266 `.bin`; README states provenance, `fastMathEnabled=false languageVersion=3.0`, user-run). Categories t1blend 79, t2acover 31, t2bring 12, t3sample 77, t4clear 47, t4loadstore 14, t5fbfetch 6; classes 134 documented / 124 observed-hardware / 8 undefined. Comparison tests `tests/metal-ref-*-lavapipe.c` and `docs/metal-fixtures-product-path-comparison-2026-12.md` (238 compared, 234 same, 4 observed-hardware differences, ring RGBA16F).
2. **Apple's Metal compiler on macOS in GitHub Actions**: Henge workflow `.github/workflows/air-compile-compare.yml` (runner label `xcode-27`, fallback `macos-latest`) compiles the five MIT `s3_*` sources with `xcrun metal -std=metal3.0 -fno-fast-math`, uploads AIR, then an ubuntu job runs lagfx's translator on that AIR. Recorded run (ledger 3745): macOS 27.0.1, Xcode 27.1, Metal 32023.921, 12 compiles rc 0; re-measure run 49087856189 at lagfx `fa09807` (ledger 504). Real Apple AIR fixtures committed: `tests/fixtures/metalref-air/*.ll` (`s3b_vertex_apple`, `s3f_*_apple`, ...), `tests/fixtures/default.metallib`, `real_vtmts_compute_s23.metallib`, `a2xghfc-variants/`. These are Apple *compiler* output, not Metal *execution* results.
3. **RefTest app** (`ios/RefTest`, Henge): the iPad harness that produced item 1; Stage 1/2 (MetalCheck, StockRun) have no recorded Apple results in either repo (`docs/metal-reference-differential-plan-2026-12.md` 1.1, written before stage 3).
4. **Not Metal results**: `air2spv-oracle-*`, `air-ref-pixels*`, `viewport-scissor-pixels` use CPU/LLVM/spec models; `docs/spec-audit.md` atomics level C ("real Metal") is "NO for everything".
5. air2ir3 itself documents Metal results from an M3 Max / macOS 27 (`COVERAGE.md:3`, `FORMATS.md:60-64`, `tests/fcrand.py` docstring), but the result files are not in its repository (README "Generated directories"); usable only as claims, not as data.

Usable as references for the points of this comparison: item 1 for blend, sampling/border (A8 view, clamp_to_zero), clear, coverage, fb-fetch ordering; item 2 for "what AIR does Apple's compiler emit for source X". Nothing in the inventory covers function constants, base_vertex/base_instance, constexpr compare/border, half derivatives or XR formats.

### 7.1 Could air2ir3's Metal-comparison tools run in a macOS GitHub Actions job? (all INFER unless shown)

- `tools/exec.py` calls `build/mtlgold` and `build/nirexec` (`exec.py:12-20`); `mtlgold.swift` creates a `MTLDevice`, a command queue and `waitUntilCompleted` (`mtlgold.swift:32-33,194`) = needs a Metal device that executes work. `vtools/mtlrefl.swift` and `tests/fixtures/fcrand.swift` also start with `MTLCreateSystemDefaultDevice()!` (`mtlrefl.swift:7`, `fcrand.swift:9`) and `fcrand.swift` renders and commits (`:40`).
- A GPU-less runner: compiling MSL with `xcrun metal` and creating a `MTLLibrary` from a metallib is what the existing Henge job already does (compile only; run 49087856189 etc., ledger 3745). Whether `MTLCreateSystemDefaultDevice()` returns a device on a GitHub-hosted macOS VM is **not shown anywhere in the repos**; INFER: Apple-silicon hosted runners are virtual machines with a paravirtual GPU or none, so `!` would crash; `makeRenderPipelineState` reflection (needed by `mtlrefl`) and rendering are unproven there. The label `xcode-27` may be a self-hosted runner (INFER: it is used for iOS builds in `build-reftest-ipa.yml`); a self-hosted Apple-silicon Mac would run all four tools.
- Even with a device, the tools need: the compiler built against **Mesa at a pinned revision fetched from gitlab.freedesktop.org** (blocked in this sandbox), Homebrew LLVM 22, `meson`, `ninja`, `spirv-tools`, `shaderc` (`README.md` Requirements; `tools/mesa-setup.sh:8`), a macOS-install-extracted corpus (`tools/corpus.py`, not published), and `build.sh` paths hard-coded to `/opt/homebrew` (`src/build.sh:21,54`). `exec.py` and `reflcmp.py` compare air2ir3's own ir3 path against Metal; they are not a lagfx comparison. What would be reusable for lagfx is the *Metal side only* (`mtlgold`, `mtlrefl`, `fcrand.swift`: MSL in, Metal pixels / reflection out), which needs a GPU for execution.
- Conclusion (INFER): a GPU-less macOS job can reproduce "Apple's compiler output" (AIR, reflection of libraries) but not "Apple's GPU output"; the second comes from the iPad harness (item 1 above).

### 7.2 Do air2ir3's NIR / llvmpipe tools build on Linux? (assessment only, not built)

INFER: not without work. `src/build.sh` and `tools/mesa-setup.sh` hard-code `/opt/homebrew/opt/llvm` (LLVM 22), zstd, spirv-tools paths (`build.sh:21,54,78`); Mesa is cloned from `gitlab.freedesktop.org` (`mesa-setup.sh:8`; reachable only through a local mirror, `MESA_URL`, in this sandbox, and I did not try); the Swift Metal tools are macOS-only (`build.sh:42-44`); this sandbox has LLVM 18 only. `nirexec` links llvmpipe from the Mesa build tree (`nirexec.cpp:50-51`), which is portable in principle (Mesa builds on Linux), so a Linux port is a path/LLVM-version job, not a design obstacle. The compiler itself is "portable C++" per the README (`README.md` Requirements).

## 8. Open questions

1. Does the guest send function-constant values / unspecialised AIR (D1)? Evidence needed: a real FC-bearing function from the guest (the Y700 export) listing `!air.function_constants` and `llvm.global_ctors`, and the pipeline-descriptor field that would carry the values.
2. Does a real guest shader use `[[base_vertex]]` / `[[base_instance]]`? (D5 fix is correct either way; priority depends on it.) Does Metal's `[[instance_id]]` include `baseInstance` (D3)?
3. Which bits of the constexpr sampler word does Apple's compiler set for `border_color` and for `compare_func` other than "none"? A cheap source: add an MSL file with `constexpr sampler` variants to the existing Henge `air-compile-compare` macOS job (compile only, no GPU), then read the word out of the AIR.
4. Is `shaderDrawParameters` present on the Qualcomm stock drivers used (Adreno 730 / 840)? Not shown; Vulkan 1.1 requires it to be queryable, not to be true.
5. Should default behaviour for unlowered non-void `air.*` calls become a refusal (D15)? Owner decision.
6. XR texel sizes: confirm against the Apple headers when the page can be fetched (WebFetch permission for developer.apple.com was not granted in this session).
7. Does a guest ever send 550/551/508/510 textures? Currently reported as "unknown format" rather than "no Vulkan equivalent" (D9, INFER).

## 9. Round 2 (2026-12-15): OpUndef audit, function constants, constexpr sampler bits, MSAA spellings

Full report: `docs/opundef-audit.md` (branch `agent5c-undef`). Effect on the rows of section 3:

- D1 (function constants): no real guest AIR in the repos or the four device exports carries a function-constant carrier (`global_ctors` empty in all 68 export modules); no evaluator written, no air2ir3 code imported.
- D6 / D7 (constexpr compare / border): every observed sampler word has compare field 8 and bits 56-62 = 0; Apple's public MSL spec gives the enumerators but no encoding; no change (no independent expected value).
- D15 (OpUndef policy): audited; no export module has a non-void unlowered `air.*` call; strict would newly refuse 4 of 336 fixtures and 2 real macOS blit kernels (all through `air.get_read_sampler`, reach none). Policy unchanged. Default-OFF diagnostic added (`LAGFX_LOG_UNLOWERED=1` summary lines with reach).
- D16 (MSAA spellings): `air.point_coord` handled (real); `air.front_facing` refused, `air.sample_id` / `air.sample_mask` input unwired (OpUndef); pinned by `tests/air2spv-msaa-builtins-unit.c`, not changed. UPDATE 2026-12-15: `air.front_facing`, `air.sample_id` and the `air.sample_mask` INPUT are now translated (BuiltIn FrontFacing / SampleId / SampleMask), see `docs/air-math-extra-2026-12.md`; the three spellings are still unseen in any guest module.
- New defect found and fixed outside the D-list: `air.fast_<op>` / `air.precise_<op>` spellings of rint / log10 / exp10 / fmod / copysign / fdim / median3 / faceforward / length_squared were typed undefs; `fdim` now follows C99 for NaN and (inf, inf).
