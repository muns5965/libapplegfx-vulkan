# S26 run 20261217-025725-013: why replay does not reproduce the device's 0xFF00FF00 in dispatch 9 (2026-12-19)

Scope: host-only analysis of the compute capture (`LAGFX_ARM64_DUMP_COMPUTE=vtmts`; index.txt + `ccap_*.bin`, 204 dispatches, 172 data files used) with `tests/arm64-compute-ccap-replay-unit.c` on lavapipe.
No device result was available for this note. "Established" = read from the capture / counted / computed on the host. "Estimate" = a reading that the capture cannot confirm. The test is a diagnostic, not a Metal oracle.

## 0. Verdict (data shortage / execution failure / output mismatch)

| candidate | verdict | basis |
|---|---|---|
| data shortage | NOT the cause for what the kernel reads; partial for what we can compare | the source snapshot (mapping 9, Metal fmt 53, 512x512) is complete (1,048,576 of 1,048,576 bytes), B0..B3 are complete (4 x 16,384 B, note=ok), the library and spv hash are known; the destination post is captured only for rows 0..63 and 2096..2159 of 2160 (section 3) |
| execution failure on the device | NOT the cause | `cap_cdisp id=9 status=ran reason=ok`; device log: `segments_run=204 segments_not_run=0`, `skipped[no_pipe=0 unbound=0 ... tex=0 mapped_view=0]`, `g7-gpu-fmt53: uintview=ON views_made=44 bindings_refused=0`; the destination words changed (0 -> 0xFF00FF00) |
| output mismatch | THE cause (established for the executed kernel and bindings; the exact Adreno sample value is an estimate) | the device ran the float YCbCr kernel (spv e0ed19dd, the same hash as all 204 dispatches) on a dispatch whose B0 is the integer consumer's (pixel-unit affine 1.0) and whose source is an R32_UINT view; a float kernel reading an integer-typed view has no defined result on Vulkan, and the host has no way to produce the Adreno's value |

Two new facts that were not in the earlier notes (both established, section 5): (a) with this B0 the float kernel reads only FOUR source texels, the corners of the 512x512 mapping 9; (b) the all-0xFF00FF00 device output therefore constrains only those four words, and they all have alpha 0xFF (negative as int32 and as float32).

## 1. Does dispatch 8's output feed dispatch 9 (chain)?

Established:
- Device: dispatch 8 `post` of binding 1 (mapping 9) and dispatch 9 `pre` of binding 0 (mapping 9) have the same hash `98e0b62504bae17a`, 1,048,576 bytes each, byte-identical (the test compares the bytes, `report_capture`). Same for the next pair: dispatch 17 post = dispatch 18 pre = `cf856aca80a85479`. The pairs (26,27) and (35,36) cannot be checked: their snapshots were skipped (budget).
- Dispatch 8's 541 source differs from dispatch 17's (raw_y hashes differ), so the tiles are not repeats.
- Replay A (dispatch 8 on lavapipe, captured inputs): 246,573 of 262,144 words (94.060%) equal the device post, max byte difference 1 (unchanged by 55de6f1).
- Chain C (dispatch 9 with replay A's output as its source instead of the device's snapshot): float kernel + BGRA8 UNORM view: 0 of 16,384 rect words differ from the run with the captured source (only four texels are read, section 5); integer kernel: 1,244 of 16,384 rect words differ (the 5.9% of dispatch-8 words where replay A is off by 1 per byte reach the copy). Neither chain gives 0xFF00FF00.
- Conclusion: the 8 -> 9 chain is real on the device, and the chain is not the reason the host does not reproduce 0xFF00FF00.

## 2. Truncation / missing data

Established (test `report_capture`, `tools/ccap-int-writemap.py`, python size check of every referenced file):
- 1,375 `cap_csnap` records: 541 status ok, 834 skipped with reason `budget` (all of them for dispatches >= 21: window `max_total=134217728`, `cap_ccap_sum bytes=214614016`). Every ok record's file exists and its size equals `bytes` (0 mismatches). No file is truncated.
- Dispatch 8: pre/post full snapshots, raw_y and raw_c (262,144 each), desc. Dispatch 9: source (mapping 9, mtlfmt 53) pre full 1,048,576 B + desc; destination (mapping 2, 3840x2160) pre/post only as row bands: rows 0..63 and rows 2096..2159 (983,040 B each of 33,177,600).
- B0..B3 of all 204 dispatches are stored (note=ok), so every dispatch's affine/extents are known even where no image was kept.
- Not captured: destination rows 64..2095 of dispatch 9, i.e. rows 64..511 of its written rectangle (114,688 of 131,072 words): whether they hold 0xFF00FF00 is unknown.

## 3. 0xFF00FF00 words in the device post (exact)

Established (device post `fee4938878fc5b49`, rows 0..63, 3840 words per row):
- 0xFF00FF00: 16,384 words (of the 245,760 words of the band, and of the 16,384 words of x 3584..3839 x y 0..63 = 100%). Bounding box x 3584..3839, y 0..63, a full rectangle (256 x 64). The pre words there were all 0 (16,384 of 16,384); no word outside x 3584..3839 changed.
- Dispatch 9's extents (B1 left/top/right/bottom = 896,0,959,511 view texels, offset (3584,0)) put its written rectangle at x 3584..3839, y 0..511 = 131,072 words; the captured 64 rows hold 16,384 of them (12.5%). Rows 64..511 (114,688 words) were not captured.
- Rows 2096..2159: pre == post, all 245,760 words are 0 (the dispatch cannot write there).

## 4. View selection, float kernel vs integer kernel (dispatch 9, captured inputs)

Rect = x 3584..3839, y 0..63 (16,384 words); "classes" = the four constant words the float kernel produces (section 5). `validation` = lavapipe validation messages. "Before" is fe962cf (the commit the device ran), "after" is 55de6f1 and later (HEAD of this worktree); both built and run in this session with the same test file.

| kernel | view (knob) | before (fe962cf) | after (55de6f1+) |
|---|---|---|---|
| float (capture's lib 001f7eb4) | R32_UINT (`LAGFX_FMT53_UINTVIEW=1`, the device's setting) | runs; 1 validation message (VUID-vkCmdDispatch-format-07753, float shader / integer view); all 16,384 words 0xFF008700 (= the all-zero-sample value); 0 words equal the device | REFUSED: not run, `skip_tex` 1, destination untouched, 0 validation messages |
| float | BGRA8 UNORM (`UINTVIEW=0`) | runs, 0 validation; classes 0xFF008700 0xFF008500 0xFF008700 0xFF187900 (a plausible reading of the colours, not 0xFF00FF00) | same |
| float | R16G16_SFLOAT (`LAGFX_FMT53_RAWHALF=1`, low 16 bits as half) | runs, 0 validation; classes 0xFF008700 x3, 0xFFFF0000 | same |
| integer (fixture `real_vtmts_intread_s26.metallib`) | R32_UINT (`UINTVIEW=1`) | runs, 0 validation; the rect is an exact copy of the source words (16,384 of 16,384 equal, max byte diff 0) | same |
| integer | BGRA8 UNORM (`UINTVIEW=0`) | runs with 1 validation message (integer shader / float view); garbage floats (0x3dc0c0c2 ...) | REFUSED (skip_tex 1) |

No cell reproduces the device's 0xFF00FF00 (0 equal words in all). The integer kernel (the kernel a guest uses with an R32_UINT-typed texture and a pixel-unit affine) is the only combination whose output is meaningful; the device did not run it (spv hash e0ed19dd on all 204 dispatches, `lib_hash` is the cached kernel's).

## 5. Which input gives 0xFF00FF00 (inversion)

Established on the host (real float kernel on lavapipe; sample supplied through the RAWHALF view = (half h, 0, 0), plus the closed-form model of the kernel's arithmetic, which the runs match within 1 per byte):
- Kernel arithmetic (docs/s26-pass14-draw27-green.md section 4): Y = s.y, Cb = s.z - 0.5, Cr = s.x - 0.5; R = Y + 1.4023 Cr; G = Y - 0.3442 Cb - 0.7144 Cr; B = Y + 1.7715 Cb; A = 1; unorm8.
- 0xFF00FF00 means R = 0, G = 255, B = 0: R <= 0.00196, B <= 0.00196, G >= 0.99804. For a single-channel integer texture the sample is (x, 0, 0): then B = -0.886 (0), and 0xFF00FF00 holds exactly for x <= -0.6561 (finite). Measured: h = 0xB900 (-0.625) -> 0xFF00F900; 0xB940 (-0.65625), -0.664, -0.672, -0.6875, -1, -2, -4, -100, -1000, -8192, -65504 -> 0xFF00FF00. x = 0 -> 0xFF008700, x = 0.5 -> 0xFF002C00, x >= 2 -> 0xFFFF0000. (-inf, +inf, NaN give 0xFF000000 on lavapipe; the model says -inf -> 0xFF00FF00 and +inf -> 0xFFFF0000; the host result for inf/NaN is a host arithmetic detail, not evidence.)
- Which texels are read: the capture's B0 for dispatch 9 is the INTEGER consumer's (offset 3584,0; affine m = 1,0,0,1,0,0 in pixel units), while dispatches 1..7 (float kernel, 541 source) carry m = 1/512 normalized scale. The float kernel multiplies the pixel position by m and samples with the default sampler (linear, clamp-to-edge, no guest sampler: `default_unset`). With m = 1 the coordinate is ~ the pixel index, so the rect collapses to four classes: dest (0,0) reads texel (0,0); row 0 x>=1 reads (511,0); column 0 y>=1 reads (0,511); everything else reads (511,511). Measured on lavapipe with the UNORM view: exactly 4 constant classes cover all 16,384 words (3 distinct values), `uni = YES`.
- The four words in the captured source: (0,0) 0xFF181816, (511,0) 0xFF0B090A, (0,511) 0xFF141412, (511,511) 0xFF5F4630. (Dispatch 18's four: 0xFF141414, 0xFF694F38, 0xFF110E09, 0xFF171715.) All have alpha 0xFF.
- Readings of an R32_UINT texel by a float shader, run through the real kernel (HYP lines of the test; the reading is fed as the sample):

| reading | corner inputs | lavapipe kernel output | verdict |
|---|---|---|---|
| H0 zero (unwritten source) | 0 | 0xFF008700 | no |
| H1 word as float32 bits -> half | -inf x4 (every word is a negative finite float32, all R bytes < 0x80, so no NaN among the four) | 0xFF000000 (inf: host-specific; the model gives 0xFF00FF00) | open |
| H1s same, conversion saturating to -65504 | -65504 x4 | 0xFF00FF00 for 16,384 of 16,384 | consistent |
| H2 word as int32 -> float -> half (about -1.5e7) | -inf x4 | 0xFF000000 (same inf caveat) | open |
| H2s same, saturating | -65504 x4 | 0xFF00FF00 for 16,384 of 16,384 | consistent |
| H3 word as uint32 -> float (4.28e9) | +inf x4 | 0xFF000000 (model: 0xFFFF0000) | excluded by the model (R would be 255) |
| H4 low 16 bits as half (the RAWHALF meaning, Apple P1 measurement) | 0.0020, 0.00015, 0.00099, 6.19 | 0xFF008700 x3, 0xFFFF0000 | excluded (not uniform) |
| H5 high 16 bits as half | NaN x4 | 0xFF000000 | excluded |

Estimate (not established): the Adreno's sample for this binding is a large NEGATIVE value in x with y = z = 0, i.e. the texel read as a signed integer or as float bits with the sign set (alpha 0xFF puts bit 31 on every word). The capture cannot say whether the hardware gave -inf, a saturated -65504, or another value <= -0.656; nor what Adreno does for y, z (assumed 0), nor whether the half conversion saturates. Any x <= -0.656 in the four texels gives the device's output; a different (y, z) is possible in principle (R <= 0.002, B <= 0.002, G >= 0.998 describes the solution region).

Also established: the all-0xFF00FF00 result tells nothing about the other 262,140 source words: the dispatch reads four texels only (so dispatch 9's device output cannot be used to verify the source picture or the dispatch-8 output).

## 6. The unwritten bottom-right corner (7,168 texels) from the same data

Established (python over B0/B1 + grid of all 204 dispatches; `tools/ccap-int-writemap.py` gives the per-exec maps; B0/B1 present for all 204):
- Four 3840x2160 destination surfaces (mappings 2, 14, 22, 29), one per 51-dispatch cycle (dispatches 1-51, 52-102, 103-153, 154-204). Per surface: 28 float-kernel 541 dispatches (7 x 4 tiles of 128x512 view texels) + 11 integer-style consumers (mtlfmt 53: 4 right strips at x 3584, 7 bottom tiles at y 2048) = 39 writers, plus 12 intermediate-producing dispatches (541 -> mapping 9, 12 = 4 right + 7 bottom + 1 corner).
- Union of the written view texels (extents clipped to the grid): 2,066,432 written once, 0 written twice, 7,168 never written, in every one of the 4 surfaces; the unwritten box is x 896..959, y 2048..2159 (view texels) = pixels x 3584..3839, y 2048..2159 = 64 x 112 texels = 256 x 112 pixels. 2,073,600 - 2,066,432 = 7,168.
- The 12th intermediate dispatch of each cycle (51, 102, 153, 204: 541 -> mapping 9, extents 0..127 x 0..511) is followed by no consumer: the corner consumer (offset (3584,2048), 2 x 2 groups) never appears. The device log supports "not dropped by lagfx": `segments=204 ... skipped[...]=0`, `segments_not_run=0`, `ignored=0 unsupported=0 bad=0`, 204 seen = 204 captured; so the corner dispatch was not issued as a compute segment that lagfx received (whether the guest issues it some other way is not known).
- Device-state check: in the 20 dispatches with snapshots, x 3584..3839 of rows 2096..2159 is 0 in every post band (the bottom strip tiles that would write y >= 2048 are dispatches 38..50, whose snapshots were skipped), so the capture gives no device pixel of the corner after the cycle; the 7,168 figure rests on B0/B1 and on the dispatch list, not on device pixels.
- The corner is 7,168 texels x 4 = 28,672 pixel words of the BGRA8 surface; the measured L (docs/s26-green-l-tile-geometry.md) is the area outside the 3584x2048 rectangle; this is the same region the earlier analysis called the tile remainder.

## 7. Reproduce

```
LAGFX_REPLAY_CCAP_DIR=<dir with index.txt, ccap_*.bin, lib_*.bin> LAGFX_REPLAY_INTLIB=tests/fixtures/real_vtmts_intread_s26.metallib \
  LAGFX_REPLAY_PART=basic|matrix|sweep|hyp  build/tests/arm64-compute-ccap-replay-unit
```
`basic` (default) = replays A, B, C, B-int, C-int + the capture facts (sections 1-3); `matrix` = section 4 + the chain; `sweep` = which texels are read + the sample sweep; `hyp` = the readings table. Each replay keeps about 100-130 MiB of host memory (lavapipe images, harness), so the parts are separate runs (all parts in one process exceeded 3 GiB and was killed by the OOM killer on a 7 GiB machine). "Before" numbers: build the same test file against fe962cf (the margin harness needs the 2-line `MEM_SIZE` change of 8305ef9).

## 8. What this capture cannot tell

- The Adreno's value for a float-typed read of an R32_UINT image (no device run of the refused/legal variants exists); H1/H2 (inf) vs H1s/H2s (saturating) cannot be told apart from the output alone.
- The device pixels of dispatch 9 outside rows 0..63, and of dispatches >= 21 (snapshots skipped by the budget).
- Whether the guest's own library for dispatch 9 was the integer kernel (the capture records the cached kernel's `lib_hash`; see the kernel-cache notes); this note only shows that the executed module was the float kernel and the bindings were the integer consumer's.
- Why the corner consumer is absent from the dispatch stream.
