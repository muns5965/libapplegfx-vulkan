# Vertex layout step function / step rate / stride: wire facts, audit and fix

Branch `agent1-vertex`. Host evidence only (lavapipe, both render-pass backends); nothing here is a statement about a device. Tests: `tests/arm64-vertex-step-unit.c`.
Marks: **[S]** read in this repository's source / tests / fixtures, **[API]** public Apple Metal API documentation by name (not checked against Apple hardware), **INFER** inferred, not established.

## 1. What the records contain

The vertex layout travels inside the serialized render pipeline descriptor (tag 0xe), not as a command. Grammar **[S]** (`src/protocol/arm64_pipeline.c`, comment above `entry_fields`; checked
by `tests/arm64-vertex-desc-real-unit.c` against the 8 device-captured descriptors `tests/fixtures/vtxdesc_pso_{12,23,34,45,61,71,77,78}.bin`):

* A field is `tag u8, 0x04, value u32 LE` (6 bytes). An entry is `u8 nfields` + fields. **Fields are addressed by tag, not by a fixed byte offset**; a property equal to its default is not serialized.
* The descriptor root has tag 0 = offset of the attribute section, tag 1 = offset of the layout section (relative to the root). A section is `u32 n`, `u32 rel[n]`, then `n` entries.
* Layout entry **[S]**: tag 0 = buffer index, **tag 1 = step function, tag 2 = step rate, tag 3 = stride**. Attribute entry: tag 0 location, 1 format, 2 offset, 3 buffer index.
* Evidence about the values: in all 8 captured descriptors every layout entry has only tags 0 and 3 (e.g. `{0: 1, 3: 48}`), i.e. **absent tag 1 / tag 2 = the default** (these are ordinary per-vertex
  pipelines). No captured descriptor in the repository has tag 1 or tag 2. The captured layout section has one (identical) entry per attribute, not per buffer **[S]** (scan of the fixtures).
* Meaning of the values: **INFER / [API]** `MTLVertexStepFunction`: 0 constant, 1 perVertex (the default of `MTLVertexBufferLayoutDescriptor.stepFunction`), 2 perInstance, 3 perPatch, 4 perPatchControlPoint;
  `stepRate` default 1. That the serializer writes the raw enum value is INFER (consistent with the default-omission seen in the fixtures; no sample of a non-default value exists here).
* Constant: all vertices and instances read element 0 **[API]**; perInstance: element index = instance / stepRate, with the draw's base instance added **INFER** (Vulkan's formula
  `floor((InstanceIndex - firstInstance) / divisor) + firstInstance` is what the device does, so this is also what the tests model).
* Stride: layout tag 3 (per buffer). Separately, tags 165 / 166 (`setVertexBuffers... attributeStrides`) carry a guest stride **[S]** (`docs/agx-tag-correspondence.md`: `{ref u32, offset u64, stride u64}` x count),
  sent only when the device reports `supportsDynamicAttributeStride`, which the device answer does not advertise. So a layout stride and a bound stride differ only for a guest that ignores the capability.

## 2. Audit table (layout entry, before / after this branch)

| Wire field | Parsed | Kept (pdesc / desc) | Used by Vulkan | Pipeline identity (`lagfx_pipeline_desc_hash`, bundle) | Non-default test |
|---|---|---|---|---|---|
| layout tag 0 buffer index | yes (selects the entry of the attributes' buffer) | `vertex_buffer_index` | which guest buffer slot is bound as binding 0 | no (slot is per-pipeline-object, not a Vulkan pipeline property) | slots 0, 1, 3 |
| layout tag 1 step function | before: decoded by `entry_fields`, **dropped**. now `pdesc.step_func` | `desc.vtx_step_func_plus1` | before: `inputRate = VERTEX` constant. now VERTEX / INSTANCE, or the pipeline is refused | **now yes** (`k_fields`) | per-instance, constant, perPatch, perPatchControlPoint |
| layout tag 2 step rate | before dropped. now `pdesc.step_rate` | `desc.vtx_step_rate_plus1` | now the instance-rate divisor (rate >= 2) | **now yes** | rates 1, 2, 3, 4; rate 0; perVertex with rate 3 |
| layout tag 3 stride | yes | `desc.vtx_stride` | binding stride | yes (before) | strides 8, 16, 24, 32, 40 |
| attribute offset / buffer / format | yes | `pso_attr_*` | attribute description | yes (before) | offsets 0, 4, 8 |
| (device) divisor limit | - | `desc.vtx_divisor_max` | whether rate >= 2 can build | **yes** (a rate that builds on one device must not hit the cache of another) | `LAGFX_VK_NO_VERTEX_DIVISOR=1` run |

## 3. Defect found and fixed

**Reproduced** (lavapipe, both backends): a layout with step function perInstance, rate 1, single stream, was fetched per vertex (`pixel (1,0) got ff0000ff want ffff0000`; the shader's per-instance
offset attribute was read at index `VertexIndex`). Input is valid for a guest (Metal allows a perInstance layout on any buffer). Fix, one commit: parser -> `lagfx_a64_pdesc_t` -> `lagfx_pipeline_desc_t` ->
`vin_build` (`inputRate` INSTANCE; `VkVertexInputBindingDivisorDescription` for rate >= 2 only when the device enabled the divisor feature and the rate <= `maxVertexAttribDivisor`), identity hash, device creation
(`VK_KHR/EXT_vertex_attribute_divisor` or core 1.4, only when the feature is present).

## 4. What is not supported (precise limits; no fallback was invented)

* **Vertex streams: up to 4 distinct buffers.** A layout whose attributes name 2..4 buffers is built as that many Vulkan bindings (first-appearance order after the stable offset sort), each with its own stride and its own step
  (perInstance rate >= 2 gets one divisor entry per binding). Each stream needs a bound buffer (slot `vtx_b_slot[j]`); a missing one skips the draw (`no_vertex_buf`). **5 or more buffers are refused** (`rf_multi_stream`), never clamped.
  A single-stream layout takes exactly the old path (same desc, same hash). Mixed layouts are tested by `tests/arm64-vertex-mixed-unit.c` (13 supported configs + refusals, 3 variants).
* **Constant** (step function 0): Vulkan has no constant rate; the divisor-0 form needs `vertexAttributeInstanceRateZeroDivisor` and reads at `firstInstance`, not element 0. Refused (`LAGFX_VIN_STEP_UNSUPPORTED`).
* **perPatch / perPatchControlPoint**: tessellation is not implemented. Refused. **perVertex with a rate other than 1**, **a rate of 0**, **a rate above `maxVertexAttribDivisor`**, **rate >= 2 on a device without the divisor**: refused.
* **Rate >= 2 together with a base instance != 0** needs `supportsNonZeroFirstInstance` (VK_KHR_vertex_attribute_divisor). **lavapipe on this host reports 0** (`maxVertexAttribDivisor` 4294967295, api 1.4), so such a draw is refused and
  counted (`vtx_step_base_instance_skipped`, warning `g7-vtx-step`), as the draw valid usage requires. The EXT-only form does not report the property and is treated as 0. Rate 1 with a base instance works (tested).
* **Dynamic stride (165 / 166)**: compared with the layout stride and counted, the layout stride fetches (pinned by a test). A stride different from the buffer's real layout would read the wrong bytes;
  not reachable by a guest that respects the capability bits.
* Refusal changes what a (hypothetical) guest sees: before, an unsupported function was silently read per vertex; now the pipeline fails (`LAGFX_ERR_PROTOCOL`, one `pipeline-build:` warning, draws skipped and counted as other failed pipelines).

## 5. Not done / open

* Capture/replay: `cap_draw` now carries `vtx_step=<func>,<rate>` and, for 2+ streams, `vtx_nstream` / `vtx_stream` / `vtx_attr_slot`; streams 1.. are `cap_bind kind=vertex`. Additive keys with `has_*` loader flags
  (no `version` bump); old files load and replay as before, and a capture whose step disagrees with the bundle pipeline is refused ("not replayed"). The pipeline-repro replay also sizes a per-instance stream by instances / rate
  (it used the vertex count, which was wrong). `examples/render-replay.c` skipped base-instance draws and `kind=vertex` binds at that time; since branch `a1d-fbf` it replays them (see `docs/field-audit-fetch-split.md` section 5). The repro replay is vertically mirrored (no Metal y flip), as before.
* g7-gpu-run now prints `vtx_step[unsupported_pipes unsupported_draws base_instance_skipped]` (additive group before `mapped_created`).
* Framebuffer-fetch split (fixed in this branch, `tests/arm64-fetch-split-unit.c`): without rasterization-order attachment access (`LAGFX_VK_NO_RASTER_ORDER=1`, the legacy render-pass backend, or such a device) a fetch draw is recorded as one sub-draw per primitive and instance with `instanceCount=1`, `firstInstance=base+n`, `firstVertex=first+k*step`. Reproduced before the fix (8 of 40 runs, wrong pictures): per-instance rate >= 2 read element `base+n` instead of `base+n/rate`; a shader reading BaseInstance saw `base+n`; a non-indexed multi-primitive draw reading BaseVertex saw `first+k*step`. Vulkan cannot express these with instanceCount 1, so the split plan **refused** them (a temporary safety measure, not a fix; since branch `a1d-fbf` the combinations that can be expressed by moving vertex data are drawn instead, the rest stays refused: status of every combination in `docs/field-audit-fetch-split.md`): rate >= 2 with more than one instance -> `vtx_step_split_skipped` (g7-gpu-run `vtx_step[... split_skipped=]`); BaseInstance with more than one instance, or BaseVertex of a non-indexed draw with more than one primitive -> `fbf_split_unsupported` (the shader's use is read from the vertex SPIR-V the pipeline carries; a pipeline without SPIR-V cannot be checked and is not refused). Unchanged and tested: rate 1 streams, InstanceIndex (`base+n`), base instance, first vertex, indexed BaseVertex, rate >= 2 with one instance, and every non-split draw. Metal's [[instance_id]] including the base instance, [[base_instance]], and [[base_vertex]] of a non-indexed draw are INFER.
* No real guest descriptor with tag 1 / 2 exists in the repository; the numeric meaning of the values (0 constant, 1 perVertex, 2 perInstance, 3 perPatch, 4 perPatchControlPoint; rate meaning) is INFER until one is captured.
