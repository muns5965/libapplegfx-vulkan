# Y700 device logs: what to look for about `mtl_format 123` (checklist, prepared BEFORE the logs exist)

Status: **a to-do list, not a finding.** The Y700 device logs this refers to (Pass 166, Pipeline 103, Scissor 960x540, 5 surface-size mismatches, `mtl_format 123`) are **not in this repository / workspace** at the time of writing, so nothing below says what they contain. No code is changed by this file; no surface size is forced anywhere (the host makes the image the SURFACE's size whatever the description says: `docs/field-audit-display-surface.md` section 3).
Labels: **[S]** read in this repository's source at base 7bdba4f; **INFER** not provable from the repository.

## 0. What `123` is in this repository

* `src/vulkan/pixfmt.c:38`: `C(123, "RGBA32Uint", R32G32B32A32_UINT, 16, 0)` - the table row says **16 bytes per texel**, 4 x 32-bit unsigned integer [S]. (The numbers 124 / 125 are RGBA32Sint / RGBA32Float in the same table.)
* The surface descriptor decoder accepts only the fourccs `BGRA` (4 bytes per pixel) and `RGhA` (8) and the `422f` planes; "anything else refused" (`surface_writeback.c`, `docs/field-audit-display-surface.md` section 2) [S]. So a 16-byte-per-texel format has **no fourcc of its own** there: what surface a mapping of format 123 is bound to (and with which row bytes) is exactly the open question.

## 1. Find the lines (the log tags exist in the code; grep the device log for them)

| Question | grep for | What the line gives (format of the line: source) |
|---|---|---|
| Which mappings use format 123, with which usage and size, next to which surface | `g7-mapdesc:` ... `mtl_format 123` | `task / ref / mapping / tag (v1, v2) / type / mtl_format / usage [ShaderRead ShaderWrite RenderTarget PixelFormatView] / description WxHxD mips samples array options | surface WxH fourcc plane row first | equals / is smaller than / is larger than / differs from / has no size`; one line per distinct combination, 32 per process (`arm64_resources.c` `ms_desc_note`) [S] |
| Descriptions the host could not decode at all | `g7-mapdesc-undecoded:` (also `mapped_unsupported`) | fourcc, `mtl_format`, plane, decode rc, first 32 bytes (`arm64_resources.c`) [S] |
| Does the host support the format as a texture / storage image / attachment on the device | `g7-fmtcap: mtl=123` and `g7-fmtcap: summary` | `vk=<VkFormat> class transfer sampled color_att ds_att blend storage input_att msaa_counts features` (`format_caps.c`) [S] |
| Did the host image creation fail | `g7-img-fail:` | stage, VkResult, `format extent type mips layers samples usage linear` (`arm64_resources.c`) [S] |
| Storage-image (ShaderWrite) handling | `g7-storage-img`, the `ext_storage_img_why[...]` / `ext_storage_swizzled` counters in the `g7-gpu-run` / `g7-gpu-fmt` lines | why a storage binding was refused / which surrogate was used (`state.h`, `spv_storage_swizzle.h`) [S] |
| What a rendered / written image holds afterwards | `g7-gpu-image:` (with `LAGFX_GPU_IMAGE_PROBE`-style probes; see the line's source) | `WxH bpp= nonblack= bbox= first= raw=` per swap (`arm64_resources.c`) [S] |
| Pass 166 / Pipeline 103 / Scissor 960x540 | `g7-draw-region: #n first draw with target=WxH ... guest_sc_set=1 sc=(x,y,960x540) pass=<n> ... pipe=<ref>`; `g7-pipe-built: pipe_ref=103 ...`; `g7-gpu-run` per-pass summary | the pass number, the pipeline ref and the scissor as recorded (`arm64_exec_run.c` `bind_for_draw`, `pipeline_for`) [S] |

## 2. What to extract for `mtl_format 123`, in this order

1. **Texture view / usage.** In the `g7-mapdesc` line(s) with `mtl_format 123`: `usage` (is `ShaderWrite` set? `PixelFormatView`?), `type`, `mips`, `samples`, `array`. Then `g7-fmtcap: mtl=123`: `storage=1`? `sampled=1`? If storage is 0 on the device, the host cannot make a storage image of this format (`ext_storage_img_why`). Then any `g7-img-fail` with `format=` the VkFormat of 123 (`R32G32B32A32_UINT`, numeric 107 in the Vulkan header).
2. **Texel size.** The description's width x height x 16 bytes (table value, [S]) against the **surface** it is bound to: `surface WxH fourcc ... row`. Write down for each line: `desc_w * 16`, `surface row`, `surface fourcc bpp` (4 / 8 / other). Do NOT assume which of them is right: the point of the log is to see whether the guest binds a 16-byte format to a surface whose fourcc says 4 or 8 bytes per pixel.
3. **Row stride.** `row` (the surface's row bytes) against `desc_w * 16` and `surface_w * bpp(fourcc)`: record all three numbers, and whether `row` is larger than each (padding), equal, or smaller. A `row` smaller than `desc_w * 16` would mean the description is wider than the memory behind it. Also `first` (first-page byte offset) and `alloc` if the descriptor dump is available.
4. **Size relation (the "5 surface-size mismatches").** Which of the five lines have `mtl_format 123`; for each the word chosen by the line (`equals` / `is smaller than` / `is larger than` / `differs from` / `has no size`), the description size and the surface size. If the description is a multiple of the surface size in one dimension (INFER: e.g. a texture that packs several pixels per 16-byte texel), say so as an observation only.
5. **ShaderWrite coordinates.** For the pipeline(s) that write a 123 texture (`Pipeline 103`? only if the log ties them: look for the pipeline ref in `g7-pipe-built` / the compute side of the same pass): which stage writes it (fragment / compute), the dispatch / draw size (`g7-draw-region` target and scissor 960x540; for compute the grid), and the coordinates used. Compare the **write coordinate range** (grid x 16 bytes per texel) with the image extent the host made (the surface size) and with the `g7-gpu-image` bbox of the result. Whether the host's image is smaller than the coordinates the shader writes is exactly what step 4 and this step must show together; a write outside the image is dropped by Vulkan (robust access), which would look like a missing region, not like an error.
6. **Pass 166 / Pipeline 103 / Scissor 960x540.** Confirm they are the same draw / dispatch: the `g7-draw-region` line with `pass=166` and `pipe=103`, its `target=` size and `sc=` (960 x 540 scissor against the target size: partial region?), and whether the `g7-mapdesc` surfaces of that pass are the five mismatching ones.
7. **What the host did about it.** Per the source the host never resizes the image to the description (section 3 of the display-surface audit) and this checklist does not change that. Record the counters that say what happened to the draw / write: `draws`, `draws_skipped` and the reasons in the `g7-gpu-run` line of that pass, `ext_storage_img_why[]`, `desc_unbound`, `mapped_unsupported`.

## 3. What would settle what (decision table, to be filled from the log; no row is a finding yet)

| Observation in the log | What it would mean (INFER until confirmed by a second line) | Next step (not done here) |
|---|---|---|
| description = N x surface in width, `row` = `surface_w * bpp`, usage ShaderWrite | the 16-byte texel packs several surface pixels | a model of the packing from the shader's write coordinates, then a test on lavapipe with that model |
| description = surface size, `row` < `desc_w * 16` | the guest binds a wider texel format than the memory holds | check the descriptor `alloc`; do not change sizes without a second source |
| `g7-fmtcap: mtl=123 ... storage=0` | no storage image on this device | the `ext_storage_img_why` route (surrogate formats) has no 128-bit sibling: a design question, not a fix |
| `g7-img-fail ... format=<R32G32B32A32_UINT>` | the image could not be made | the VkResult / extent / usage in the line |
| none of the above, all `equals` | the mismatches are other mappings | look at the other four lines |

## 4. Not to do

* Do not force the description size, the surface size or the scissor to agree; do not add a special case for 123 before one of the rows above is shown by a log line.
* Do not read Metal's `[[texture]]` coordinate rules into this: no Metal oracle exists; everything written here about the guest is INFER until a log or a capture shows it.
