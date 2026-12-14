# Design (implemented, verified on lavapipe): size-capped dump of the final composite draw's vertex / uniform buffers

Status: IMPLEMENTED (src/protocol/arm64_capture.c, test tests/final-dump-unit.c). Default OFF. Host evidence only; nothing here is a statement about a device.

Implementation notes (differences / limits of the first version):
* The swap side is `lagfx_a64_cap_final_swap(p, mapping_id)` (arm64_capture.h), called from `lagfx_a64_display_count` (arm64_resources.c, op 0x08) right after `mapping_id` is parsed. Verified through the REAL op 0x08 (see "Verified through the real swap" below), not only by a direct call.
* Why the old selector selected nothing in /tmp/q1: composite_decide needs a render target of a dependency size (default 800x600 / 1600x1200) before a 1920x1080 pass; the run had none (`dependency_targets_seen=0`), so every 1920x1080 pass counted as `dropped_no_dependency`. Test: test_composite_default_dependency_sizes (tests/arm64-capture-unit.c).
* Candidate = a pass with an attachment whose mirror object has `mapping != 0`. Needs only LAGFX_ARM64_DUMP_FINAL=1 (+ EXEC, DUMP, dump dir), not DUMP_DATA; with FINAL on, a mapped pass is taken by the final dump instead of the ordinary capture. No pre/post/texture snapshot is ever taken for it; image binds are listed (cap_bind img=0), not captured.
* Per buffer object one window [lowest bound offset aligned to 16, + BUF_MAX); binds of the same object beyond it are cut (trunc). The fragment function name is not in the cap_draw record (pipe_ref / pipe_hash / fs_spv are).
* A swap that arrives before its exec was written stays pending (one slot) and resolves when the entry is pushed. Older entries of the same mapping are dropped at a hit; entries of other mappings stay.
* cap_final line + `final[ring_hits= no_match= budget_drop= trunc= written= older_draws_dropped= passes_seen= swaps=]` suffix on the g7-capture-window log line (only when the switch is on). Cap_pass ids of named passes (LAGFX_ARM64_DUMP_PASS) can be off when final passes are written between.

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

## Verified through the real swap (tests/final-dump-unit.c, lavapipe; host evidence only)

The swap is submitted as op 0x08 through the ring and `channel_compute_dispatcher_drain` (payload word 2 = mapping id), i.e. through `lagfx_a64_display_count`. What was checked:

* (a) a swap naming surface A dumps A's newest passes only (B's draws absent); a swap naming B dumps B only.
* (b) two surfaces used alternately (A B A B, swaps A then B, SWAPS=2): each swap writes the newest pass of its own mapping; the older pass of each surface is superseded and not written.
* (c) one surface over four swaps with FROM=1, SWAPS=2: swap 1 skipped, swaps 2 and 3 written (each with the pass rendered before it), swap 4 over the cap; all four counted (`swaps=4 written=2`).
* (d) a `0x20` drop-task-cache (slot>>1 = task), a `0x38` re-definition of the task with another root and a direct change of the task's mirror root between the render exec and the swap: the ring entry is a private deep copy, the dump is complete and byte-equal to the guest bytes of the render exec. (`0x20 arg>>1`, `0x38` handling and the translator were not touched.)
* (e) switch unset: no `cap_final`, no `final[` counters, no `cap_*` files (only the `LAGFX_ARM64_DUMP` pipeline files), and the rendered surfaces (guest pages written back at the swap, `LAGFX_ARM64_MAPPED_WRITEBACK=swap`) are byte-identical to a run with the switch on, for both surfaces. The dump does not change rendering.
* (f) per-bind cap (`BUF_MAX=16`: 16 bytes, `trunc=1`, full length reported) and own byte budget (`TOTAL=16`: record written with `blob=0`, `budget_drop` counted). The 1 MiB hard ceiling is not reachable with the 16 KiB test buffer (unverified).
* (g) ring eviction (`RING=2`, passes A B B): the swap naming A writes nothing and counts `no_match=1`; the swap stays pending and a later pass of A resolves it (written).
* (h) buffer bytes: the snapshot is a GPU copy recorded in the exec's command buffer right after the render pass has ended (pass-end time, `lagfx_a64_cap_pass_close` after `target_end`), into private host memory, then deep-copied into the ring. Measured: (h1) the guest overwriting the vertex buffer after the exec and before the swap: pass A's dump holds the original bytes, the next exec's dump the new ones; (h2) a GPU write (Blit command 306 fill) after the pass in the same exec: A's dump holds the pass-time bytes, a pass recorded after the fill in the same exec shows the filled bytes (so the fill really happened, the comparison is not vacuous). No defect found. Limit: "pass end", not "draw time": a buffer that a draw of the SAME pass writes through a shader storage binding after an earlier draw read it would be seen in its final state. Not constructed in a test (no such shader in the harness), so unverified.

Defect found and fixed: the `final[...]` counters were only printed on the per-exec `g7-capture-window` line, so a swap that arrived after the last written exec (`swaps`, `no_match`, an unresolved pending swap) never showed. They are now also appended to `cap_end` and `g7-capture-end` (additive text).

Not covered: `LAGFX_CAPTURE_ASYNC=1` writer thread with the swap racing the worker (the ring and the pending slot are under `F_mu`, but no test drives both threads), device runs.

## NaN first-occurrence attribution (LAGFX_ARM64_NAN_ATTR=1, default off; src/protocol/arm64_nanattr.c, tests/nan-attr-unit.c)

Why: the `g7-gpu-image-fp` census (swap probe) counts NaN / Inf / >1 channels in the final image but cannot say which pass produced them. This switch only observes; it never clamps, replaces or re-orders anything (rendered float images are byte-identical with it on, NaN included: tested).

* Which passes: the colour target is RGBA16F or RGBA32F (other float formats are counted, not read: `skipped_format`; multisampled targets `skipped_msaa`) and the pass is "relevant": a target with a display mapping (`mapping != 0`), or a texture that a later pass of the same exec samples when that pass is relevant (closure from the last pass backwards), or a texture that an earlier frame showed to feed such a pass (learned table). A float pass that is not relevant is counted (`skipped_irrelevant`), not read. The copy itself is recorded for every float pass up to the per-exec bound, the relevance is decided when the exec finished.
* How: a copy of the target (tight rows, leading rows when larger than `LAGFX_ARM64_NAN_ATTR_MAX_BYTES`, default 64 MiB: no row sampling, a larger target is cut at its last complete row) recorded in the exec's command buffer after the pass, read after the fence with `half_census.h`. A float target that is loaded (Load / DontCare) without any earlier recorded write also gets a copy BEFORE the pass. Bounds: `_MAX` (copies per run, 512), `_BUDGET_MB` (2048), `_PER_EXEC` (16), `_MAX_BYTES`. A thrown-away exec (deferred / failed) is discarded by its hook.
* Producer to consumer: per texture (task, ref, generation) a table keeps: written, the pass that last wrote it, its last census state (clean / NaN / unknown), whether it feeds a display pass. Per pass the sampled textures (image binds of its executed draws) are kept.
* Log: the first 8 passes with NaN / Inf are logged (`g7-nan-first` for the first, `g7-nan-next` after) with pass number, target, pipeline ref / generation, fragment function name and SPIR-V hash, draw number range, load action (0 DontCare, 1 Load, 2 Clear), blend state, number of sampled inputs and how many already had NaN / were unchecked, the producer pass, counts and first NaN pixel. Kinds: `created_in_this_pass`, `propagated_from_input` (a sampled input was already NaN: producer pass given), `present_before_pass_uninitialised` (the "before" copy already held NaN: load without earlier write), `load_without_prior_write_unverified` (no before-copy could be taken), `created_by_nan_clear_colour`, `carried_by_load_from_earlier_write`. An input that was not read back counts as unchecked: such a pass is reported as created and `inputs_unchecked` says how many inputs were not known.
* Tested (lavapipe, default and `LAGFX_VK_FORCE_LEGACY_RENDERPASS=1`, validation layer messages 0): clean run logs nothing; 0/0 in pass 1 sampled by pass 2 (pass 1 created, pass 2 propagated with producer = pass 1); NaN only in the final display-mapped pass (created, the unrelated clean float pass not read); NaN present in a display-mapped target loaded with Load and with DontCare before any write (uninitialised); a cleared target loaded by the next pass is not reported; switch unset records nothing and the images are byte-identical; per-exec bound. The display mapping is simulated by setting the mirror object's `mapping` (the module reads nothing else); a real type-11 surface was not used in this test.
* Note: with the default colour DontCare handling `LAGFX_COLOR_DONTCARE_LOAD` unset, the guest's DontCare stays DONT_CARE in Vulkan; the module reports the guest's load action.
* Not verified: together with `LAGFX_ARM64_DUMP_DATA` capture on (the draw hook runs for capture-unselected draws too, but no test combines them), `LAGFX_CAPTURE_ASYNC=1`, any device run, RGBA32F targets (code path present, no test), targets larger than the byte cap.
