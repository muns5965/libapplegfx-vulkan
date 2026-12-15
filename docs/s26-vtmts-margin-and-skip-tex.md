# S26 13:19 / 13:13: why 78 % of the compute segments are skipped, what the VTMTS kernel does with the margin, and black-vs-green L across runs

Branch a1j-vtmts, base d173390. Data: `/tmp/s26-1319` (S26 Ultra, Adreno 840, run 20261215-131921-619, lagfx a1fac7a), `/tmp/y700-1313` (= S26 13:13, run 20261215-131312-792, no dump), `/tmp/y700-0813` (Y700, Adreno 730, run 20261215-081320-898, lagfx 860884c), and the older Y700 logs / PNG sets in the uploads directory.
Status words: implementation (code exists) / host-verified (lavapipe, CPU model, NO Metal oracle) / device-verified (NOTHING here is device-verified).
Every finding carries exactly one class: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현.

## 0. Result
1. The 40 skipped `skip_tex` segments of the first counter print (and 160 of 204 at the end) are all one reason, derived from counters that already exist in the log (진단 완료, derived, not observed per dispatch): the SOURCE texture of the dispatch is a Metal pixel format 541 (`RGB8_422_2P`) texture over a '422f' bi-planar surface (mapping 1 / 15, 512x512, alloc 512x512x2); with `LAGFX_422F_RGB541=0` (the shipped default, logged `g7-422f-desc541 ... LAGFX_422F_RGB541=0`) the executor cannot make that texture, `lagfx_a64_res_prepare_sampled` returns false and `do_dispatch` skips (`arm64_compute.c` site "prepare_sampled"). The 40 / 114 / 160 skips are exactly the segments that carry a tag-204 sampler table.
2. The VTMTS kernel (the only kernel of this library) NEVER stores outside its extents and never reads `dst.color` / backgroundColor (AIR re-read, section 3). My earlier statement "backgroundColor ... 4 `texture2d<half>` sources" in `s26-1319-quarter-and-green-l.md` was wrong for this library: one half source texture, two sampler bindings, four BUFFERS (the "4 k1/16" of the exec lines). So there is no "store backgroundColor outside the extents" semantic to reproduce, and no host defect in the margin handling was found: the margin of mapping 2 is exactly what the guest's surface held (host copy-in / copy-out preserves it; new test, section 4).
3. The dispatch that wrote mapping 2 first (task 3 exec #31) RAN; the eight earlier mapping-2 dispatches (execs #15..#29, source = the undecodable 541 texture) were SKIPPED. So on S26 the interior of mapping 2 was written by the table-less subset only; whatever the 541-source dispatches would have written (the real conversion of the 422f frame) never reached mapping 2 (section 2).
4. "Black on old builds (compute not running) vs green now (compute running)" is NOT a clean A/B: the Y700 0813 build predates the RGBA32Uint view (lagfx ae04891, 12-15 11:17), the devices differ (Adreno 730 vs 840), and the 541 skip is identical on both (section 5). Nothing here shows the L is a regression of a specific commit; nothing excludes it either. One cheap device A/B decides it (section 7).

## 1. What fired for the skipped dispatches (task 1)
Counters of `g7-gpu-compute` / `g7-gpu-compute-sampler` / `g7-gpu-unsup` (same print times; line numbers are `/tmp/s26-1319/lagfx.txt`):

| print (log line) | segments | dispatches | skip_tex | table_binds | default_unset | mapped_unsupported (by_site[0]) | mapped_view skips |
|---|---|---|---|---|---|---|---|
| 1 (9569) | 51 | 11 | 40 | 40 | 62 = 2x11 + 40 | 80 = 2 x 40 | 0 |
| 2 (23785) | 142 | 28 | 114 | 114 | 170 = 2x28 + 114 | 228 = 2 x 114 | 0 |
| 3 (42472..67695) | 204 | 44 | 160 | 160 | 248 = 2x44 + 160 | 320 = 2 x 160 | 0 |
| S26 13:13 final | 255 | 55 | 200 | 200 | - | 400 = 2 x 200 | 0 |

(The "51 dispatches / 40 skip_tex" quoted earlier is segments 51 / dispatches 11 / skip_tex 40.)
- `mv_refuse_* = 0`, `skip_mapped_view = 0`: none of the mapped-view refusal sites (class / format / geometry / alias / device) fired. `skip_unbound`, `skip_desc`, `skip_local`... are 0.
- The kernel has TWO runtime sampler bindings (the new test shows `default_unset == 2` without a table, `table_binds == 1, default_unset == 1` with one), which explains `default_unset = 2 x dispatches + skipped`: every dispatched segment has no 204 table, every skipped segment has one.
- `g7-gpu-unsup`: `mapped_unsupported = 2 x skip_tex` at every print, ALL at site 0 (descriptor undecodable). `g7-mapdesc-undecoded: ... mapping 1 / 15 ... fourcc 0x34323266 ('422f') mtl_format 541 plane 0 decode_rc -1` (`ms_desc_for_fmt`, `arm64_resources.c:956`: 541 "names no plane"). `g7-422f-desc541: mapping 1 ... 512x512 ... LAGFX_422F_RGB541=0`.
- The equality holds at four independent print points in two runs; if another `skip_tex` site had fired for some dispatch, the equality would break. Remaining uncertainty: the exact C line (the source resolve fails before any other site can run: `prepare_sampled` -> false is the only `skip_tex` site reachable once the texture object does not exist) is inferred, not observed per dispatch.
- Segment structure from the log: execs #15, #17, ... #29 (task 3, `t1:204 x1`, `res[... k11 (read) k11 (written)]`) are the 541-source dispatches whose destination is mapping 2 (`arm64 mapped texture: mapping 2 surface 3840x2160` appears before each); exec #31 (no `t1:204`, record length 240 instead of 260, source = ref 12 = mapping 9, a 512x512 BGRA surface described as fmt 53 ShaderRead) is the first one that created the RGBA32Uint view (`g7-mapped-view: mapping 2`, log line 1383, right before the exec #31 line 1388). All 11 / 28 / 44 dispatches used a mapped view (`mv_binds == dispatches`).
Classification: skip reason = 진단 완료 (derived from existing counters). The 541 source texture = 미구현 (opt-in `LAGFX_422F_RGB541=1` exists with ASSUMED semantics, `planar422.h`; default off).

### Observation-only instrumentation added (default behaviour unchanged) - 정상 구현 (diagnostic)
- `skip_tex` is now exactly one of 13 reasons (`LAGFX_A64_SKT_*`, `skip_tex_why[]`, sum == `skip_tex`); the end-of-run summary line is `g7-gpu-compute-skip: skip_tex=N by_reason[tex_disabled=.. sampler_table=.. sampler_default=.. prepare_sampled=.. obj_not_2d_colour=.. mv_refused=.. mv_alias_bind=.. mv_device=.. linear_or_surr=.. view_null=.. rw_same_tex=.. mv_alias_sampled=.. mv_alias_stored=..]`.
- The first 24 skips of a run also log `g7-gpu-compute-skip-first: #n why=.. task= pipe_ref= bind= kind= metal_index= tex_ref= obj[kind mtl_format WxH ms linear st_surr ds samples_req desc=WxH] table_samplers= n_bind= kernel=` (no pixel data, no guest memory).
- Files: `src/protocol/arm64_compute.c/.h` (`SKT()` replaces the 13 `CNTC(skip_tex)` sites, the control flow is untouched), `state.h` (`skip_tex_why[16]`, `skip_tex_logged`), `diag.c`.
- Tests: `arm64-compute-mapped-view-rgba32uint-unit` (refusal cases: alias -> `mv_alias_bind`, geometry / class -> `mv_refused`, sum == `skip_tex`, 1 log line), `arm64-compute-mapped-view-unit` (case B -> `mv_refused`; control run -> all reasons 0).
Implementation: done. Host-verified: yes (lavapipe). Device-verified: no. The next S26 run prints the per-reason line and the first 24 bindings, which turns the derivation above into an observation.

## 2. Did the dispatch that writes mapping 2 run, and what does the margin contain?
- Execs #15, #17, #19, #21, #23, #25, #27, #29 (task 3, source = mapping 1 format 541 texture): skipped (before the first `g7-mapped-view` line at log 2773/1383 of the exec window).
- Exec #31 (source mapping 9 = 512x512 BGRA surface, destination mapping 2 through the 960x2160 RGBA32Uint view): ran; the 11 view creations of the first window are all `mapping 2`, later windows `mapping 14` (11152 ...), i.e. every mapped-view dispatch of the table-less subset.
- Margin: the host's mapped-surface image is created from the guest's bytes (`mapped_make`, first use) and the 4:1 view is copied in before and out after each dispatch, texel-exact (test, section 4); the kernel stores only inside the extents. The margin of mapping 2 is therefore, by construction, the guest's previous bytes (a fresh IOSurface = zero). Whether those were really zero is NOT in this capture (pass 14's mapping-2 snapshot was skipped by the 64 MiB exec budget, `skipped_resources=4`). Not hidden, not clamped, not filled by the host.
- Open: the destination content that the eight skipped 541 dispatches would have produced (interior of the 3584x2048 region?) is missing on this host; what remains interior is the output of the table-less subset only. This, not the margin, is the host-side gap near the L (section 6).
Classification: dispatch #31 ran = 진단 완료; margin content = 진단 완료 (guest bytes, host preserves them), its actual value = 미구현 (needs the capture in section 7).

## 3. Real semantic of VTMTSComputeFunction for the margin (task 2) - AIR re-read
Source: `lib_001f7eb4d1e963ee.bin` (bitcode at 328, 9164 bytes, `llvm-dis-18`), identical to `tests/fixtures/real_vtmts_compute_s23.metallib`. Arguments (`!air.kernel`): texture0 `src0HalfTexIndv0` `texture2d<half, sample>`, texture1 `dstIntTexComb0` `texture2d<uint, write>`, sampler0 `inSmp0`, buffer3 `VTMTSScaleAndOffset params` (512 B), buffer4 `VTMTSTextureExtents`, buffer5 placeholder, buffer6 ISP parameters (124 B), `thread_position_in_grid` uint2.
Per thread `gid`:
- `x4 = 4*gid.x`, `y2 = 2*gid.y`; `p = (x4*a + tx + y2*c, x4*b + ty + y2*d)` from `params.src[0].affine`; destination texel `(offset.x/4 + gid.x, offset.y + 2*gid.y + row)`.
- It reads 4 pixels x 2 rows by `air.sample_texture_2d.v4f16` (coordinates advance by `(a, b)` per pixel, `(c, d)` per row), converts each with the YCbCr -> RGB dots `(1,0,1.4023) (1,-.3438,-.7139) (1,1.7725,0)` of `(g, b-.5, r-.5)`, `air.pack.unorm4x8` with alpha 1 -> one BGRA word per pixel, four words per texel (memory order B G R A, which is the 4:1 assumption of `lagfx_a64_res_mapped_view`: the AIR itself stores `uint4(px0..px3)`, so the byte order of the view is no longer only INFER for this kernel: it is the kernel's own packing).
- The ONLY store is `air.write_texture_2d.u.v4i32` in block `%81`, reached only when `x >= left && x <= right && y >= top && y <= bottom` (four `icmp` + `air.convert.u.i32.f.f32` of `extents[1]`); every failed test branches to the loop latch with NO store. `params.dst.color` (VTMTSColorMultiType) is declared in the struct but there is no load of it anywhere in the function (`grep` of the GEPs on `%3`: only `src[0].affine` and `dst.offset`).
So for threads whose 4x2 block is wholly outside the extents there is NO store of backgroundColor: the margin keeps whatever the surface held. 정상 구현 of the host side (the host executes that AIR; nothing to fix); the earlier text in `s26-1319-quarter-and-green-l.md` section 2 about "backgroundColor / 4 texture2d<half> sources" is withdrawn.

## 4. Host regression test (task 2, lavapipe, CPU model, no Metal oracle)
`tests/arm64-compute-vtmts-margin-unit.c` (registered in `tests/meson.build`): the real kernel through the segment executor with the destination a type-11 BGRA8 mapped surface (64x16 px, row 320 = 64 padding bytes, first row at byte 40) seen as the 16x16 RGBA32Uint 4:1 view, uniform source, extents `[L..R]x[T..B]`, cases: zero margin + default sampler; zero margin + sampler table (tag 204, as in the S26 segments); sentinel margin 0x5A; extents = whole view. Checked per case: every texel inside the extents = 4 x the model pixel (+-3 per byte for the half-float math); every other byte of the surface pages (margin texels, row padding, bytes before / after the rows) unchanged; `dispatches 1, mv_binds 1, copy_in 1, copy_out 1, skip_tex 0`; `table_binds` / `default_unset` as predicted; no validation message. Result: PASS (4 cases, 100 / 100 / 84 / 256 texels matching, 0 margin texels changed).
This shows that for the kernel's AIR and the 4:1 mapping the host preserves the margin; it cannot show what Metal's IOSurface held. Implementation: done. Host-verified: yes. Device-verified: no. Class: 정상 구현 (margin preservation).

## 5. Black vs green L across runs (tasks 3 and 4)
Run -> commits -> compute counters -> L evidence. Henge/lagfx pairs from each run's `g7-gpu-options` (cboot); lagfx commit times from `git log`. Evidence of the L: `g7-gpu-image nonblack` per swap and a pixel scan of the exported swap PNGs (green = G > R+40 and G > B+40, top-fifth / right-fifth counts); the log lines `g7-pvg-gamma` carry the gamma table, not map-probe pixels, so they were not used.

| run | device | henge / lagfx | compute | L? (PNG / log) |
|---|---|---|---|---|
| 20261208-202042 | Y700 | 18982c95 / e61b466 | no compute line | PNG not present; image 100 % non-black from swap 16 (grey desktop) |
| 20261211-001843 | Y700 | 86eeed7d / c0c489e | no compute line | PNG set: no green, grey desktop gradient (mean ~34 grey) |
| 20261212-024528, 090856 | Y700 | 78683540 / 6742522 | no compute line | PNG set (02:45): green 0..54 px, 99.9 % grey gradient: NO L |
| 20261213-024144 | Y700 | bef1a208 / dbe3525 | no compute line | log only: 99.998 % non-black, swap 8 bbox 19,15-1193,953: no quarter, no L |
| 20261213-095021 | Y700 | a34f3cfe / 6b16e98 | segments 153, dispatches 0, table 120, mapped_unsupported 240 | swap 4 100 % non-black alpha-only, later 0.4 %: no L |
| 20261213-194951, 222229 | Y700 | 6bc439d6 / 17b8a0d, 8bab2bc3 / c2de6f8 | same 153 / 0 / 120 / 240 | black screens, 0.02 % non-black: no L |
| 20261213-232711 (hello + Chinese greetings) | Y700 | a0ebddaf / 63efbd1 | same 153 / 0 / 120 / 240 | PNG set: black background + text (bbox 701..1178 x 440..1009), green only in text/cursor (<= 600 px), right/top fifth 0: NO L |
| 20261215-081320 | Y700 | b90edc27 / 860884c | same 153 / 0 / 120 / 240 | log: swap 4..32 nonblack 76..235 px, swap 64 3228 px: NO L, no quarter-L |
| 20261215-131312 | S26 | a1c24a5c / a1fac7a | 255 / 55 / skip_tex 200 / table 200 / 400 | log: swap 8..32 nonblack 5.73 % bbox (0,0)-(959,539): quarter + L glow (no PNG) |
| 20261215-131921 | S26 | a1c24a5c / a1fac7a | 204 / 44 / 160 / 160 / 320 | PNG: green 31083 px in the quarter (swap 4), 225k green px full frame later, top-fifth 28296 / right-fifth 149779: L GREEN |

Evidence for / against "black on older builds (compute not running) vs green now (compute running)":
- For: every Y700 run with the guest pipeline that reaches the greeting/Setup screen shows NO L (several PNG sets, 4 builds), including the 23:27 run with the same spec/n09 uber paths that the independent analyst cites; the two S26 runs, both with dispatches > 0, show the L. In the Y700 runs `dispatches = 0` because the RGBA32Uint view did not exist yet (lagfx ae04891 lands 12-15 11:17; 860884c is 01:39), see `docs/y700-0813-mapped-view-and-adreno13.md`.
- Against / confound: (a) device: all black-L runs are Adreno 730, both green-L runs are Adreno 840; no run has the other combination (no Y700 with the new build, no S26 with an older build). (b) the 541-source skip is IDENTICAL in both groups (mapped_unsupported = 2 x table segments, 240 on Y700, 320 / 400 on S26), so the L is not explained by "541 sources work now". (c) A zero-source reading ("compute off -> mapping 2 all zero -> same green everywhere") predicts a fully green / uniform frame on the Y700 runs, which they do not show; so the simple "unwritten bytes = green" story of the earlier doc does not explain the Y700 black either, unless pass 14's inputs differed on Y700 (no dump on 0813; the S26-only capture is the only one with pass 14).
- Therefore the L cannot be classified as a regression of one commit from the available data. What is established: it appears together with (new build + Adreno 840 + the table-less subset of VTMTS dispatches writing mapping 2 through the assumed 4:1 view), never without. 진단 완료 for the correlation; the cause stays open.
- The older swap-image scans also show a different background across builds (grey gradient on 12-11 / 12-12, black from 12-13 on): a separate change, not analysed here.

## 6. Classification
| finding | class | implementation / host / device |
|---|---|---|
| 40 (160) skips are the 541-over-422f source dispatches (derived from counter equality at 4 points) | 진단 완료 | - / counters / not device-verified per dispatch |
| 541 (RGB8_422_2P) source texture on the default path | 미구현 (opt-in path exists, semantics ASSUMED) | opt-in code / its own tests / no |
| per-reason `skip_tex` counters + `g7-gpu-compute-skip(-first)` | 정상 구현 (observation only) | done / lavapipe unit tests / no |
| VTMTS stores only inside the extents, never reads backgroundColor | 진단 완료 (AIR) | - |
| host preserves the margin through the 4:1 view (copy-in / copy-out, padding) | 정상 구현 | done / new test PASS / no |
| exec #31 ran, #15..#29 skipped; interior of mapping 2 written by the table-less subset only | 진단 완료 | - |
| actual margin bytes / what Metal would hold | 미구현 (needs capture) | - |
| 4:1 byte mapping of the RGBA32Uint view | 임시 안전조치 (INFER; the kernel's own packing agrees with it for VTMTS) | done / yes / no |
| dispatched source `fmt 53` (R32Uint) description sampled through the BGRA8 image as `texture2d<half>` in exec #31 | 미구현 (not examined: format reinterpretation of a sampled view; INFER only) | - |
| green L = regression? | 진단 완료 (correlation) / cause open | - |

## 7. What would decide the open points (next device run, no behaviour change needed)
1. Same S26 build with the new counters: `g7-gpu-compute-skip` + the first 24 `g7-gpu-compute-skip-first` lines (expect `prepare_sampled` for all 160, kernel VTMTSComputeFunction, `tex_ref` = the 541 mapping-1 object, `obj` empty).
2. Decisive A/B for the L: the same APK with `LAGFX_ARM64_COMPUTE=0` (or the table-less dispatches disabled) on the S26: if the L is black / absent, the L depends on the dispatches that write mapping 2; if still green, it is Adreno-840 / uber-path specific and unrelated to compute.
3. `LAGFX_422F_RGB541=1` run (opt-in, ASSUMED conversion) to see whether materialising the 541 source changes mapping 2 and the L; clearly labelled experiment.
4. Pass-14 capture from `s26-1319-quarter-and-green-l.md` section 5 (`LAGFX_ARM64_DUMP_DATA_MAX_EXEC=134217728`) to read the margin bytes of mapping 2 directly.

Tests run (all on lavapipe, built in `/tmp/a1j-build`): `arm64-compute-vtmts-margin-unit` PASS (new); `arm64-compute-mapped-view-rgba32uint-unit` PASS (extended); `arm64-compute-mapped-view-unit` PASS (extended); `arm64-compute-real-kernel-unit`, `-real-kernel-sampler-unit`, `-tex-unit`, `-unit`, `-fields-unit`, `compute-surface-visibility-unit`, `air-compute-kernel-unit` PASS (meson, 10 of 10). No full suite was run.
