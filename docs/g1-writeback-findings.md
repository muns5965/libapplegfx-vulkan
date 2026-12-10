# G1 write-back duplicate copy: findings (no default change)

Roadmap item C-002 "G1 generation-duplicate copy removal". Result: no safe, host-testable default change exists; device counters are needed first.

## Where the duplicate copy is
`src/protocol/arm64_resources.c`, `ms_record_down` (~1119-1170), the `wm` branch:
- `ms->guest_stale` with an empty hull -> `WBD_STALE_NO_WRITE` (full image->staging copy, then full staging->guest in `ms_finish_down`).
- empty hull, not stale -> `WBD_CLEAN_SYNC` (full copy) unless `LAGFX_WB_DIRTY_SKIP_CLEAN=1`.
- default `LAGFX_WB_DIRTY=0` copies everything every time (no tracking at all).

## Why nothing is changed by default
- `clean_sync` full copy is a deliberate contract: `tests/arm64-mapped-unit.c` "synchronize" overwrites guest pages with a sentinel and expects the GPU image restored. Skipping it by default breaks that and `docs/writeback-dirty-region.md` 4.4 (guest CPU writes without flag 0x01).
- `stale_no_tracked_write` means the exec list said the GPU writes the surface but no hook tracked rows: skipping it is only safe if the tracking is complete, which only mode 2 (verify, `wbd_violations`) can show on real guest traffic. Host tests use lavapipe with synthetic writers, so they cannot prove that for macOS 14/15 command streams.
- The existing opt-ins already provide the reduction: mode 1 (bands) and `LAGFX_WB_DIRTY_SKIP_CLEAN=1`. Whether they are worth enabling by default is a device question.

## Device data needed (exact fields)
Run once with `LAGFX_WB_DIRTY=2` (verify) and once with `LAGFX_WB_DIRTY=1` plus `LAGFX_WB_READBENCH=1`, same scenario:
- `g7-gpu-sync` line: `wb_dirty=`, `bytes_down_full_equiv`, `bytes_down_actual`, `bytes_img_full_equiv`, `bytes_img_actual`, `wbd_bands`, `wbd_full`, `wbd_full_cover`, `wbd_skip_clean`, `wbd_violations`, `wbd_full_why=` (look at `stale_no_tracked_write`, `clean_sync` shares).
- `g7-wb-readbench:` lines (first 6 write-backs >= 1 MiB: staging->RAM vs RAM->RAM copy and hash ns).
- Decision rule: if `wbd_violations=0` over a long session and `stale_no_tracked_write + clean_sync` bytes dominate `wbd_full_why_bytes`, enabling mode 1 (+ SKIP_CLEAN) by default is justified; any violation means a missing hook must be found first.
- Also check byte equality of the visible result (same screen/hash) between mode 0 and mode 1.

## Safety tests still to write before any default change
untracked CPU write, aliasing surfaces, Ref reuse, GPU failure mid write-back, Vulkan device recreation (all listed in C-002).

## G1 product code: `LAGFX_WB_G1=1` (opt-in, default OFF)
`ms_record_down` / `g1_check` / `ms_finish_down` in `src/protocol/arm64_resources.c`. Independent of `LAGFX_WB_DIRTY` (0/1/2) and `LAGFX_WB_DIRTY_SKIP_CLEAN`; with the flag unset the code paths are unchanged.

What it does: after every successful whole-surface write-back it hashes the guest pages (`ms_pages_hash`, plane 0 only) and remembers hash, creation generation (`wgen`), `VkImage` and guest mapping identity. At the next write-back of the same surface the image -> staging and staging -> guest copies are NOT recorded when ALL hold, otherwise the unchanged full copy runs:
- baseline exists (`no_baseline`), plane 0 (`plane`);
- tracking says image == staging everywhere: not `dall`, empty dirty hull (`dirty_or_unknown`), not `guest_stale` (`stale_no_tracked_write`), no copy in flight (`copy_pending`);
- same surface generation, same `VkImage` (a Vulkan device / image re-create), same guest mapping identity and a readable descriptor with the same geometry (`identity_changed`, `descriptor_unreadable`);
- the guest pages hash to exactly what they held after the last write-back (`guest_changed`, `guest_hash_unreadable`): no guest CPU write, alias write or pull changed them, so the copy would write the same bytes.

Explicit synchronize contract: unchanged. A guest CPU write between two syncs changes the hash -> the full copy overwrites it as before (`arm64-mapped-unit` untouched). Only a sync that would have written bytes the guest already holds is skipped.

Counters in the `g7-gpu-sync` line: `g1=0|1 g1_skipped= g1_skipped_bytes= g1_fallback_reason=name:count,...` (`g1_skipped_bytes` = image -> staging + staging -> guest bytes avoided).

Remaining assumption (host cannot prove): a GPU write is tracked or flagged in the exec list (flag 2 -> `stale_no_tracked_write`); the same assumption `SKIP_CLEAN` makes. A window between the check at record time and finish is not re-hashed: a guest write in it is kept, not overwritten. Cost: one guest read of the surface per write-back (record-time hash) plus one after each real write-back; unmeasured on a device. Host proof: `tests/wb-g1-unit.c`. NOT verified on a device; performance gain unmeasured.
