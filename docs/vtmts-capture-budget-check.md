# VTMTS compute capture: is the default budget enough for the next S26 run?

Branch `a5n-budget`, base `fix-strip-restart` 6814137. Diagnostic only: nothing here clamps, colour-corrects, blanks margins or enables `LAGFX_422F_RGB541`; with the environment unset the writer, the record format and the execution are unchanged.

## Verdict: INSUFFICIENT (for the whole run); sufficient only for the first executed dispatch

APK `0.2+a072e42` runs the writer with `LAGFX_ARM64_DUMP_COMPUTE=vtmts`, `..._MAX` 128 MiB, `..._ROWS` 64, `..._ROWS_MAX` 64 MiB, `..._BUF_MAX` 64 KiB, `..._BUF_TOTAL` 32 MiB and nothing else.

| Question | Answer | Numbers |
|---|---|---|
| Does the first executed VTMTS dispatch (S26: exec #31) get full source + full dst pre + full dst post? | YES | 67 403 776 B (64.28 MiB) of 134 217 728 B |
| Does the second executed dispatch? | PARTLY: src + dst pre full, dst post only head 64 + tail 64 rows | needs 134 807 552 B, 589 824 B (0.56 MiB) over the budget; the post falls to bands of 1 966 080 B |
| Third to 18th executed dispatch | dst pre AND post only head 64 + tail 64 rows (no full frame; right margin visible only in those 128 of 2160 rows) | 4 980 736 B charged each (src full 1 048 576 + 2 x 1 966 080) |
| 19th executed dispatch | dst pre rows, dst post `skipped(budget)` marker | row budget 66 846 720 of 67 108 864 B used |
| 20th to 44th executed dispatch | no destination bytes at all (markers); the 1 MiB source stays full up to the 33rd, a band at the 34th, a marker from the 35th | |
| Is the margin-producing dispatch known to be covered? | CANNOT BE SHOWN from the logs: it is covered only if it is the first (#31) executed one | see "What the logs do not tell" |

So the planner's worry is justified: with 44 executed dispatches the 128 MiB image budget is spent by the first one and a half. A repeat of the device run would be needed whenever the green L comes from any executed dispatch other than the first (or the second one's pre).

## 1. What is stored per dispatch (src/protocol/arm64_ccap.c, 7f343e5 code)

Per dispatch (`cap_cdisp`): kernel / function / spv, blob and lib hashes, pipeline ref, grid and threadgroup (raw record: `n[3]`, `tg[3]`, `threads`), buffer / texture / sampler counts, status `ran|skipped` + reason. At most 256 dispatches per exec (`MAXD`), 16 buffer / 8 texture / 8 sampler bindings.

- Buffers (`cap_cbuf`): for every buffer binding the first `BUF_MAX` (64 KiB) bytes, PRE; for writable buffers also POST; charged to `BUF_TOTAL` (32 MiB). S26 VTMTS: 4 buffer bindings per dispatch, upper bound 44 x 4 x 64 KiB (x2 for writable) = 11 to 22 MiB < 32 MiB, so the buffers are not the problem.
- Samplers (`cap_csamp`): table entry raw first 32 bytes + decoded Vulkan state, no budget.
- Textures (`cap_ctex` + `cap_csnap`): every texture binding gets a PRE snapshot (source first, destination second; both are in binding order); only destinations (role `stored` / `mview4`) get a POST snapshot. A snapshot is the whole level 0 (`w*h*bpp`, the BGRA8 surface for an mview4 destination: 3840x2160x4 = 33 177 600 B = the 960x2160 RGBA32Uint view) when `img_used + full <= MAX`; otherwise head K + tail K rows (`2*K*w*bpp`, whole image if 2K >= h) charged to `ROWS_MAX`; otherwise a `skipped(budget)` marker. Also the raw shell descriptor (`desc`, <= 128 B) and, with `LAGFX_422F_RGB541=1` only, the raw 541 planes.
- Margin bands: there is NO special margin handling by default; the "margin" is whatever lies outside the dispatch extents (`grid`, `tg`) inside a full snapshot or inside the head / tail rows.
- Order of consumption: strictly in dispatch order, pre of the source, pre of the destination, post of the destination; nothing is prioritised, nothing is deduplicated before charging (the files `ccap_<hash>.bin` are deduplicated on disk, the budget is charged anyway).
- A dispatch skipped before its destination is reached (S26: the `422f` / format 541 source fails `prepare_sampled`, the source is binding 0) records the source (marker `unsupported_fmt_541` + raw descriptor) and the destination as `not_reached` with a marker: 0 image bytes (verified with the real writer, below).
- The GPU render capture ("GPU 데이터 덤프", `LAGFX_ARM64_DUMP_DATA`, `..._DATA_MAX_TOTAL`, `..._MAX_EXEC`) has its OWN budgets and is not part of the 128 MiB (docs/vtmts-capture-extension.md; unit test case 3 exhausts the render budget with 1 byte and the compute records are unchanged). `LAGFX_ARM64_DUMP_EXEC_SPV` has a separate 16 MiB. Neither takes bytes from the compute image budget; the compute capture itself does not need `DUMP_DATA`.

## 2. Simulation of the S26 pattern

Real writer, scaled 1:16200 (guest memory of the harness is 2 MiB, so 3840x2160 cannot be run): `tests/arm64-compute-ccap-unit.c` `test_sequence_budget` runs 3 skipped-541 dispatches followed by 3 executed ones in ONE capture run with MAX = 20479 (= "two pre+post pairs do not fit by a hair"):

| dispatch | img bytes | row bytes | full / rows snapshots |
|---|---|---|---|
| 3 skipped (541) | 0 | 0 | 0 / 0 (snap_skipped 6 = markers) |
| executed 1 | 10240 | 0 | 3 / 0 |
| executed 2 | 16384 | 4096 | 5 / 1 (post = rows) |
| executed 3 | 18432 | 12288 | 6 / 3 (pre + post = rows) |

`tools/vtmts-ccap-budget-sim.py` is the same arithmetic as a model; `--self-test` asserts it reproduces exactly these real-writer numbers, then it is run at the real sizes (source 512x512x4 = 1 048 576 B, destination 3840x2160x4 = 33 177 600 B, 9 skipped, 44 executed, defaults). Result: the table in the verdict. Totals after 44 executed dispatches: image budget 134 135 808 B used (the sources keep filling it), row budget exhausted (67 108 864 B), 36 full snapshots (3 of the destination), 35 bands, 61 markers.

Demand if everything were stored full: 44 x 67 403 776 B = 2.76 GiB; raising `LAGFX_ARM64_DUMP_COMPUTE_MAX` is not a realistic fix (and the APK does not expose it).

## What the logs do not tell

- /tmp/s26-1509 and /tmp/s26-1319 contain no `cap_c*` records at all (older lagfx d173390 / the render path), and the log prints exec lines only for execs #1..#32 and then every 256th, so the destination, kernel and order of the other 204 - 10 compute segments are not visible. Known: 204 compute segments, 44 executed (each with one mapped-view binding: `mapview binds=44`), 160 skipped as `tex`, 8 pipelines (all `VTMTSComputeFunction`), task-3 execs #13..#31 are the first VTMTS dispatches (#13 also has a 422f source in the log: 8 or 9 skipped, 0 bytes either way), #31 is the first with a BGRA source (512x512, 1 MiB).
- Which executed dispatch writes the green L is therefore unknown. If it is exec #31 the default capture is sufficient; if it is any later one, only head / tail rows (bottom margin yes, right margin only in 128 of 2160 rows) or nothing exists.

## 3. The minimal selective capture (diagnostic, default OFF, implemented)

`LAGFX_ARM64_DUMP_COMPUTE_MARGIN=<K>` (unset / 0 = off = nothing changes; `1` = K 32). A DESTINATION snapshot (pre or post) whose width and height both exceed 2K is, in margin mode, never stored whole, so it does not use the image budget (before this change a destination that fitted the budget was stored whole and starved the sampled sources; the test case 9 of arm64-compute-ccap-unit checks it). Instead of whole / head + tail rows it keeps the bottom K rows (`scope=rows y0=h-K`, full width) and the right K columns (`scope=cols x0=w-K cols=K y0=0 rows=h`, new keys `x0= cols=` only on such a line), read with a new rectangle readback (`lagfx_a64_res_snap_texture_rect`). A band whose hash equals one stored before in the run is not charged again (pre of the next dispatch = post of the previous one, unchanged margins). Everything else (first full frame, sources, buffers, other kernels) is untouched; extents already live in `cap_cdisp` (`grid`, `tg`). `cap_ccfg` gets ` margin=K` only when on.

Model at S26 sizes (K 32 = 768 000 B per band set, K 64 = 1 536 000 B):

| setting | destination data of the 44 executed dispatches |
|---|---|
| default (APK 0.2+a072e42) | #1 full, #2 pre full + post rows, #3..#18 rows, #19 post marker, #20..#44 none |
| MARGIN=32 | #1 full, #2 pre full, all 44 posts as bands; pre bands of #3..#43 (row budget 63.5 of 64 MiB; only #44 is marker) |
| MARGIN=32 + repeated bands free | all 44 pre + post, 34.2 MiB of 64 |
| MARGIN=64 | bands for ~21 dispatches (row budget), so 32 is the right default |

This needs a new APK (the planned run uses the old one, which sets neither variable); no Henge change was made. Analyzer (`tools/vtmts-ccap-analyze.py`) support for `scope=cols` is not written: the files are plain `ccap_<hash>.bin`, tight rows of `cols*bpp` bytes, the loader (`lagfx_cap_csnap_t.x0 / cols`) reads them.

## Tests run

- `arm64 compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE) + LAGFX_ARM64_COMPUTE_SKIP_KERNEL on the real VTMTS kernel (lavapipe)`: cases 1-6 unchanged and green, plus case 7 (budget sequence, real writer) and case 8 (margin bands: exact bytes, no head band, dedup).
- `vtmts ccap analyzer self-test (python)`, `python3 -I tools/vtmts-ccap-budget-sim.py --self-test`.
- Not run: the full suite (by instruction).

## Classification

| Item | State |
|---|---|
| compute capture writer / budgets as in 7f343e5 | 정상 구현 (host-verified, not device-verified) |
| budget check of the default for the S26 pattern (this document, real writer scaled + model) | 진단 완료 |
| `LAGFX_ARM64_DUMP_COMPUTE_MARGIN` + rect readback + dedup of bands + `cols` records | 임시 안전조치 (diagnostic switch, default off, host-verified only) |
| `tools/vtmts-ccap-budget-sim.py` | 진단 완료 |
| analyzer support for `scope=cols`; APK with the switch; device run with it | 미구현 |
| which executed dispatch produces the green L; the green-L root cause | 미구현 (cannot tell from the logs) |
