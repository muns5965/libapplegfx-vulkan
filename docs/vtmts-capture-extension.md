# VTMTS compute dispatch capture, executed-SPIR-V capture and kernel-skip diagnostic

Everything here is diagnostic and observation only. All switches default OFF; with the environment unset, execution and output are unchanged (tested: `arm64-compute-ccap-unit`, case 1). Nothing here clamps, colour-corrects or blanks margins, and `LAGFX_422F_RGB541` is not defaulted.

Purpose: find out what VTMTSComputeFunction really receives when it writes the green L into mapping 2 (3840x2160 BGRA8 through the 4:1 RGBA32Uint view): the source plane bytes (fmt 541 `422f`), `inSmp0`, constant buffers 0/1, the grid, and the mapping-2 bytes before / after each dispatch.

## Environment

| Env | Default | Meaning |
|---|---|---|
| `LAGFX_ARM64_DUMP=1` (+ `LAGFX_ARM64_DUMP_DIR`) | off | existing capture sink; the compute records go into the same `index.txt` |
| `LAGFX_ARM64_DUMP_COMPUTE` | off | `vtmts` (or `1`) = dispatches whose kernel/function name contains `VTMTS` (case-insensitive); `all` = every compute dispatch; any other string = that substring as filter; unset / `0` = off |
| `LAGFX_ARM64_DUMP_COMPUTE_MAX` | 128 MiB | compute image budget (full snapshots, raw descriptors, raw 541 planes) |
| `LAGFX_ARM64_DUMP_COMPUTE_ROWS` | 64 | K rows for head/tail bands when a snapshot does not fit the image budget |
| `LAGFX_ARM64_DUMP_COMPUTE_ROWS_MAX` | 64 MiB | budget of those bands |
| `LAGFX_ARM64_DUMP_COMPUTE_MARGIN` | off | `<K>` (`1` = 32): a DESTINATION snapshot (pre or post) that the margin rule covers is stored as its bottom K rows + right K columns instead of whole or head / tail rows (never whole in margin mode, so the image budget stays for the sampled sources); a band equal to one already stored is not charged again (docs/vtmts-capture-budget-check.md) |
| `LAGFX_ARM64_DUMP_COMPUTE_BUF_MAX` | 64 KiB | bytes kept per buffer binding (hash and size are of the stored bytes; `note=trunc`) |
| `LAGFX_ARM64_DUMP_COMPUTE_BUF_TOTAL` | 32 MiB | total of stored buffer bytes |
| `LAGFX_ARM64_DUMP_EXEC_SPV=1` | off | also store the EXECUTED fragment SPIR-V per draw (blob id in `fs_run_spv`); implied by `LAGFX_ARM64_DUMP_COMPUTE` |
| `LAGFX_ARM64_DUMP_EXEC_SPV_MAX` | 16 MiB | budget of executed-SPIR-V blobs; not charged to the render budget |
| `LAGFX_ARM64_COMPUTE_SKIP_KERNEL=<substr>` | unset | skip and count dispatches whose kernel/function name contains the substring |
| `LAGFX_ARM64_COMPUTE=0` | (existing) | compute is on only for exactly `1`; otherwise all compute segments are not run and counted |

The compute budgets are separate from the render capture budgets (`LAGFX_ARM64_DUMP_DATA_MAX_TOTAL`, `..._MAX_EXEC`): an exhausted render budget does not affect compute records, and vice versa (test case 3).

## Records (index.txt, `version=1` unchanged; additive)

Old loaders count the new kinds in `lines_unknown`; the new loader reads old files (new fields empty). Keys are `key=value`, hashes are 16 hex digits. Blobs: `ccap_<hash>.bin`.

- `cap_ccfg mode= max= rows= rows_max= buf_max= buf_total=` once per run.
- `cap_cdisp id exec task seq status reason kernel fn spv_hash blob_hash lib_hash pipe_ref grid=x,y,z tg=x,y,z threads dispatch_type nbuf ntex nsamp`
  - `status` = `ran` | `skipped`; `reason` = `ok`, `skip_kernel_diag`, `skip_tex:<why>` (e.g. `skip_tex:prepare_sampled`), `skip_no_pipe`, ...
- `cap_cbuf disp binding idx ref gen off length writable when len hash file note` (`when=pre|post`; post only for writable); `note` = `ok` | `trunc` | `budget` | `not_reached` | ...
- `cap_ctex disp binding idx ref gen mapping mtlfmt vkfmt w h bpp desc_w desc_h role plane surf_fourcc surf_w surf_h surf_row surf_first surf_alloc c_first c_row note`
  - `role` = `sampled` | `mview4` | `stored` | `unresolved`; `mtlfmt` is the Metal format (541 = '422f'); `surf_*` is the plane layout from the shell descriptor (stride, first-row offset, allocation).
- `cap_csnap disp binding when scope status reason y0 rows w h bpp bytes full hash file`
  - `scope` = `full` | `rows` (head/tail band starting at `y0`; in margin mode the bottom K rows) | `cols` (margin mode only: right K columns, `y0=0 rows=h`, extra keys `x0= cols=` at the end of the line; tight rows of `cols*bpp` bytes) | `desc` (raw surface descriptor) | `raw_y` / `raw_c` (541 planes, only with `LAGFX_422F_RGB541=1`) | `none`
  - `status=skipped` carries an explicit `reason`: `budget`, `unsupported_format`, `readback_failed`, `unsupported_fmt_541`, `no_object`, `no_entry`, `write_failed`; `file=-`.
  - Rows are tight (`w*bpp` bytes each), not the guest stride.
- `cap_csamp disp binding idx source table_ref raw_len raw_hex decoded min mag mip addr_u addr_v addr_w border unnorm aniso lod_min lod_max`
  - `source` = `table` | `constexpr` | `default_unset` | `default_unreadable` | `default_cache_full` | `default_state`; `raw_hex` = first 32 payload bytes of the sampler table entry (`raw_len` = full length).
- `cap_ccap_sum seen recorded ran skipped snap_full snap_rows snap_skipped bytes max mode` cumulative; the last line wins.
- `cap_draw ... fs_run=<id>:<bytes>:<src> fs_run_spv=<blob id>` (additive keys). `id` = SPIR-V hash (`lagfx_pipeline_spv_hash`) of the fragment module that ran, `bytes` its size, `src` = `rt` (runtime-specialised) | `tbl:<name>` (pre-built table variant) | `var` (unnormalised-sampler / msfetch variant) | `orig` (original pipeline). `fs_run=-` when unknown (e.g. skipped draw). `fs_run_spv` only with executed-SPIR-V capture on; for `var`, no bytes are retained (id only).
- `cap_xspv enabled=1 bytes= max= dropped=` in the window summary when executed-SPIR-V capture is on.

Loader API: `lagfx_cap_load` fills `cdisps/cbufs/ctexs/csnaps/csamps`, `ccap`, and `has_fs_run/fs_run_*` in draws; `lagfx_cap_find_cdisp`, `lagfx_cap_read_file(c, file, &len)`.

## Kernel-skip diagnostic and COMPUTE=0

`LAGFX_ARM64_COMPUTE_SKIP_KERNEL=VTMTS` makes `do_dispatch` return before binding anything. The dispatch is counted in `skip_tex` with the new reason `skip_kernel_diag` (index 13; `sum(skip_tex_why) == skip_tex` holds), and logged (`g7-gpu-compute-skip-kernel`). The destination surface is untouched. A cdisp record (if capture is on) has `status=skipped reason=skip_kernel_diag`, with the bindings still described.

## Expected log lines

```
g7-gpu-compute-mode: LAGFX_ARM64_COMPUTE=<val|(unset)> enabled=0|1 segments_run=N segments_not_run=N dispatches=N skip_kernel=<filter|-> skip_kernel_diag=N dump_compute=<val|->
g7-gpu-compute-skip-kernel: LAGFX_ARM64_COMPUTE_SKIP_KERNEL=<f> switches off kernel <k> (function <fn>): N dispatch(es) skipped on purpose (...)
g7-gpu-compute-skip: ... skip_kernel_diag=N          (existing reason table, one more entry)
g7-ccap: exec=E task=T dispatches=N ran=N skipped=N run_totals[...]
```
`LAGFX_ARM64_COMPUTE=0` shows as `enabled=0`, `segments_not_run=N` (= `seg_unsup_type[1]`, also in `g7-gpu-unsup by_type[1(compute)]`), `dispatches=0`.

## Classification

| Item | Class |
|---|---|
| compute dispatch capture (cdisp/cbuf/ctex/csnap/csamp, own budgets, markers) | 진단 완료 (host) |
| `fs_run` in cap_draw, writer, loader, tests | 정상 구현 |
| executed-SPIR-V blob (`DUMP_EXEC_SPV`) | 진단 완료 |
| `LAGFX_ARM64_COMPUTE_SKIP_KERNEL` | 임시 안전조치 (diagnostic switch, default off) |
| `LAGFX_ARM64_COMPUTE=0` reporting | 정상 구현 (pre-existing counters + new mode line) |
| real source plane bytes / inSmp0 / cbuf 0,1 / mapping-2 bytes of the actual device run | 미구현 (needs a device run with the capture on) |
| the green-L root cause | 미구현 |

## Verification

- Implementation: `src/protocol/arm64_ccap.[ch]`, hooks in `arm64_compute.c`, `arm64_resources.c`, `arm64_capture.c`, `arm64_exec_run.c`, `diag.c`.
- Host-verified (lavapipe, real `VTMTSComputeFunction` fixture): `arm64-compute-ccap-unit` (OFF invariance, record round trip, budgets, kernel skip, COMPUTE=0, 541 marker), `arm64-capture-unit` (fs_run, EXEC_SPV blob, old/new index compatibility).
- Device-verified: nothing.

## Open issues

- Records are written synchronously from the exec finish hook (no async queue); a large `LAGFX_ARM64_DUMP_COMPUTE_MAX` costs time at that point.
- Dispatches skipped by the walker before the callback (tainted / no pipeline) and kernels failing `kernel_get` are not captured.
- `var` fragment variants: id only, no bytes.
- Raw 541 planes (`raw_y`/`raw_c`) exist only when `LAGFX_422F_RGB541=1`; otherwise the marker + raw descriptor is all there is, because the 541 source has no resource object.
- Observation paths do not call `lagfx_a64_res_object` (side effects), so a source that was never prepared shows `role=unresolved`.

## Replay of recorded dispatches (host, lavapipe; diagnostic, not device evidence)

`tests/arm64-compute-ccap-replay-unit.c` (needs `LAGFX_REPLAY_CCAP_DIR=<capture dir>`; skipped otherwise; `LAGFX_REPLAY_INTLIB=<metallib>` adds replays with another kernel) rebuilds a recorded
dispatch (library file, the four constant buffers, the sampler table entry, source and destination surfaces from the `pre` snapshots) in the harness of `arm64-compute-vtmts-margin-unit.c` and compares the
destination with the capture's `post` snapshot. First use: S26 run 20261217-025725-013 (device ran lagfx fe962cf, `LAGFX_422F_RGB541=raw`, `LAGFX_FMT53_UINTVIEW=1`), dispatches 8 and 9.

Recorded facts: all 204 recorded dispatches name library 001f7eb4 (byte-identical to `tests/fixtures/real_vtmts_compute_s23.metallib`, the float YCbCr kernel) and spv e0ed19dd; `lib_hash` in `cap_cdisp` is the
hash of the CACHED kernel, so the capture cannot say which library the guest had in its object table at the time of a later dispatch. Dispatch 8: Metal 541 source over a 422f surface (mapping 8, 512x512) -> RGBA32Uint 4:1
view (128x512) of BGRA8 mapping 9, grid 4,8,1, extents 0..127 x 0..511. Dispatch 9: mapping 9 read as Metal 53 -> 960x2160 view of the 3840x2160 mapping 2, grid 2,8,1, B0 offset 3584,0, identity affine, extents
x 896..959, y 0..511; the device post shows 16384 words 0xFF00FF00 in x 3584..3839, y 0..63 (the captured rows).

Host replay results (same inputs, lavapipe): dispatch 8 = 94.06% of the 262144 words equal to the device post, max byte difference 1, with fe962cf and with 55de6f1. Dispatch 9 with the capture's float kernel:
fe962cf runs it (1 validation message VUID-vkCmdDispatch-format-07753: the shader needs a FLOAT component type, the bound view is not) and writes 16384 words, all 0xFF008700 (the model value of an all-zero source); 55de6f1
refuses it (skip_tex 1, destination untouched, 0 validation messages). Dispatch 9 with the integer kernel fixture (`real_vtmts_intread_s26.metallib`): runs with 0 validation messages under both and writes 16384 picture-like
words (not constant, not 0xFF00FF00). No replay reproduces the device's constant 0xFF00FF00: the value the float kernel produces from an R32_UINT-typed read is not determined by the shader and was not reproduced on lavapipe.

Follow-up (2026-12-19): the replay test now has parts (`LAGFX_REPLAY_PART=basic|matrix|sweep|hyp`) and the analysis of why dispatch 9 does not reproduce the device's 0xFF00FF00 (capture completeness, 8 -> 9 chain, exact word counts, view/kernel matrix before and after 55de6f1, the four source texels the float kernel reads with the integer consumer's B0, input inversion, the unwritten 7,168-texel corner) is in `docs/s26-dispatch9-mismatch-2026-12.md`. The statement above that the float kernel with the UNORM view or the zero source "writes 16384 words" is refined there: the rect consists of 4 constant classes.
