# Framebuffer-fetch split draws: which logical Metal values a sub-draw keeps, per combination

Branches `a1d-fbf` (base 259fe90; sections 1 - 6) and `a1e-instbase` (base 7bdba4f; section 7, option A built for the combinations below). Host evidence only (lavapipe, Vulkan 1.4, no GPU, no Metal): nothing here is a statement about a device or about Apple hardware.
Code: `fbf_split_plan` / `fbf_draw_split` / `fbf_ibr_wanted` / `ibr_variant` in `src/protocol/arm64_exec_run.c`, the SPIR-V rewrite `lagfx_spv_variant_instbase` in `src/vulkan/spv_variants.c`. Tests: `tests/arm64-fetch-split-unit.c` (split vs non-split, independent coverage model), `tests/spv-instbase-unit.c` (the rewrite), `tests/arm64-replay-unit.c` (capture -> replay round trip).
Companion: `docs/field-audit-vertex-step.md` (wire facts of the step function / rate, the first defect report).

## 0. Status classes (kept distinct everywhere; a refusal is never recorded as a fix)

| Class | Meaning in this document |
|---|---|
| **정상 구현** (implemented, output correctness verified) | The draw is recorded and its pixels equal an expected picture computed independently of the executor, in the split path AND as the non-split reference, in all three render modes (default / `LAGFX_VK_NO_RASTER_ORDER=1` / `LAGFX_VK_FORCE_LEGACY_RENDERPASS=1`), on lavapipe. "Verified" means: equal to the CPU model of the **assumed** Metal semantics (section 1, INFER). There is no Metal oracle and no device run, so nothing is verified against Apple hardware. |
| **임시 안전조치** (temporary safety measure) | The draw is refused and counted (`draws_skipped` + a named counter); nothing is drawn with a wrong value. This is NOT a fix: real guests that issue the combination still lose the draw. |
| **진단 완료** (diagnosed) | Cause and a sound design are written down; no code, or code without a test that could fail on it. |
| **미구현** (not implemented) | Neither code nor a design that was checked. |

## 1. Assumed Metal semantics (INFER, none verified)

* `[[instance_id]]` (Vulkan `InstanceIndex`) = base instance + n for instance number n. `[[base_instance]]` (`BaseInstance`) = the draw's base instance. `[[base_vertex]]` (`BaseVertex`) = the indexed draw's base vertex; for a **non-indexed** draw the model uses the first vertex (what Vulkan defines; the Metal value is not verified).
* A perInstance stream with step rate r is read at element `base_instance + n / r` (integer division). A perVertex stream at `first_vertex + i`, or `index + base_vertex`.
* The CPU model of the tests encodes exactly these rules, so "passes" = matches Vulkan's draw semantics plus these rules.

## 2. The three defects (reproduced before the 259fe90 refusal, 8 of 40 runs wrong pictures)

Every split sub-draw is a draw of its own with `instanceCount = 1`, `firstInstance = base + n`, `firstVertex = first + k * step`. Vulkan therefore shows the sub-draw its own values:

1. **Step rate r >= 2**: Vulkan reads element `floor((InstanceIndex - firstInstance) / r) + firstInstance = firstInstance = base + n`; Metal reads `base + n / r`.
2. **BaseInstance** read by the shader: the sub-draw sees `base + n`; Metal's is the draw's `base`.
3. **BaseVertex** of a non-indexed draw with more than one primitive: the sub-draw sees `first + k * step`; Metal's (INFER) is `first`.

## 3. Options investigated

| Option | What it needs | Verdict |
|---|---|---|
| A. Per-split push constant / UBO carrying the logical base values, shader-side BuiltIn substitution | A SPIR-V rewrite of the vertex shader (replace the `BaseInstance` / `BaseVertex` / `InstanceIndex` loads), a push-constant range added to every guest-derived pipeline layout (the layouts are built from the guest's descriptor sets, in the resolver, not in one place), identity-hash changes, a variant of every pipeline per split use | Sound and the only way to express **InstanceIndex AND BaseInstance read by one shader** (they are equal in Vulkan, they differ by n in Metal). Large, invasive, and the layout / resolver path is shared with the production draw path. **Diagnosed, not implemented.** |
| B. Extra constant vertex binding (stride 0) carrying the values as an attribute | A new binding + attribute + shader input per use; `LAGFX_VTX_MAX_BINDINGS` (4) is already the slot limit and may not be raised | Rejected (slot limit; also needs the SPIR-V rewrite of A). |
| C. Keep the ids, **move the data**: choose the sub-draw's `firstInstance` / `firstVertex` so the BUILT-IN is the draw's logical value, and rebind the affected vertex buffers at a larger offset so the fetch still reads the logical element | Only `vkCmdBindVertexBuffers` between sub-draws; no shader or layout change. Offsets are always non-negative (`offset + n/r * stride`, `offset + k*step*stride`). Needs the shader's built-in use (read from the vertex SPIR-V the pipeline carries), the effective strides (`lagfx_pipeline_vertex_input_mb`, the same function the pipeline was built with) and a range check | **Implemented** for the combinations in section 4. Cannot express what needs `InstanceIndex = base + n` and the element `base + n / r` (or BaseInstance) from one `firstInstance`. |
| D. Negative binding offsets (`firstInstance = base + n`, element shifted back by `n - n/r`) | Offsets cannot be negative; needs `supportsNonZeroFirstInstance` (0 on lavapipe) | Rejected; those combinations stay refused. |
| E. `instanceCount > 1` sub-draws (group the `r` instances that share an element) | Changes the order: fragments of instance 1 / primitive 0 would not follow instance 0 / primitive k; breaks the ordered-fetch guarantee the split exists for | Rejected (wrong ordering). |

Chosen: **C**. In `fbf_shift_t`: `inst_shift` (firstInstance = base for every sub-draw; instance-rate bindings are rebound `n / rate` elements further, rate 1 = n) and `vtx_shift` (firstVertex = first for every sub-draw; vertex-rate bindings are rebound `k * step` elements further). The sub-draw of a rebound binding is checked at plan time: stride known, buffer bound, and the largest shifted offset is below the buffer length (else refused).

## 4. Status of each combination (split path = fetch draw without rasterization order access)

| # | Combination | Class | Evidence / counter |
|---|---|---|---|
| 1 | perInstance rate 2..4, more than one instance, shader reads neither InstanceIndex nor BaseInstance, base instance 0 | **정상 구현** | `arm64-fetch-split-unit`: "step rate 2/3/4 ..." configs (elements 0,0,1,1,2 / 0,0,0,1,1,1,2), strides 24/16, buffer offsets 16/8, indexed + base vertex; 3 modes, 0 failures; mutation check (disabling the rebind) makes 10 configs fail |
| 2 | the same with base instance != 0 | **정상 구현** for a split draw (section 7: `firstInstance` 0, data moved by `base + n / rate`; needs no `supportsNonZeroFirstInstance`; lavapipe, 3 render modes). **임시 안전조치** remains for a draw that is NOT split (one primitive, one instance, or rasterization order available) on a device without `supportsNonZeroFirstInstance` (`vtx_step_base_instance_skipped`, unchanged). On a device that reports the property the old path is not used for these draws either: **미검증** on such a device (none here) | `arm64-fetch-split-unit` "mib: step rate 2 ... base 3", "m4 ... base 3"; refusal kept under `LAGFX_FBF_NO_INSTBASE=1` |
| 3 | perInstance rate >= 2, more than one instance, shader reads **InstanceIndex** | **정상 구현** (section 7; lavapipe, 3 render modes). **임시 안전조치** (`vtx_step_split_skipped`, unchanged) only when the vertex SPIR-V is missing / cannot be rewritten (`fbf_ibr_refused`), or with `LAGFX_FBF_NO_INSTBASE=1` | `mii`, `mxi`, `mib`, `m4` configs |
| 4 | shader reads **BaseInstance only**, more than one instance (any base) | **정상 구현** | `bo` shader configs (base 0 / 3 / 5 / 9, non-indexed, indexed, first vertex): each instance lands in the cell named by the draw's base instance; mutation check (firstInstance = base + n) makes them fail |
| 5 | shader reads **InstanceIndex AND BaseInstance** (the `InstanceIndex - BaseInstance` idiom), more than one instance | **정상 구현** (section 7; unsigned and signed 32-bit built-in types). **임시 안전조치** (`fbf_split_unsupported`) only when the rewrite is not possible, or with `LAGFX_FBF_NO_INSTBASE=1` | `ib`, `sib`, `mib`, `m4` configs |
| 6 | shader reads **BaseVertex** of a non-indexed draw with more than one primitive, no `VertexIndex` | **정상 구현** | `bv` and `mbv` configs: 2 / 3 triangles, with 1..5 instances, first vertex 0 / 3; mixed streams with rate 1 and 2 |
| 7 | the same, shader also reads `VertexIndex` | **정상 구현** (section 7: firstVertex stays `first + k*step`, so `VertexIndex` is Metal's `first + k*step + i`; only `BaseVertex` is replaced by the push constant `first`; lavapipe, 3 render modes). 임시 안전조치 only without a rewritable SPIR-V / with `LAGFX_FBF_NO_INSTBASE=1` | `bvx` configs |
| 8 | indexed draw, BaseVertex | unchanged: **정상 구현** (Vulkan `vertexOffset` is the logical value in every sub-draw) | `bv` indexed config, `ii` indexed config |
| 9 | InstanceIndex only / no built-in, instance-rate streams of rate 1, base instance, first vertex | unchanged: **정상 구현** (`firstInstance = base + n`, no rebinding) | existing configs of `arm64-fetch-split-unit` |
| 10 | the shifted offset would leave its buffer / unknown stride / more bindings than the decoder reports | **임시 안전조치** | `fbf_split_unsupported`; code reading only (no test) |
| 11 | two vertex streams (one per-vertex + one per-instance), different strides / slots / attribute and buffer offsets | **정상 구현** for the configs tested (rows 1, 4, 6) | `mbv` / `mixed` configs |
| 12 | three or four streams in a split draw with a shift | **정상 구현** for the section 7 combinations (3 streams: first-stream attribute interleaved; 4 streams: per-vertex, per-instance x2, per-vertex; rates 1 / 1, 2 / 3, 3 / 2; strides 24 / 16, buffer offsets 16 / 8; indexed). The old (non-section-7) shift modes with 3 - 4 streams are not tested | `m4` configs |
| 13 | `PrimitiveId` in the fragment shader, strips below Vulkan 1.3 with cull / stencil, split over the 16384 cap | unchanged: **임시 안전조치** (`fbf_split_unsupported` / `fbf_split_capped`) | not touched here |

## 5. Capture / replay

| Item | Class | Evidence |
|---|---|---|
| Capture keeps `base_vertex`, `base_instance`, `vtx_step`, `vtx_nstream` / `vtx_stream` / `vtx_attr_slot`, and the buffers of streams 1.. as `cap_bind kind=vertex` | **정상 구현** (already present before this branch; the format is unchanged, additive keys only, old files load as before) | `arm64-capture-unit`, `arm64-vertex-step-unit`, `arm64-vertex-mixed-unit` |
| `examples/render-replay.c` replays draws with a base instance (tag 0x05 non-indexed, 0x1d indexed) and binds every vertex stream's buffer under its Metal slot and offset | **정상 구현** (lavapipe) | `tests/arm64-replay-unit.c` round trip: 9 configurations x 3 render modes (single stream, InstanceIndex / BaseInstance, indexed + base vertex, two streams with different slots / strides / offsets, rate 1 / 2 / 3, plain and framebuffer-fetch split): the replay built from the capture only equals the captured post image of the direct execution byte for byte, and the direct picture equals an expected picture computed from the draw arguments |
| A capture whose draw lists N streams but holds fewer `kind=vertex` lines | **임시 안전조치** (the pass is SKIPped with the reason, never replayed with fewer streams) | negative test in the round trip |
| A capture with another base instance than the one drawn | detected (replay differs from the captured post image) | negative test in the round trip |
| Replay limits that remain | **미구현**: counts / start / base instance above 16 bit, base vertex outside i16, a base vertex on a non-indexed draw, depth / stencil, non-triangle primitives (SKIP with reason, as before) | |
| The replay needs the Metal libraries of a real dump for its PSOs | unchanged; the round trip uses a resolver seam (`g_rr_resolver`) with hand-written SPIR-V instead. A capture of a real guest draw with a base instance has **not** been replayed here (no such capture is in the repository) | |

## 6. What is NOT shown

* No Metal behaviour: section 1 is assumed. If real Metal differs (for example `[[instance_id]]` not including the base instance, or a different `[[base_vertex]]` for non-indexed draws), the expected pictures of the tests are wrong in the same way and the implementation would be too.
* No device run (Adreno / Mali / Apple). Only lavapipe, `supportsNonZeroFirstInstance` = 0, so the base-instance-with-divisor path (row 2) has never executed here.
* Sub-draw cap (16384), PrimitiveId, strip facing and the other refusals are not part of this change.
* Behaviour change: every draw this branch draws was refused before (rows 1, 4, 6); no previously drawn draw takes another path (rate-1 / InstanceIndex-only draws never set `inst_shift` / `vtx_shift`, so they record exactly the sub-draws they did). The refusal set only shrank.

## 7. Instance / base push-constant path (branch `a1e-instbase`, base 7bdba4f)

Everything in this section is host evidence on lavapipe (Vulkan 1.4, no GPU, no Apple hardware). The Metal values it reproduces are the section 1 INFER values, none verified.

### 7.1 What it is

`fbf_ibr_wanted` (evaluated BEFORE the pipeline is chosen, from the draw and the vertex SPIR-V the pipeline carries) says yes only for a draw that must be split (fetch, no rasterization order, more than one sub-draw, within the cap, no `PrimitiveId`) AND that needs one of the combinations the data-movement scheme of section 3 option C refused:

| Condition | Why option C cannot do it |
|---|---|
| more than one instance, shader reads `InstanceIndex` and `BaseInstance` | equal in Vulkan, differ by n in Metal |
| more than one instance, step rate >= 2, shader reads `InstanceIndex` | `firstInstance = base + n` would need a negative binding offset |
| step rate >= 2 and base instance != 0 on a device without `supportsNonZeroFirstInstance` | a divisor pipeline with `firstInstance != 0` is invalid; option C keeps `firstInstance = base` |
| non-indexed, more than one primitive, shader reads `BaseVertex` and `VertexIndex` | `firstVertex = first` would show `VertexIndex = first + i` |

For such a draw:

* every sub-draw has `firstInstance = 0` (and the natural `firstVertex = first + k * step`, `vertexOffset = base vertex`);
* every instance-rate binding is rebound `base_instance + n / rate` elements further (rate 1: `base + n`), the same `vkCmdBindVertexBuffers` mechanism as option C, range-checked at plan time (a shift that would leave its buffer refuses the draw: `fbf_split_unsupported`);
* when the shader reads `InstanceIndex` / `BaseInstance` / `BaseVertex` (`fbf_ibr_pc`), the vertex module is the rewritten variant and each instance pushes `{ inst_add = base + n, base_instance = base, base_vertex = (indexed ? base vertex : first vertex) }` (12 bytes, vertex stage, offset 0) before its sub-draws. A shader that reads none of them (the step-rate-with-base case) needs no variant: only `firstInstance = 0` and the moved data.

SPIR-V rewrite (`lagfx_spv_variant_instbase`): every `OpLoad` of the `InstanceIndex` built-in becomes the same load plus `OpIAdd` of the member 0; `BaseInstance` / `BaseVertex` loads become loads of member 1 / 2 (32-bit unsigned or signed result types, signed through `OpBitcast`). The three Input variables stay declared and unused. SPIR-V 1.4+ gets the new variable in every `OpEntryPoint` interface. Refused (no output): malformed module, a PushConstant variable already present, a built-in variable of another type, any use of a built-in variable other than `OpLoad`.

### 7.2 Layout, caches and identity

* **Push-constant ranges.** Before this change no guest-derived graphics pipeline layout (`lagfx_build_pipeline_layout_from_spv`, `src/protocol/arm64_pipeline.c`) had a push-constant range (checked: no `pPushConstantRanges` in the draw path; the only graphics layouts with a range are the library's own passthrough layout in `pipeline.c`, which is not used by guest pipelines). The variant's layout is made per pipeline object from the SAME descriptor set layout (`src.dsl`; an empty layout when the pipeline has none) plus one VERTEX range, only for pipelines that need it. A pipeline layout with another push range is not compatible for descriptor sets with the original (Vulkan: compatibility needs identical push ranges), so the descriptor set is bound again with the variant's layout (`bind_descriptors` uses it for exactly those draws). The unaffected pipelines keep their layout and their handles.
* **Pipeline cache key.** Bit 10 of the key (`A64_KEY_IBR`; the topology is bits 0..3, the fragment-variant index bits 4..9, the index read through `A64_KEY_VARIANT`) selects the variant: the object's `VkPipeline` cache keeps the plain and the variant pipeline apart (test: one pipeline object, draws with 1 / 4 / 1 instances build exactly two `VkPipeline`s). The async build key and the learned-quarantine key include the key / the `ident_extra` hash of the rewritten module (hash value of every other pipeline unchanged: the extra mixing runs only under bit 10).
* **A draw that already carries a replaced vertex module** (an unnormalized-sampler vertex rewrite in `fv[].vm`) is NOT rewritten a second time: refused, counted `fbf_ibr_refused` + `fbf_split_unsupported`.
* **Fallback pipelines** (value-preserving variants after a failed build) rewrite from `desc.vertex_spv`, which is the rewritten module for such a draw; the specialized-fragment fallback is not used for these draws.
* **No effect on unaffected draws**: the counters `fbf_ibr_draws` / `fbf_ibr_variants` stay 0 for every other configuration of `arm64-fetch-split-unit` (it checks that for all runs), and the pipeline's shaders, layout and sub-draw sequence are the ones of section 3 option C / the plain split.
* `LAGFX_FBF_NO_INSTBASE=1` switches the path off (for A/B comparison): the covered draws are refused again and counted as before. Two test runs use it.

### 7.3 Counters (diag line `g7-gpu-fmt`, `fbf_ibr[draws variants refused]`)

`fbf_ibr_draws` split draws recorded with this path; `fbf_ibr_variants` push-constant variants made (one per pipeline object that needed one); `fbf_ibr_refused` draws that needed it and could not get it (no vertex SPIR-V, rewrite does not apply, capability, layout / module creation, a vertex module already replaced). A refusal also counts `draws_skipped` and `fbf_split_unsupported`.

### 7.4 Status per combination (host: lavapipe, `supportsNonZeroFirstInstance` = 0)

| Combination | Class | Evidence |
|---|---|---|
| InstanceIndex AND BaseInstance, rate 1, > 1 instance, base 0 / != 0, non-indexed / indexed / first vertex (unsigned and signed types) | **정상 구현** | `ib`, `sib`, `mib`, `m4`; 3 render modes; mutations (no push, `inst_add` without base, no `base` in the rebinding, wrong `OpIAdd` operand) fail 21 / 9 / 11 / 20 runs |
| InstanceIndex with step rate 2 / 3 (and 1), base 0 / != 0, > 1 instance | **정상 구현** | `mii`, `mxi`, `mib`, `m4` |
| step rate >= 2 with base != 0, split, no `supportsNonZeroFirstInstance`, also one instance x several primitives | **정상 구현** (host); **미검증** on a device that reports `supportsNonZeroFirstInstance` (the path is taken there too; the old path is no longer used for these draws) | `mib` / `m4` base 3 / 5, 1 instance x 2 triangles |
| non-indexed BaseVertex AND VertexIndex, > 1 primitive, 1 - 3 triangles, 1 - 3 instances, first vertex 0 / 3 | **정상 구현** | `bvx` |
| indexed BaseVertex with VertexIndex | unchanged **정상 구현** (not a combination that needed a change) | `bvx` indexed config |
| two / three / four vertex streams in these draws (rates 1 / 1, 2 / 3, 3 / 2; slots, strides 24 / 16, attribute and buffer offsets, indexed) | **정상 구현** | `m4` (3 streams: attribute interleaved into stream 0; 4 streams) |
| split vs non-split output | **정상 구현**: the non-split run of the same configuration (rasterization-order default mode, and the plain-fragment-shader twin of every config) equals the same independent CPU model | all configs x 3 modes |
| capture -> replay | **정상 구현** (lavapipe): capture keeps base instance / base vertex / first vertex / streams / step (the values the push constants are derived from; nothing new is stored); the replay, split again, reproduces the direct picture and the model picture for `ib`, `mib`, `mxi` configs (base != 0, rates 1 / 2 / 3, indexed, offsets / strides / slots) | `arm64-replay-unit` round trip |
| device **without** the section 7 conditions (no `InstanceIndex` / `BaseInstance` / `BaseVertex` read, rate 1, ...) | unchanged | counters 0 in every other config |
| no vertex SPIR-V, a rewrite that does not apply, a vertex module already replaced, shifted offset past its buffer, cap, `PrimitiveId`, strip below Vulkan 1.3 | **임시 안전조치** (refusal + counter, not a fix) | code reading + `LAGFX_FBF_NO_INSTBASE=1` runs; **no test forces the rewrite-failure refusal on a real pipeline** |
| Metal semantics of any of this | **INFER, 미검증** | no Metal oracle |

### 7.5 Not shown / risks

* Not run on Adreno / Mali / Apple, nor with `VK_EXT_rasterization_order_attachment_access` absent on a real device; lavapipe only. Push constants of 12 bytes are within the guaranteed minimum (128 B).
* A real guest shader may read `InstanceIndex` / `BaseVertex` in a form the rewrite refuses (e.g. through an `OpAccessChain` or `OpCopyObject` of the variable): the draw is then refused as before, counted `fbf_ibr_refused`. The translator output (`air2spv`) was not scanned for such uses in this change (no real module was available); the unit shaders use plain `OpLoad`.
* One extra `VkPipeline` + `VkShaderModule` + `VkPipelineLayout` per pipeline object that uses the path.
* The validation layer installed here predates `VK_KHR_dynamic_rendering_local_read`: its pre-existing messages (`renderPass-06061`, `04151`, `vkCmdPipelineBarrier-None-08719`) appear in the same kinds and are not new; no push-constant / layout-compatibility message appears.
