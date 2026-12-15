# S26 13:19 run, pass 14 draw 27: where does the green L come from? (shader / specialization vs. input)

Branch a5j-pass14 (base d173390). Data: `/tmp/s26-1319` (Galaxy S26 Ultra / Adreno 840, capture of passes 1..143, run 20261215-131921-619). Predecessor: `docs/s26-1319-quarter-and-green-l.md`.

Words used below: implementation done / host verified (lavapipe 25.2.8, llvmpipe LLVM 20.1.2, NO Metal oracle) / device-verified. NOTHING here is device-verified.
Every finding carries exactly one class: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현.

## 0. Answer
**(1) holds, (2) is excluded.** The green is the CORRECT evaluation of the pass-14 fragment shader on a source texture whose margin texels are (B,G,R,A) = (0, 135, 0, 255) (an L-shaped strip), not on a zero margin.
The defect (if it is one) is the content of mapping 2 (ref 81, 3840x2160 BGRA8) written by `VTMTSComputeFunction`, i.e. the VTMTS compute path / its inputs, and not the 48 KB runtime-specialized module, the pre-built n09 variant or the FB-fetch path.

Evidence in one line each (all host-verified, lavapipe):
- Original 278,444 B fragment shader (capture blob 42) and the regenerated 48,044 B module (id 03332713c22bd9ae) give BYTE-IDENTICAL 2184x1344 RGBA16F output (0 differing pixels) for every input tried (5 inputs, table in 3).
- Both reproduce the DEVICE image (pass 15's texture, blob `cap_5ac36d1dbf2448ed.bin`) with 0 differing pixels / 0 differing 16-bit words, when the source is: opaque black everywhere except G = 135 in an L (bottom strip y >= 2048, x < 3584, and right strip x >= 3584, y < 2048); the corner x >= 3584 && y >= 2048 stays opaque black.
- A zero margin does NOT give green: texel (0,0,0,0) gives output (0,0,0,0) (alpha 0, so not even the black of the device interior). The "all zero source" reading of the predecessor doc is refuted; the margin carries a non-zero, opaque, specific value.
- G = 135 is exactly what `VTMTSComputeFunction` writes for a source sample of (0,0,0,*): see 4. So the L is "VTMTS evaluated on zero planes / out-of-source samples inside its extents", written by the kernel, and the corner is different (not written, or sampled non-zero).

## 1. How it was run (reproducible)
Tool: `examples/render-replay.c` (`render-replay capture <dir> <outdir>`), same default pipeline resolver and the same `lagfx_a64_exec_*` path as the device. Tool-only changes in this branch (no library change):
- `RR_INJECT="idx=3 ref=81 w=3840 h=2160 bg=BBGGRRAA fg=BBGGRRAA rect=x0,y0,x1,y1 | file=raw.bgra"`: supplies a texture the capture could not snapshot (cap_bind img=0; here mapping 2 / binding 23). Texel bytes are BGRA memory order.
- `RR_TEX3D=46`: the capture index does not record the image type; binding 33..35 (ref 46) are texture3d in the shader (Dim3D descriptor), so ref 46 must be built as a 1-slice 3D texture (without it the draw is skipped: `desc_unbound texview`).
- `RR_FAIL_ORIGINAL=1`: sets the library's own unit-test hook `lagfx_specfs_test_fail_original` ("original build unavailable"), so the draw takes exactly the device's path (spec table, else runtime specialization from fragment buffer 0). Without it the ORIGINAL module is drawn.
- `RR_DRAWS=n,m`, `RR_PRE0=file` (slot-0 pre-state, load forced to Load; chains two draws of one pass), `RR_RAW=1` (raw readback next to the PNG), `RR_VERBOSE` prints the spec counters.
- the synthetic guest address space grew from 4000 to 8000 pages (second leaf page): pass 14 needs 80 MB (3840x2160 BGRA8 + two 2184x1344 RGBA16F).
- `tools/rgba16f-compare.py` (bit-exact compare against a capture blob).

PITFALL: the original module takes ~25 s on lavapipe (`g7-gpu-slow phase=x_wait ms=24655`, pipeline build 0.7 s); with the default 2 s bounded wait the readback is an UNFINISHED image (all zero, `g7-gpu-pending`). Always `LAGFX_VK_WAIT_MS=240000` for the original. The specialized module needs ~1 s (build 155 ms).

Command pattern (output in /tmp/a5j-out): `LAGFX_VK_WAIT_MS=240000 RR_PASS=14 RR_RAW=1 RR_TEX3D=46 [RR_FAIL_ORIGINAL=1] RR_INJECT="..." render-replay capture /tmp/s26-1319/export/dump <outdir>`.

Assumptions (stated, nothing else is assumed): the capture's pass-14 inputs are used as captured (vertex/index/constant buffer ref 21 gen 4 blob 59, buffers 48/52, textures 44/46/47, samplers 43/45, viewport/scissor 2184x1344, clear 0,0,0,0, slot 1 DontCare); mapping 2 is treated as a plain BGRA8 2D texture 3840x2160 (the device samples it through the same view type); its content is the injected one (that content is exactly what is unknown).

## 2. Regenerated module = the device's module (task b)
`g7-spec-rt-feat` line of the replay (cfg from the captured buffer: `0000000005010600000003000101ff000000000000000000000000000000ff000001030001000100000000010000000000000a00`, `result=nomatch` -> runtime specialization) is IDENTICAL to the device's (lagfx.txt ~9282): `pipeline_ref=63 id=03332713c22bd9ae 48044 B spv=1.4 instrs=3020 functions=2 blocks=308 ... in_locs=[2,3,4,5,6]`; resolved original `278444 B instrs=15820 functions=56 blocks=1320` also identical. Pass 13's module regenerates likewise (`id=dedf55fef85b4424 10588 B`). The specialization is deterministic from (original FS, 52-byte cfg), so the executed module can be rebuilt offline (see 6).

## 3. Results (task a/b; pixels of the 2184x1344 target; "green" = pixels bit-equal to the device bar value (-0.11901855, 0.5517578, -0.04162598, 1) = fp16 0xAF9E 0x386A 0xA954 0x3C00; device has 231,424 of them)
Source texture (BGRA8 3840x2160) per case; O = original 278 KB FS, S = regenerated 48 KB module. Device values at (1900,540) and (1000,20) are both (-0.1190, 0.5518, -0.0416, 1).

| case | source | O: green px | O: (1900,540) / (1000,20) | O: differing px vs device (16-bit words) | S == O |
|---|---|---|---|---|---|
| (i) | all texels (0,0,0,0) | 0 | (0,0,0,0) / (0,0,0,0) | 2,073,600 (2,767,872) | 0 px differ |
| (ii) | (0,0,0,0) outside the 3584x2048 top-left rectangle, opaque black (0,0,0,255) inside | 0 | (0,0,0,0) / (0,0,0,0) | 238,592 (932,864) | 0 px differ |
| (iii) | background fill G=135 opaque outside the rectangle (incl. corner), black inside | 238,592 | (-0.1190,0.5518,-0.0416,1) / same | 7,168 (21,504): the corner 128x56 | 0 px differ |
| (iv) | opaque black everywhere | 0 | (0,0,0,1) / (0,0,0,1) | 231,424 (694,272) | 0 px differ |
| (v) | opaque black + G=135 L (corner black) | 231,424 | (-0.1190,0.5518,-0.0416,1) / same | **0 (0)** | 0 px differ |

Orientation: the vertex shader flips v, so the source's BOTTOM margin lands on the target's top rows 8..63 (the predecessor doc said "top 112 rows"; the rectangle that matches is x < 3584 and y < 2048, i.e. margin at the bottom and right of the SOURCE). Case (ii)/(iii) first run with the rectangle at y 112..2160 produced green at the right bar only, which is how this was found.
Sweep (S module, uniform source (0,g,0,255)): g = 76..80 -> G_out 0.3105..0.3269 (not the bar); g = 135 -> (-0.11901855, 0.5517578, -0.04162598, 1) bit-exact; g = 134 / 136 differ in the last digits. So the bar value pins the source texel to G = 135 exactly (R = B = 0, A = 255).
Interior: opaque black source -> output (0,0,0,1) as on the device; outside the 1920x1080 content the target stays (0,0,0,0) (e.g. (7,7) in both).

### (c) pass 15 / variant n09
Pass 15 has two draws (28: pipe 60, 29: pipe 63 with n09 = pre-built 3,356 B module, cfg `...013b...` matched; `spec_built=1`). Inputs: texture ref 79 gen 304 = the DEVICE output of pass 14 (blob 62), cfg/buffers as captured. Draw 29 alone over a cleared target: original vs n09 -> 0 differing pixels (max |diff| 0). Both vs the device texture that pass 17 reads as "pre" (blob `cap_a4e40ea104bcf9be.bin`, 1920x1080): 2,539 px differ, max |diff| 0.0024; these are the low-value pixels (e.g. (1792,3) = (-4.6e-4, 2.2e-3, -1.6e-4, 1) on the device) that belong to draw 28, which replays as all-zero here (not investigated: pipe 60 with a vertex buffer, 48 indices; unrelated to the green). The green bars of pass 15's output are therefore reproduced from the device's own pass-14 output by original AND n09 alike.
Pass 13 (pipe 63, `dedf55fef85b4424`, gray gradient): original vs S (draw 26 only) 0 px differ; original vs the device post image 1,818,100 px differ by <= 0.000244 (fp16 ulp class, identical set for original and S).

## 4. Why G = 135: what the VTMTS kernel does (host-verified by reading the AIR, lib_001f7eb4d1e963ee)
`VTMTSComputeFunction` (llvm-dis of the extracted bitcode, no execution): per thread 4 pixels in x. For each: `air.sample_texture_2d.v4f16(src0HalfTexIndv0, inSmp0, coord)`; takes (y,z,x) of the sample, adds (0,-0.5,-0.5), then three half-precision dot products with (1,0,1.4023), (1,-0.3442,-0.7144), (1,1.7715,0) -- BT.601 FULL-range YCbCr -> RGB -- alpha 1.0, `air.pack.unorm4x8` (BGRA byte order), then one `write_texture_2d.u.v4i32` of the 4 pixels, only if the texel x/y lies inside the extents rectangle taken from constant buffer 1 element 1 (`left/top/right/bottom`).
For a sample of (0,0,0,*): Y = 0, Cb' = Cr' = -0.5: R = 1.4023*(-0.5) < 0 -> 0; G = 0.3442*0.5 + 0.7144*0.5 = 0.5293 -> unorm 135; B = 1.7715*(-0.5) < 0 -> 0; A = 255. That is exactly the margin texel (B,G,R,A) = (0,135,0,255) found above. Full-range BT.601 (not BT.709 video range as the predecessor assumed; its "texel 0.29-0.30" came from an inexact inversion of gain/matrix: the texel is 0.529 and the uber shader's gain/matrix map it to 0.5518 bit-exactly).
Consequence: the L strips are texels the kernel WROTE (inside its extents) from samples that were exactly zero in all four channels (source plane unwritten / outside the source texture with a zero border, or a zero plane fed by the host); the corner was not written by it or got a non-zero sample. The kernel itself never writes outside its extents (and leaves the surface content), so "margin = untouched surface" cannot produce 135.

## 5. Classification
| finding | class | state |
|---|---|---|
| Original 278 KB FS and the runtime-specialized 48 KB module (03332713c22bd9ae) are pixel-identical on lavapipe, 5 inputs | 정상 구현 | host verified |
| Regenerated module id/size/structure = the device's g7-spec-rt-feat (pass 14: 48,044 B; pass 13: 10,588 B) | 정상 구현 | host verified |
| n09 (pass 15 draw 29) == original, device bars reproduced from the device's own pass-14 output | 정상 구현 | host verified |
| FB-fetch path (dynamic rendering local read) gives the same result for both modules | 정상 구현 | host verified (lavapipe only; Adreno equality is shown only by the device image matching, see 0) |
| Device pass-14 output is reproduced bit-exactly (0 differing words) by lavapipe from the L source | 진단 완료 | host verified (the L source is inferred from the output, so this proves "output explained by this input", not "this was the input") |
| Zero margin (BGRA 0) does not make green; predecessor "zero margin" reading refuted | 진단 완료 | host verified |
| Margin texel = (0,135,0,255) = BT.601 full-range YCbCr(0,0,0) written by VTMTSComputeFunction | 진단 완료 | AIR read; not executed against the real inputs |
| Why the kernel saw zero samples in the L, and whether Metal would see the same (src plane content / sampler address mode `inSmp0` / extents) | 미구현 (not decidable here) | needs the compute capture in 7 |
| 4:1 byte mapping of the RGBA32Uint view of mapping 2 | 임시 안전조치 (assumed, unchanged) | not verified against Metal |
| render-replay tool additions (RR_INJECT, RR_TEX3D, RR_FAIL_ORIGINAL, RR_DRAWS, RR_PRE0, RR_RAW, 8000-page space) | 정상 구현 | host verified (unit test below) |
| Capture stores only the ORIGINAL fragment SPIR-V, not the executed specialized one | 미구현 (see 6) | proposal only |
| No library/host defect reproduced: no source change, no fallback added, no mask/spec loosened, no clamp/NaN/tone-mapping | -- | -- |

## 6. Should the capture store the executed specialized SPIR-V?
Not necessary for this question: the module is a pure function of (original FS blob, 52 cfg bytes in `cap_buf` ref 21 at the bound offset), both captured, and the replay regenerated an identical id/size/structure (2). Bytes would add ~48 KB per distinct module.
Smallest worthwhile change (NOT implemented: needs the cap_draw line format, writer `arm64_capture.c` ~l.1330, loader `lagfx_cap_load`, header doc and the capture unit tests, so it is not trivial): add `fs_run=<hex id>:<bytes>:<rt|tbl:name|orig>` to `cap_draw`, filled from `pp->fv[sv-1].rid` / the spec table entry in the spec branch of `draw_cmd_inner` (`arm64_exec_run.c` ~l.1760) via `cap_dinfo_t`. That makes "which module really ran" a captured fact instead of a log line, and lets a replay assert id equality.

## 7. Open points / what decides the rest
- The L is produced by VTMTS, whose dispatch arguments are not in the capture (render passes only; 40 of 51 compute segments were skipped `tex`, per-reason counter missing). Needed: for task 3 execs that write mapping 2 (log 1391..2778, exec #31 last before pass 14): constant buffers 0/1 (dst offset/dimensions, source affine, extents), the `inSmp0` sampler state (address mode / border: zero border vs clamp-to-edge decides whether Metal would also give zeros), the 4 source planes (size, first/last rows, zero or not), and the mapping-2 surface bytes before and after each dispatch. With the corner being black while both strips are green, the dst offset/extents of more than one dispatch (or a non-rectangular write) is the likely structure.
- Whether the guest really asks for a 3584x2048 content area inside 3840x2160 (the 128x56 target L) is consistent with the data but unconfirmed.
- Pass 15 draw 28 replays as all-zero here while the device has tiny non-zero values; unrelated to the green, not analysed.

## 8. Tests / verification state
- Existing: `arm64-replay-unit` (new `test_inject_and_va`: inject texel byte order, rect, empty rect, second-leaf page table and write), `arm64-capture-unit`: both PASS on lavapipe (run directly). With `LAGFX_TEST_DUMP` scene tests: 35 PASS, 5 FAIL, abort on /tmp/x0245/dump -- identical to the baseline binary built before this branch (/tmp/e-build), i.e. pre-existing, not caused by this change.
- No before/after regression test: no host defect was reproduced, so there is no fix to pin.
- implementation done: tool additions + this doc; host verified: everything in 3; device-verified: nothing.
