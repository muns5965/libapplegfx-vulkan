# Y700 run 20261215-081320-898: reconstruction of the passes before the Swap-64 NaN (mapping 4)

Status: ANALYSIS OF ONE LOG, no source change. Evidence = `lagfx.txt` of the run (APK Henge b90edc2, lagfx 860884c, a host-ancestor of HEAD aeba2d6; all diagnostics off except `G7_DRAW_DIAG`, `LAGFX_PIPELINE_MATRIX`, `LAGFX_AIR_CAPTURE_DIR`; header in `cboot.txt` line 3). Line numbers below are `lagfx.txt` line numbers. Logs are not copied into the repo. There is no Metal oracle: every statement about what Metal / the guest *means* is marked INFER.

Class labels used: **정상 구현 / 임시 안전조치 / 진단 완료 / 미구현**.

## 1. Short answer

* CERTAIN: the NaN lives in the 960x540 top-left quarter of mapping 4 (bbox (8,0)-(959,499), 2240 px, sign bit clear, raw `007e007e007e003c` = RGB quiet NaN, A = 1.0; line 19854-19855).
* CERTAIN: the only pass in the frame that draws into mapping 4 with a 960x540 scissor is **pass 166** (line 19579: target 1920x1080, vp (0,0,1920x1080), sc (0,0,960x540)). Pipelines 103 (quad, 6 idx, premultiplied blend) and 140 (fullscreen triangle, 3 idx, framebuffer fetch) are used there for the **first time in the whole run** (g7-draw rows, lines 26475-26476: `first=35775ms` / `35782ms`).
* INFER (strong, not proven): the NaN is written by pass 166 draw 1 or draw 2, or carried through them. The log has no per-draw readback, no NaN attribution (`g7-nan-*` count 0 in `lagfx.txt` and `cboot.txt`) and no shader bytes for pipe 103 / 140, so the producing draw is **not identified**.
* CERTAIN: a selection bias in the probe: `g7-gpu-image` runs only when the GPU-content swap counter is a power of two (`arm64_resources.c:3462`); the display alternates mapping 4 / 1 from swap #3 on (`g7-pvg-gamma op8` descs: odd swaps = mapping 1, even = mapping 4; checked for #1-#64), so **every probed swap (1,2,4,...,64) except #1 is mapping 4 and mapping 1 was never read back**. "Black through swaps 1-32" is a statement about mapping 4 only.

## 2. Frame 64 = lines 19363 (op8 #63, mapping 1) to 19840 (op8 #64, mapping 4)

Swap #62->#63 is 40 lines (19323-19363), #63->#64 is 477 lines: frame 64 is the first frame with real composite work. Passes seen by `g7-draw-region` (first draw of a new target / viewport / scissor combination) and the draw lines in between; pass numbers are the log's; `idx` = indexed draw, vertex counts from `translate_render_draw_indexed`:

| pass | line | target (VK fmt 97 = RGBA16F unless noted) | pipe_ref (vs/fs AIR hash) | draws / scissor |
|---|---|---|---|---|
| 155 | 19415 | 96x64 ref111 | 64 (b3ff20df/a08c83bf, uber ColorProgram, fbfetch, pre-built spec module n19) | 1 idx=3, sc 96x27 |
| 156 | 19431 | 128x64 ref66 | 59 (636d180b/3213e6a3) | 2 idx=48 |
| 158 | 19455, 19459 | 128x64 ref113 | 64 (spec n11); 93 (bd51e6bc/e0ffda4e, blend) | idx=3; 2x idx=6 |
| 160 | 19493 | 1224x804 ref127 | 99 (bd51e6bc/ac5e593e, blend 1/7) | 1 idx=6, sc full |
| 161 | 19502 | 960x540 ref130 (att1 ref131) | 59, 101 (bd51e6bc/e0ffda4e, no blend) | idx=48, idx=6, sc 960x540 |
| 162 | 19525 | 122x70 ref132 | 59, 65 | idx=48, idx=6 |
| 163 | 19535 | 960x540 | 59 | idx=6,48,6, sc 79x53 |
| 164 | 19547 | 122x70 | 59 | idx=48, sc 81x55 |
| 165 | 19557 | 960x540 | 59 | idx=48, sc 81x55 |
| **166** | **19579** | **1920x1080 ref110 = mapping 4** (att1 ref122) | **103** (bd51e6bc/2632b886), **140** (cf2530a7/e82eede2) | idx=6, then idx=3; vp (0,0,1920x1080), **sc (0,0,960x540)** |
| 167 | 19601 | 64x64 ref141 | 65 (idx 54,24,24), 64 | sc 25x24; sc (2,2,4x3) |
| 168/169 | 19621/19631 | 128x64 | 59, 148 | small |
| 170 | 19669 | 64x64 ref143 | 148, 64 | idx=6, idx=3 |
| **171** | **19691** | **1920x1080 ref110 = mapping 4** (att1 ref122) | **64** x7 draws, idx=3, first sc (463,406,34x34) | draw 5 NOT_DRAWN (see 5); scissors of the other draws are not logged |
| - | 19783 | BLITOP CopyFromBufferToTexture, 17x23 texels | | small upload |
| - | 19832 | one non-indexed draw `v=6` (target not logged) | | immediately before op8 #64 |

New mapped input in this frame: `g7-mapdesc` line 19476: task 2 ref 129 mapping 5, mtl_format 80 (BGRA8), ShaderRead, **3840x2160** (the same size class as mapping 6 at line 9056, also 3840x2160). 3840x2160 / 4 = 960x540 = target of passes 161/163/165 (INFER: a 4x down-scale chain of this surface; the texture binds of the draws are not logged, so the link is not proven).

Pass 166 detail (certain unless marked):
* pipe 103 gen 30: built here for the first time (19574-19576 `g7-pipe-final`): n=2 attachments, independent blend, a0 fmt 97, blend ON, `rgb=1/7/0 a=1/7/0` (Vulkan enum: src ONE, dst ONE_MINUS_SRC_ALPHA, op ADD = premultiplied "over"), wm 0xf; a1 blend off, **wm 0x0**; `fs_out=0x1 unwritten=0x2` (the FS writes only output 0; attachment 1 is masked off, not written); 4 vertex inputs, stride 48, 7 bindings. FS SPIR-V: 4260 B, 239 instrs, 8 blocks, 3 selects, 1 ExtInst, 1 image sample, 4 FConvert, caps Float16/Int16/Int8/16-bit storage (19575).
* pipe 140 gen 31: no blend, a0 wm 0xf, a1 wm 0x0, FS 944 B / 59 instrs / 1 block / no ExtInst / `img_rw=2` = framebuffer fetch (reads attachment 0, rewrites it), vs cf2530a7 1968 B (19589, 19590). Draw 2 is one triangle (3 idx).
* Draw 2's own viewport / scissor is not logged (`g7-draw-region` prints only the first draw of a combination). That Metal keeps scissor across draws and so pipe 140 is also clipped to 960x540 is INFER; the NaN bbox ⊂ 960x540 is consistent with it.
* Load / store action of pass 166's attachment 0: **not in the log** (`g7-gap-pass` exists only for the later gap capture). Vulkan keeps DONT_CARE as DONT_CARE (`arm64_exec_run.c:1893`, `color_load_op.h`, `dontcare_mode=OFF` in the header), so a guest DontCare on ref 110 would show tile garbage; **not determinable**.

## 3. Everything that drew into mapping 4 before the NaN (g7-draw summary rows, lines 26457-26480, 31613; `rt0_map=4`)

| key (first pass / draw) | pso (vs/fs) | role (INFER) | count in run |
|---|---|---|---|
| 11 / 1, line 1376 | 79 (5fe1a87a/cb2fc9b5), no blend, **full 1920x1080 scissor** | background fill, ref 1 (swap 1) | 1 |
| 12 / 1 | 84 (d18d5c9a/9778e680), blend | menu-bar piece | 1 |
| 32 / 2 | 93 (bd51e6bc/e0ffda4e), blend 1/7, ref110 | small sprite (the animated 22x13 px region of swaps 4-32) | 61 draws, 29812-36218 ms |
| **166 / 1** | **103**, ref110 | composite from a sampled texture | **3** (first 35775 ms) |
| **166 / 2** | **140**, ref110 | fbfetch fullscreen triangle | **2** (first 35782 ms) |
| 171 / 1..7 | 64 (uber A2Xghfc) | ColorProgram / gamma | 1 NOT_DRAWN (draw 5), others drawn |

So before frame 64 the log shows exactly one full-screen draw into mapping 4 (pass 11, swap 1) and then small sprites. Swap images 1-32 agree: nonblack 299 / 76 / 232 / 235 / 233 px in a 22x13..24x38 region at the top (lines 1462, 9803, 14093, 14944, 16529). Alpha is 255 everywhere (`alpha_nonzero=2073600`): black opaque. At swap 64 `alpha_nonzero=2073460`, i.e. 140 px with alpha 0, and 3228 nonblack of which 2240 NaN: 988 other changed pixels (not described further in the log).

Passes 11/12 are the only draws into the first mapping-4 texture (ref 1, line 1361); mapping 4 was re-created later (line 9750), pass 32 onward targets ref 110. The probe takes the first live texture object whose `ms->mapping == 4` (`arm64_resources.c:3396`); that it read ref 110 is INFER (the swap-8..32 hashes change with the pass-32 draws).

## 4. Why most of the frame stays black in swaps 1-32 (what the log supports)

1. Selection bias (certain, section 1): only mapping 4 was ever read back.
2. Mapping 4 simply received little (certain from the draw rows): one full fill (pass 11) plus sprites; no draw of a size class >= 960x540 exists in the log before pass 160-166. The 960x540 / 1224x804 targets, the 3840x2160 texture in this role and pipes 99/101/103/140 first appear in frame 64.
3. The guest-side reason (why it draws nothing large for 60 frames) is not in the log. INFER: damage-driven redraw of two alternating drawables; the first big composite arrives at frame 64.
4. Draws skipped: `no_pipeline=3` (line 26431, 26481) are: pass 17 draw 1 (pso 64, target 2184x1344 ref67, 28696 ms), pass 25 draw 1 (pso 33, 2184x1344 ref56 fmt 44, 29674 ms) and **pass 171 draw 5 (pso 64, mapping 4, 35955 ms, line 19752)**. All three are the uber `A2Xghfc` module (`vk_build_or_bind`, vkCreateGraphicsPipelines -13; line 19748/19750, SSA variant also failed: 340 of 353 locals). The first two target unmapped 2184x1344 images and do not write mapping 4; the third does, but a skipped draw leaves old content, it cannot create NaN. Its constants (b4 = 2.4,2.4,2.4, line 19752) look like a gamma-2.4 step (INFER). The failure class is the known Adreno 730 `-13` (`docs/adreno730-pipeline-13-analysis.md`).
5. `mapped_unsupported=240` is **not** the display path: all `by_site[0]` (descriptor does not decode, line 26433); the logged kind is `mtl_format 541` / fourcc `f422` (mappings 5 and 7, lines 1560, 2245, 11094: 100+ occurrences by line 11094). Unrelated to the mapping-4 draws unless a draw samples such a mapping; not logged.
6. `g7-pvg-gamma lut-probe swap#N task=2` reports `match=0 finite=0` in swaps 1, 2, 3, 32 and 64 alike (lines 1456, 1493, 9193, 16525, 19850) and its `head16` is `4d544c42` = "MTLB": VA 0x118000 of task 2 is a metallib, not a LUT. Constant over the run, so it is no explanation of a change at swap 64.
7. `g7-gap-draw` lines "viewport/scissor never set by the guest" (31764, 31794, 32305...) belong to the 30-100 s gap capture of swaps 75-78 (ref 9/10 / ref 1/10), **not** to frame 64 and not to pass 166.

## 5. Where could NaN come from (candidates, evidence for / against)

* A texture sample of BGRA8 (3840x2160, mtl 80) cannot hold NaN. Only RGBA16F intermediates can: 1224x804 ref127, 960x540 ref130 / others, 122x70, 128x64, 96x64, 64x64 (all fmt 97, same frame). Which one pass 166 draw 1 samples is not logged. So `created_in_this_pass` vs `propagated_from_input` cannot be told apart from this log.
* Arithmetic in the FS of pipe 103: 1 ExtInst, 3 selects, half-precision capability set (Float16). An overflow of a half intermediate (> 65504) to Inf followed by Inf-Inf / 0*Inf gives a quiet NaN with the sign bit clear (0x7e00): consistent with the 2240/2240 sign-clear census, but equally consistent with a copied NaN. Which ExtInst is unknown (no SPIR-V). INFER only.
* The blend of pipe 103 is `src + dst * (1 - srcA)`: **NaN in dst survives even with srcA = 1** (NaN * 0 = NaN), so one earlier NaN in ref 110 would stay through draw 1. Whether Apple hardware does the same is not verified.
* Pipe 140 (framebuffer fetch) can only pass on or alter what it reads; with 59 instrs and no ExtInst it creates NaN only through division / multiplication of an infinite or NaN value (a division count is not in `g7-pipe-spvfeat`).
* NaN present before frame 64: swaps 33-63 of mapping 4 were not probed (and mapping 1 never). The only NaN-free reading is swap 32. The pipes of pass 166 do not exist before frame 64, so a NaN created by them cannot predate it; a NaN created by something else in 33-63 is not excluded, but would be expected to cover the area of that draw, not a 960x500 sub-region of the later pass's scissor (INFER).
* 2240 = 32 x 70 = 40 x 56 = 28 x 80; nothing in the log says whether the 2240 px are a rectangle or scattered (only bbox 944 x 500 = 472000 px).

## 6. Shader availability and host reproduction

* The run had `LAGFX_AIR_CAPTURE_DIR` only: it writes **failing** pipeline bundles and rejected AIR (`arm64_pipeline.c:727`, `pipeline_bundle.c:61`). `export/aircapture` holds 8 `pipefail_*` bundles for refs 33, 53, 59, 61, 64, 156, 160, 200 (all -13 failures) and 22 `segdump_t1_*.bin` (compute segments). **Pipes 103 and 140 built (vk=0), so no AIR / SPIR-V for them exists** anywhere in the export; grep of the export and the repo for 2632b886 / 7f13092870182778 / 168ce363a7aff37a / e82eede2 / cf2530a7 finds no fixture (`bd51e6bc` and `cf2530a7`, the vertex-shader hashes of pipes 103 / 140, appear in `docs/adreno730-pipeline-13-analysis.md` only as usage counts, no shader text). `export-info.txt` states "this run has no GPU dump".
* Consequently no translate-and-run on lavapipe was done: inventing operands for an unseen shader would not be a finding. Not attempted. No host-reproducible defect found; no source or test change.

## 7. What the second run must add (all exist already; nothing new to implement)

Per `docs/nan-origin-trace-procedure.md` and `docs/final-composite-buffer-dump-design.md` (implemented, host-tested on lavapipe, device-unverified):

| need | env option | why this run could not answer |
|---|---|---|
| producing pass / kind (created, propagated, uninitialised), load action, producer pass, first NaN px, fragment name + SPIR-V hash | `LAGFX_ARM64_NAN_ATTR=1` (optional `_MAX_BYTES`) | no `g7-nan-first/next` line in this run |
| AIR + SPIR-V of pipes 103 / 140 / 99 / 101 and the pass-171 modules (to translate and run on lavapipe with the real constants) | `LAGFX_ARM64_DUMP=1` + `LAGFX_ARM64_DUMP_DIR=<dir>` (full pipeline dump; the AIR-capture dir is not enough) | only failures were captured |
| vertex / constant buffers of the last draws of the final pass(es), `cap_draw` blend / scissor per draw | `LAGFX_ARM64_DUMP_FINAL=1` (needs EXEC + DUMP + dir), `_FINAL_DRAWS` (>= 8), `_FINAL_BUF_MAX`, `_FINAL_FROM` set just under the NaN swap, `_FINAL_SWAPS` (>= 2) | `GPU data dump off`; the draw 2 scissor and the quad coordinates are unknown |
| which pipeline was named in the log with full state | `LAGFX_PIPE_LOG_REFS=103,140,99,101,93` (budgeted `g7-pipe-final` lines) | refs printed only because of the first-64 budget |
| mapping 1 / odd swaps | no env exists for it; the probe is fixed to power-of-two swap counts and cannot be re-aimed. Use `LAGFX_ARM64_NAN_ATTR` (it census-es every display-mapped pass, both mappings) | selection bias, section 1 |
| texture binds of pass 166 (which 960x540 / 1224x804 image feeds draw 1) | `LAGFX_ARM64_DUMP_DATA=1` with `LAGFX_ARM64_DUMP_DATA_REFS` / `LAGFX_ARM64_DUMP_PASS` naming the pass; FINAL lists image binds (size / format, no data) | not logged now |

Keep `G7_DRAW_DIAG=1`, `LAGFX_PIPELINE_MATRIX` as before, do not set `LAGFX_COLOR_DONTCARE_LOAD` (it changes what is observed) and do not enable `LAGFX_ARM64_DUMP_DATA` + NAN_ATTR + FINAL on a long run without the budget in mind (host cost x2.3-2.5 on lavapipe micro scenes; not measured on the phone). Reproducibility of "swap 64" is not guaranteed (timing, async build); NAN_ATTR logs the first 8 NaN passes whatever the swap number, so the next run does not depend on hitting swap 64 exactly. The Henge app's start-dialog names for these env variables are outside this repo; the request to the app side is "pass these env variables".

## 8. Status (four classes)

| item | class |
|---|---|
| Observation tools (`g7-gpu-image-fp`, `NAN_ATTR`, `DUMP_FINAL`, pipeline dump): implemented, lavapipe-tested; device behaviour unverified | 정상 구현 |
| Identifying the draw / shader that wrote the 2240 NaN px | 미구현 (not identified; log insufficient) |
| Probe bias: mapping 4 only, even swaps only; frames 33-63 and mapping 1 unobserved | 진단 완료 |
| Frame-64 pass / pipe / target / scissor reconstruction (section 2-3) | 진단 완료 (blend, formats, scissor certain; load action, draw-2 scissor, texture binds unknown) |
| `-13` on the uber FS (pso 64/33): spec-module / pre-built fragment fallback ("because the original pipeline could not be built") and the skipped pass-171 draw 5 | 임시 안전조치 (fallback modules) for the built draws; the skipped draw = 미구현 |
| `mapped_unsupported=240` (f422 / mtl_format 541 descriptors) | 진단 완료 as to kind; support itself 미구현 |
| Lut-probe `match=0` of task 2 | 진단 완료 (VA holds a metallib; no relation to swap 64) |

No NaN is clamped, replaced or hidden by anything in this note; nothing was run on a device.
