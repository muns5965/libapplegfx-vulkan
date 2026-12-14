# Framebuffer-fetch split draws: which logical Metal values a sub-draw keeps, per combination

Branch `a1d-fbf` (base 259fe90). Host evidence only (lavapipe, Vulkan 1.4, no GPU, no Metal): nothing here is a statement about a device or about Apple hardware.
Code: `fbf_split_plan` / `fbf_draw_split` in `src/protocol/arm64_exec_run.c`. Tests: `tests/arm64-fetch-split-unit.c` (split vs non-split, independent coverage model), `tests/arm64-replay-unit.c` (capture -> replay round trip).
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
| 2 | the same with base instance != 0 | **임시 안전조치** on lavapipe (`supportsNonZeroFirstInstance` = 0: the pre-split check refuses it, split or not, `vtx_step_base_instance_skipped`). On a device that reports the property the split code is the same path as row 1 with `firstInstance = base`; **미검증** (no such device here) | `arm64-fetch-split-unit` expects the refusal on lavapipe |
| 3 | perInstance rate >= 2, more than one instance, shader reads **InstanceIndex** (or no SPIR-V to check) | **임시 안전조치**; design D/A diagnosed | `vtx_step_split_skipped`; `mii` shader config "REFUSED when split" |
| 4 | shader reads **BaseInstance only**, more than one instance (any base) | **정상 구현** | `bo` shader configs (base 0 / 3 / 5 / 9, non-indexed, indexed, first vertex): each instance lands in the cell named by the draw's base instance; mutation check (firstInstance = base + n) makes them fail |
| 5 | shader reads **InstanceIndex AND BaseInstance** (the `InstanceIndex - BaseInstance` idiom), more than one instance | **임시 안전조치**; option A **진단 완료**, 미구현 | `fbf_split_unsupported`; `ib` shader configs |
| 6 | shader reads **BaseVertex** of a non-indexed draw with more than one primitive, no `VertexIndex` | **정상 구현** | `bv` and `mbv` configs: 2 / 3 triangles, with 1..5 instances, first vertex 0 / 3; mixed streams with rate 1 and 2 |
| 7 | the same, shader also reads `VertexIndex` | **임시 안전조치** (VertexIndex would be `first + i`, Metal's `first + k*step + i`); option A **진단 완료** | `fbf_split_unsupported` (no test shader exists for this one: covered by code reading only) |
| 8 | indexed draw, BaseVertex | unchanged: **정상 구현** (Vulkan `vertexOffset` is the logical value in every sub-draw) | `bv` indexed config, `ii` indexed config |
| 9 | InstanceIndex only / no built-in, instance-rate streams of rate 1, base instance, first vertex | unchanged: **정상 구현** (`firstInstance = base + n`, no rebinding) | existing configs of `arm64-fetch-split-unit` |
| 10 | the shifted offset would leave its buffer / unknown stride / more bindings than the decoder reports | **임시 안전조치** | `fbf_split_unsupported`; code reading only (no test) |
| 11 | two vertex streams (one per-vertex + one per-instance), different strides / slots / attribute and buffer offsets | **정상 구현** for the configs tested (rows 1, 4, 6) | `mbv` / `mixed` configs |
| 12 | three or four streams in a split draw with a shift | **진단 완료** (the code loops over all bindings; no test with three streams exists) | none |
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
