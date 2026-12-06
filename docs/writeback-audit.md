# Write-back audit (LAGFX_WB_AUDIT): why 4-5 GB per 10 s?

Scope: the GPU -> guest copies of the ARM64 exec path (`ms_finish_down` for mapped display surfaces, `guest_download` for buffer / linear / task-texture objects).
Code: `src/protocol/wb_audit.{h,c}`, call sites in `src/protocol/arm64_resources.c`, snapshot block in `include/libapplegfx-vulkan.h` (version 2), `lagfx_device_wb_audit_json`.
Everything below is from reading the code and from the lavapipe harness (`tests/wb-audit-unit.c`). Nothing here ran on a device.

## 0. Rules

* **The audit is evidence only.** It never skips, delays, merges or narrows a copy. A copy whose content equals the previous copy of the same resource is STILL made: the guest CPU may have
  changed the pages in between (an unannounced write, see writeback-dirty-region.md 4.4), a second view / alias may exist, and the host cannot observe a guest read. `tests/wb-audit-unit.c`
  (`test_audit_is_evidence_only`) checks that guest bytes, copy counts, bands and fallbacks are identical with the audit on and off, and that three identical Clear execs still make three copies.
* Default OFF. The always-on part is a handful of relaxed counters and a fixed 32-entry table (no allocation). Hashing, per-row hash arrays (allocated lazily, once per audited resource) and the
  `g7-wb-audit:` line exist only with `LAGFX_WB_AUDIT=1`.
* The audit's own cost is reported separately from the copy cost: `wb_audit_hash_ns` (hashing) and `wb_audit_book_ns` (everything else in the audit call). `wb_ns` (phase F_WB) INCLUDES the audit
  while it is on, so the real copy cost is `wb_ns - hash_ns - book_ns`.
* Not in `g7_perf.csv`: the 191-column schema is untouched. The detail goes through the bounded snapshot block, the `g7-wb-audit:` line, and `lagfx_device_wb_audit_json()` (a runner may write it as
  `g7_wb_audit.json` next to the perf files, tmp + rename; the library only formats it, Henge has no writer yet).

## 1. What is recorded

Per resource (key = kind, task, id, **generation**; kind 0 = mapped display surface used as colour attachment, 1 = buffer / linear download, 2 = task texture download; generation = creation count, so an id
re-used after its surface was freed or re-made is a different entry):

| field | meaning |
|---|---|
| copies, bytes, full_bytes | completed copies into guest memory, bytes actually moved (present pages), bytes a whole-surface copy moves |
| dirty_rows, last_y0 / last_y1 | rows the dirty tracking knew to be written (whole height when it could not tell); range of the last copy. The tracking is maintained in every `LAGFX_WB_DIRTY` mode |
| full_fallbacks | copies where the tracking could not bound the written rows (baseline, remap, failed write-back, undo, unbounded writer, nothing tracked) |
| cause_copies / cause_bytes[9] | by primary cause (below) |
| no_swap_between | copies with no display swap since the previous copy of the same resource |
| hashed / identical / identical_bytes / rows_total / rows_changed / hash_ns / hashed_bytes | AUDIT ONLY: whole-content equality with the previous copy, rows that differ from the previous copy, time hashing |
| list_pages / list_runs / list_max_run | AUDIT ONLY, mapped surfaces: layout of the guest page list (runs of consecutive guest-physical 16 KiB pages) |

Global: execs begun, execs with at least one copy, copies per exec histogram (0..6, 7+), copies made by an exec's own finish vs by a synchronize / swap pay-out, table evictions, fallbacks.
Execs per second = the caller's delta of `wb_exec_n` over its own clock (the library reads no clock for this; the periodic line uses one only with the audit on).

Causes (primary = priority pick of everything that touched the surface since its previous copy: resolve > compute > blit > fb_clear > fb_draw > other_target > upload_rt > no_writer):
`fb_draw` (Load pass, rows from scissors), `fb_clear` (Clear / DontCare), `blit_dst`, `compute` (storage view / listed written), `resolve`, `other_target` (unbounded attachment path), `upload_rt` (the guest
uploaded the surface, flag 1, and it went straight back with no GPU writer), `no_writer`, `buffer` (not a mapped surface: compute buffer / linear / task texture download). "Drain" in the sense of
"which copy loop" is the exec finish vs sync / swap split above.

NOT observable, hence not counted: whether the guest READ the copied pages between two copies (no read notification for guest RAM). The proxy is `no_swap_between`. Whether guest CPU wrote the pages in
between is also unobservable except through the flag-1 pull (`upload_rt`).

## 2. Reading the answer to "why 4-5 GB / 10 s"

With one 16.6 MB surface per exec, 4.5 GB / 10 s is about 270 copies / 10 s = 27 execs/s each copying the whole surface. The audit separates the candidates:

1. `wb_copies_per_exec_hist` / copies / execs: is it one copy per exec, or several resources / several copies per exec?
2. `wb_cause_*` and the top table: which resource and which cause (a Clear / DontCare compositing pass cannot be banded; a Load pass with small scissors can; a compute / blit write is a fallback today).
3. `identical` (audit): copies whose content equals the previous copy of that resource: pure redundancy candidates. `rows_changed / rows_total`: how many rows really differ between consecutive copies
   (an upper bound on what a perfect dirty-row copy would need; compare with the `LAGFX_WB_DIRTY=2` prediction).
4. `no_swap_between`: copies superseded before any display swap.

These counters answer "what is copied", not "is it safe to copy less": see section 0.

## 3. Host numbers (lavapipe, a shared 2-vCPU host with load average 8; indicative only, NOT device data)

Command: `/tmp/x7/tests/wb-audit-unit --audit-bench` (1920x1080 RGhA mapped surface, immediate write-back, 24 execs, Load pass with a 32-row scissor, 3 repetitions each).

* Standalone hash of one 16,588,800-byte surface: 14-16 ms (about 1.1 GB/s) under load, 5 ms (3.3 GB/s) on a quiet run; a plain `memcpy` of the same size 3.4-8 ms.
* In the bench (quiet-ish repetitions): audit OFF f_wb 41-91 ms per 24 copies (1.7-3.8 ms per copy, real copy cost); audit ON f_wb 214-240 ms, of which hashing 146-151 ms (about 6.1-6.3 ms per
  copy, 2.6-2.7 GB/s) and bookkeeping 0.008-0.013 ms in total (the table is negligible); real copy 66-93 ms. So the audit costs about 3x the copy it observes on the host: acceptable for a diagnosis
  run, not for normal operation.
* Wall time of the loop: OFF 171-270 ms, ON 339-402 ms for 24 execs.
* Content: in this synthetic loop 718 of 24,840 rows (2.9 %) changed between consecutive copies and 0 of 24 copies were identical, which is what a 32-row scissor over a 1080-row surface should give.

Disk / memory: the per-row hash array is 8 bytes x height per audited resource (8.6 KB for 1080 rows), at most 32 resources.
