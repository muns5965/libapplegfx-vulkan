# Design (not implemented): size-capped dump of the final composite draw's vertex / uniform buffers

Status: design only, no code. Default OFF. Host evidence only; nothing here is a statement about a device.

## Why the existing capture does not reach the draw

* `LAGFX_ARM64_DUMP_DATA=1` already records `cap_draw` / `cap_bind` lines and buffer blobs (limits in `src/protocol/arm64_capture.h`: `MAX_OBJ` 32 MiB per snapshot, `MAX_TOTAL` 128 MiB per run, `MAX_DRAWS` 256).
* Its "composite pass" selector (`composite_decide`, `arm64_capture.c`) takes a pass whose target is `LAGFX_ARM64_DUMP_COMPOSITE` (default 1920x1080) **only after** a target of a dependency size (`LAGFX_ARM64_DUMP_COMPOSITE_DEPS`, default 800x600,1600x1200) was rendered. In the run in /tmp/q1 the `g7-capture-composite` lines read `selected=0 dropped_no_dependency=1202 dependency_targets_seen=0` at the end: no pass of that run was selected, because the run's targets are other sizes (e.g. 960x540, 1224x804 in the `g7-draw-region` lines). So the final composite draw can currently be captured only by naming draw / pass numbers by hand (`..._DRAWS`, `..._PASSES`), which needs a first run to find them, and an image snapshot (15.8 MiB for 1920x1080 RGBA16F) is taken with every selected pass.

## Selection: by relation to the swap, not by size

The final composite is the pass that rendered the surface a display swap (op 0x08, `lagfx_a64_display_count`) then names. At pass begin the swap is not known, so:

1. Keep a bounded in-memory ring of the last `K` passes (default 4) for targets whose texture object has `ms->mapping != 0` (a display surface). Per pass keep only the small data below, never image snapshots.
2. At a swap whose `mapping_id` equals a ring entry's mapping, write the newest matching ring entry; drop the rest. A swap with no matching entry writes nothing and is counted.
3. Per swap written at most `LAGFX_ARM64_DUMP_FINAL_SWAPS` (default 1, counted from the first swap at or after `LAGFX_ARM64_DUMP_FINAL_FROM`, default 0); a run-wide cap stops it.

## What is kept per draw (the last `D` draws of the pass, default 8)

* `cap_draw`-compatible record: pipeline ref, fragment function name, vertex/index counts, first / instance, viewport / scissor as sent, blend state, colour format (the existing fields; the `cap_*` format is reused so `arm64_capture_replay` tools keep working: additive, no version bump).
* For each buffer bind of the vertex and fragment stages (`cap_bind kind=buffer`): the bytes of `[off, off + min(range, B))` with `B = LAGFX_ARM64_DUMP_FINAL_BUF_MAX` (default 64 KiB per bind, hard ceiling 1 MiB). `trunc=1` and the full `range` are written when cut. Vertex buffers are read at their bound offset; index buffers likewise (`min(index_count * size, B)`).
* No images, no samplers' textures, no storage buffers larger than `B`; sampled texture refs and their format / size are listed (no data), so a later targeted capture can fetch one.
* Identical blobs are written once (existing content hash).

## Budgets and failure behaviour

* Own budget, independent of the draw / focus / composite budgets: `LAGFX_ARM64_DUMP_FINAL_TOTAL` (default 4 MiB per run). Over budget: records are still written with `blob=0`, counted (`cap_final_budget_drop`).
* Held memory is bounded by `K * D * binds * B` (default 4 * 8 * ~8 * 64 KiB = 16 MiB worst case; the ring stores copies only for passes whose target is a display surface, so ordinary passes cost nothing). No new fallback: if a bind cannot be read (unmapped, gpu-dirty), the record says `skip=<reason>` as the existing `FAIL` mode does.
* Reading a buffer that the GPU owns uses the same snapshot path as the existing capture (a copy recorded in the exec's command buffer, read after its fence), so no extra sync point is added to normal runs: with `LAGFX_ARM64_DUMP_FINAL` unset **nothing** is recorded (the same property `DUMP_DATA` has). With `LAGFX_CAPTURE_ASYNC=1` the writer is the existing worker.

## Switches (all default off / unset)

`LAGFX_ARM64_DUMP_FINAL=1` (needs `LAGFX_ARM64_EXEC=1`, `LAGFX_ARM64_DUMP=1`, an open dump dir), `_FINAL_RING` (K), `_FINAL_DRAWS` (D), `_FINAL_BUF_MAX`, `_FINAL_TOTAL`, `_FINAL_SWAPS`, `_FINAL_FROM`.

## Log / index lines

`cap_final swap=<n> mapping=<id> pass=<n> draws=<n> bytes=<n> trunc=<n>` plus the usual `cap_draw` / `cap_bind`; the `g7-capture-window` line gains `final[ring_hits= no_match= budget_drop= trunc=]`.

## Tests to write with the implementation

Host (lavapipe): a two-pass command buffer rendering a mapped RGBA16F surface and an unrelated surface, then a swap naming the first; assert the dump holds only the first pass's last draws, vertex / uniform bytes equal the guest bytes up to the cap, `trunc` set for a bind above the cap, nothing written when the env is unset, nothing held beyond the ring.

## Open points

* "Mapped surface" is read from the mirror object's `ms->mapping`; a surface composited through an intermediate non-mapped target before the swap would need one more hop (the target's sampled refs, not known at pass start). Not designed here.
