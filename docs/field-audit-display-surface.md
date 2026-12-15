# Display / Surface command group: field-level audit

Scope: ARM64 vmapple path (the Y700 / S26 runs): display ops 0x01 / 0x02 / 0x08, the shell's surface descriptor, type-11 mapped textures, the guest write-back of the finished image, VBL. The x86 / legacy display channel (`lagfx_display_t`, ops 0x10..0x1e) is covered where it shares a field.
Method: source reading plus host tests on lavapipe (`tests/arm64-display-surface-fields-unit.c`, `tests/vbl-online-tick-unit.c`). Format of the other `field-audit-*.md` files.

Labels: **[S]** read in this repository's source at e17bd10; **[API]** documented Metal / Vulkan behaviour (stated, not re-verified here); **INFER** not provable from this repository; **[H]** reproduced on the host (lavapipe or CPU).
**No Metal oracle exists. "Passes" below means "equals the model written in the test"; nothing here claims Metal equivalence.** Henge (`devices/pvg_lite.c`, `pvg_half.h`, `pvg_lagfx.c`) is not in this repository and was not read; statements about it come from comments in this repository and are INFER.

## 1. Display ops 0x01 / 0x02 / 0x08 (channel_compute_dispatcher.c:139-160, arm64_resources.c `lagfx_a64_display_count`)

| Field | Where parsed | Used for | Status |
|---|---|---|---|
| op number 0x01 (set page), 0x02 (ack) | `display_count`: only `op_setpage++` / `op_ack++` | counters | payload of 0x01 / 0x02 is **not parsed at all** by the library; the shell gets the raw command [S] |
| header word `arg_count_8b` (barrier slots) | `skip = arg * 8` in `display_count`, `lagfx_dd_note_cmd`, `lagfx_gd_desc_parse` | start of the arguments | honoured [S]; [H] one slot: mapping read 8 bytes later (test D) |
| swap payload length | `payload_size < skip + 40` | `swap_short++`, return, **the command is still forwarded** | [S], [H] (existing `arm64-mapped-unit` 3d2) |
| swap word 0 (port / display index) | not by `display_count`; `gamma_diag.c` reads it as `port` (layout INFER) | diagnostics only | ignored by every decision |
| swap word 1 | `gamma_diag.c` `w1`, logged on change | none | unknown meaning |
| swap words 2..3: **mapping id (u64)** | `display_count` at `payload + skip + 8` | `display_note` / `display_info`: the newest surface with that id (`for (i = nms; i--;)`); id > 32 bit: not resolved | the ONLY swap field the library acts on [S]; [H] arbitrary other words do not change anything (test D) |
| swap words 4..9 (gamma table offset / length / count / checksum, INFER layout of `gamma_diag.h`) | `gamma_diag.c` | read-only diagnostics (table probes, logs) | no visible effect; `docs/g7-gamma-select.md` |
| width / height / crop / scale / pitch / pixel format / x,y | **no such field is parsed from op 8** | n/a | The library knows no such field in the swap payload. Whether the guest sends any is **unknown**; the whole command is forwarded byte for byte to `display_command(chan, cmd, len)` (checked [H], test D: header + 40 payload bytes identical) and the shell decides what is shown. |
| write-back trigger | `lagfx_a64_res_display_swap` runs BEFORE the shell sees the command (`=swap` mode pays every OWED surface, not only the named one: [H] test D) | | [S] |
| stamp / interrupt | drain loop after the handler | | unchanged |

Channel: the case labels 0x01 / 0x02 / 0x08 are reached on whatever channel the drain runs (`ch=` is only passed to the shell). `lagfx_dd_note_cmd` and the gamma probe act on channel 4 only.

## 2. Surface descriptor (shell-supplied via `get_surface_desc`; `surface_writeback.c` `decode_impl`)

Layout [S] (comment cites Henge `decode_surface`, INFER): +0 u32 page-list (bit0 present, `(v & ~1) << 12` = GPA), +4 fourcc, +0x18 u64 alloc, +0x20 u64 width, +0x28 u64 height, +0x30 u64 row bytes, +0x60 u32 first-page byte offset; at least 0x64 bytes (`LAGFX_SURF_DESC_BYTES`; the public header's comment says 0x70: a comment mismatch, the code accepts 0x64).

| Field | Checked | Used | [H] test (non-default) |
|---|---|---|---|
| fourcc | `BGRA` -> bpp 4, `RGhA` -> bpp 8 (`decode_any`), `422f` planes separately; **anything else refused**, logged once per distinct (fourcc, size, row, alloc) | image format (below), bpp | existing refusal tests |
| width, height | 1..8192 | image extent = **surface** size; write-back / upload moved as `w x h` tight | 101x37, 77x45, 64x48, 40x72 (non-square, odd) |
| row bytes | `>= width * bpp`, `<= 0x10000` | `first + y * row` per row | 456 (> 404), 656 (> 616), 288, 200, 232: padding bytes between rows, before `first` and after the last row stay untouched [H] |
| first-page byte offset | none beyond the page bound | start of pixel (0,0) in the page run | 0x2a44, 0x1004, 0x100, 0x24, 0x3c; a row (BGRA) and a pixel (RGhA, odd 4-byte first) straddle a 16 KiB boundary [H] |
| alloc | `<= 64 MiB`; `npages = ceil((alloc + first) / 16 KiB) <= 4096`; last pixel inside `npages * 16 KiB` | page-list length | alloc is not compared with `row * height` (a descriptor whose alloc is smaller than the pixels but whose rounded page count still covers them is accepted: harmless) |
| page list | each entry bit0 = present | missing page: bytes skipped + counted (`mapped_pages_skipped`); unreadable list: the transfer fails | existing tests |
| descriptor size / re-read | descriptor is requested again at every pull, copy and swap scan | identity (`id_pl/alloc/first/np/row/list-hash`) detects a re-map | existing tests (remap) |

Pages of one test surface are in reverse pfn order, so a "contiguous pages" assumption would fail.

## 3. Type-11 mapped texture object (`mapped_make`, arm64_resources.c:1505)

Wire: `{u64 mapping, u32 tag, u32 size, u32 ref, description}`.

| Field | Parsed | Used / only compared / ignored | Test |
|---|---|---|---|
| mapping id (u64) | yes; > 32 bit refused (site 4) | key for `get_surface_desc` and for the one-image-per-surface registry | existing + D |
| tag | yes (0x39 = v2 description, else v1) | selects where the format u16 lives (v2 +1, v1 +2) | existing (0x34, 0x39, 0x2f) |
| size | yes; `< 24` refused (site 3) | read length (<= 84) | |
| ref (+16) | **no** | ignored | |
| description: Metal pixel format u16 | yes | 81 -> `B8G8R8A8_SRGB`; 10 / 1 -> Y plane, 30 -> CbCr plane of a `422f` surface; 541 special case; else only logged (`mtl_fmt`) | F: 80 vs 81 [H] (clear 0.2 -> 51 vs the sRGB encoding, +-1 tolerance for the driver) |
| description: type, usage, **width, height**, depth, mips, samples, array length, options | **not parsed** (only logged in the 541 case) | **ignored**. The image is the SURFACE's size, 1 mip, 1 layer, 2D, single sample, colour attachment + sampled (+ transfer) always | E [H]: description 32x16 / 200x200 over a 64x48 surface -> image 64x48, the last surface pixel is written, both refs share one image. **INFER**: in Metal a texture made over an IOSurface may be smaller than the surface (then it covers its top-left rectangle); this library never does that. Whether a real guest sends such a description is unknown. |
| pixel format vs fourcc | **not compared** | BGRA surface always becomes B8G8R8A8 (UNORM, or SRGB for 81); `RGhA` always R16G16B16A16_SFLOAT whatever the description's format says | not tested (a mismatch is not a case the library can detect) |

Image sharing: `m->ms[]` is keyed by (mapping, width, height, fourcc, plane): the same id at another size is a **second** image; lookups by id (swap, `display_info`) take the newest.

## 4. Resolution change / re-mapping

- New ref (new table entry) over a re-made mapping id at another size: a new image of the new size, written at the new geometry, the old surface's pages are not touched, `display_info(id)` reports the new size [H] (test C).
- **Same ref, same table entry, payload unchanged, surface re-made at another size** [S+H, observed]: `obj_resolve` returns the cached object because the 12-byte entry (the payload ADDRESS) is equal. For buffers the header is re-read once per exec (`payload_repoints`); a type-11 payload is never re-read. The old image (101x37) keeps being rendered; its write-back is refused (`mapped_unsupported`, sites 1 / 2: "the guest re-made the surface with another size"), nothing reaches the new pages (test C `INFO`). Whether this is wrong depends on whether a guest ever re-points a live mapped texture without a new entry: **unknown**; in Metal the texture object would also keep its original surface (INFER). Not changed.
- Same size, other pages / pitch / first offset: existing `arm64-mapped-unit` 3e (identity change, write-back dropped / adopted).

## 5. Rendering geometry on a mapped target (field relevant to "shrunk to the top left")

Render extent = image extent = surface extent [S]. Viewport / scissor: unset = the whole target; set = as recorded (`lagfx_vk_region_to_vk`, no scale, no offset) [S, `docs/top-left-surface-review-2026-12.md`].
[H] test A (101x37 BGRA, default AND legacy render pass): triangle with the guest's NDC vertices, expected per pixel from an analytic model in Metal conventions (clip +y up, origin top-left):
- viewport unset: every pixel outside a 1.25 px band around the edges equals the model (about 1277 inside, 1967 outside); padding intact;
- explicit full viewport: same;
- sub-rectangle viewport (20,6,60,25) (crop + offset): same model with that rectangle.
So at these sizes nothing in the host path shrinks, offsets or flips the picture. The same on RGhA 77x45 (exact binary16 words) and for A/B surfaces of different size (D). This does **not** explain the Y700 symptom; it only removes the viewport-unset / pitch / first-offset / page-straddle hypotheses at the sizes tested (not 1920x1080, not Adreno).

## 6. Write-back of the final image to the guest surface

- Library path (ARM64): **raw copy** image -> staging -> guest pages row by row (`lagfx_guest_surface_xfer_rows`): BGRA bytes as they are, `RGhA` as raw binary16 words, no conversion, no gamma, no clamp [S]. [H] exact for both (tests A, B, D; existing 65536-pattern round trip).
- `lagfx_rgha_to_bgra8` (pixel_convert.c): **no caller in `src/`** (only `tests/pixel-convert-unit.c`, `tests/readback-4k-unit.c`). The half -> 8 bit conversion that the screen shows is done by the shell (Henge `pvg_half.h`, INFER, not read). [H] on the written-back pages of test B with a padded source (poisoned with NaN halves) and a padded destination: equals an independent model (`floor(clamp(v,0,1) * 255 + 0.5)`, NaN / negative -> 0, >= 1 -> 255), clear 0.25 / 0.5 / 0.75 / 1 -> 64 / 128 / 191 / 255, destination padding untouched. This verifies the helper, not the shell's converter.
- Legacy path `lagfx_display_write_guest_surface` -> `lagfx_vk_render_target_to_guest_surface`: BGRA / RGBA8 render targets only (RGBA16F: `LAGFX_ERR_INVALID_ARG`), size mismatch = top-left overlap **without scaling** (a warning is logged). Not wired into the ARM64 forwarding (header comment); existing `arm64-surface-writeback-unit` covers smaller / larger sources.
- `=swap` / immediate / idle-present / G1 / dirty-row: unchanged, existing tests.

## 7. VBL / display events / counters

- ARM64: the library has **no** VBL, shared-state page or vblank counter. Op 0x01 (set page) and 0x02 (ack) are counted and forwarded; the shell owns them [S]. `diag2.disp`: `op_setpage, op_ack, op_swap, swap_short, surface_resolved, surface_unresolved, gpu_content, written_back, gpu_unwritten, handed_to_shell, not_handed` (existing tests move each separately).
- x86 / legacy only: `lagfx_timer_tick_vblank` raises the online event (pending bit `ss[+0x100] = 4`, interrupt vector 0) once when `ss[+0x104] == 0xC`. `lagfx_ops_display_tick_vblank` / `vblank_counter` in `ops_display.h` are **declared but not implemented** (no `ops_display.c`); nothing counts frames.
- [H] `tests/vbl-online-tick-unit.c`: no enable word -> nothing; 0xC -> one raise, bit 4, second tick silent; value 0x4 never raises; two displays in one tick -> both pending bits, ONE interrupt; unreadable page -> no state change.
- **Observed, not fixed:** if the pending-bit write fails on the tick that sees 0xC, `display_ss_enabled` is set anyway (`timer.c:122`), so the event is never retried (second tick with a working write: no raise, pending stays 0). x86 / legacy path only; the ARM64 path never installs a shared-state page. A fix (set the bit only on success) would warn on every tick if the write fails permanently; left for a decision.
- Legacy scanout geometry: `lagfx_display_scanout_size` uses `modes[0]` only and falls back to 1920x1080 when a side is 0 or > 4096 (pinned by `display-shared-state-size-unit`): a larger mode is silently not honoured.

## 8. Results

| Check | Result |
|---|---|
| A, B, C, D, E, F, H of `arm64-display-surface-fields-unit` | all pass, default and `LAGFX_VK_FORCE_LEGACY_RENDERPASS=1` (validation layer on, 0 messages) |
| mutation (row stride -> `w * bpp` in `xfer_rows`) | test fails (A: 1336 / 1336 / 1053 bad pixels, 1664 padding bytes; B, C, H fail too), reverted |
| host-reproducible defect in the display / surface geometry fields | **none found** |
| `vbl-online-tick-unit` | pass; the failed-write retry is observed and printed (INFO), not asserted |
| first run of the new tests failed: a test bug (an 8-byte pixel read through one page pointer across a page boundary), fixed in the test; not a library result |

## 9. Not supported / not tested / unresolved

- Not tested: 1920x1080 / 4K sizes (existing `surface-4k-unit` covers sizes only), Adreno / Turnip, a real guest, Henge's converter and presentation, Metal behaviour of any kind.
- Not verifiable here: which fields a real op-8 payload carries beyond the mapping id; whether a real guest sends description sizes smaller than the surface, re-points a live mapped texture without a new entry, or uses a description format different from the surface's fourcc.
- The black L-shaped corner, the white rectangle and the black screen: **not reproduced and not explained** by any field audited here (see `docs/corner-artifact-analysis-2026-12.md`, `docs/top-left-surface-review-2026-12.md`).
- Next (evidence-driven, not done): log the description width / height / usage of every type-11 object next to the surface's size (one line per distinct combination, the data `ms_541_note` already decodes for 541 only); log op-8 words 0, 1 and 4..9 raw once per distinct value; a device run with `LAGFX_ARM64_MAPPED_WRITEBACK=swap` as in `g7-surface-publish-status.md`.

## 10. Addendum: Y700 run 20261215-081320 (see docs/y700-0813-mapped-view-and-adreno13.md)

Real device data for the open question of section 3 / 9 ("whether a real guest sends description sizes smaller than the surface"): YES. Five ShaderWrite mappings with Metal format 123 (RGBA32Uint, INFER) 960x2160 (and 128x512) over 3840x2160 (512x512) BGRA surfaces, i.e. a 16-byte texel = 4 BGRA pixels; they are written by compute segments and sampled as BGRA8 (format 80) by render passes. The image is still the surface's size and format (unchanged for render / sampling). A compute STORAGE binding of such an object is now refused (`skip_mapped_view`), because a store at texel (x, y) cannot land on pixels 4x..4x+3 of row y in a BGRA8 image; the 16-byte-texel view itself is not implemented.
