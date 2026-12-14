# Draw records, encoder-state records, texture / sampler binding: field-level audit

Model: `docs/field-audit-render-pass.md`. Base commit 44d7689 (+ the test commits of this audit). Host evidence only (lavapipe, validation layer); nothing here is a statement about a device or about Metal (no Metal oracle).
Sources read: `src/protocol/arm64_draw_decode.{h,c}` (layouts), `arm64_exec_run.c` (`draw_cmd_core`, `render_tag`, `apply_encoder_state`, `bind_for_draw`, `bind_descriptors`, `sampler_variant`), `arm64_pipeline.c` (vertex descriptor decode), `arm64_sampler.c`, `arm64_resources.c` (sampled views), `src/vulkan/pipeline_build.c`.
Columns as in the render-pass audit: **Parsed** (read by the decoder / tag handler), **Kept** (stored in `lagfx_a64_draw_t` / run state), **Executed** (changes what Vulkan is asked to do), **Key** (part of a cache key), **Test** (an existing test uses a non-default value and checks the result). "NEW" = added by this audit.

## 1. Draw records (tags 0x00-0x0b, 0x1c / 0x1d direct, 0x10 / 0x11 indirect)

| Field (record) | Parsed | Kept | Executed | Key | Test (non-default) | Note |
|---|---|---|---|---|---|---|
| primitive type (all) | yes (u32 / u16) | `prim` | yes: 0..4 -> topology; > 4 refused (`prim_unsupported`) | topology is in the pipeline cache key (`topo`) | yes (`arm64-exec-run-unit` seq_prim 1..4; strips in `arm64-vertex-index-unit`) | |
| first vertex / start (0x00-0x05) | yes | `first_vertex` | yes (`vkCmdDraw` firstVertex) | no | yes (vertex-index-unit, ext-unit) | > 32 bit refused + counted |
| vertex / index count | yes (u16 compact, u64 wide) | `count` | yes; 0 = no draw (`ext_draw_zero`) | no | yes | wide forms with a value > 0xffff: not found in any test (decode-unit uses 16-bit-range values) |
| instance count | yes | `instances` | yes; 0 = no draw | no | NEW `arm64-exec-instance-unit` (0x04 / 0x05 / 0x09 / 0x0a / 0x0b / 0x10 / 0x11, shader reads InstanceIndex) | before: only "a draw happens" |
| base instance (0x04, 0x05, 0x0a, 0x0b, 0x1c, 0x1d, 0x10, 0x11) | yes | `base_instance` | yes (`firstInstance`), so InstanceIndex = base + n | no | NEW (instance-unit: last instance index = base + count - 1, both backends) | 0x02 / 0x03 / 0x06-0x09 carry none (0) |
| index type (0x06-0x0b, 0x11) | yes | `index_type` | yes (UINT16 / UINT32); > 1 refused (`no_index_buf`) | no | yes (16 / 32 bit) | |
| index buffer ref | yes | `index_ref` | yes; missing / not a buffer refused | no | yes | |
| index byte offset | yes (u16 / u64; the offset comes BEFORE count in 0x0b / 0x1d) | `index_offset` | yes (`vkCmdBindIndexBuffer` offset); not a multiple of the index size, or past the buffer: refused | no | yes (odd, deep, 32-bit) | |
| base vertex (0x0b unsigned u16, 0x1d signed i16, 0x0a / 0x1c i64) | yes | `base_vertex` | yes (`vertexOffset`, i32 range checked) | no | yes (+/-, both widths) | |
| indirect offset / ref (0x10 / 0x11) | yes | `indirect_*` | yes (snapshot of the argument block at record time) | no | yes (ext-unit, vertex-index-unit) | |
| indirect block {count, instances, start, baseInstance} / {.., baseVertex, baseInstance} | yes | merged into the draw | yes | no | yes | |
| index restart | not a field: always on for strip topologies (`primitiveRestartEnable` set from the topology in `pipeline_build.c`) | | yes | topology | yes (strip restart 16 / 32 bit, non-indexed strip) | list topologies cannot restart |
| vertex buffer ref / offset (tag 125 `{index, count}` x `{ref, offset u64}`, 126 `{index, offset}`) | yes | `vb[index+i]` | yes (bound at the offset; offset >= length refused `no_vertex_buf`) | no | yes (offsets 0..260; gather copy for pulling) | slot of the layout = `vertex_buffer_index` (one stream) |
| fragment buffer ref / offset (110 / 111) | yes | `fb[]` | yes (storage buffer descriptor at offset; unaligned offsets gather-copied) | buffer gen + offset in the descriptor-set key | yes at slot 0; NEW at slot 7 (`arm64-exec-slot-index-unit`) | |
| vertex stride per binding (165 / 166) | yes | `vb[].stride` | **no**: compared with the pipeline's stride and counted only (`vbs_draws_*`) | no | yes (equal / differing counted) | known partial, `docs/agx-tag-correspondence.md`; no guest has sent it |
| pipeline vertex stride | decoded from the vertex descriptor (layout tag 3) | `vtx_stride` | yes (binding stride) | in the pipeline object | yes (real descriptors) | |
| attribute offset / format / buffer index | decoded (attribute tags 1 / 2 / 3) | `pdesc.attrs` | yes (offset, format); only the FIRST attribute's buffer index selects the one stream fed | in the pipeline object | yes | multi-stream vertex layouts are not fed (one `vertex_buffer_index`) |
| **vertex step function (layout tag 1) and step rate (tag 2)** | **no** (`decode_vertex_desc` reads layout tags 0 and 3 only; `entry_fields` keeps tag 1 / 2 values that nothing uses) | no | **no**: `inputRate = VK_VERTEX_INPUT_RATE_VERTEX` is a constant (`pipeline_build.c`, binding description) | no | no | per-instance / constant attributes and step rates > 1 read as per-vertex. NOT reproduced: a pixel test needs a descriptor with step function 2 AND a second vertex stream (the instance data is a separate buffer in practice) AND the plumbing that does not exist; no real guest descriptor with a non-default step function is known (the 43 / 37 / 36 device descriptors of the older dumps were checked for the grammar, not for this value). Candidate fix is three layers (pdesc field, desc field, `inputRate` + `VK_EXT_vertex_attribute_divisor` for rates > 1), not minimal; left documented |

## 2. Encoder-state records

| Record / field | Parsed | Executed | Key | Test (non-default) | Note |
|---|---|---|---|---|---|
| 130 viewport x, y, w, h (doubles) | yes | yes, flipped (negative height); clamped to the target / device limits at record time | no (dynamic) | yes (`viewport-scissor-pixels-lavapipe`, 23 cases) | |
| 130 / 131 znear, zfar | yes (clamped [0, 1], NaN -> default) | yes | no | yes (`b_vp_depth_range`) | |
| 131 / 118 several viewports / scissors | head + n parsed, rect 0 only | rect 0 | no | yes (counted partial) | |
| 117 scissor x, y, w, h (u64) | yes | yes (clamped, empty rect for 0 / negative) | no | yes | |
| 107 cull mode | yes (> 2 refused) | yes (dynamic `cullMode`) | no | yes (`arm64-exec-run-unit` cull table, front / back / none) | needs Vulkan 1.3 or the EDS functions (`vk_core13`): otherwise the state is not applied at all |
| 115 front-facing winding | yes (> 1 refused) | yes | no | yes (both triangle orientations) | |
| 108 depth bias constant | yes (NaN -> 0) | yes (`vkCmdSetDepthBias` constantFactor) | no (`depthBiasEnable` always on with dynamic state) | yes (+/- 1e6) | |
| 108 slope scale | yes | yes (slopeFactor) | no | **no** (every test sets slope 0; needs a sloped-depth triangle, not built) | argument order checked by reading: `vkCmdSetDepthBias(cb, bias[0], clamp, bias[1])` |
| 108 clamp | yes | yes unless the device lacks `depthBiasClamp` (then dropped, `bias_clamp_dropped`) | no | NEW (`arm64-exec-state-fields-unit`: clamp -1e-9 cancels bias -1e6, both backends) | |
| 119 stencil reference front / back | yes | yes (`vkCmdSetStencilReference` per face) | no | NEW (`arm64-exec-state-fields-unit`: front != back, a CCW (back-facing) and a CW (front-facing) triangle, both orders). Earlier tests always wrote front == back | |
| 101 blend colour (4 f32) | yes | yes, set before every draw of a pipeline with `blend_const_dyn` | pipeline desc flag | yes (`arm64-pipe-unit`, `metal-ref-blend-lavapipe`) | |
| 124 fill mode / 109 depth clip mode | yes | only with `LAGFX_RASTER_EXT=1` and device support; otherwise non-default modes are `unsup` and counted | dynamic-state set in the pipeline | yes (`arm64-exec-run-unit` b_fill / b_clip under LAGFX_RASTER_EXT=1) | default builds never apply a non-default mode |
| 104 depth-stencil state object | yes (decoded object) | yes (compare, write, ops, masks both faces) | no (dynamic) | yes | |

## 3. Texture / sampler binding and view state

| Field | Parsed | Executed | Key | Test (non-default) | Note |
|---|---|---|---|---|---|
| fragment / vertex texture slot index + count (114 / 129) | yes | yes (slot = the shader binding's `metal_index`) | descriptor-set key mixes texture gen | NEW (`arm64-exec-slot-index-unit`: slot 5 with start 4 / count 2, vertex slot 3; neighbouring slots skipped + counted). All earlier resource tests used slot 0 | |
| fragment / vertex sampler slot (112 / 127 / 113 / 128) | yes | yes | sampler gen + VkSampler handle in the set key | NEW (slot 3 / 2 / 15 negative) | |
| sampler LOD min / max clamp (113 / 128) | yes | yes: variant of the sampler (cached per object, at most `A64_SAMP_VARIANTS`, then the plain one + `ext_samp_lod_dropped`); ignored for a non-mip-mapped sampler | variant keyed (lo, hi) on the sampler object | yes (ext-unit, texview-unit, res-unit) | |
| sampler object: min / mag filter, mip filter, address S / T / R, border, aniso, normalized coordinates, LOD clamps in the object | yes (`arm64_sampler.c`, positions are INFER) | yes via `lagfx_sampler_state_from_mtl` | state-keyed cache in `src/vulkan/sampler_cache.c` | yes (`arm64-sampler-wiring-unit`, `vulkan-sampler-*-unit`, `air2spv-sampler-lavapipe`) | field positions unverified against a device (`arm64_sampler.h`) |
| sampler compare function | yes | **no** (`allow_compare = false`, reported `COMPARE_IGNORED`) | no | n/a | translator emits no depth-compare sampling; unchanged |
| sampler lodAverage | yes | no (`LODAVG_IGNORED`) | no | | |
| sampler bias | not a sampler field in Metal (shader argument `bias(x)`); handled by the translator | | | `air2spv-texture-sample-options-unit` | |
| mirror clamp to edge | yes | exact only with `samplerMirrorClampToEdge`, else mirror repeat (counted) | | yes | |
| view base level / level count | the descriptor's whole mip chain; no guest view record is decoded (`docs/texture-view-swizzle-input-audit-2026-12.md`) | yes: whole chain of layer 0 (2D) / all layers (2D array) | one view per object (`view`, `sview`, `mview`, `aview`, `view3`) | yes (`arm64-exec-texview-unit`) | a base level / count of a guest view object: not read (view tags 7 / 8 / 0x1b refused `c_type`) |
| view base layer / layer count | as above | texture2d: layer 0 only, counted (`ext_tex_layers_base_only`); array shader: all layers | | yes | |
| view format / swizzle | not decoded (v2 description swizzle +0x23..0x26 never read) | only the fixed A8Unorm (0,0,0,R) mapping | per object | yes (A8) | see the view audit; no pixel evidence of a guest swizzle in any capture |
| unnormalized-coordinate sampler + texture with mips / layers | | level 0 / layer 0 view, counted | | yes | |

## 4. What this audit ran

* NEW `tests/arm64-exec-slot-index-unit.c` (slots != 0), `tests/arm64-exec-state-fields-unit.c` (stencil ref front != back, bias clamp), `tests/arm64-exec-instance-unit.c` (+ `arm64-exec-instance-{vs,fs}.spvasm` sources and the assembled `arm64-exec-instance-shaders.h`). All pass on lavapipe with validation, default and `LAGFX_VK_FORCE_LEGACY_RENDERPASS=1` (the state / instance tests are registered for both; the slot test is backend independent).
* `arm64-exec-run-unit` (default and legacy render pass), `arm64-exec-res-unit`, `arm64-vertex-index-unit`: pass.
* No wrong host result was reproduced for any field above, so there is no source change in this audit.

## 5. Read-but-unused / replaced by a constant, not reproduced as a wrong result

1. Vertex step function / step rate: dropped, `inputRate` constant VERTEX (section 1). Not reproducible without new plumbing; no guest evidence; documented only.
2. Per-binding vertex stride (165 / 166): applied only as a diagnostic comparison (existing documented partial).
3. Depth bias slope: forwarded but never tested with a non-zero value (sloped depth triangle needed).
4. Sampler compare / lodAverage: ignored by design.
5. Guest texture-view level / layer / format / swizzle: refused or not read (separate audit).
6. Wide draw records with values above 16 bits: decoded, but no test draws with such a count.

## 6. Unknowns

* Metal semantics of `[[instance_id]]` with a non-zero base instance (the executor emits Vulkan InstanceIndex = base + n; not compared with Metal here).
* Whether any real guest sends a non-default vertex step function or per-binding stride.
* Sampler state-word field positions (INFER in `arm64_sampler.h`).
