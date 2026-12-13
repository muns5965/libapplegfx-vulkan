# Texture view / swizzle / pixel-format-view input audit: why 20 Apple `views/read` cases are "not comparable" (December 2026)

Status: READ-ONLY AUDIT, docs only. No file under `src/` or `tests/` was changed. Nothing was run on a device; the one host fact below (section 5, the A8 equality) was computed from the committed Apple fixture bytes.
Evidence labels: [source-says] read in code at the quoted file:line; [source-says Henge] read in the Henge repository (`/home/claude/muns5965/henge`, read-only, the user's own code); [host] computed here; [inferred] a conclusion not shown by a run;
[not checked] not verified. Line numbers are those of lagfx commit 5896db3 (this worktree) and of the Henge checkout on this host (`devices/pvg_metal.m` last changed 2026-11-25, 208e62b9).

## 0. Answer in five lines

1. The "20 cases have no lagfx input" statement (`tests/metal-ref-views-lavapipe.c:11-15`, `docs/metal-fixtures-product-path-comparison-2026-12.md` section 3) is too strong. The guest protocol DOES carry a per-view record (pixel format, texture type, level range, slice range, 4 swizzle bytes) and a per-texture
   swizzle field in the v2 texture description [source-says Henge]. What is missing is a lagfx decoder for them: lagfx never sees the fields (view case) or never reads them (description case).
2. Layer that drops the information: lagfx's object decoder `obj_make` in `src/protocol/arm64_resources.c`. A view entry (object type 8, payload tag 7 / 8 / 0x1b) reaches it, only the 4-byte tag is compared, and the entry is refused with `TEXWHY_C_TYPE` (line 1691). The v2 description's swizzle bytes
   (+0x23..+0x26) are never read (the v2 branch reads +7..+24, lines 1618-1621). Everything after that (the sampled-view builders) takes no format / swizzle / range input from the guest; its only swizzle is hard-wired for Metal format 1 (A8Unorm).
3. "Applied only partially": only the A8Unorm component mapping (0,0,0,R) is applied, and it is a property of the pixel format, not of a view. Level / layer ranges: the descriptor's whole chain is used; a sub-range view exists as a host-tested helper that no guest path calls.
4. Captures: [not checked] directly (no capture or log file is on this host). From the written census: no draw with a view / swizzle input is documented in the two device runs R1 / R2 (section 4), with a caveat about which counter was read. No evidence either way for later runs.
5. Test-side only, without any `src/` change: 6 of the 20 cases can be driven with a FORMAT ALIAS (they are not view-path tests), and all 20 can be driven as "forged guest record -> measure the refusal / the ignored field" so that the table says "product refuses" or "product ignores" instead of "no input". Details in section 6.

## 1. Which Apple operation the 20 cases are

`ios/RefTest/App/Stage3/S3Sample.swift:93-115` (Henge repo): for every view `v` of the 11 (`rt_s3_view_count`) the harness calls ONE API, `base.makeTextureView(pixelFormat:textureType:.type2D, levels: 0..<1, slices: 0..<1, swizzle: sc)`, always with the swizzle overload, and runs a compute kernel with `sample` (mode 0, class documented) and `read` (mode 1,
class observed-hardware) through it. `view-rgba8-base` is the same call with the identity swizzle; the BGRA8 / sRGB views are the same call with `pixelFormat` changed (`viewPF`, line 100) and the identity swizzle. Swizzle raw values: 0 zero, 1 one, 2 r, 3 g, 4 b, 5 a (same numbering as `VW[]` in the lagfx test).
Consequence [inferred]: if the guest serialises that call as it is, every one of the 22 `view-*` cases (including the compared `view-rgba8-base-*`) is a tag-0x1b view object. The comparable `view-rgba8-base-sample|read` cases (2 of the 7 compared, with `read-*` x5) are driven by lagfx on the BASE texture, not through any view object, so they do not exercise view handling either.
How the guest (macOS) serialises `makeTextureView` is not captured anywhere I could read; the mapping call -> tag comes from Henge's decoder only.

## 2. (1) Does the guest protocol carry the information? [source-says Henge]

| information | carried? | where (Henge `devices/pvg_metal.m`) |
|---|---|---|
| per-view component mapping (swizzle) | yes: 4 bytes in the view record, tag 0x1b only | line 648 `h.tag == 7 \|\| 8 \|\| 0x1b`; record `{tag, size, ref, parent ref, format u16, type u16, levels {u64 base, u64 count}, slices {u64 base, u64 count}, swizzle[4]}`; swizzle passed through `safe_swizzle` at line 660 |
| pixel-format view | yes: `format u16` of the view record (tags 7, 8, 0x1b) | lines 649, 657-659 (`newTextureViewWithPixelFormat:`) |
| texture type of the view | yes (tags 8, 0x1b) | line 658-659 |
| base / count of mip levels and of slices | yes (tags 8, 0x1b); tag 7 = whole texture | line 655 (`levels`, `slices` NSRange) |
| sRGB <-> linear reinterpretation | only as a pixel-format view (an sRGB format number in `format`); no separate flag | same fields |
| per-texture swizzle in the (v2) texture description | yes: bytes +0x23..+0x26 of the v2 description (tags 0x34, 0x39, 0x37, 0x38), identity forced for render targets; an all-zero field is treated as "unread" = identity, a value > 5 as identity | lines 329-343 (`descriptor_v2`, line 341), 296-311 (`safe_swizzle`) |

Where a view lives in the guest's object table: Henge routes it through its `makeLinearTexture` (object TYPE 8) because the payload TAG distinguishes it (`docs/research/oss-opcodes.md:176`: "8 texture view (Henge: linear texture, alias 9)"). So "object types 7 / 8 / 0x1b" in the lagfx comment mixes two things: type 8 is the entry type, 7 / 8 / 0x1b are payload tags inside it (type 7 is the serialized-object container: sampler, pipeline, ...) [source-says Henge; source-says lagfx `arm64_resources.c:1672-1691`].
[not checked] whether any real guest has been seen to send a tag 7 / 8 / 0x1b record, and the exact meaning of the Metal enum value 0 in a swizzle on the guest side (Henge's all-zero rule suggests the guest can leave the field unwritten).

## 3. (2) Does lagfx decode it, ignore it, or apply it partially?

| item | lagfx behaviour | evidence |
|---|---|---|
| view record, tags 7 / 8 / 0x1b | the type-8 branch reads the entry and compares the tag with 9, 0x37, 0x34, 0x39, 0x14, 1; any other tag (so all view tags, and the heap tags 0x15 / 0x38) goes to `MKFAIL(TEXWHY_C_TYPE); goto bad_linear`. Object not created; counters `linear_unsupported`, `bad_object`; reason memo `c_type`. A draw that binds the missing texture builds no descriptor set (`desc_unbound++`, `return false`) and is skipped. | `arm64_resources.c:1672` (branch), `1680-1691` (tag chain, refusal at 1691), `1711-1714` (`bad_linear` / `bad`), `arm64_exec_run.c:1408` (missing texture: `desc_unbound_why[3]++`, draw not built) [source-says] |
| the same entry in the diagnostic peek | tag chain repeated; for an unknown tag format and size stay 0 | `arm64_resources.c:3155-3162` [source-says] |
| v2 description swizzle +0x23..+0x26 | never read. the v2 branch reads width +7, height +11, depth +15, mips +19, samples +21, array +23 (tags 0x34 / 0x39); minimum description size accepted is 28 bytes, shorter than the 0x27 bytes the swizzle needs | `arm64_resources.c:1618-1621`, size gate line 1603 (`12 + 0x18 + 36*mips + 12 + 28 <= size`) [source-says] |
| A8Unorm (format 1) component mapping (0,0,0,R) | applied, fixed, from `mtl_format == 1` | `arm64_resources.c:2840` (mip / array views), `2858-2860` (level-0 view), `2924` (sub view); pixel format table `src/vulkan/pixfmt.c:25` (`LAGFX_PIXF_SWIZZLE`) [source-says] |
| level / layer range of a sampled view | whole mip chain of layer 0 (2D) or all layers (2D array); a draw with an unnormalised-coordinate sampler gets a level-0 / layer-0 view and the drop is counted | `arm64_resources.c:2832-2899` [source-says] |
| sub-range view helper | exists, same-format only, aliases the parent image, A8 swizzle only, takes `{base_mip, levels, base_layer, layers}`; no format, no swizzle, no guest caller; host-tested by `tests/arm64-exec-texview-unit.c` | `arm64_resources.c:2905-2927`, `arm64_resources.h:197-200`, comment 2905-2907 says "not used by any guest path yet" [source-says] |
| pixel-format-reinterpreting view (RGBA8 <-> BGRA8 <-> sRGB) | nothing. Images are created without `MUTABLE_FORMAT`; the single exception is the BGRA8 storage surrogate (`st_surr`), created `MUTABLE_FORMAT \| EXTENDED_USAGE` only when the device answers it is creatable. So a view with another format would also need an image-creation change. The Metal table already has the sRGB and BGRA8 formats as DISTINCT texture formats (70 / 71 / 80 / 81 in `pixfmt.c:32,33`) | `arm64_resources.c:815-826`, `src/vulkan/pixfmt.c:32,33` [source-says] |
| view usage | only `view_usage()` (drops STORAGE for the `st_surr` surrogate) | `arm64_resources.c:2813-2817` [source-says] |
| the sampler side | the A8 + border case is handled by the sampler / border documents, not here; a non-identity view swizzle with a border colour is the "undefined by the base spec" case of `VK_EXT_border_color_swizzle` (`docs/metal-sampling-border-vs-vulkan-2026-12.md` section 3, `docs/android-sampling-probe-2026-12.md`) | [source-says docs] |

Stale statements found while reading (documentation only, nothing changed): the comment at `arm64_resources.c:2906-2907` and `tests/metal-ref-views-lavapipe.c:13` say "object types 7 / 8 / 0x1b are not decoded"; type 8 IS decoded (linear textures), only its view TAGS are refused. `docs/research/followup-ledger.md:599` (Henge repo) says the record format is "not in code / docs":
`devices/pvg_metal.m:648-662` has it (file last changed 2026-11-25; the ledger line's date was [not checked]). The refusal path is also documented in `docs/corner-artifact-analysis-2026-12.md` item 1.

## 4. (3) What do captured guest textures show? [not checked directly]

No capture directory, dump or device log is on this host (`/tmp/x231501`, `/tmp/x230109` of the census do not exist here). What the written material says:

* The capture format (`src/protocol/arm64_capture.h:56-90`) records, per bound image, `vkfmt`, `mtlfmt`, size, mips, layers and the mirror's guest layout, and per draw the `cap_bind` image id. It has NO view fields (no base mip / slice, no swizzle, no view format): a view object is never mirrored, so it never appears in a capture. A capture can therefore not show a view; only the refusal counters can.
* Counters that would show it: `texwhy[c_type]` (a refused view tag) and `linear_unsupported` / `bad_object` (`arm64_resources.c:1691, 1711-1714`). The census records for R1 (run 20261126-231501): draws without a texture 33, "texwhy: not_mirrored=30, slot_unbound=3" and no `c_type` (`docs/research/census.md:131`, row O09 in the Henge repo) [source-says, second hand].
* Census row O05 (texture views 7 / 8 / 0x1b: "0 seen; obj_unsupported=0") is weaker than it reads: `obj_unsupported` counts a sampler or serialized object the exec table cannot build (`arm64_exec_run.c:486, 559`) and linear render targets (`:1823`), NOT a refused view tag inside a type-8 texture entry, which lands in `c_type` / `linear_unsupported`. The census row itself says its numbers for these tags come from the excluded reference.
  So the supported statement is: the R1 / R2 texwhy lists contain no `c_type`, hence no draw in those two runs is known to have bound a view object [inferred from the written lists; the raw logs were not re-read]. R1 / R2 are Nov 26 runs of one workload; the 12-12 / 12-13 runs (Y700 `e1aef4a0`, S26) are not reported with a texwhy list in the documents I read. [not checked] for them.
* Swizzle in captures: the v2 description swizzle bytes are not stored by lagfx and not part of the capture format, so a non-identity per-texture swizzle would be invisible in any existing capture [source-says]. The `docs/corner-artifact-analysis-2026-12.md` item 1 lists the guest swizzle as "not applied", effect on the HUD "[unproven]".
* sRGB views: `mtlfmt` 71 / 81 / 11 / 31 textures themselves are mirrored (distinct formats). A format-81 or format-71 texture in a capture says nothing about a VIEW; a guest sRGB view of a linear texture is not distinguishable from nothing in the capture [source-says].
* Draws sampling a view: [not checked] in any capture. The only replay note I found ("26/40: unbound texview", `docs/corner-artifact-analysis-2026-12.md` section 1.4) is about a texture slot that has no captured image; whether any of those were views is [not checked].

## 5. The 20 cases (all 10 views x {sample, read})

Columns: carries = which guest field would carry it ([source-says Henge], assuming the guest serialises the harness call as tag 0x1b, section 1); decodes = does lagfx read it; applies = does the product path act on it; seen = in the written census of R1 / R2 (section 4; nothing is known about other runs);
lagfx input = the `src/` input a product change would have to feed; test-side = what a test could do now without touching `src/` (section 6; A = format alias, B = forged-record probe). Cases come in sample / read pairs with identical product status; sample is class documented, read is observed-hardware (a stricter statement for sample).

| # | Apple case (sample / read) | what Metal does | carries | decodes | applies | seen in captures | test-side now |
|---|---|---|---|---|---|---|---|
| 1 | rgba8-swz-bgra | view swizzle (B,G,R,A) | tag 0x1b, swizzle bytes | tag only; entry refused (`c_type`) | no; draw skipped | no `c_type` in R1/R2 (second hand) | B |
| 2 | rgba8-swz-argb | (A,R,G,B) | same | same | same | same | B |
| 3 | rgba8-swz-zero-one-r-a | (0,1,R,A) | same | same | same | same | B |
| 4 | rgba8-swz-ones | (1,1,1,1) | same | same | same | same | B |
| 5 | rgba8-swz-rrr1 | (R,R,R,1) | same | same | same | same | B |
| 6 | rgba8-swz-000a | (0,0,0,A) | same | same | same | same | B |
| 7 | r8-swz-rrr1 | R8 view (R,R,R,1) | same | same | same | same | B |
| 8 | r8-swz-000r | R8 view (0,0,0,R) | same | same | same; but the product's fixed A8 mapping gives the same numbers for an A8Unorm texture | same | A and B |
| 9 | rgba8-view-bgra8 | BGRA8 pixel-format view of an RGBA8 texture, identity swizzle | `format` of the view record (tag 0x1b, 8 or 7) | same | same; no `MUTABLE_FORMAT` image either | same | A and B |
| 10 | rgba8-view-srgb | RGBA8_sRGB view, identity swizzle; tolerance abs:2e-3 | `format` of the view record | same | same | same | A and B |

(Each row is two cases: 10 x 2 = 20. The 2 further `view-rgba8-base-*` cases and the 5 `read-*` cases are the 7 compared ones.)

* [host] Row 8 equality: the Apple bytes `view-r8-swz-000r-sample.bin` and `view-r8-swz-000r-read.bin` are identical (max |difference| 0.0) to `read-a8unorm.bin` in `tests/fixtures/metal-ref/a17pro-ipados27.3/stage3/t3sample/`. The product's A8Unorm path already matches `read-a8unorm` (7 compared, 0 differ), so the numeric value of case 8 is already reproduced by the product through the A8 FORMAT, not through a view.
* [host] Rows 9 / 10 Apple values (first texel, rgba): bgra8 view (0.9608, 0.0431, 0.0392, 0.502) is the base texel (0.0392, 0.0431, 0.9608, 0.502) with red and blue exchanged; sRGB view (0.0029, 0.0034, 0.9131, 0.502) is the sRGB-to-linear decode of the base texel colour channels with alpha untouched; sample and read are equal.
* None of the 20 is a case the product could pass today through a view, because the product has no view object; the honest per-case status today is "product refuses the view record / ignores the swizzle", not "no input".

## 6. (4) Which cases could be exercised through the product path with a TEST-SIDE change only (no `src/` change) [inferred; none of this was implemented or run]

A. Format alias (6 cases: rows 8, 9, 10). Create the texture directly in the format the view would produce and feed the same bytes: rows 8: Metal format 1 (A8Unorm) with the R8 bytes; row 9: format 80 (BGRA8Unorm) holding the RGBA8 bytes; row 10: format 71 (RGBA8Unorm_sRGB) holding the RGBA8 bytes.
   `mr_put_tex` (`tests/metal-ref-exec.h:17`) already takes the Metal format number. What this measures is the product's format path (mirror image, upload, sampled view, `OpImageFetch` / sample on lavapipe) against the Apple view result; it must be reported as "format alias, not the view path", in its own column, never merged with a view pass.
   Expected from the model: row 9 exactly (a channel exchange is exact), row 10 within the existing abs:2e-3 [not run]. The read() variants of rows 9 / 10 are observed-hardware class (report-only).
B. Forged-record probe (all 20, honest status instead of "not comparable"). The test already forges guest object entries (`mr_put_tex` builds a type-2 entry with a tag-0x14 description). It can instead forge (i) a type-8 entry with tag 0x1b whose parent is the base texture, expected: object refused, `texwhy[c_type]`, `linear_unsupported` +1, the draw skipped
   (`desc_unbound`), no pixel output; and (ii) a type-2 entry with a v2 description (tag 0x39) whose bytes +0x23..+0x26 carry the swizzle, expected: swizzle ignored, identity output, i.e. a real DIFFERENCE for rows 1-7 where the swizzle is not the identity, reported as a known difference with the lagfx field named. Both outcomes are measurable on lavapipe now and make the table state "refused" / "ignored" by measurement.
   Caveats: (i) the view record layout is read from Henge's decoder only and has never been seen in guest data [not checked], so a forged record proves only that lagfx refuses THAT layout; (ii) the v2 description size gate (28 bytes) must be enlarged by the test to 0x27 so that the bytes exist at all.
C. Not possible without `src/` (needs the feature): a passing comparison of rows 1-7 (a swizzle on an RGBA8 / R8 texture that is not the A8 one), because no existing product input carries it. Rows 1-7 can only be compared after a decoder exists.

## 7. Candidate design (NOT implemented, nothing in `src/` changed; for review)

1. Measure first (cheap, no behaviour change): a counter or one bounded log line per refused type-8 entry carrying the payload tag (7 / 8 / 0x1b / 0x15 / 0x38 / other) and, for 7 / 8 / 0x1b, the raw 40 bytes of the record. A device run then answers "does the guest send views at all" with data. [not done]
2. A view object: a new object kind holding `{parent ref, parent generation, format, type, base mip, levels, base slice, slices, swizzle[4]}` built at `obj_make` for tags 7 / 8 / 0x1b (size check, range check against the parent, as `lagfx_a64_res_make_sub_view` already does), no new image: the sampled view aliases the parent (like the helper). Extend the helper's input by an optional format and a `VkComponentMapping`.
   Metal swizzle -> Vulkan: 0 ZERO, 1 ONE, 2 R, 3 G, 4 B, 5 A; apply Henge's rule for an all-zero or > 5 field (identity). Composition with the A8 mapping: the view swizzle acts on the A8 result (0,0,0,R), i.e. each selector s maps through the parent's mapping [inferred from Metal semantics; not checked on Apple].
3. Per-texture swizzle (+0x23): read and apply to the texture's own sampled views; identity for render targets (Henge does the same).
4. Pixel-format views: needs `VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT` (and `VkImageFormatListCreateInfo` where available) at image creation, only for guest textures whose usage says a format view may be made [the guest usage bit for this was not checked], only for format pairs in one Vulkan compatibility class (RGBA8 / BGRA8 / their sRGB twins are 32-bit class), with the creation answered by `vkGetPhysicalDeviceImageFormatProperties2` first (as the `st_surr` path does), otherwise refuse and count. Cost: MUTABLE_FORMAT can disable compression / fast paths on some GPUs [not checked on Adreno / Mali].
5. Border colour: a non-identity swizzle with a border-colour sampler is the case where Vulkan leaves the result driver-dependent; the border probe (`docs/android-sampling-probe-2026-12.md`) is the data source for whether `VK_EXT_border_color_swizzle` is needed. Out of scope here.
6. Verification path once built: the 20 cases become comparable (A vs L under the manifest tolerance, sample documented / read observed); the forged-record probe of section 6B turns into the regression test of the decoder (record accepted instead of refused).
Order proposed: 1 (measure), then B-probe in the test (documents the status), then 2 only if a device run shows view records.

## 8. Not done, not checked

* [not checked] Any capture, dump or device log (none on this host); the counters `c_type` / `linear_unsupported` in runs after R1 / R2; whether a real guest ever sends tag 7 / 8 / 0x1b or a non-zero v2 description swizzle.
* [not checked] That the guest serialises `makeTextureView(..., swizzle:)` as tag 0x1b (only Henge's decoder is the source). The Henge record layout was not compared with any guest bytes.
* [not checked] The guest `usage` bit for pixel-format views and how lagfx's image usage derivation (`format_caps.c`) treats it.
* [not checked] The read() / gather / write behaviour of a swizzled view on Apple beyond the fixture's observed read values.
* Nothing was compiled or run for this audit except one `python3 -I` read of the committed fixture bytes (section 5).
