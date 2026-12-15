# S26: can a SKIPPED VTMTS dispatch leave a surface un-updated that a LATER dispatch turns into the green L? (planner H2, indirect path)

Branch a1n-indirect, base 6814137 (fix-strip-restart). Analysis only, existing data only: `/tmp/s26-1319` (S26 13:19, lagfx a1fac7a, run 20261215-131921-619) and `/tmp/s26-1509` (S26 15:09, lagfx d173390, run 20261215-150937-645). No source change, no new test (no host defect found). Nothing here is device-verified; no Metal oracle exists.

Every finding carries one class (정상 구현 / 임시 안전조치 / 진단 완료 / 미구현) AND one evidence level: CONFIRMED (read directly from a log / index / counter), INFERRED (follows from confirmed facts by a stated argument, not observed), UNKNOWN (no data).

## 0. Answer in five lines
1. The direct form of H2 (skipped dispatch -> its destination is MAPPING 2 -> pass 14 reads the stale zeros) is real only for the 28 interior tiles; those are NOT the green texels. The green L is produced by the 11 dispatches that RAN, and what they read is mapping 9 (a 512x512 BGRA8 intermediate) whose only writers (12 dispatches) were all SKIPPED. That is the indirect form of H2, and the data fit it (CONFIRMED chain, INFERRED geometry). It is NOT proven that mapping 9 holds zeros, and it is NOT proven that valid 541 data would remove the green (section 5, caveat C1).
2. Mapping 2 is written only by ran dispatches (res_history `compute_w`: execs 31, 49, 67, 85, 89, 93, 97, 101, 105, 109, 113). Before the first of them its content is the guest's own bytes (UNKNOWN; no snapshot). The skipped ones are an identity round trip (pull from guest, write back unchanged).
3. A texel of (0,0,0,0) in mapping 2 does NOT become green in pass 14 (docs/s26-pass14-draw27-green.md case (i): output (0,0,0,0)). "Zeros in mapping 2 read as YCbCr(0,0,0)" is therefore wrong at the pass-14 level; the YCbCr(0,0,0) -> (0,135,0,255) conversion happens inside VTMTS, i.e. on mapping 9 -> mapping 2.
4. Interior and corner of mapping 2 show opaque black on the device (alpha 1 after pass 14), so they are not zero in guest memory; nothing that ran writes them (INFERRED). Their value predates the first dispatch.
5. Consumers of mapping 2 in the capture: pass 14 draw 27 (exec 117) and pass 23 draw 41 (exec 127), same object (ref 81 gen 305), same original fragment shader (fs_spv 42). Nothing else samples it within passes 1..143.

## 1. Method / reproducible reads
- Per-segment source and destination mapping: lagfx.txt lines `arm64 mapped texture: mapping N surface WxH ... format F` and `arm64-dump mapped task=3 ref=.. mapping=..` that precede each `compute: 0x43 (arm64) exec #n` line (the `g7-capture-window ... begun=n` line marks the exec; odd execs 15..115 are the 51 dispatch segments, even execs are 60-byte info segments `t4:450/460`).
- Ran vs skipped: `/tmp/s26-1319/export/dump/res_history.txt` event `compute_w` (written only when a dispatch executed) and the `g7-mapped-view` WARN (one per executed dispatch of the table-less subset); cross-checked with counters `dispatches=11 skipped tex=40` at the print before pass 14 (segments=51; pass 14 is exec 117).
- Host data flow: `src/protocol/arm64_resources.c` (`ms_pull`, `msurf_unref`, `exec_finish`, `lagfx_a64_res_mapped_view{,_pre,_post}`), read only.
- Byte counters of `g7-gpu-run` (log line 9551, execs=125) reconcile exactly with the segment list (section 3).

## 2. (a) Compute dispatches by destination (1319; 51 segments, execs 15..115)
Source of every skipped dispatch = a 512x512 '422f' surface, mtl_format 541 (mappings 1/6/7/8 rotating), undecodable (`g7-mapdesc-undecoded`, `LAGFX_422F_RGB541=0`). Ran dispatches read mapping 9, mtl 53 ShaderRead, and write mapping 2 through the 960x2160 RGBA32Uint view.

| execs | count | source | destination | status |
|---|---|---|---|---|
| 15,17,19,21,23,25,27 | 7 | 541 (map 1,6,7,8,1,6,7) | mapping 2 (3840x2160 BGRA8, desc 960x2160 mtl 123) | SKIPPED (prepare_sampled) |
| 29 | 1 | 541 (map 8) | mapping 9 (512x512 BGRA8, desc 128x512 mtl 123) | SKIPPED |
| 31 | 1 | mapping 9 (mtl 53) | mapping 2 | RAN (compute_w exec 31) |
| 33..45 (7), 47 -> map 9 skipped, 49 | 7+1+1 | 541 / 541->m9 / m9 | m2 / m9 / m2 | 7 skipped, 1 skipped, #49 RAN |
| 51..63 (7), 65 -> m9, 67 | 7+1+1 | same pattern | | 8 skipped, #67 RAN |
| 69..81 (7), 83 -> m9, 85 | 7+1+1 | same pattern | | 8 skipped, #85 RAN |
| 87/89, 91/93, 95/97, 99/101, 103/105, 107/109, 111/113 | 7 pairs | 541 -> m9 (skipped), then m9 -> m2 | m9, m2 | 7 skipped, 7 RAN |
| 115 | 1 | 541 (map 8/6/..) | mapping 9 | SKIPPED; its consumer is after pass 14 |

Totals (CONFIRMED, equals the counters 51 / 11 / 40): 28 skipped 541 -> mapping 2; 12 skipped 541 -> mapping 9; 11 ran mapping 9 -> mapping 2. res_history `compute_w` execs = 31,49,67,85,89,93,97,101,105,109,113 (task 3, 3840x2160). Between the last ran dispatch (113) and pass 14 (117) only exec 115 (writes mapping 9) intervenes; mapping 2 is not written again.
Class: 진단 완료. Evidence: CONFIRMED.

Same structure in 1509 (lagfx d173390; mapping 5 plays the role of mapping 2, ran execs 29,47,65,83,87..111, 51 segments / 11 dispatches / groups=120 at the first print, 153 / 33 / 360 later = exactly 3 x 120). CONFIRMED. The pass-14 output blob `cap_5ac36d1dbf2448ed.bin` (23,494,656 B) is byte-identical in both runs (cmp), i.e. the L is deterministic across two runs and two lagfx commits. CONFIRMED.

## 3. (b) What mapping 2 / mapping 9 hold, and how a skipped dispatch treats them
Host mechanism (CONFIRMED by code read + counters):
- Every dispatch segment creates its destination (and source) mapped objects anew; `msurf_unref` frees the host image with the last object; each creation does `ms_pull` = copy of the GUEST bytes (`mapped_created == mapped_uploaded`). After the segment the destination is written back to the guest (`exec_end bytes=33177600` appears in lagfx.txt for ran AND skipped segments, e.g. exec #15 line 1429).
- Reconciliation at log line 9551 (execs=125): `mapped_bytes_down 1,357,750,272` = 39 x 33,177,600 (mapping 2: 28 skipped + 11 ran) + 12 x 1,048,576 (mapping 9: the 12 skipped) + 3 x 16,588,800 (RGhA 1920x1080 passes) + 1,474,560 (early) with `mapped_written_back = 61 = 39 + 12 + 3 + 7`. `mapped_bytes_up 1,376,841,728` = 39 x m2 + 12 x m9 (dest pulls) + 11 x m9 (source pulls of the ran dispatches) + 3 x 16,588,800 + 8,294,400 + 737,280. Both are exact.
- Consequence: a skipped dispatch is an identity round trip on its destination (guest -> host -> same bytes -> guest). A ran dispatch changes only texels inside its extents (host test `arm64-compute-vtmts-margin-unit`, docs/s26-vtmts-margin-and-skip-tex.md section 4). So the content of mapping 2 / 9 is always "guest bytes + writes of ran dispatches". Class: 진단 완료. CONFIRMED (mechanism), UNKNOWN (the guest bytes themselves).
- Mapping 9 is NEVER written by anything that ran: its only writers are execs 29,47,65,83,87,91,...,115, all skipped (CONFIRMED). Every ran dispatch therefore samples mapping 9 as the guest left it (its pull is the 11 x 1,048,576 above). Skipping the producer = the consumer reads its initial / previous guest bytes. This is the indirect H2 path.

Texel values before / after each write (requested): there is NO captured data of mapping 2 or mapping 9 at any point before pass 14. pass 14's mapping-2 snapshot was skipped by the exec budget (`dropped_blobs=4`, `cap_bind img=0` for binding 23; 1509 the same), compute segments are not captured at all (no constant buffers, no extents, no dst offsets). The table is therefore:

| point | mapping 2 texel values | evidence |
|---|---|---|
| before exec #15 | no data (guest bytes) | UNKNOWN |
| after any skipped dispatch | identical to before | CONFIRMED mechanism |
| after each ran dispatch (11) | kernel output inside its extents; elsewhere unchanged; no data | UNKNOWN values |
| before pass 14 (as seen by the shader) | interior + corner opaque black, strips (B,G,R,A) = (0,135,0,255) | INFERRED from the pass-14 device output via the replay in docs/s26-pass14-draw27-green.md (0 differing 16-bit words); not observed |

## 4. (c) Zero-initialised memory vs. kernel output; is the margin ever written?
Kernel facts (AIR re-read of lib_001f7eb4d1e963ee, bitcode at offset 328, 9164 B, llvm-dis-18; all `i1` mode flags of the generic VTMTS source are folded to constants, no function constants): per thread 4 px x 2 rows; one `air.sample_texture_2d.v4f16`; (y,z,x) of the sample + (0,-0.5,-0.5); three half dots (1,0,1.4023) (1,-0.3438,-0.7139) (1,1.7725,0); alpha 1.0; `air.pack.unorm4x8`; one `air.write_texture_2d.u.v4i32`, executed only inside `extents[1]`. CONFIRMED (code read, not executed with real inputs).
- Sample (0,0,0,*) -> (B,G,R,A) = (0,135,0,255) exactly the strip texel. INFERRED link: strip = kernel(zero sample).
- A zero texel in mapping 2 (what a skipped direct writer leaves, if the guest bytes are zero) gives pass-14 output (0,0,0,0), not green (case (i), host verified). So the direct form of H2 cannot produce the L, whatever mapping 2's initial value is: zero gives alpha 0, opaque black gives black, only (0,135,0,255) gives green. CONFIRMED (replay results of the earlier doc).
- Is the margin written by any dispatch? The kernel never writes outside its extents, so "margin = untouched" would keep guest bytes. But the strips here are written, by ran dispatches: INFERRED from geometry, strong but not observed:
  - the 28 skipped -> mapping 2 dispatches = 7 per group x 4 groups = a 7 x 4 grid of 512x512 tiles = 3584 x 2048 = exactly the interior rectangle of the L analysis;
  - the 11 ran dispatches = 4 (one at the end of each 7-tile row) + 7 (one per tile of an extra row) = 4 right-strip tiles (256 x 512, x >= 3584, y < 2048) + 7 bottom-strip tiles (512 x 112, y >= 2048, x < 3584) = exactly the two strips; the corner (x >= 3584, y >= 2048) has no dispatch;
  - `groups=120` per 51-segment frame (identical in 1319 first print and 1509: 120 / 360 for 33 dispatches) fits 4 x 16 + 7 x 8 with a 32 x 32-thread group (4 x 2 px per thread: 256x512 -> 2 x 8 = 16 groups, 512x112 -> 4 x 2 = 8 groups). Not unique ((x,y) = (9,12) and (2,16) also satisfy 4x+7y = 120) and the thread-group size is not logged.
  - the dst offset / extents of the ran dispatches are in constant buffers that are not captured.
- Interior and corner: not written by anything that ran (INFERRED, same geometry). On the device they are opaque black after pass 14 (alpha 1; texel (0,0,0,0) would give alpha 0). So the guest's mapping-2 memory was not zero there at the start (opaque black written by the guest before exec #15, or by something not in this capture). UNKNOWN which.
- Host-side initial contents: the host adds nothing (images are filled only from guest bytes; `pages_skipped=0` in the 1319 print, so no absent-page hole is involved). The "zero" in mapping 9 is a guest value, not a host initialisation. UNKNOWN whether it is zero.

Class: kernel semantic 진단 완료; strip = ran dispatches over unwritten mapping 9 INFERRED (진단 완료 as inference, not proof).

## 5. What would the margin hold if the kernel had run on valid 541 data? (caveats)
- C1 (important, UNKNOWN): the same unconditional kernel converts YCbCr -> RGB at every stage. If the first stage (541 -> mapping 9) writes RGB, the second stage (mapping 9 -> mapping 2) converts again; an RGB-black mapping 9 (0,0,0,255) would then ALSO give (0,135,0,255). Only a mapping 9 that holds YCbCr-coded black ((R,G,B) = (128,0,128)) gives black. Which one the guest's first stage produces (and whether the second stage really uses this function; the logged function hash is 001f7eb4 for the first 8 segments only) is not decidable from this data. So "skipped producer" is a necessary link of the chain but NOT shown sufficient for the green, and executing the 541 path might leave the L unchanged. Do not read section 0.1 as "fixing 541 removes the L".
- C2 (UNKNOWN): the second stage samples mapping 9 as `texture2d<half>` while the guest describes it as mtl_format 53 (R32Uint) over the BGRA8 surface; the host binds it as a BGRA8 sampled image (earlier doc, 미구현). The sampler (`inSmp0`) of the ran dispatches (no tag 204: default sampler) and the source affine decide whether any sample falls outside the 512x512 source.
- C3: the tile geometry above is inferred; if the strip dispatches have other extents the conclusions of section 4 about which dispatch writes the strips change, the mapping-9 chain does not.

## 6. (d) Consumers of mapping 2
res_history (1319): `create task=2 ref=81 gen=305 3840x2160 exec=116`; `sample/bind ref=81 gen=305 binding=23` at exec 117 pass 14 draw 27 (pipe 63 hash e5ab734a6ed610d8, `fs_spv=42`, targets ref 79 RGBA16F + ref 80) and again at exec 127 pass 23 draw 41 (pipe_ref 31 hash bcb4dd47afecd28f, `fs_spv=42`, targets ref 103 BGRA8 + ref 104 RGBA16F, 2184x1344). No other event names this object in passes 1..143 (CONFIRMED). The pass-14 target (ref 79 gen 304) is then sampled by pass 15 draw 29 (n09) as documented; pass 23 is a second, independent read of the same texels, so it shows the same L if the texels are the same (not examined: its post image is captured, not compared here). Mapping 14 / 22 (later 3840x2160 surfaces, later frames) are outside the passes studied.
Class: 진단 완료, CONFIRMED.

## 7. Classification
| finding | class | level |
|---|---|---|
| 51 segments = 28 (541 -> m2) + 12 (541 -> m9) + 11 (m9 -> m2); only the 11 ran | 진단 완료 | CONFIRMED (log + res_history + counters) |
| mapping 9 is never written by anything that ran; ran dispatches read it as the guest left it | 진단 완료 | CONFIRMED |
| skipped dispatch = identity pull/write-back on its destination (exact byte reconciliation of `mapped_bytes_up/down`) | 진단 완료 | CONFIRMED |
| 541 source not materialised (skip) | 임시 안전조치 (skip) / 미구현 (541 sampling) | CONFIRMED |
| content of mapping 2 / 9 before / after any dispatch | 미구현 (no capture) | UNKNOWN |
| strips = outputs of the 11 ran dispatches over an unwritten mapping 9 (kernel(0,0,0) = (0,135,0,255)) | 진단 완료 | INFERRED (geometry + counts + AIR) |
| interior / corner are guest bytes (opaque black), not host initial contents | 진단 완료 | INFERRED |
| zero texel in mapping 2 is not green at pass 14 | 진단 완료 | CONFIRMED (host replay of the earlier doc) |
| valid 541 data would remove the L | 미구현 (undecidable) | UNKNOWN (C1) |
| mapping 2 consumers: pass 14 draw 27, pass 23 draw 41 | 진단 완료 | CONFIRMED |
| H1 / H2 / H3 | not decided | H2 (indirect, via mapping 9) is the best-supported reading; not proven |
| no library change, no clamp / colour correction / fallback / mask loosening, `LAGFX_422F_RGB541` untouched | -- | -- |

Observation, not a defect: every skipped dispatch still costs a full 33 MB pull + write-back of its destination (exec_end ~20 ms each); harmless for correctness.

## 8. What would decide it (no behaviour change)
1. Capture the compute segments' constant buffers 0/1 (dst offset / dimensions, source affine, extents) and the sampler of the 11 ran dispatches: confirms or refutes the 4 + 7 strip geometry.
2. Snapshot mapping 9 right before exec 31 / 89 and mapping 2 before / after exec 31 and 113 (needs `LAGFX_ARM64_DUMP_DATA_MAX_EXEC` above the 64 MiB exec budget): turns C1 and "is mapping 9 zero" into data.
3. If the capture shows mapping 9 non-zero opaque black before the ran dispatch and the strip is still green, the 541 path is not the cause (kernel semantic / second-stage sampling, C1 / C2); if it is zero, H2 holds and the open question is only what the skipped producer would have written.
