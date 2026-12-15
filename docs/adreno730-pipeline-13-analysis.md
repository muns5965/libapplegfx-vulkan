# Adreno 730 (Lenovo Y700) vkCreateGraphicsPipelines = -13: host-only analysis

Scope: host-only analysis of stored data. No device was run for this document.
Tags: [source] = read from a stored file or log; [INFER] = my inference, not
measured. "Passes" means it matches the Vulkan/CPU model; there is no Metal
oracle. A lavapipe pass only shows the state is valid per lavapipe, not that a
vendor driver is wrong. No vendor-bug claim is made here.

Ledger numbers refer to Henge docs/research/followup-ledger.md.

## 0. Data provenance (what was and was not available)

Available:
- Y700 22:22 run logs /tmp/p1/{cboot,lagfx}.txt (run id 20261213-222229-739,
  31,136 lines). These live OUTSIDE the repos [source].
- lagfx tests/data/y700-fail-spv (7 modules from a 12-05 Y700 log), fixtures
  tests/fixtures/uber_a2xghfc_231501.air.bc and a2xghfc-spec-rt/{vs.bc,state},
  tools/caps-profiles/*.json (A730 stock, A840 stock).
- Henge ledger and docs/research/*.md, including
  docs/research/data/spec-rt-device-cfgs-232711.txt (117 device configs).

Missing:
- No pipefail_* bundle from a device exists in either repo. Only host-generated
  ones (/tmp/repro-judge-*, /tmp/lagfx-spv-*).
- The 23:27 run logs (source of ids 68/70/44/48/52) were never delivered
  (ledger 516). The 12-05 raw matrix log and per-row Y700 table are not stored.
- SPIR-V of PASSING Y700 modules is not stored; the log dumps failed modules
  only (pipeline-build-fail-spv hex).
- The driver gives no message with -13 (VK_ERROR_UNKNOWN). No Vulkan
  validation or pipeline-creation feedback on this device has ever been captured.

Id caveat: pipe_ref numbers are per run. 68/70 (Uber class) and 44/48/52 (small
class) come from the 23:27 run (ledger 516/517); in the 22:22 log the small
class is refs 52,59,61,157,160,199,202,204 and the Uber class is 27 and 65.

## 1. Established facts

### 1.1 Device [source: /tmp/p1/lagfx.txt]
- Adreno (TM) 730, device 0x7030002, api 1.1.128, driverVersion 0x80267060,
  driver build 700cfb7ebe, compiler EV031.36.08.30 (2025-02-14).
- 90 device extensions incl. VK_KHR_spirv_1_4, shader_float_controls,
  EXT_pipeline_creation_feedback, KHR_pipeline_executable_properties,
  pipeline_creation_cache_control, EDS1. No VK_KHR_dynamic_rendering; legacy
  render-pass backend (reason=no_dynamic_rendering).
- Enabled (15): float16_int8, 8/16-bit storage, variable_pointers, spirv_1_4,
  float_controls, create_renderpass2, depth_stencil_resolve,
  bufferDeviceAddress, demote, subgroup_size_control, atomic_float, EDS.
  NOT enabled: EXT_pipeline_creation_feedback, KHR_pipeline_executable_properties.
- Features: shaderInt64=0, shaderFloat16=1, shaderInt8=1, SB16/SB8=1,
  variablePointers(+SB)=1, independentBlend=1, dynamicRendering=0,
  dynamicRenderingLocalRead=0, rasterizationOrderColorAttachmentAccess=0.
- Unsupported vertex formats: only USCALED/SSCALED 8/16-bit. Failing attribute
  formats 109/103/97 are not in that list. Formats 44 and 97 support
  COLOR_ATTACHMENT+BLEND. maxFragmentInputComponents=112, maxInputAttachments=8.
- Profile diff A840 vs A730 stock (tools/caps-profiles): features differ only in
  dynamicRenderingLocalRead, ROAA, shaderInt64; A840 has api 1.4.295, 96 more
  extensions, compiler E031.50.19.27 (2026).

### 1.2 Two distinct -13 classes [source: 22:22 log + ledger]
50 distinct pipelines in the 22:22 run: 40 pass, 10 fail first attempt
(8 small, 2 Uber).

Class S (small):
- VS AIR hash 636d180b (SPIR-V ac57a54d18374262, 1628 B, 91 instrs, 1 block):
  4 Location inputs; Locations 1 and 2 (v2float) are declared and never read.
  Float16 FConvert round trip, SSBO read. Vertex input: fmt109@0, 103@16,
  103@24, 97@32, stride 48.
- 8 of 8 pipelines with this VS fail, across 6 different FS (1272-3208 B, some
  with InputAttachment), both format pairs (44/97, 97/97), fetch 0 and 1.
- All 8 are recovered by production fallback variant 4 (drop unread Location
  inputs; 6 instrs), 4-5 ms builds. Also ledger 250/297 (6/6, 4/4).
- Builds on S26 (A840) (lagfx docs/spec-nomatch-s26-2026-12.md).

Class U (Uber):
- VS b3ff20df (a45d15bc84a67bd0, 7996 B, no vertex inputs) + FS A2Xghfc a08c83bf
  (SPIR-V 9db3095d2225882b, 286,428 B, 16217 instrs, 56 functions, 162 calls,
  14 loops, 732 selects, 72 image samples, 2 ImageRead, 32 bindings, fs_out 0x3,
  fetch=1, blend off, triangle list). Pipes 27 (44/97) and 65 (97/97).
- Original and SSA variant always -13. Also -13 on S26/A840. Turnip builds it
  slowly (17-54 s) then hangs/device-loses.

### 1.3 Failing vs succeeding table (22:22 run, stored data only)
Table A, passing VS groups (hash(count)): 5fe1a87a(3, 2 attrs/stride 32),
bd51e6bc(18, 4 attrs/stride 48), c6796e6d(2), d18d5c9a(3), b7a7c026(8),
cf2530a7(2), 9a612f62(2, fetch=1, 4/4/48), 43d3b13b(2, topo=1).
Failing: 636d180b(8), b3ff20df(2).

- 20 passing pipelines have the same 4-attr/stride-48 vertex-input shape as the
  failing small class [source]. Blend on (5 pipes), fetch=1 (5 pipes) and both
  format pairs also appear among passing pipelines [source]. So none of vertex
  layout, blend, fetch, render-target formats discriminates [INFER from source].
- The discriminator for class S is the VS module (all 8 fail, all others pass)
  [source], specifically the two never-read Location inputs, because removing
  exactly them (M22 on device, ledger 248; variant 4) makes it build [source].
- Whether passing VSs ever contain dead inputs is unknown (their SPIR-V is not
  stored).

Table B, 23 runtime-specialised FS modules built for the Uber pipelines in the
same pipeline state (g7-spec-rt; regenerated offline, sizes match the device
log exactly with LAGFX_NARROW_INT64=1; the 20 loop-free ones are byte-identical
by FNV-64 to the device id):

| Group | n | size B | instrs | blocks | loops | calls | PtrAccessChain | FConvert | vk |
|---|---|---|---|---|---|---|---|---|---|
| loop-free | 20 | 6,500-13,976 | 404-891 | 30-95 | 0 | 0-1 | 0-2 | 4-8 | 0 (built) |
| loop | 3 | 48,012-48,828 | 3014-3057 | 306-308 | 14 | 6 | 27 | 23-24 | -13 |

All 117 device configs split the same way: 114 loop-free (6,872-13,976 B) and 3
with 14 loops (~48 KB) [source, offline generation]. Size, loops, call count,
ptr-chains and structure are perfectly confounded in this data [source]. The 3
loop modules and the 286 KB original match the device g7-spv-stats counts but
not the FNV hash (device applies binding offsets after translation) [INFER]:
structural equivalence only.

Table C, capabilities vs enabled features for the failing Uber FS: Shader,
Float16, VariablePointersStorageBuffer, Int8, ImageQuery, Int16, InputAttachment,
StorageBuffer16BitAccess, StorageBuffer8BitAccess. No Int64. Each has an enabled
feature on the device [source]. No capability/feature mismatch.

## 2. Experiments already done (do not repeat)
- Ledger 187 (M2 SPIR-V 1.3, M4b, M9g/h/j, M12 all FAIL for small pair; M11a
  real VS + stub FS FAIL). 
- Ledger 248 (Y700 matrix): small pair M0/M2/M11a FAIL; M16 (stub VS+FS, same
  state), M22, M22n, M23 BUILT. Uber pair: M23 FAIL, M11a BUILT.
- Ledger 250/297/298: variant 4 recovers 6/6, 4/4 small-class pipelines.
- Ledger 188-194: ANGLE gates SPIR-V 1.4 off for Qualcomm <512.829; Y700 0x80267060
  decodes to 512.615.96 [INFER]. M2/M23 show 1.4 is not the sole cause.
- Ledger 103-108, 124-128: vertex-input elimination (105), ConstOffset signed fix
  (108), size reduction 354->255 KB changed nothing (128).
- Ledger 350/351/389: Uber on A840 matrix, 14-17 state/layout/format/SPIR-V1.3/
  legacy-RP rows all -13 (also "-13 on-device results 2026-11-27", follow-up 47).
- Ledger 505: translator defects A/B/C fixed, byte-identical translation.
- Ledger 516-520, 526: id numbering, 23:27 run, small/Uber classification.
- CH10 vs CH11 (A840, old module; uber-13-host-analysis.md,
  reduce-ch10-ch11-analysis.md): live vs nulled loads of 5 FS Location inputs
  flips FAIL to BUILT; RI8 (inputs nulled, 13,398 instrs) FAIL; IFC (3,043
  instrs) BUILT.
- Never run on a device: reduction groups x/v/w/y, YSINK, FBKDL, LKALL,
  pipeline-repro on Y700 (CI packaging check only).

## 3. Hypotheses ruled in / out

Ruled out as sole or necessary cause:
- Pipeline state / layout / render-pass path: M16 built with identical state;
  Uber state builds with 20 small spec modules [source].
- fb-fetch / InputAttachment declaration: small FSs with InputAttachment build;
  CH10/CH11 flip without it [source].
- Int64: not declared on Y700 [source].
- Float16/Int8/SB caps, VariablePointersStorageBuffer alone: present in building
  modules [source].
- SPIR-V 1.4 alone: M2/M23 [source].
- ROAA: roaa=0 on Y700 [source].
- Unsupported vertex formats [source]. Capability/feature mismatch [source].
- Translator defects A/B/C [source].
- SPIR-V validity: spirv-val --target-env vulkan1.1spv1.4 (SPIRV-Tools
  v2025.1) accepts all 6 reconstructed log modules, the original Uber FS/VS and
  all 23 regenerated spec modules [source: run for this doc]. Host replay with
  examples/pipeline-repro of the 3 failing 48 KB modules + s1 control: builds on
  lavapipe x3, "does NOT reproduce" [source]. Only says state valid per lavapipe.

Ruled in (supported, not proven mechanism):
- Class S: presence of declared-but-never-read vertex Location inputs in the VS
  is sufficient to see -13 on the stock driver for this VS and necessary within
  the tested variants (M22 builds) [source]. Mechanism is unknown; a dead-input
  "gap" pattern in the vertex input interface is a conjecture [INFER].
- Class U: -13 correlates with the ~48 KB / 14-loop / 6-call / 27-PtrAccessChain
  FS family and not with the small family under identical state [source]. Which
  of size, loops, calls, ptr-chains is causal is undetermined (fully confounded).
  A840's -13 on a different, older module (CH10 vs CH11 flip on live inputs)
  suggests more than one compiler trigger exists [INFER].

## 4. Unknown
- The compiler trigger for class U (size vs loops vs calls vs PtrAccessChain).
- The mechanism of class S, and why A840 builds it.
- Whether passing VSs contain dead inputs (sufficiency vs coincidence).
- Whether PASSING Y700 modules differ structurally from the failing ones beyond
  the above (their SPIR-V is not stored).
- Any driver-side message or pipeline creation feedback for failures.
- Whether the 23:27 ids (68/70/44/48/52) map to the same modules as in 22:22.
  Pipe 52 does in both runs.

## 5. SPIR-V vs device features
Checked the capability list of every failing module against enabled features
and limits (Table C). Nothing is declared that the 1.1.128 driver does not
expose. Extensions used are SPIR-V-1.4-level (spirv_1_4, float_controls
enabled). maxFragmentInputComponents=112 covers FS inputs. No unsupported vertex
format. Conclusion: no static feature/limit violation found [source+INFER].

## 6. Diagnostics
Implemented (commit 63d4c84, logging only, tested):
- `g7-pipe-spvfeat`: per distinct (vs hash, fs hash, state_hash, VkResult) one
  line with pipe_ref, gen, vk (and "(FAILED)"), state_hash (FNV of describe_state
  text), and per stage: hash, size, SPIR-V version, instr/function/block/call/
  loop/switch/select/undef/access-chain/ptr-access-chain/FConvert counts,
  Location inputs and unread inputs, caps. Source src/vulkan/spv_feat.{h,c};
  tests spv-feat-unit (real fixtures incl. in_loc_unread equals what variant 4
  removes) and arm64-pipefail-unit.
Proposed only (not implemented):
- VkPipelineCreationFeedback: needs VK_EXT_pipeline_creation_feedback enabled at
  device creation (changes device creation); value on failure unverified; mainly
  per-stage time for passing pipelines.
- KHR_pipeline_executable_properties statistics: needs extension + feature +
  create flag; may alter driver behaviour; separate run.
- Log VkPhysicalDeviceLimits vertex limits (maxVertexInputAttributes etc.).

## 7. Next device questions
1. Run pipeline-repro x3 on the Y700 with bundles of the three 48 KB spec modules
   (cfg hex in the offline generation, rows 5, 8, 14) plus controls s1 and s15:
   does the failure reproduce standalone, and is it deterministic?
2. Run the never-run reduction rows (loop-skip LKALL, YSINK, FBKDL, x/v/w/y) to
   separate loops from size/calls/ptr-chains, as diagnostics only.
3. "M22-inverse": add a dead Location input to a passing VS. Does it fail? This
   decides sufficiency for class S.
4. Capture g7-pipe-spvfeat on a full run: does any passing VS have in_loc_unread>0?
5. Does the 23:27 id mapping hold, and can the missing 23:27 logs be supplied?
6. Optionally, in a separate run, VkPipelineCreationFeedback and executable
   statistics for passing pipelines to compare against failing structure.

## 8. Update from the Y700 run 20261215-081320 (APK 0.2 + b90edc2)

See `docs/y700-0813-mapped-view-and-adreno13.md` section 2. Short form: first pipefail bundles (8: 2 Uber, 6 class S) are valid SPIR-V (spirv-val vulkan1.1spv1.4) and do NOT reproduce on lavapipe (pipeline-repro x3 each); `g7-pipe-spvfeat` also prints passing pipelines, and across 77 distinct (vs, fs, result) rows a VS with exactly two unread Location inputs failed 19/19 while one unread input passed 21/21 (class S is a VS-side effect, independent of FS size, also with a 128-byte stub FS); FS modules with 2 loops (8 KB, block-dispatch lowering) build, so loops alone do not trigger class U; three `vk=0` spvfeat rows that show the 286 KB module are spec-rt builds whose log fields kept the original SPIR-V.
