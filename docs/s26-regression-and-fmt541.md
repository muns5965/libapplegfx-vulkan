# Greeting-stroke stride: regression or not (task A) and Metal pixel format 541 expected values (task B)

Branch a5k-stride-541, base 86b98ab (= fix-strip-restart merge, contains the stride fix 86691a8). Build dir /tmp/a5k-build (HEAD) and /tmp/a5k-old-build (lagfx 63efbd1 + the new regression test copied in, scratch, not committed).
Data (read-only): `/mnt/user-data/uploads` (all `*g7_lagfx_*` / `*g7_cboot_*` logs, the 12-13 23:27 export zip), `/tmp/s26-1319`, `/tmp/y700-0813`, `/tmp/y700-1313`.
Status words: implementation (code exists) / host-verified (lavapipe or CPU model, NO Metal oracle) / device-verified (NOTHING in this document is device-verified).
Every finding carries exactly one class: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현. Labels: [log-shows] [png-shows] [source-says] [host-verified] [inferred] [unproven].

## 0. Result

**Task A: not a regression (stride defect present, unchanged, since 2026-07-20; the 12-13 23:27 run shows it too).** The planner's observation is true but misattributed: the clean "hello" / Chinese frames of 23:27 (swaps 479..502) were drawn BEFORE the stroke pipelines (vs 43d3b13b / fs 4cd952bb, PSO 76 / 16) were ever built in that run; the Japanese greeting frames after the build (swaps 512, 515) show the same streaks / diagonals as the S26 run. [log-shows, png-shows, host-verified]
**Task B:** the opt-in 541 path (LAGFX_422F_RGB541=1, default stays OFF, untouched) converts correctly to RGB (host-verified vs textbook), but it is NOT consistent with the consumer we know: VTMTSComputeFunction converts YCbCr -> RGB itself from the sampled (g, b, r) = (Y, Cb, Cr). Feeding it converted RGB converts twice: black -> (0,135,0) green, white -> (255,120,255). The exact green of the S26 "L" is the kernel's output for a zero sample. [host-verified model; consumer-side hypothesis inferred from AIR, unproven on a device]

## 1. Task A: per run

Stroke pipelines: log name vs=43d3b13b fs=4cd952bb (g7-pipe-final), SPIR-V naming vs 68a71aaf / fs 74b67082 (1448 / 1468 B on S26; the Y700 08:13 `g7-pipe-spvfeat` shows vs 42fbdd81... 1440 B, fs 74b67082, same two float4 inputs, `in_loc=2`; the 23:27 log `air2spv: dce 1868 -> 1440 / 2292 -> 1468`). Binding stride the host used: no log has a `g7-vb-stride` / `vbstride` line (grep 0 in all 13 logs); the only stride print, `g7-pipe-built vtx_stride=16`, is the DESCRIPTOR's stride, not the VkVertexInputBindingDescription's. So the binding stride is not logged anywhere; it is derived from source + host reproduction (section 3).
Pipelines are built at the first DRAW that selects them (`pipeline_for`, `arm64_exec_run.c:917`, called per draw at :1757, topology `prim|alt`), so "built" means "a draw reached it".

| run (Henge / lagfx) | device | stroke pipes (pipe_ref, built, vtx_inputs=2 stride=16, topo=1) | stroke draws executed | what the screen showed |
|---|---|---|---|---|
| 12-08 20:20 (e61b466), 12-11, 12-12 x2, 12-13 02:41 | Y700 | none (0 lines with 43d3b13b / 4cd952bb; `g7-vin-elim` 0, topo=1 builds 0) | N (never reached) | no stroke |
| 12-13 09:50 (6b16e98) | Y700 | none (topo=1 builds 4, other shaders) | N | 100 % alpha-only then 0.4 %; no stroke |
| 12-13 19:49 (17b8a0d) | Y700 | PSO 104 (blend), 113 (no blend), also vs 43d3b13b + fs 30c631b5 on 175 / 217 (fmt 44); built, stride 16 desc | Y (built at draw; draws=19972 total; per-pipe count not logged, draw_diag OFF) | black screen (0.02 % non-black); no PNG in the export |
| 12-13 22:22 (c2de6f8) | Y700 | PSO 186, 109 | Y (same reasoning; draws=538) | black screen; no PNG |
| **12-13 23:27 (63efbd1)** | Y700 | PSO 76 (line 57497), 16 (57510); `vtx_inputs=2 pso_attrs=2 vtx_stride=16` | **Y, but only late: build between op_swap 474 (line 43117) and 509 (57708); exec counter interpolation (exec 2268 of 1752..2280) puts it at about swap 507** | swaps 479..502 clean hello / Chinese, swaps 512 / 515 Japanese with streaks (section 2) |
| 12-15 08:13 (860884c) | Y700 | PSO 89, 182 (`g7-pipe-final topo=1`) | Y: `g7-draw` pass 280 pso 89 n=18, pso 182 n=52, 41.66..42.27 s, rt0 2184x1344 (at op_swap 74..76, the run ends at 78) | last swap image is swap 64 (3228 px non-black): no image after the stroke; no PNG |
| 12-15 13:13 (a1fac7a) | S26 | PSO 83 (blend), 110 (no blend); + 216 / 224 (same vs, fs 30c631b5, fmt 44) | Y: pass 246 pso 83 n=6 / pso 110 n=2 (rt0 120x157), pass 258 pso 83 n=345 / pso 110 n=105 (rt0 666x704), 29.4..34.3 s | quarter-size + L glow; brightest 172 / 204 / 259 at swaps 64 / 128 / 256 (no PNG) |
| 12-15 13:19 (a1fac7a) | S26 | PSO 105, 103, 81, 214 | Y: pass 192 pso 105 n=2153, pso 103 n=526, 33.9..41.4 s, rt0 2184x1344 (the `g7-draw` print is capped, 81 / 214 not listed) | PNG: swap 34..147 distorted stroke + green L |

Counts come from `g7-draw: new` lines (only runs with draw_diag on: 08:13, 13:13, 13:19); the 12-13 runs have no per-draw lines (draw_diag OFF), their "executed" rests on the build-at-draw rule above.

## 2. The 23:27 frames (PNG set in 5af489c5-g7_export_20261213-232711-557-2.zip, pixel scan + visual)

`g7-gpu-pipe topo[0 4 0 71 0]`; 79 draws captured, all of the early boot window (draws 46..140, `prim=3`, pipes 74 / 79): the stroke draws are not in the capture, no vertex data exists.
Display swaps (cboot `frame file ... swap=N`) vs the stroke build:

| PNG | swap | run time | shows | after the stroke build (about swap 507)? |
|---|---|---|---|---|
| chg_00 / 01 | 479 / 485 | 117.0 / 118.1 s | handwritten "hello" growing, solid white body, one-pixel multi-colour speckle fringe, a few thin dark lines at crossings | no |
| chg_02..03 | 491 / 495 | 119.9 / 120.4 s | Chinese stroke growing (a vertical, a "你" part) | no |
| chg_04 / 05 | 499 / 502 | 121.0 / 121.5 s | grey rectangle + "现在开始" label, "你女" strokes | no |
| chg_06 | **512** | 123.7 s | **Japanese: blob with horizontal 1-px rows, long diagonals in green / blue / yellow: the S26 picture** | **yes** |
| chg_07 | **515** | 124.2 s | the same, a larger streaky blob | **yes** |
| chg_08, last | 517, 384 s | 156 s | black | yes |

Evidence the streaks are the stride defect rather than something else: the same shape as `/tmp/s26-1319` swap 48 (horizontal rows, diagonals); `g7-gpu-image: swap=512` (printed after the build) reads `brightest=429.5000 at (771,510) raw=b65e7251562b003c` and a NaN pixel (`raw=007e...` at (1912,0)), i.e. out-of-range values like the S26's 172..259; no earlier swap image (1..256) has brightest > 1.0. [log-shows, png-shows]
Which pipelines drew the clean hello / Chinese frames: [unproven]. Candidates built in the same window (log lines 47636..49183): stage-in triangle pipelines (stride 48: 162 164 169 172 176 207 211 212 214 216 218) and pipe 70 (vs b3ff20df fs a08c83bf, LINE_LIST, vertex pulling, 0 inputs, no stride issue). The fringe speckles of those frames are a second, smaller artefact not analysed here.

## 3. When the floor was introduced and what it did on each date

`vin_build` (`src/vulkan/pipeline_build.c`), the single line `if (desc->vtx_stride >= off && desc->vtx_stride <= 256u) stride = desc->vtx_stride;` where `off += c * 4` per REFLECTED input (components, not attribute bytes):
- introduced by **c2bf452** (2026-07-20 13:11, "M2: descriptor-driven per-pipeline vertex stride"); kept by 8a36055 (07-20 17:05, "decoded PSO stride is authoritative", it dropped only the +8 B clamp), by d9d15cd (11-29, still `>= off`, `git show d9d15cd:... | grep` line 381) and at 63efbd1; 3a7745b (12-15 01:14) turned `off` into the per-stream `tight` with the same single-stream semantics; **86691a8** (12-15 13:49) is the first change of the rule.
- Behaviour: for two reflected float4 inputs `off` = 32 > decoded stride 16, so the decoded stride is rejected and `(off + 7) & ~7` = 32 becomes the binding stride, on every date. Before **d9d15cd** (11-29 21:39) the pipelines did not exist at all (the input with no traced source was refused: `LAGFX_VIN_UNKNOWN_SRC`), so there was no stride and no draw; d9d15cd made them buildable, which is when the defect became reachable. No log older than 12-13 19:49 contains these pipelines (the guest did not reach the stroke before).
- Host reproduction on the OLD tree (63efbd1, the 23:27 build): `tests/stroke-line-stride-lavapipe.c` + its three fixtures copied into a detached worktree: `FAIL: binding stride is the PSO's 16 bytes ... got 32`; `1296 stroke pixels differ from the CPU model`; `12 pixels outside the model's segments were written`. Identical to the numbers on a1fac7a (before the fix) in `s26-1319-greeting-distortion.md` section 4. [host-verified]
- Commits 63efbd1..d173390 touching vertex input / stride / vin_build / line topology (git log, `-- src/vulkan/pipeline_build.c pipeline.c` plus subject search): a3ada1b (12-14 08:07, primitive restart for STRIP topologies only; LINE_LIST unaffected), b87cded (12-14 21:33, step function / rate; stride rule untouched for per-vertex single streams), 3a7745b (12-15 01:14, multi-binding, same floor), fe1eb13 (12-15 09:19, instance / base-vertex push-constant path), 150e96c (BaseVertex / BaseInstance builtins), 3cd3586 + a79f14c (diagnostics only), 86691a8 (the fix). None changes the stride of the stroke pipelines before 86691a8; the old-tree test and the pre-fix test agree. Line topology: no commit in the range touches LINE_LIST creation.

## 4. Task A conclusion

**Regression: no (determined for the stride defect).** The same wrong stride (32) was in the code and (by the host reproduction) in the 63efbd1 binary; it affected every draw through these pipelines since d9d15cd made them build. What differed between the 23:27 Y700 run and the S26 / 08:13 runs is WHICH content reached the stroke pipelines when, not the stride: in 23:27 the clean hello / Chinese frames did not go through them (build at about swap 507), the Japanese ones did and are distorted. The "hello displayed correctly at 23:27" observation therefore does not show a pre-regression state.
Residual uncertainty: [inferred] the order build -> swap 512 rests on exec-counter interpolation (the build line sits 210 log lines before the op_swap=509 print) plus the PNG evidence; [unproven] which pipelines drew the clean frames; [unproven] that the streaks in 23:27 are only the stride (no stroke vertex data was captured, NaN / 429.5 are consistent with the section-3 mechanism of `s26-1319-greeting-distortion.md` but do not prove it).
What would settle it: (1) a 23:27-like run with `G7_DRAW_DIAG=1` (per-draw `g7-draw` lines with pso/vs/fs, first / last time, count) so the stroke draw start can be ordered against the swaps; (2) the binding stride in `g7-pipe-built` (class 미구현, proposed in the predecessor doc, not done here: small, but a behaviour-neutral log field I did not add because the task allowed fixes only for a defect); (3) a capture window covering the stroke pass (`LAGFX_ARM64_DUMP` pass range) to read the vertex data; (4) the fixed build on the Y700 and S26: streak gone => confirmed.

## 5. Task B: what the guest descriptor says, and what 541 is

Known (all [log-shows], S26 13:19 `lagfx.txt` lines 1401-1402 / 2114 / 11472, dump `index.txt` 572..678):
- texture description of the 541 mappings (mapping 1, 6, 7, 8, 15; ref 5..13): 48-byte tag-0x2f v1 object, type 2 (2D), **512x512x1, 1 mip, 1 sample, array 1, usage 0x1 ShaderRead, options 0x10, mtl_format 541**, `plane_index 0 (0xffff = not readable)`; description bytes `42 01 1d 02 00 02 00 00 00 02 00 00 01 00 00 00 01 00 01 00 01 00 10 00 ...` (0x021d = 541).
- surface descriptor (first32 logged, `g7-mapdesc-undecoded`): `bd 38 0e 00` (page list | 1), `66 32 32 34` = fourcc '422f' (0x34323266), +0x18 u64 = 0x080000 = **alloc 524288 = 512 x 512 x 2**, row 512 and first 0 from the `mapped` capture lines; mapping 1 / 15 differ only in the list word (0x0e38bd, 0x0ed5dd). **No plane count, plane offsets or plane strides are in anything logged**: only the first 32 of the 256 descriptor bytes (and the 0x64 the decoder knows) are printed; bytes +0x34.. (above the row field) are never shown.
- Plane bytes: none captured. The dump holds descriptions only (`mapped ...` lines, 8 of fourcc 34323266), no blob for the 541 mappings (`mtlfmt=541` matches 0 `cap_img` lines); passes 1..143 were captured and the 541 dispatches are in the compute path.
- The 541 textures are only ever described as ShaderRead; the destination of those dispatches is the 3840x2160 BGRA mapping 2 (the stale comments saying "3840x2160 '422f'" in `planar422.h:95` / `arm64_resources.c:965` are corrected in this branch: comment only).

What is public vs assumed about 541's layout:
| item | status |
|---|---|
| 541 = RGB8_422_2P, 2 planes, 4:2:2 | ASSUMED: the name comes from a reverse-engineered enum list (`planar422.h`), not from official Metal documentation (public MTLPixelFormat has GBGR422 = 240, BGRG422 = 241 and no 541). I did not read or use any other source. |
| surface = Y plane (512x512) packed directly before a full-height interleaved CbCr plane (256 samples x 512 rows, 2 B each), one pitch | ASSUMED but size-consistent: alloc 524288 = 262144 + 262144 fits exactly; the layout default (`LAGFX_422F_LAYOUT` default / consistent) is identical for this size; any other offset / padded rows is not excluded |
| Cb then Cr interleave order | ASSUMED (kCVPixelFormatType_422YpCbCr8BiPlanarFullRange convention from the fourcc) |
| chroma subsampling horizontal only, co-sited at the even pixel | ASSUMED (4:2:2 name); siting not recorded |
| value range | ASSUMED full (fourcc 'f' = full range; the kernel's own dots are full-range BT.601) |
| what a `texture2d<half>` sample of 541 returns | UNKNOWN (see below) |

What the consumer implies (AIR re-read, `s26-vtmts-margin-and-skip-tex.md` section 3, re-checked against the kernel test's `ref_pack`): VTMTSComputeFunction forms v = (s.g, s.b - 0.5, s.r - 0.5) and applies (1,0,1.4023) (1,-.3438,-.7139) (1,1.7725,0) = full-range BT.601, unorm8 pack. So it expects **g = Y, b = Cb, r = Cr** from the sample (the public GBGR422 channel layout), i.e. raw YCbCr, NOT RGB. [inferred; the kernel is generic: exec #31 dispatched it on a BGRA / R32Uint-described source and the output there was the (0,135,0) of a zero sample, `s26-pass14-draw27-green.md`].

## 6. How the opt-in path materialises 541 and which assumptions are ASSUMED (source)

`mapped_make` (`arm64_resources.c:1556-1570`) -> `ms_desc_541` (:990, plane 1 + 2 decode via `lagfx_guest_surface_decode_422f_plane`, `surface_writeback.c:206`: reads +0 / +4 / +0x18 / +0x20 / +0x28 / +0x30 / +0x60 only; Y at `first`, CbCr at `first + row * height` packed by default) -> one `VK_FORMAT_B8G8R8A8_UNORM` image of the luma size, msurf plane `MS_PLANE_RGB541` -> `ms_pull_541` (:1115): both planes read padding-free, `lagfx_p422_convert_rows` (`planar422.c`): integer BT.601 / full / nearest-chroma / alpha 255 into the BGRA stage buffer. Env knobs: `LAGFX_422F_MATRIX` (601|709), `LAGFX_422F_RANGE` (full|video), `LAGFX_422F_CHROMA` (nearest|linear), `LAGFX_422F_LAYOUT`, `LAGFX_422F_CBCR_OFFSET`. GPU writes are never converted back (`p541_skip_wb`). ASSUMED in it: (a) the sample is RGB (conversion on the host), (b) BT.601 + full range + nearest, left co-sited chroma, (c) Cb,Cr order and packed planes, (d) alpha 255. Default OFF (`lagfx_p422_rgb541_enabled`, test asserts unset and "0" are off). Not changed.

## 7. Tests (host, CPU model, no Metal oracle)

New `tests/planar422-541-expected-unit.c` (meson: `planar422-541-expected-unit`; links no Vulkan). Expected values come from an independent model written in the file (textbook BT.601, the kernel's dots with half quantisation), not from the library's constants. Checks (all PASS):
1. opt-in default off (unset and "0").
2. the device-shaped 0x64-byte descriptor (list|1, '422f', alloc 524288, 512x512, row 512, first 0) decodes to Y 512x512 @0 and CbCr 256x512 @262144 row 512; noise in +0x38..+0x5f does not move the planes (those bytes are not read: if a plane-offset field is there, the host ignores it).
3. an 8x4 synthetic surface in a flat byte array (Y bytes 0..31, CbCr 32..63): `lagfx_p422_layout_build` places CbCr at 32; the opt-in conversion of known triples is within 1 per channel of the textbook formula; (Y,Cb,Cr) = (0,128,128) -> RGB(0,0,0), (0,0,0) -> (0,135,0); swapping Cb / Cr in memory changes the red pixel (the order decides the colour).
4. kernel model under R (sample = Cr,Y,Cb) vs M (sample = what the opt-in path stores):

| texel (Y,Cb,Cr) | R: kernel RGB | M: kernel RGB | textbook RGB |
|---|---|---|---|
| (0,128,128) black | (1,0,1) | **(0,135,0) green** | (0,0,0) |
| (0,0,0) | (0,135,0) | (0,255,0) | (0,135,0) |
| (255,128,128) white | (255,254,255) | **(255,120,255) magenta** | (255,255,255) |
| (128,128,128) grey | (129,127,129) | (129,127,129) | (128,128,128) |
| (76,85,255) red | (255,0,1) | (177,0,0) | (254,0,0) |
| (16,128,128) video black | (17,15,17) | (0,134,0) | (16,16,16) |
| (235,128,128) video white | (236,234,236) | (255,121,255) | (235,235,235) |
| (255,255,255) | (255,120,255) | (255,0,255) | (255,121,255) |

Under R the kernel reproduces the textbook conversion (+-2: the kernel IS the converter); R and M agree only near mid grey and differ by > 100 on black and white. The "(0,0,0)" of black under R is (1,0,1): 128/255 - 0.5 = 0.00196, times 1.7725 times 255 = 0.9 rounds to 1 (half math); +-1 is the true tolerance.
5. sampler address mode at the plane edge, the out-of-range sample value and the kernel result (rgb only; alpha is not read by the kernel):

| address mode (Metal) / Vulkan | out-of-range sample rgb | kernel RGB, source black video (R / M) | kernel RGB, source white (R / M) |
|---|---|---|---|
| clamp_to_edge / CLAMP_TO_EDGE (the only state ever seen in a captured runtime sampler: `cap_samp addr 2`) | the edge texel | (1,0,1) / (0,135,0) | (255,254,255) / (255,120,255) |
| clamp_to_zero / CLAMP_TO_BORDER + transparent black (`sampler_map.c`) | (0,0,0) (+ alpha 0, or 1 for alpha-less) | **(0,135,0)** / (0,135,0) | (0,135,0) / (0,135,0) |
| border colour transparent black / opaque black | (0,0,0) | (0,135,0) / (0,135,0) | (0,135,0) / (0,135,0) |
| border colour opaque white | (1,1,1) | (255,120,255) / (255,120,255) | the same |

So a kernel store of (0,135,0) needs a sample of exactly zero RGB (or the double-converted black): zero border / clamp_to_zero out-of-range samples, a never-written source, or the opt-in path's black. The compute sampler state itself (the tag-204 table of tag-3 objects) is not logged (`samplers_created=1`, state words are inferred, device-unverified); the render-pass samplers captured in this run are all clamp-to-edge.

Self-consistency of the opt-in path: internally consistent (its conversion equals the textbook formula, its layout equals the one the 512x512 surface fits exactly); **not consistent with the consumer under hypothesis R** (double conversion). Under hypothesis M (a 541 sample returns converted RGB) the kernel would be wrong on a real Mac for black, which is implausible, so R is the more likely reading; which of them holds only a device capture settles.

## 8. Findings, classified

| # | Finding | Class | impl / host / device |
|---|---|---|---|
| 1 | Stroke pipelines got binding stride 32 since d9d15cd made them build (floor `>= off` since c2bf452, 07-20); 63efbd1 (12-13 23:27) has it (old-tree test FAILS 3 checks) | 진단 완료 (cause); the fix 86691a8 = 정상 구현 | fix yes / old and new tree yes (lavapipe) / no |
| 2 | 23:27 "clean hello" drawn before the stroke PSOs existed; Japanese frames after them show the streaks (swap 512 brightest 429.5, NaN) | 진단 완료 (order inferred from counters + PNG) | - / - / no |
| 3 | Which pipelines drew the clean hello / Chinese frames | 미구현 (undetermined; needs per-draw log) | - |
| 4 | binding stride not logged anywhere (`g7-pipe-built` prints the descriptor stride) | 미구현 | no / no / no |
| 5 | 541 surface descriptor: only 32 of 256 bytes logged; no plane offset / pitch / plane bytes captured; 512x512, alloc 524288, row 512, first 0 | 진단 완료 | - |
| 6 | 541 name / plane layout / Cb,Cr order / range / matrix / siting | 임시 안전조치 for the opt-in path (ASSUMED, default OFF, never writes back); the default path 미구현 (refused, 160 skips) | opt-in yes / its tests / no |
| 7 | Opt-in conversion = textbook BT.601 full (+-1), layout, off by default | 정상 구현 | yes / yes (CPU) / no |
| 8 | VTMTS kernel converts YCbCr -> RGB itself from (g,b,r); the opt-in path converts first => black -> green, white -> magenta | 진단 완료 (consumer inferred from AIR) ; fixing it (materialise raw (Cr,Y,Cb) instead of RGB) 미구현, not done: no default change, needs the device A/B | model yes / yes / no |
| 9 | Out-of-range sample by address mode (table above) | 진단 완료 (model) | - / yes (CPU) / no |
| 10 | stale "3840x2160 '422f'" comments (160 requests are all 512x512) | 정상 구현 (comment fix) | yes / - / - |

## 9. What only a device capture can settle
1. Full 0x64..0x100-byte surface descriptor of a 541 mapping (plane count, offsets, pitches), and the first bytes of its Y and CbCr planes (a `LAGFX_ARM64_DUMP` mapped-blob of mapping 1, bytes 0..64 and 262144..262208) - confirms the packed layout, the Cb,Cr order, black = Y 0 / C 128.
2. The sampler state word of the tag-204 table of the VTMTS dispatches (address mode at the plane edge).
3. Hypothesis R vs M: a LAGFX_422F_RGB541=1 run whose materialisation is raw (Cr,Y,Cb) vs RGB would show whether the green L or the black frame follows (this would be a new experiment flag, not done here).
4. `G7_DRAW_DIAG=1` on the Y700 to order stroke draws vs swaps (task A).
