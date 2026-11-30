# G7: how a finished guest surface reaches the host display (task #19) - design / status

Scope: ARM64 vmapple guest (`LAGFX_PROTO_ARM64_VMAPPLE`), library `lagfx_*` plus Henge's runner. Written offline from source (lagfx `research/g7-integration` 3cba2b8,
Henge `research/g7-integ-apk`); no device. Tags: **[S]** read in source, **[L]** stated in a Henge log/ledger entry (not re-verified here), **[U]** unknown.
Related: `docs/s8-compat-matrix.md` (row E), `docs/g7-4k-audit.md`, Henge `docs/research/green-frame-evidence.md`, `docs/integ7-henge-runbook.md` (T9).

## 1. The chain, stage by stage (what exists)

| # | Stage | Where | State |
|---|---|---|---|
| 1 | Guest encodes render work; the render target is a *mapped* (object type 11) texture whose mapping id names a guest display surface | `src/protocol/arm64_resources.c` (`ms` = mirror surface; descriptor from the shell: `get_surface_desc`, `include/libapplegfx-vulkan.h:150`; Henge `devices/pvg_lagfx.c` `cb_get_surface_desc`) | [S] implemented. Fourcc `BGRA` and `RGhA` (RGBA16F, the guest's main surface); other fourcc (e.g. `422f`) go through `planar422.c` with an ASSUMED layout |
| 2 | GPU draws into a device image (copy, not alias: `cb_map_memory` copies guest bytes in once, `devices/pvg_lagfx.c:100-106`) | `arm64_exec_run.c`, `render_pass.c` / dynamic rendering | [S] implemented; content correctness on device is the open problem (see 4) |
| 3 | "Ledger entry on publish" = the write-back: GPU image -> host-visible staging -> `shell.write_memory` into the guest's 16 KiB pages, row by row (`lagfx_guest_surface_xfer`, `src/vulkan/surface_writeback.c`) | `ms_record_down` / `ms_finish_down`; triggered by exec flag 4, by `lagfx_a64_res_sync_to_guest` (0x35/0x3e "synchronize"), by `LAGFX_ARM64_MAPPED_WRITEBACK=1` (after every exec that drew) or `=swap` (surface is *owed*, paid at the next display command: `lagfx_a64_res_display_swap`, `arm64_resources.c:1744`, called from `channel_compute_dispatcher.c:123` before the command is forwarded) | [S] implemented, host-tested at small sizes on lavapipe (`tests/arm64-mapped-unit.c` cases 3d/3e, `gpu-readback-unit.c`). [L] on device: `mapped_written_back=3507` (S8, ledger l.359), `written_back=223/223` (l.610) |
| 4 | Display op 8 (swap, mapping id at payload words 2..3) is counted (`lagfx_a64_display_count`, `arm64_resources.c:2329`; counters `g7-gpu-display: surface_resolved / gpu_content / written_back / gpu_unwritten`) and handed to the shell (`cb_display_command`, `devices/pvg_lagfx.c:134`) | `channel_compute_dispatcher.c:120-130` | [S] implemented; the library only *counts*, it never decides what is shown |
| 5 | Henge's decoder (`devices/pvg_lite.c` display ops 1/2/8) keeps `last_mapping`; `hv_vm_boot_display()` (`host/vm.c:472`) calls `hv_pvg_lite_live_surface_bgra()`, which under the device lock validates the descriptor (same caps as `surface_writeback.c:34`: w,h <= 8192, row <= 64 KiB, alloc <= 64 MiB, <= 4096 pages), copies the guest pages and converts `RGhA` -> BGRA (`pvg_half.h`, clamp to [0,1]) | Henge `devices/pvg_lite.c:359-600`, `host/vm.c:488-530` | [S] implemented; `BGRA`/`RGhA` only, any other fourcc is refused and logged (`log_refused`) |
| 6 | Frame goes to the shared-memory ring (`host/frame_shm.c`) and, once per `frame_line()`, to the full-resolution file `g7_frame.bin` (`host/g7_frame_file.h`, header `G7FRAME1`); Java reads it | `host/ui_runner_vm_clone.c:220-260` | [S] implemented, [L] `frames published 185, shm_errors 0` on the G4 device run (`docs/g4-real-device-baseline-2026-11-22.md`) |

So the publish path is *not missing*; it is a complete copy chain GPU image -> guest pages -> Henge copy -> shm -> file.

## 2. What is missing / unproven

1. **The GPU image itself is almost black [L]** (S8 and S26: `g7-gpu-image` nonblack 344-1326 px of 2,073,600, bbox 0..40; ledger l.389, 620, 657). The write-back is faithful (hash identical to the GPU read-back), so the publish chain is not the first wrong stage; the render is. Green first frame: cause indicated (Half4 read as float), fix present, post-fix screen **not looked at** (`green-frame-evidence.md`, census l.271).
2. **Default mode does not publish flag-2 surfaces** (ledger L5): without `LAGFX_ARM64_MAPPED_WRITEBACK` a surface only reaches the guest on flag 4 or synchronize. Which setting the launcher uses for the next device run is a Henge choice (`G7CloneBoot.java:124`, 3-state option); the library default is unchanged. [U] which mode gives the correct picture; only one is needed for a first real frame: `swap`.
3. **Ordering between stamp completion and publish in `=swap` mode (L5)**: the compute stamp can complete while the surface is still owed; the guest may read the surface before the swap pays it. Not reproduced, not proven harmful. [U]
4. **Only the *last swapped* mapping is shown** (`p->last_mapping`, Henge) and `g7-gpu-image` probes only one mapping (ledger l.657: a 3840x2160 surface appeared at swap ~1416, never inspected). [U] whether the macOS desktop is composited into that surface or another.
5. **Scanout colour pipeline** after the copy: `RGhA` -> 8 bit is a clamp, no gamma / EDR handling beyond what `pvg_half.h` does; the gamma-table handling (`gamma_apply.c`, `docs/g7-gamma-select.md`) is a separate, unverified stage. [U] expected pixels.
6. **No zero-copy / no change notification**: the runner polls the surface (~0.1 s) and re-copies the whole frame under the device lock (Henge comment: 9-20 ms at 1080p). Fine at 1080p; see `docs/g7-4k-audit.md` for 4K.
7. **Henge-side blockers for non-1080p** are listed in the 4K audit (shm ring 16 MiB, etc.). Henge is read-only for this task.

## 3. Smallest implementable next step

Library side (nothing blocks it, but nothing device-independent is wrong either): no code change is justified by the evidence. The evidence says the next
unknown is *what the GPU drew*, which needs a device run with `LAGFX_ARM64_MAPPED_WRITEBACK=swap`, `LAGFX_ARM64_DUMP`, and a build containing the Half4 fix (>= ea60375).
Concrete, in order:
1. Device run, `swap` mode, look at `g7_frame_pvg_surface_*.png` and the `g7-gpu-image` / `g7-gpu-display` lines: `gpu_unwritten` must stay 0, `written_back` == `gpu_content`. (Pass/fail criteria exist already; this is the green-frame post-fix check.)
2. Extend `probe_swap_image` (`arm64_resources.c:2285`) to probe the *mapping named by the swap* each time a new mapping id first appears (today `mapping=5` is the only one read in the logs, ledger l.657). Host-testable with the existing `arm64-mapped-unit` harness; small; not done here because it only adds logging and the review chain wants a device log first.
3. Only after 1 shows correct pixels on the GPU image: look at the Henge conversion (stage 5) with `tools`-style expected-pixel compare.

Host-testable part that exists and was re-run for this task: `meson test` (`arm64 mapped ...`, `gpu readback ...`, `guest surface 1080p / 4K ...`) - all green in this worktree. No new lagfx code was added for #19.

## 4. Device checklist (publish)
- [ ] Build >= ea60375 (Half4) + current lagfx; launcher option write-back = `swap`.
- [ ] `g7-gpu-display:` `op_swap > 0`, `surface_resolved == op_swap`, `gpu_content > 0`, `gpu_unwritten == 0`.
- [ ] `g7-gpu-image:` nonblack grows beyond the 20x20 corner after the desktop should be visible; record `distinct_nonblack`.
- [ ] `wbverify` `hash_written == hash_guest` (round trip) AND Henge `g7-frame` hash differs from a black frame.
- [ ] Screenshot of `g7_frame_pvg_surface_last_*.png` compared with the `g7-gpu-image` brightest pixel (stage 5 conversion check).
