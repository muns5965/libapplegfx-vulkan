# GPU -> guest write-back: what is copied today, and the dirty-row variant (LAGFX_WB_DIRTY)

Scope: type-11 "mapped" textures (guest display surfaces) of the ARM64 exec path, `src/protocol/arm64_resources.c`
(`msurf_t`, `ms_pull`, `ms_record_down`, `ms_finish_down`, `ms_owe`), `src/vulkan/surface_writeback.c`.
Motivation (device log, Adreno 730, 1920x1080 `RGhA` = 16,588,800 bytes per surface): `mapped_written_back=15592`,
`mapped_bytes_down=257.8 GB`, `mapped_pages_skipped=0`, `f_wb` 2.9-4.0 s per 10-76 s window inside the device-lock drain.

Everything below is from reading the code and from the lavapipe harness. Nothing here was run on a device.

## 1. What is copied today

### 1.1 image -> staging (`ms_record_down`, recorded into the exec's command buffer)

* One `vkCmdCopyImageToBuffer` of the WHOLE image: `imageExtent = {w, h, 1}`, mip 0, layer 0, `bufferOffset 0`, tight rows
  (`w * bpp` bytes, `bpp` 4 for BGRA, 8 for RGhA), layout GENERAL, between `barrier()` and `host_barrier()`.
  There is no sub-rectangle anywhere. Staging is a host-visible `VkBuffer` of `w * h * bpp` bytes, one per surface (`msurf_t.stage`, `stage_map`).
* Only for `host_valid` surfaces, once per write-back generation (`down_gen` / `down_pending`).
* An extra read-only copy of the same image is recorded when `LAGFX_GPU_READBACK=1` (`lagfx_rb_record`); unrelated to this document.

### 1.2 staging -> guest pages (`ms_finish_down`, after the fence)

* Re-reads the descriptor (`ms_desc`): unreadable -> `ms_owe` (owed again, bounded by `WB_RETRY_MAX`), size / format changed -> dropped (`mapped_unsupported` site 2).
* Remap check: page-list GPA, allocation, first offset, page count, row pitch and a hash of the page list must equal what the last pull recorded
  (`id_*`); otherwise `mapped_remapped++` and the write-back is DROPPED (`-1`).
* `lagfx_guest_surface_xfer(to_guest = true)` of all `h` rows: per row, per 16 KiB page chunk `shell->write_memory`; an absent page is skipped
  and counted (`pages_skipped`). Only `w * bpp` bytes of each row are written, the row padding is never touched.
* Success: `mapped_written_back++`, `mapped_bytes_down += bytes`, `guest_stale = false`, `owed = false`, `wb_retries = 0`.

### 1.3 When, in which mode

| trigger | what runs |
|---|---|
| resource flag 0x04 (`exec_finish`) | record at `lagfx_a64_res_end`, finish after the fence |
| resource flag 0x02 + `LAGFX_ARM64_MAPPED_WRITEBACK=1` (immediate) | same as flag 4: a copy after every exec that rendered into the surface |
| resource flag 0x02 + `LAGFX_ARM64_MAPPED_WRITEBACK=swap` | no copy; the surface is marked `owed`; `lagfx_a64_res_display_swap` (and the idle-present timer) records + finishes it with its own generation, possibly parked (`sw_cb`) and finished by a later poll |
| flag 0x02, no env | nothing: the surface stays `guest_stale` until a flag 4 / sync |
| `0x35` synchronize (`lagfx_a64_res_sync_to_guest`) | record + finish for the listed refs |
| any failed write-back (any mode) | `ms_owe`: owed again, paid by the next display command |

The measured `mapped_written_back` ~ one per exec means the immediate mode or flag 4 on (almost) every exec.

## 2. What is known about the rows a GPU exec wrote

| writer | information available at record time | used |
|---|---|---|
| render pass colour attachment, load action Load | render area is the whole attachment (`fw x fh`); every fragment passes the scissor of its draw (`lagfx_vk_region_to_vk`, always recorded with `vkCmdSetScissor` right before the draw) | YES: rows `[sc.y, sc.y + sc.h)` of each draw, hull per surface |
| colour attachment, load action Clear / DontCare | the whole render area is written (clear value, or undefined content that the store keeps) | whole surface |
| draw with a viewport Vulkan cannot express | scissor is empty, the draw is skipped | whole surface (conservative, rare) |
| storage-image view (compute kernel, fragment storage write, tile kernel) | grid size is known, the written texels are not | whole surface (any `lagfx_a64_res_storage_view`, even for reading) |
| `lagfx_a64_res_tex_written` (compute list) | none | whole surface |
| blit 300 buffer -> texture, 303 texture -> texture | the box (origin, size) IS known | whole surface today (see 7: easy refinement) |
| MSAA resolve copy into the texture, resolve attachment | whole image | whole surface |
| any other `target_begin` (resolve target, tile pass resume) | - | whole surface |
| resource flag 0x02 without any of the above | the guest says the GPU changes it, nothing was seen | full copy (`stale_no_tracked_write`) |

Not written by a GPU exec and therefore not tracked: guest CPU writes (the mirror cannot see them), depth / stencil (a different image).

## 3. Guest-coherence invariants (already present, relied upon)

* The guest CPU may write the same pages. It announces that with resource flag 0x01: `guest_stale = false, host_valid = false`, so the next
  `ms_pull` reads the pages (`lagfx_guest_surface_xfer(to_guest = false)`, rows -> staging) and records a staging -> image copy of the whole surface.
  A surface that is `guest_stale` (flag 0x02 seen, not yet written back) is NEVER pulled: GPU output beats a stale guest copy.
* `ms_pull` is the only guest -> image path. It sets `up_epoch`, the identity `id_*` (page list, allocation, first offset, pages, row, list hash)
  and clears `owed` ("the guest's newer pixels replace whatever the GPU owed").
* "owed": `ms->owed` marks a surface whose GPU image the guest has not got yet (swap mode, or a failed write-back). `ms_owe` sets it and counts retries.
* Generation counters: `m->epoch` (bumped per exec / sync: one pull and one down-copy per epoch), `down_gen` (the recording whose staging bytes are pending;
  `ms_finish_down` ignores a pending copy of another generation), `refused_gen`, `m->down_gen_seq`.
* Remap detection: only at the finish (identity compare above) and at the next pull. There is no guest write notification for the pages' contents.
* One exec at a time: a new exec / swap copy cannot start while one is pending (`m->pending`, `m->sw_fence`), so between a record and its finish nothing else touches the
  staging buffer or the image's tracked rows.

## 4. The dirty-row variant

Switch: `LAGFX_WB_DIRTY` (default unset = 0 = today's behaviour, exactly).

* `=1` band copies. `=2` verification: the band is computed, counters are filled with the projection, but the copies stay FULL, and the rows outside the band are checked
  (a CPU copy of the staging bytes before the exec's copy is compared with the staging bytes after it): a changed row outside the band bumps `wbd_violations` and logs `g7-wbdirty: VIOLATION`.
  Mode 2 is safe to run on a device: it moves the same bytes as mode 0 plus one memcpy of the surface per write-back.
* `LAGFX_WB_DIRTY_SKIP_CLEAN=1` (only with mode 1/2): a write-back of a surface that is neither dirty nor stale copies nothing instead of everything (see "clean_sync" below). Off by default.

### 4.1 State per mapped surface (`msurf_t`)

`dirty hull [dy0, dy1)` and a flag `dall` with the first reason. INVARIANT while `dall` is false: on every row outside the hull, STAGING == IMAGE (and
the guest pages hold those rows from the last pull / write-back). Marking:

* `ms_mark_rows` (draw scissor) widens the hull; `ms_mark_all(reason)` sets `dall`.
* The state is always maintained (cheap integer work); only `ms_record_down` / `ms_finish_down` consult it, and only with the switch on.

Reset points (`ms_baseline`: dall = false, hull empty):

* a successful `ms_pull`: staging, image and guest agree on every row;
* a successful write-back whose copy covered every row (a full copy), or whose rows covered the whole hull (a band copy: hull cleared; a larger hull that grew in between is kept).

`dall` is SET (so the next copy is a full one) by: surface creation (`baseline`), a remap seen at a finish or a size/format change (`remap`), any failed write-back /
unreadable descriptor / failed swap submit / cleared pending copy (`failed_writeback`), an undone exec (`undo`), and every writer in section 2 that cannot be bounded.

### 4.2 Decision at record time (`ms_record_down`)

1. `dall` -> full copy, reason = the first reason recorded.
2. hull empty and `guest_stale` (the list said the GPU writes it, nothing tracked) -> full copy (`stale_no_tracked_write`).
3. hull empty, not stale: full copy (`clean_sync`) unless `LAGFX_WB_DIRTY_SKIP_CLEAN=1`, then no row.
4. else rows `[dy0, dy1)`: `VkBufferImageCopy{bufferOffset = dy0 * w * bpp, imageOffset.y = dy0, extent = {w, dy1 - dy0, 1}}`. If that covers every row it is counted as `wbd_full_cover`.

At the finish: `lagfx_guest_surface_xfer_rows(..., y0, y1, to_guest)` writes the same rows (same chunking, absent pages skipped and counted as before). Descriptor read,
size / format check and remap check are unchanged and run for every write-back, including an empty band.

### 4.3 Why the staging bytes outside the band are valid

Staging is written only by (a) `ms_pull` (guest bytes; the same bytes are copied to the image in the same command buffer), (b) the image -> staging copy.
After either, staging == image on every row it covered. Every later GPU change of the image goes through a hook of section 2 that widens the hull or sets `dall`, and the
hull is only reset after a copy that covered it. A band copy therefore leaves staging == image everywhere (rows outside the band were equal before and the image did not change there).
Cases that break "equal" are exactly the ones that set `dall`: no baseline, failed / dropped write-back, remap, undone exec, unbounded writer.
The code in `ms_wb_verify` / `lagfx_rb_finish` (LAGFX_WB_VERIFY / LAGFX_GPU_READBACK) reads the whole staging buffer and stays valid for the same reason.

The one writer class the tracking cannot know about is "a GPU write that bypasses every hook" (a new code path that records into `o->img` directly). That is what mode 2 is for,
and what the tests' mutation / unseen-writer cases demonstrate.

### 4.4 Behavioural difference to document (not a bug of the band)

With mode 0 every write-back overwrites ALL rows of the guest pages with the GPU image. If the guest CPU changed rows without announcing it (no flag 0x01 on the next exec) and the image
is older, mode 0 destroys the guest's bytes; mode 1 keeps them for the rows outside the band. The result differs byte for byte in exactly that situation (test case 4 of
`tests/wb-dirty-unit.c`; also `tests/arm64-mapped-unit.c` section "synchronize" overwrites the guest pages with a sentinel and expects them restored, which is why `clean_sync` is a full copy by default). All other
cases are byte-identical (randomized test, below).

## 5. Counters (`g7-gpu-sync` line, appended fields)

`wb_dirty=<env> bytes_down_full_equiv bytes_down_actual bytes_img_full_equiv bytes_img_actual wbd_rows_full_equiv wbd_rows_actual wbd_bands wbd_full wbd_full_cover wbd_skip_clean wbd_violations wbd_full_why=name:n,...`

* `*_full_equiv`: what a whole-surface copy would have moved (`w*h*bpp` per write-back). `bytes_down_actual` = staging -> guest bytes actually moved (present pages only), `bytes_img_actual` = image -> staging bytes.
  With the switch off actual == equiv. In mode 2 the `*_actual` values are the PROJECTION of the band (`mapped_bytes_down` keeps counting the real, full copy).
* `wbd_bands`: copies narrower than the surface; `wbd_full`: full copies; `wbd_full_cover`: band that happened to cover all rows (part of `wbd_full`, not a fallback);
  `wbd_skip_clean`: empty band, no copy; `wbd_violations`: mode 2, rows changed outside the band.
* `wbd_full_why` (full copies only, per reason): `baseline, remap, failed_writeback, undo, stale_no_tracked_write, target_unbounded, load_not_load, storage_view, blit, resolve_copy, tex_written, viewport_unbounded, clean_sync`.

## 6. Tests (`tests/wb-dirty-unit.c`, registered in `tests/meson.build`, lavapipe + validation)

* 72 randomized sequences x 36 steps (BGRA and RGhA; flag-4 / immediate / swap write-back; with and without `SKIP_CLEAN`): render passes with random scissors / viewports / load actions / no draw,
  image copies marked as compute writes, blits (tag 300) into the surface, guest CPU writes (announced by the next exec), page-list remaps, syncs, display swaps, flagged execs without commands.
  The guest pages (both surfaces, padding included) must hash identically after EVERY step for `LAGFX_WB_DIRTY` 0, 1 and 2, and mode 2 must report 0 violations.
* Mutation: a band one row short (last row, then first row; `lagfx_a64_test_wbd_mutation`) must change the guest bytes in mode 1 (21 / 25 of 36 sequences) and be flagged by mode 2.
* Unseen writer (raw copy into rows 30..39 with only rows 0..3 tracked): mode 2 reports it, mode 1 loses the rows.
* Failed write-back and remap: next copy is full with the right reason, guest bytes equal mode 0.
* Documented difference (4.4).
* `wb-dirty-unit --bench`: 1080p RGhA harness numbers, not part of the test run.

Existing mapped-surface tests (`arm64-mapped-unit`, `arm64-mapped-541-unit`, `gpu-readback-unit`, `compute-surface-visibility-unit`) pass with the switch unset, and with `LAGFX_WB_DIRTY=1` and `=2`.

## 7. Savings: estimate vs measurement

Measured (lavapipe harness, 1920x1080 RGhA, 12 execs, immediate write-back; NOT device data, no timing): a Load pass whose draws scissor to 32 rows: 5.6 MB instead of 189.8 MB down
(3.0 % of the full copies, on both image -> staging and staging -> guest); top-half scissor: 94.9 MB (50 %); a Clear pass every exec: 189.8 MB (100 %, 12 full copies, reason `load_not_load`).

ESTIMATE for the device (unverified): the saving is the fraction of rows not touched per write-back. It is 0 for every exec whose pass clears or does not load the display surface (Clear / DontCare:
WindowServer's compositing passes may well do this), for compute- or blit-written surfaces, and for execs flagged 0x02 where no draw was recorded. So `f_wb` of 2.9-4.0 s per window can drop by up to the
non-full share and no more; whether that share is 10 % or 90 % cannot be known from the logs. The first device run should be `LAGFX_WB_DIRTY=2` (full copies, same cost as today plus one memcpy per write-back):
its `wbd_rows_actual / wbd_rows_full_equiv` and `wbd_full_why` give the real figure, and `wbd_violations` must be 0 before mode 1 is considered.

Refinements not done (each is a new writer to bound, so each needs a test): bound blits 300/303 by their box (rows `origin.y .. origin.y + size.h` when level 0 / slice 0); compute dispatch grids when the
kernel is known to write only its own tile; a Clear pass with a scissor is NOT boundable (the clear covers the render area).

## 8. Risks

* A GPU writer added later that records into `o->img` without a hook is invisible to mode 1 (rows silently stale in the guest). Mitigation: mode 2 + the unseen-writer test; default off.
* Unannounced guest CPU writes outside the band survive in mode 1 and are overwritten in mode 0 (4.4).
* Absent guest pages: rows are not rewritten later when a page appears without a page-list change (the full copy would have rewritten them every exec). A page-list change is a remap (dropped + `remap` reason).
* The draw hook relies on `lagfx_vk_region_to_vk` giving the scissor `vkCmdSetScissor` got; a future path that draws without `bind_for_draw` would be missed (mode 2 would show it).
* Tile-based GPUs: a LOAD / STORE pass is assumed to leave pixels outside the scissor unchanged, as Vulkan specifies. A DontCare load is treated as writing everything.

## 9. Audit and the invariant checks per writer kind (added with LAGFX_WB_AUDIT)

`docs/writeback-audit.md` documents the per-resource / per-cause audit (evidence only: it never elides a copy). `tests/wb-audit-unit.c` checks the invariant of this document for every writer kind
on the lavapipe harness (64x80 BGRA surface, flag-4 write-back, random guest bytes pulled first). For each case the guest pages after the exec are compared between `LAGFX_WB_DIRTY=0` and `=1` and `=2`
(mode 2 must also report 0 violations), EXCLUDING bytes whose content the Vulkan specification leaves undefined, stated per case:

| case | before this change | compared bytes | expected path |
|---|---|---|---|
| Clear | covered by the random sequences (op load 2) | every byte of both surfaces, padding included | full copy, reason `load_not_load` |
| DontCare | random sequences (load 0) compared whole pages, which is not spec-clean | surface A: only the triangle interior (rows 36-44, byte columns 96-159); padding, rows outside the pixel area and surface B ARE compared | full copy, `load_not_load` |
| Load | random sequences | every byte | band (rows 10..13) |
| Blit | random sequences (tag 300) | every byte | full copy, `blit` |
| Compute | random sequences (raw copy + `tex_written`) | every byte | full copy, `tex_written` |
| Resolve | NOT tested before | every byte | full copy (`target_unbounded` on this path; `resolve_copy` for the copy-resolve path) |
| alias (two views of one image) | NOT tested before | every byte (draw through view 1 with view 2 listed: band; compute write through view 2: fallback) | band / full copy `tex_written` |
| multiple attachments | NOT tested before | surface A every byte; surface B every byte except rows 10..13 (colour output 1 is not written by the fragment shader inside the draw's scissor: undefined) | band on both |

Fallback accounting is also asserted: `wbd_full_why[reason]` rises by exactly one (modes 1 and 2) and the audit's `full_fallbacks` rises by exactly one in EVERY mode (including mode 0), while the
band cases add none.

## 10. LAGFX_WB_DIRTY_DIFF=1 (opt-in, default off, only with LAGFX_WB_DIRTY=1)

Why: a Y700 run (20261211-001843-269) showed mode 1 saving 0%: 319 of 336 write-backs were render passes whose scissors together cover every row (wbd_full_cover), so the hull is the whole surface, yet only 13.4% of rows differed from the previous copy (g7_wb_audit: 29,369 of 218,895 rows). Scissor / viewport / load action are already used; a tighter hull would need vertex-shader bounds, which are not known cheaply.

What: the surface keeps a copy (wsh) of the bytes the last successful write-back left in the guest pages. A full staging -> guest copy compares staging with it row by row and writes only the row runs that differ (gaps of fewer than 8 rows are merged). It saves staging -> guest bytes only; image -> staging stays a full copy. Cost: one memcmp of the surface and one memcpy into wsh per write-back.

Valid only while nothing else touched the guest pages: dropped at a pull (guest CPU data), a remap, a failed write-back, an undo; never set from a copy that skipped an unmapped page; not combined with G1; mode 2 ignores it. Counters (g7-gpu-sync line): wbd_diff_copies, wbd_diff_rows_total, wbd_diff_rows_written, wbd_diff_bytes_saved.

Documented difference (as the band of 4.4): a guest CPU write the exec list did not announce, to a row whose GPU bytes did not change, survives; the full write-back would overwrite it.

Tests: tests/wb-dirty-unit.c section 2b (guest bytes identical to mode 0, rows really skipped, mutations 3 "last row of a run missing" and 4 "no invalidation after a pull" detected).
