# Render pass descriptor (opcode 0x1a): field-level audit

Source of the layout: `src/protocol/render_pass.h` (584-byte POD). Parser: `src/handlers/compute/render_pass.c`. Executor: `begin_pass` in `src/protocol/arm64_exec_run.c`,
`src/protocol/arm64_msaa.c` (store / resolve), `src/protocol/arm64_resources.c` (`target_begin`, `target_level`, `ds_begin`), `src/vulkan/render_pass.c` (legacy caches).
Checked at commit 13ed196 plus the diagnostics commit that follows it. Host evidence only (lavapipe); nothing here is a statement about a device.

Columns: **Parsed** = read by `lagfx_parse_render_pass_descriptor`. **Kept** = a member of `lagfx_render_pass_full_desc_t`. **Executed** = changes what Vulkan is asked to do.
**Key** = part of a cache key (see the key note below). **Test** = an existing test sets a non-zero / non-default value (and checks the result).

## Colour attachment (8 entries of 0x3c bytes from +0x4c; offsets are within the entry)

| Field | Off | Parsed | Kept | Executed | Key | Test (non-default) | Note |
|---|---|---|---|---|---|---|---|
| texture_ref | +0x00 | yes | yes | yes (object, format, view) | via view / format | yes (all) | entries with 0 are skipped; `slot` keeps the original index |
| resolve_texture_ref | +0x04 | yes | yes | only for a multisampled colour texture with store action 2 / 3 (`arm64_msaa.c`) | resolve layout in the render-pass key | yes (arm64-msaa-guest-unit) | ignored on a 1x texture (counted `resolve_on_1x`) |
| level | +0x08 | yes (since 8df9ab3) | yes | yes: view of that mip, extent `w>>level` | yes: the view handle (one per level/slice, `rview[4]`) and width/height are in the framebuffer key | yes (arm64-exec-rt-level-unit, both backends) | 3D, multisampled, out of range or a 5th distinct (level, slice) of one image: attachment refused (`no_target`) |
| slice | +0x0a | yes (since 8df9ab3) | yes | yes: layer of the view | yes: as level | yes (rt-level) | as level |
| depth_plane | +0x0c | **no** | no | no | no | no | only meaningful for 3D textures; the mirror refuses 3D render targets (`is_tex3d` in `target_begin`), so a plane is never needed on an accepted attachment |
| resolve_level | +0x0e | yes | yes | only as "non-zero -> refuse" | no | no | multisampled attachment with a resolve and non-zero resolve_level/slice: `resolve_subresource`, no resolve (exact mode: whole pass rejected). The resolve target is always level 0 / layer 0 otherwise. 1x textures: ignored |
| resolve_slice | +0x10 | yes | yes | as resolve_level | no | no | |
| resolve_depth_plane | +0x12 | **no** | no | no | no | no | |
| load_action | +0x14 | yes | yes | yes (Load / Clear / DontCare; `LAGFX_COLOR_DONTCARE_LOAD` modes) | load op in the legacy render-pass key | yes | |
| store_action | +0x16 | yes | yes | **only for multisampled textures**; a 1x colour attachment is always STOREd (comment in `begin_pass`) | store op in the key (legacy) | yes (msaa) | a DontCare store on a 1x attachment keeps the data: more than Metal, never less |
| store_action_options | +0x18 | **no** | no | no | no | no | |
| clear_color[4] | +0x1c | yes | yes | yes (`lagfx_fmtcap_clear_color`, per format class) | no (clear values are not part of any key; they travel in the begin info) | yes | |

## Depth attachment (+0x00..+0x27)

| Field | Off | Parsed | Kept | Executed | Key | Test | Note |
|---|---|---|---|---|---|---|---|
| texture_ref | +0x00 | yes | yes | yes | via view / format | yes | |
| resolve_texture_ref | +0x04 | yes | yes | only MS depth with store action 2 / 3 (`ds_plan`) | resolve layout / modes | yes (msaa) | |
| level | +0x08 | yes | yes | **refused**, not honoured: non-zero -> `ds_attach_unsupported` (compat) / pass rejected (exact) | no | no | depth textures of the mirror have one level (creation fails otherwise), so a non-zero level names a subresource that does not exist |
| slice | +0x0a | yes | yes (`depth_slice`) but never read by the executor | **no** (layer 0 attached whatever the value) | no | no | depth textures are 2D, one layer (creation requires type 2D); a non-zero slice is out of range and is silently treated as 0. Unlike level it is not counted |
| depth_plane | +0x0c | **no** | no | no | no | no | |
| resolve_level / resolve_slice / resolve_depth_plane | +0x0e / +0x10 / +0x12 | **no** | no | no | no | no | the depth resolve target is attached as a whole (level 0 / layer 0) |
| load_action | +0x14 | yes | yes | yes | legacy key | yes (arm64-exec-run-unit `cb_pass_ds`) | |
| store_action | +0x16 | yes | yes | only for the MS resolve plan; otherwise always STORE (inner ops 0x69 / 0x6a in `render_inner_ops.c` are a separate path, not audited here) | legacy key | yes | |
| store_action_options | +0x18 | **no** | no | no | no | no | |
| clear_depth | +0x1c | yes | yes | yes, clamped to [0, 1] | no | yes | |
| resolve_filter | +0x24 | yes | yes | yes (MS resolve mode: Sample0 / Min / Max) | resolve modes in the key | no capture / test exercises it (comment in `msaa_host.h`) | |

## Stencil attachment (+0x28..+0x49)

| Field | Off | Parsed | Kept | Executed | Key | Test | Note |
|---|---|---|---|---|---|---|---|
| texture_ref | +0x28 | yes | yes | yes (same texture as depth, or a stencil-only one; a stencil in another texture than the depth is ignored: `ds_split_ignored`) | via view | yes | |
| resolve_texture_ref | +0x2c | yes | yes | MS only | resolve layout | no | |
| level, slice, depth_plane (+0x30 / +0x32 / +0x34) | | **no** | no | no | no | no | for a stencil-only pass the level/slice of the stencil are never looked at (the depth_level check is guarded by `dref`): level 0 / layer 0 attached. Same reasoning as depth: the mirror's depth/stencil textures have one level and one layer |
| resolve_level / resolve_slice / resolve_depth_plane (+0x36 / +0x38 / +0x3a) | | **no** | no | no | no | no | |
| load_action | +0x3c | yes | yes | yes | legacy key | yes | |
| store_action | +0x3e | yes | yes | MS resolve plan only; otherwise STORE | legacy key | yes | |
| store_action_options | +0x40 | **no** | no | no | no | no | |
| clear_stencil | +0x44 | yes | yes | yes (raw u32 into the stencil clear value) | no | yes | |
| resolve_filter | +0x48 | yes | yes | yes (MS) | resolve modes | no | |

## Trailer (+0x22c..+0x247)

| Field | Off | Parsed | Kept | Executed | Key | Test | Note |
|---|---|---|---|---|---|---|---|
| visibility_result_buffer_ref | +0x22c | yes | yes | **no** (read nowhere after the parser; visibility result mode tag 0x84 is handled separately in the inner-op table) | no | no | |
| render_target_array_length | +0x230 | yes | yes | **no**: every render begin uses `layerCount = 1` and a single-layer view | no | no | a pass that expects layered rendering (several slices, layer chosen in the shader / tag 0xa3) renders into the one attached layer only; not reproduced here (needs a layered shader, not built) |
| render_target_width | +0x238 | yes | yes | **no** (logged by the inner-op handler only); the render area is the attachment's own extent (level extent since 8df9ab3) | no | no | when a guest sets a smaller render-target size than the attachments, this executor still uses the full attachment extent unless the guest's viewport / scissor bound it |
| render_target_height | +0x240 | yes | yes | **no**, as width | no | no | |

## Trailer: render_target_width / height / array_length, host probe (tests/arm64-exec-rt-size-unit.c)

Apple's documentation summary: `renderTargetWidth` / `renderTargetHeight` are "the width / height, in pixels, to constrain the render target to"; `renderTargetArrayLength` is "the number of active layers that all attachments need to have for layered rendering" (summaries only; the full discussion pages were not readable here, so nothing below depends on the fine print).
Probe: 16 x 16 BGRA8 colour attachment, one clear + one triangle draw, result compared to the default descriptor. Cases (u64 at +0x238 / +0x240 / +0x230): rt 8 x 8 with a 16 x 16 guest viewport; rt 8 x 8 with no viewport; rt 32 x 32 (larger than the attachment); rt 16 x 16 + array_length 4; array_length 4 alone.
Observed on lavapipe (dynamic rendering and `LAGFX_VK_FORCE_LEGACY_RENDERPASS=1`): **all six are pixel-identical to the default descriptor** (98 red, 158 clear, whole 16 x 16 cleared and drawn). So the values are ignored; with rt smaller than the attachment this executor clears and draws the whole attachment.
Not shown: that this is a wrong result relative to Metal. There is no Metal oracle here, no captured guest value in the logs examined (/tmp/q1: the executor does not log the trailer on the arm64 path; the 0x1a inner-op log line is the older handler), and "constrain" does not say whether Metal also limits the clear. No fix is made (an executor change would be a guess at the clamp / clear semantics and would need a captured pass whose rt size differs from its attachment). The probe test pins only that these descriptors do not fail the submit or the validation layer.
If a capture ever shows rt size < attachment size, the cheap candidate is: render area = min(attachment, rt size) (Vulkan renderArea, plus the default scissor) — to be decided with that evidence.

## Depth / stencil / resolve level, slice, plane: host probe (tests/arm64-exec-ds-fields-unit.c)

Each field below was set to 1 in an otherwise ordinary depth (or stencil) pass and the picture compared to the default descriptor (depth test / stencil EQUAL decide red vs green at a probed pixel); both render-pass backends.
* depth slice, depth plane, depth resolve level / slice / plane; stencil level / slice / plane / resolve level / slice / plane; colour `depth_plane`, `resolve_level`, `resolve_slice`, `resolve_depth_plane` on a 1x texture: **identical to the default** (ds_passes 1, nothing counted). For a depth / stencil texture of the mirror this is the only possible picture: texture creation requires type 2D, one level, one layer (`arm64_resources.c`, the `ds_aspects` branch: `(mtype != 2 && ms_req <= 1) || mips != 1` -> `TEXWHY_C_DIMS`), so a guest depth array / mip-mapped depth texture is not mirrored at all (its pass renders without depth, counted at texture level), which is a different and larger limit than these fields. A non-zero slice / plane names a layer that does not exist here.
* depth level 1: the pass is drawn **without** depth (`ds_attach_unsupported` 1, painter's order; green at the probed pixel). Counted, not silent.
No wrong result was reproduced that these fields cause; no source change.

## Tile dispatch: slice != 0 and the 0xa3 render-target index (tests/arm64-tile-slice-unit.c)

Real kernel tile_simd_blur_15 on a 2-layer RGBA16F 2D-array texture, pass colour slice 1: tag 0x9b, tag 0xa3 with index 0, and tag 0xa3 with index 1 each compute into slice 1 (CPU model, every texel) and leave slice 0 untouched (the slice half of cf4eadd, which `arm64-tile-level-unit` did not cover). Index 1 is counted `tile.rt_index_ignored` and the kernel still runs on the pass's own layer: recorded as current behaviour, not as Metal's (a layered pass is not implemented, see render_target_array_length above). Test fails closed on `submit_failed` / `resume_failed`. Not verified: that the slice test fails without cf4eadd (that commit's src diff does not revert cleanly on this base).

## Cache keys (legacy render-pass backend; the dynamic backend has no cache)

* Render pass (`make_key`): attachment format, samples, layout, load / store ops, resolve layout and depth/stencil resolve modes. No level, slice or extent: a render pass is compatible across them, correctly.
* Framebuffer cache entry: render pass, attachment count, **extent (w, h)** and the **list of `VkImageView` handles** (resolve views last). A level or slice of an image is a different view handle (`o->rview[]` holds one per (level, slice), up to 4), so two passes to different levels / slices of one image never share a framebuffer. Pinned by `arm64-exec-rt-level-unit` (two passes in one command buffer, legacy and dynamic) added in a3ce277.
* Clear values and the clear/load choice are not keys: they are given to `vkCmdBeginRenderPass` / `vkCmdBeginRendering` on every pass.
* Limit: `rview[4]` is not evicted; a fifth distinct (level, slice) of one image is refused (`no_target`), not wrongly shared.

## Read but unused or replaced by a constant (summary)

* Parsed and kept, never used by the executor: `depth_slice` (layer 0 always), `visibility_result_buffer_ref`, `render_target_array_length`, `render_target_width`, `render_target_height`.
* Parsed, used only to refuse: `depth_level`, `resolve_level`, `resolve_slice` (colour).
* Not parsed at all: all `depth_plane` / `resolve_depth_plane` fields, stencil level / slice / resolve_*, all `store_action_options`, colour `depth_plane`.
* Store action: honoured for multisampled attachments only; STORE otherwise (constant).

## Regression tests

No non-default test was added in the first audit pass (see the sections below for the tests added since): for every field above that is dropped, either the mirror cannot hold the subresource it would name (depth / stencil are 2D single-level single-layer; 3D render targets are refused) or the visible effect needs a layered or render-target-size-bounded guest draw that was not built. None of that was reproduced as a wrong host result, so no fix is claimed.
The tile path found by task 2 (imageblock and resumed pass used level 0) was reproduced and fixed in 13ed196 with `arm64-tile-level-unit`.
