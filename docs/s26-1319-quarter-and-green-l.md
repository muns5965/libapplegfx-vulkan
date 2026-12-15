# S26 Ultra 13:19 run: the 960x540 "quarter" frame (swap 4) and the green L glow (swap 3 on)

Branch a1i-quarter, base a1fac7a. Data: Galaxy S26 Ultra / Adreno 840, Henge a1c24a5c, lagfx a1fac7a, run 20261215-131921-619
(`lagfx.txt`, `export/dump/index.txt` + blobs + 20 PNGs). Capture covers passes 1..143; the greeting distortion (swap >= 34) is outside it.

Status words used below: implementation done / host verified (lavapipe, CPU/Vulkan model, NO Metal oracle) / device-verified (NOTHING here is device-verified).
Every finding carries exactly one class: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현.

IMPORTANT premise: the "device" PNGs and `g7-gpu-image` lines are OUR HOST's Vulkan readback on Adreno 840, not Metal output. They show what the host drew
from the guest's commands; they do not show what macOS meant to draw.

## 0. Result in one paragraph
1. The quarter is guest-authored geometry, not a host scissor/viewport/load-op effect (진단 완료; host path 정상 구현). Swap 4's image is exactly the swap-3 image
   scaled by 1/2 into the top-left 960x540 (mean abs diff 0.22/255 on 8-bit, box-downscaled swap 3 vs swap 4 quarter). The pass that produced it (pass 50) has a full
   1920x1080 viewport AND scissor, `loadAction=Clear`, and draws ONE textured quad whose vertex positions in the guest's vertex buffer are (0,0)-(960,540).
2. The pass-92 scissor 960x540 (the thing that looked suspicious) happens AFTER swaps 4, 8 and 16 (swap 16 = after pass 75), so it cannot explain them (진단 완료).
3. The green L is not drawn by a host pass of its own. Its first appearance is the output of pass 14 (pipe 63, UberShader A2Xghfc blur/tint) sampling mapping 2
   (3840x2160 BGRA8, ref 81, written by task 3's `VTMTSComputeFunction` through our assumed-byte-mapping RGBA32Uint view). Whether the green margin is guest content or a
   host input defect (zero / unsynchronised source bytes) is NOT decidable from this capture: the mapping-2 snapshot was skipped (진단 완료 for the origin, open question for the colour).
4. No clear host defect reproduced, so no source change. The scissor<viewport x loadOp question is already pinned by an existing regression test (cursor-afterimage-unit S3),
   re-run here: PASS.

## 1. Which passes write mapping 10 and mapping 12 before swaps 3 and 4

Pass numbers = `cap_pass id` = log `pass=` of `g7-draw-region` (checked: first draw with target 1920x1080 / scissor 960x540 is pass=92 in both). Pass at a log line
= last `g7-capture-window end_pass=`. Refs are guest handles and are REUSED (mapping 12 is ref 66 for swap 2, ref 1 gen 628 for swap 4).

| frame | mapping | pass (index.txt line) | target | load | draws (guest viewport / scissor) |
|---|---|---|---|---|---|
| swap 1 (after pass 21) | 10 = ref 1 gen 301 | 13 (l.840) | 1920x1080 RGBA16F | Clear | d25 pipe78 solid fill; d26 pipe63 samples ref 9 (BGRA8 1920x1080, grey gradient, blob 60); vp/sc full |
| | | 20 (l.1105) | same | Load | d37 pipe63 full-screen, blend off, samples ref 82 (the L bars, see 3) ; vp/sc full |
| | | 21 (l.1166) | same | Load | d38 pipe92 pointer sprite (34x46 tex), blend on; vp/sc full |
| swap 2 (after pass 30) | 12 = ref 66 gen 322 | 30 (l.1515) | same | Clear | d52 pipe78 fill; d53 pipe95 quad (0,0)-(1920,1080), proj ty=-1; vp/sc full |
| swap 3 (after pass 41) | 10 = ref 1 gen 301 | 34 (l.1843) | same | Load | d59 pipe78; d60 pipe95 full quad (0..1920, 0..1080) samples ref 118; vp/sc full |
| | | 41 (l.2022) | same | Load | d71 pipe100 quad (-32..1952, -32..1120), blend add, samples ref 82 gen 606 (blurred glow); vp/sc full |
| swap 4 (after pass 50) | 12 = ref 1 gen 628 (mapped at pass 49, log 18332) | 50 (l.2264) | same | Clear (0,0,0,0) | d85 pipe78 fill; d86 pipe95 quad x[0,960] y[0,540], proj (2/1920, 2/1080, tx -1, ty 0), uv 0..1, samples ref 103 (BGRA8 1920x1080 layer, written by pass 42/49); vp 0,0,1920,1080 sc 0,0,1920,1080 |
| later frames | 10 = ref 89 gen 826 / 12 = ref 1 gen 628 | 51.. alternating, Load | pointer sprite quad x[0,22] y[517,540], same proj (ty 0); vp/sc full |

Answers to the specific questions:
- Mapping 12 is NOT a copy of mapping 10 and is not a partial update of it: at swap 4 it was cleared by pass 50 (Clear fills the whole attachment whatever the scissor,
  proved by cursor-afterimage-unit S3). Its previous content (swap 2) was all black (`g7-gpu-image swap=2 nonblack=0`). So "content outside the scissor that should
  have been preserved" does not exist for swap 4: there is no scissor smaller than the viewport in pass 50 at all.
- The guest scissor 960x540 is first seen in pass 92 (draw 148, pipe 100 = the same glow pipeline as pass 41 draw 71, ref 1 gen 628 = mapping 12, load=Load,
  viewport 1920x1080). Passes 87/89/91 are 960x540 targets (122x70 blur level). That is a half-resolution effect chain (pass 14-19 / 36-40 had 1920x1080, 242x137, scissor 79x53,
  81x55; passes 87-91 have 960x540, 122x70, same scissor sizes) followed by a damage-rect Load draw - consistent with the guest believing its canvas is 960x540 at that time.
  It is after swaps 4/8/16 and is not evidence for them (진단 완료).
- Y700 pass 166 (960x540 scissor on 1920x1080) is the same later pattern; not re-analysed (no Y700 data here).

Numeric proof that swap 4 = swap 3 at half size (`g7_frame_pvg_surface_chg_00/01`): downscale swap 3 by 2x2 box and compare with swap 4's top-left 960x540:
max abs 8.75, mean abs 0.22 (of 255); swap 4 bbox (0,0)-(959,539), nonblack 5.63 %; glow profile at row 270: swap 3 G = 121/114/95/72/41/13 at x = 1919..1720 (offsets 0/20/60/100/150/200),
swap 4 G = 115/107/90/68/39/11 at x = 959..859 (offsets 0/10/30/50/75/100): same shape at half scale.

Guest data of the pass-50 quad (buffer ref 75 gen 314, blob cap_e3181659da207a7d.bin, vtx_off 320 stride 48): positions (0,0), (960,0), (960,540), (0,540), uv (0,1)(1,1)(1,0)(0,0),
indices 0,1,2,2,3,0; VS matrix at buffer offset 256: sx=0.001042 (=2/1920), sy=0.001852 (=2/1080), tx=-1, ty=0. Compare pass 30/34/41/49 (full-size frames): quad 0..1920 x 0..1080
(or -32..1952), tx=-1, ty=-1. The pointer draws of every later frame use the same (ty=0) matrix with the quad at y 517..540, i.e. the guest's coordinate system from pass 50 on has its
top edge at y=540: the guest believes the screen is 540 high (960x540 logical), while its projection scale 2/1920,2/1080 is the pixel one. Whether that mismatch is macOS's own
(HiDPI layer-vs-drawable bookkeeping) or caused by a host-reported value (display mode / scale / surface size that the guest reads) is OPEN; nothing in this capture shows the host
supplying a 960x540 value, and the rules forbid forcing sizes.
Reproduce: `python3 -I tools/capture-quads.py 41 51 <dump>`.

## 2. First appearance of the green L (and whether it is plausible guest content)
Findings, in order of the data flow (all blobs from the capture, RGBA16F decoded with numpy):
- Blob `cap_a4e40ea104bcf9be.bin` (ref 82 gen 307, `pre` of pass 17 = result of pass 15): 11 % nonblack, uniform green bars: a top bar and a right bar, sharp edges, value (R,G,B) = (-0.119, 0.552, -0.042).
- Its source is blob 62 (`cap_5ac36d1dbf2448ed.bin`, ref 79 gen 304 2184x1344, tex of pass 15 = OUTPUT OF PASS 14): bbox (8,8)-(1927,1087); top bar = rows 8..63 (56 rows), right bar = columns 1800..1927 (128 columns),
  constant colour, alpha 1; everything else (0,0,0,1). The pre-state of pass 14 (blob 61) is all zero. So the L exists from pass 14 on; pass 14 is the first pass whose output contains it.
- Pass 14 (draw 27, pipe 63, exec 117) is a blur/tint of ONE texture: binding 23 = ref 81, `mapping 2 surface 3840x2160 BGRA8 ShaderRead` (log 9267), scaled by 0.5 into the 2184x1344 target.
  Its capture bind has `img=0` = no snapshot (`g7-capture-window ... skipped_resources=4`: pass 14's textures exceed LAGFX_ARM64_DUMP_DATA_MAX_EXEC 64 MiB). 56 and 128 are exactly half of 112 = 2160-2048 and 256 = 3840-3584:
  in the SOURCE surface the margin is the part outside a 3584x2048 rectangle (top 112 rows, right 256 columns).
- Mapping 2 is written by task 3, 9+ execs (log 1391-2778) of `VTMTSComputeFunction` (VideoToolbox scale-and-offset kernel; AIR extracted from lib_001f7eb4d1e963ee.bin: threads handle 4x2 pixels, `texture2d<uint, write>`
  "Comb0" destination, 4 `texture2d<half>` sources `src0HalfTex`, `backgroundColor`, per-pixel extents test `left/top/right/bottom`, `air.pack.unorm4x8`). Our host feeds it a R32G32B32A32_UINT view of the BGRA8 surface
  (`arm64_resources.c:3000-3075`, log "g7-mapped-view ... ASSUMED byte mapping, not verified against Metal"). The kernel only writes inside its extents / grid; texels outside keep whatever the surface held.
- Colour: the bar value = pure green in a wide-gamut source space after the uber shader's colour program and the 1.8 gain in its constant block (b4 = 1.8,1.8,1.8): R/G = -0.215 and B/G = -0.075 equal the Display-P3 -> sRGB conversion of (0,1,0).
  Pre-gain/pre-matrix the texel is therefore (R=0, G~0.29-0.30, B=0) opaque. That is exactly what BT.709 video-range YCbCr (0,0,0) converts to (G = 0.301, R and B clamp to 0). Competing readings:
  (a) guest content: VT/WindowServer deliberately fills the margin green (unlikely: a macOS Setup Assistant "Get Started" screen is not green-edged);
  (b) host input defect: the source planes (4 `src` textures, taken "from the guest's bytes on first use", `arm64_compute.c:410`) or the surface margin hold zeros when the kernel/blur reads them, i.e. unwritten YCbCr -> green;
  (c) host execution defect inside the VTMTS path (byte mapping / extents). Not decidable here. The interior (black, Y=16,Cb=Cr=128 equivalent) shows the kernel itself produced valid data for the written region.
- The L is a static input: it is identical in swaps 3, 4, 8, 16, 21 (Get Started button over it), 147 (the later PNG), so it is not an animation and not caused by pass 50's scaling.
- It reaches the DRAWABLE at pass 41 (draw 71, pipe100 additive glow, sampling ref 82 gen 606, the blurred copy; flipped by the pass-36..40 matrices so the bars end up right+bottom). At swap 1 it is absent
  (pass 20 draws ref 82 gen 307 into mapping 10 with the full-screen pipe 63, blend off, yet `g7-gpu-image swap=1` is black except the pointer; the pipe-63 config of pass 20 evidently outputs zero: a guest fade-in, not investigated further).

Classification: origin chain = 진단 완료; colour correctness = open (needs the capture below); VTMTS byte mapping = 임시 안전조치 (assumed, documented, counted `g7-gpu-compute-mapview`).

## 3. Host code path checked (nothing blanks outside the scissor)
- Scissor vs viewport: separate Metal commands, decoded separately (`arm64_exec_run.c:2927` tag 117 MTLScissorRect x,y,w,h as u64; tag 118 rect 0; viewport tag 130) and recorded per draw by
  `lagfx_vk_region_to_vk` (`vulkan/draw_record.c:63-90`): viewport = guest viewport (Y-flipped by negative height), scissor = guest scissor clamped to the target, unset = whole target. No viewport/scissor unit confusion,
  no HiDPI logic, no size derived from attachments. The capture's `cap_draw_coord` shows guest and Vulkan values equal. 정상 구현.
- Load action: `arm64_exec_run.c:1899-1904` + `color_load_op.h`: Metal 0 DontCare -> DONT_CARE (env LAGFX_COLOR_DONTCARE_LOAD=1/2 as diagnostics), 1 Load -> LOAD, 2 Clear -> CLEAR with the guest colour (format-class aware). 정상 구현.
  DontCare attachments (slot 1 of nearly every pass here) are stored (STORE) - their content is undefined by Metal's contract.
- Dirty-row write-back for a Load attachment writes only rows the draw scissors reach (`arm64_exec_run.c:1908`); Clear/DontCare write the whole render area; verified by existing tests (see 4). 정상 구현.
- Mapped (type 11) surface: the GPU image is the single truth for render/sample; guest pages get written back after the pass; the RGBA32Uint view for compute is copied in/out of that image around each dispatch
  (`lagfx_a64_res_mapped_view_pre/post`), not re-read from stale guest pages. 정상 구현 for the image-as-truth logic; the 4:1 byte mapping itself is INFER (임시 안전조치).
- Compute coverage in this run (log 9569): 51 compute segments, 11 dispatched, 40 skipped `tex` (reason not broken down in the counters; `mapped_view=0`). Whether any of the 40 are VTMTS dispatches that would have written the margin or the source planes is OPEN
  (`CNTC(skip_tex)` has ~12 call sites, `arm64_compute.c:342-454`, no per-reason counter). Needs a per-reason counter or log (not added here: diagnostics only, no defect shown).

## 4. Replay and tests
`examples/render-replay.c` (`render-replay capture <dir> [outdir]`, `RR_PASS=a-b`) exists and ran on lavapipe on this capture (commit base, build /tmp/a1i-build, passes 1..100, chained state):
`143 passes: 5 pass, 27 fail, 68 skipped; 30096192 px compared, 1894439 differ` (143 = the loader's pass count; only 1..100 were replayed).
- The comparison needs the captured `post` image. After pass 48 the capture budget (128 MiB total) was exhausted: passes 49..100 have no post blob (`cap_img ... blob=0`, "no captured post image"), so NO pass in 41..100 other than pass 42 can be compared with the device;
  pass 42 (ref 103 BGRA8) matches exactly (0 of 2073600 px differ). Passes 41, 49, 50 have replay PNGs only.
- First differing pass: pass 2 (4 of 23040 px, 1/255, Adreno vs lavapipe rounding, not a defect); first substantive: pass 16/18 (RGB up to 0.55) caused by pass 14 = SKIP "texture snapshot missing" (mapping 2), i.e. the replay input is missing, not a host
  output error. Pass 34: 1.8 M px differ by <= 0.00024 (fp16 ulp class).
- Replay of pass 50 on lavapipe from the captured guest buffers reproduces the quarter placement: replay PNG bbox (0,4)-(951,539) vs device PNG (0,0)-(959,539) (intensity differs because the layer texture ref 103 chain lacks the mapping-2 input).
  That is a host-verified statement that guest data + our viewport/scissor/load plumbing => 960x540 placement independent of the GPU (lavapipe vs Adreno). Not device-verified.
- Existing test that already pins "scissor smaller than viewport x load op": `tests/cursor-afterimage-unit.c` S3 (partial scissor(8,16,32x40)+viewport(4,4,56x72): Load keeps = previous, Clear fills all = clear colour, DontCare store stored; 72 runs of S1/S2/S5) and `tests/wb-dirty-unit.c`.
  Run here (lavapipe, binaries run directly): `cursor-afterimage-unit` PASS (validation messages 0), `wb-dirty-unit` PASS. No new regression test is needed because no new defect was reproduced.

## 5. What would decide the open points (next device capture; no code change needed)
- Capture only pass 14 with its inputs: `LAGFX_ARM64_DUMP=1 LAGFX_ARM64_EXEC=1 LAGFX_ARM64_DUMP_DATA=1 LAGFX_ARM64_DUMP_DATA_DRAWS=27 LAGFX_ARM64_DUMP_DATA_MAX_EXEC=134217728` (draw n=27 is pass 14's draw;
  mapping 2 is 33,177,600 B = 31.6 MiB, below the 32 MiB MAX_OBJ default; the skip came from the per-exec 64 MiB limit, hence MAX_EXEC). Then look at ref 81: margin texels (0,0,0,0) = guest/host-zero source, (0,~77,0,255) = something wrote green.
- Additionally capture the 4 `src0HalfTex` planes of the last VTMTS dispatch before pass 14 (task 3 exec #31) to see whether they are zero outside a 3584x2048 area (decode hole) or fully written.
- For the quarter: log the display/surface values the guest reads around pass 49-50 (display mode, scale, any `surface size` query answers); the matrix ty 0 vs -1 change between pass 49 and pass 50 is the guest-side moment to explain.

## 6. Classification table
| finding | class |
|---|---|
| Quarter at swaps 4/8/16 is guest-authored (quad 0..960 x 0..540 in guest VB, full vp/scissor, Clear) | 진단 완료 |
| Pass-92 scissor 960x540 is after swaps 4/8/16; Load + damage rect | 진단 완료 |
| Scissor/viewport decode and recording (draw_record.c, arm64_exec_run.c) | 정상 구현 |
| Load/Clear/DontCare mapping, Clear fills whole attachment, Load keeps | 정상 구현 |
| Mapped-surface image-as-truth, dirty-row write-back | 정상 구현 |
| Green L first output = pass 14 sampling mapping 2 (VTMTS compute output); margin = outside 3584x2048 | 진단 완료 |
| Green L colour = guest content vs host input/execution defect | 미구현 (undecided; needs the capture in 5) |
| RGBA32Uint 4:1 byte mapping for VTMTS | 임시 안전조치 (assumed) |
| 40 of 51 compute dispatches skipped `tex` (no per-reason counter) | 미구현 (diagnostic) |
| Replay of passes 41..100 against device | 미구현 (capture budget: no post blobs after pass 48) |

Verification state: implementation done = none (analysis + docs + read-only helper tools/capture-quads.py); host verified = replay on lavapipe, existing tests cursor-afterimage-unit and wb-dirty-unit PASS; device-verified = none.
