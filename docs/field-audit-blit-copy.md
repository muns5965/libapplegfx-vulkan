# Blit / Copy records (tags 300, 301, 302, 303, 306, 307, 319): field-level audit

Source of the layouts: the comments of `src/protocol/arm64_resources.c` (`blit_300_302`, `blit_301`, `blit_303`, `blit_306`, `blit_307`, `blit_319`), which cite Apple's host (`devices/pvg_metal.m blit()`) and
`pvg-vulkan-wire ops/blit.rs`; those two sources are NOT in this repository and were not read here, so every offset below is **[S] as the executor reads it**, not independently confirmed. Parsers: the functions
above plus `src/protocol/arm64_blit_glue.c` (plans) and `src/translate/blit_ops.c` (Vulkan recording). Test builders `c300 / c302 / c303` of `tests/arm64-exec-blit-unit.c` write the same offsets, so a
mistaken offset would be symmetric in executor and builder; the layouts are therefore only as good as the cited sources. Host evidence only (lavapipe + validation layer).

Columns as in `docs/field-audit-render-pass.md`: **Parsed**, **Kept** (lifetime beyond the record: none of these commands keeps state, the values live in the call), **Used by Vulkan**, **Key** (a blit records a command, there is
no pipeline or cache key; the only identity is the barrier planner's per-handle hazard list, which sees buffer / image handles only), **Test (non-default)**.

## 300 buffer -> texture (payload >= 0x58) and 302 texture -> buffer (payload >= 0x56)

| Field | 300 off | 302 off | Parsed | Used by Vulkan | Key | Test (non-default) | Note |
|---|---|---|---|---|---|---|---|
| buffer ref / texture ref | 0 / 4 | 4 / 0 | yes (`lagfx_a64_res_object`) | buffer + image of the copy | n/a | yes; swapped operands refused (`BW_KIND`) | unresolved ref: `BW_OBJ_A/B` |
| buffer offset | 8 | 0x38 | yes | `bufferOffset` | n/a | yes (0x100, 0x1000, 0x3000, 0x40) | misaligned (not a multiple of the texel / block size) refused as pitch; past the buffer refused |
| bytes per row | 0x10 | 0x40 | yes | `bufferRowLength` (texels = row / texel size) | n/a | yes (80, 96, 128, 160, 72) | 0, below `w * bpp`, not a texel multiple, > 2^31: refused (`BW_PITCH`) |
| bytes per image | 0x18 | 0x48 | yes | `bufferImageHeight` (rows = image / row) | n/a | yes for 3D (1440, 792) | only used when depth > 1 (`planes > 1`); **a value that is not a multiple of the row pitch is refused** (Vulkan counts rows): tested, refusal, not a wrong copy |
| size w / h / d | 0x20 / 0x28 / 0x30 | 0x20 / 0x28 / 0x30 | yes (u64) | `imageExtent` | n/a | yes (16x10x3 on 3D) | 0 or > 65536 refused (`BW_BOX`); depth > 1 on a 2D texture refused |
| origin x / y / z | 0x38 / 0x40 / 0x48 | 8 / 0x10 / 0x18 | yes | `imageOffset` | n/a | yes (8,4 / 0,2,1) | a z origin on a 2D texture refused |
| slice (u16) | 0x50 | 0x50 | yes | `baseArrayLayer` (`layerCount` 1) | n/a | **yes, new: 2D array slices 0..3** (`arm64-blit-fields-unit`) | out of range refused |
| level (u16) | 0x52 | 0x52 | yes | `mipLevel` | n/a | yes for 302 (existing), **300 new: levels 1, 2** | out of range refused |
| options (300: word at 0x54, record is 0x58 long; 302: the record is 0x56 long, so at most 2 bytes at 0x54) | 0x54 | 0x54 | **no** | no | n/a | colour texture with options 1: executed like 0 (new) | `MTLBlitOption` (depthFromDepthStencil, stencilFromDepthStencil, rowLinearPVRTC) **[API]**. Not parsed: a combined depth-stencil texture is refused (`BW_BOX`, glue comment: encoding unverified), single-aspect D16 / D32 / S8 are mapped without it, D24 is not mapped. The width of the 302 options field (need 0x56) is INFER |

## 303 texture -> texture (payload >= 0x58)

| Field | Off | Parsed | Used by Vulkan | Test (non-default) | Note |
|---|---|---|---|---|---|
| src / dst ref | 0 / 4 | yes | `vkCmdCopyImage` | yes; buffer as texture refused | both must be textures of the same image type (2D -> 3D refused: tested) |
| source origin | 8 / 0x10 / 0x18 | yes | `srcOffset` | yes | |
| size | 0x20 / 0x28 / 0x30 | yes | `extent` | yes | destination box = size at the destination origin |
| destination origin | 0x38 / 0x40 / 0x48 | yes | `dstOffset` | yes | |
| source slice / level | 0x50 / 0x52 | yes | `srcSubresource` | **new: slice 2, 3; level 1** | |
| destination slice / level | 0x54 / 0x56 | yes | `dstSubresource` | **new: slice 0, 1; level 2** | `slice_count` / `level_count` are fixed to 1 (the 304 / 318 forms are not executed) |
| (checks) | | | | overlap inside one image, multisample, depth-stencil mirror images (no TRANSFER_SRC usage), format mismatch / not copy-compatible: refused and counted | |

## 301, 306, 319, 307

| Tag | Layout | Parsed | Used by Vulkan | Test | Note |
|---|---|---|---|---|---|
| 301 copy buffer | src ref@0, dst ref@4, srcOffset u64@8, dstOffset u64@0x10, size u64@0x18 | yes | `vkCmdCopyBuffer` | yes; overlap in one buffer refused; ranges refused | |
| 306 fill (byte) | ref@0, location u64@4, length u64@12, value u8@20 (record 21 bytes) | yes | `vkCmdFillBuffer` for the 4-aligned middle, staging copy for edges | yes (heads, tails, every alignment); a refused fill records nothing | |
| 319 fill (32-bit pattern) | ref@0, location@4, length@12, pattern u32@20 (24 bytes) | yes | as 306 | yes (`arm64-blit-glue-equiv-unit`, inline in `arm64-exec-blit-unit`) | location must be a multiple of 4 |
| 307 generate mipmaps | ref@0 | yes | `lagfx_mipgen_record` | yes (`test_generate_mipmaps`) | `docs/blit-coverage.md` still lists 307 as "not executed": stale, the code executes it |

## Result

* **No wrong result reproduced.** The new `tests/arm64-blit-fields-unit.c` (expected bytes computed in the test, validation layer clean, a mutation that folds the level or the slice to 0 makes it fail: 4 and 8 failed checks)
  shows level and slice of 300 / 302 and the source / destination level and slice of 303 are honoured, a 3D copy with depth 3 from z = 1 with padded pitches is exact, and the options word does not change a colour copy.
* **Refusals (not wrong data):** image pitch that is not a multiple of the row pitch (no Vulkan form; INFER whether Metal allows it), combined depth-stencil, D24, multisample, coordinates / extents above 65536, overlap.
* **Not executed, no layout in the repository:** 304, 305, 312, 313, 318, 320, 321 (counted `blit_unsup_tag`, first payloads logged).
* **Unverified:** the offsets themselves (see the top), the options word, whether any guest sends a non-zero level / slice / depth with these commands.
