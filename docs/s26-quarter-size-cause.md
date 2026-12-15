# S26 Setup Assistant: why the background is drawn at 960x540 (top-left quarter) on a 1920x1080 surface

Branch a1m-quarter, base 7f343e5 (fix-strip-restart). Data: Galaxy S26 Ultra / Adreno 840, two runs, `/tmp/s26-1319` (Henge a1c24a5c / lagfx a1fac7a, run 20261215-131921-619)
and `/tmp/s26-1509` (Henge 78c4c81 / lagfx d173390, run 20261215-150937-645). Both: `lagfx.txt`, `cboot.txt`, `export/dump` (index.txt, cap_*.bin, PNG frames).
Follow-up of `docs/s26-1319-quarter-and-green-l.md` (which proved the quarter is guest-authored geometry) and of Henge ledger 378/396/453/455 (the "(480,270) / 960x540 first layout" thread).

Status words: implementation done / host verified (arithmetic and parsers only here, no new GPU run) / device-verified (nothing here is device-verified).
Each finding carries one class: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현.
Premise (unchanged): the PNGs are OUR host's Vulkan readback of mappings 10/12, not Metal output. No source change was made; no defect reproduced on the host, so no regression test was added.

## 0. Result in six lines
1. The quarter is a TRANSIENT state of the guest, not a permanent scale: both runs show the picture at full size again (1319 by swap 21, 1509 by swap 77, and every later frame). 진단 완료.
2. It is deterministic: swap 3 (full) and swap 4 (quarter) PNGs are byte-identical across the two runs (different Henge/lagfx builds): md5 40b24ae8... and 72dc6e5e.... 진단 완료.
3. In the quarter pass the guest's own vertex buffer holds a 960x540 quad and its VS matrix has ty = -0.0 instead of -1; sx, sy (2/1920, 2/1080) and viewport/scissor (1920x1080) are the same as in the full-size composite. 진단 완료.
4. During the quarter phase the guest ITSELF works on a 960x540 canvas: halved intermediate targets (960x540, 122x70, 1224x804), halved element size/position (34x34 at (463,406) vs 68x68 at (926,812) later, exactly 2x), and a 960x540 scissor on the glow draw. It is not only a final blit. 진단 완료.
5. Nothing the host tells the guest is 960x540 or a scale: ONE display page (1920x1080, 400x225 mm, 1 mode, 60 Hz), acked after ~1-2 ms, never re-announced; every swap surface is 1920x1080 RGBA16F, only mappings 10 and 12. 진단 완료.
6. Why the guest starts on a 960x540 canvas (and what switches it to full size) is NOT shown by any log we have. Open; no host-side fix is justified (no clamping, no scale, no HiDPI/physical-size change).

## 1. Which frames are quarter, which are full (bbox of non-black pixels; swap = the sNNN field of the PNG name, or the `g7-gpu-image: swap=` log line)
Tool: `python3 -I tools/png-content-bbox.py <dump>` (new, read-only); log lines for swaps without a PNG.

### 1.1 Run 1319 (13:19)
| swap | source | mapping | bbox | non-black | state |
|---|---|---|---|---|---|
| 1 | `early_0` / log | 10 | (19,15)-(42,52) | 0.01 % | pointer only |
| 2 | `early_2` / log | 12 | none | 0 % | black |
| 3 | `chg_00_..._s3_m10` | 10 | (0,0)-(1919,1079) | 22.91 % | full (L glow at right/bottom) |
| 4 | `chg_01_..._s4_m12` (= `1_t10s`) | 12 | (0,0)-(959,539) | 5.63 % | QUARTER |
| 8 | log | 12 | (0,0)-(959,539) | 5.667 % | QUARTER |
| 16 | log | 12 | (0,0)-(959,539) | 5.667 % | QUARTER |
| 21 | `chg_02_..._s21_m10` | 10 | (0,0)-(1919,1079) | 18.05 % | full ("Get Started" visible) |
| 32 / 64 / 128 | log | 12 | (0,0)-(1919,1079) | 18.6 / 20.8 / 21.1 % | full |
| 34, 48, 60, 68, 79, 83, 94, 147, `2_t30s`, `last_t48s` | PNG | 10/12 | full | 18-21 % | full |
Swaps 5-7, 9-15, 17-20 have no PNG/log line. Quarter first seen at swap 4 (PNG at run 39.09 s, pvg +7.78 s), last confirmed at swap 16 (display-mode event t=42.6 s), full at swap 21 (PNG at run 49.89 s, pvg +18.58 s).
So the quarter lasted at least ~3.5 s and at most ~10.8 s. Between swap 19 (t=44.3 s) and swap 20 (t=48.5 s) the log has a 4.2 s gap with the big guest work of passes 85..131 (see 4).

### 1.2 Run 1509 (15:09)
| swap | source | mapping | bbox | non-black | state |
|---|---|---|---|---|---|
| 1, 2 | log | 10, 12 | pointer / none | 0.01 / 0 % | as 1319 |
| 3 | `chg_00_..._s3_m10` | 10 | (0,0)-(1919,1079) | 22.91 % | full (identical file to 1319) |
| 4 | `chg_01_..._s4_m12` (= `1_t10s`) | 12 | (0,0)-(959,539) | 5.63 % | QUARTER (identical file to 1319) |
| 8, 16 | log | 12 | (0,0)-(1630,539) | 5.797 % | quarter + extra non-black pixels at x up to 1630, y < 540 |
| 32, 64 | log | 12 | (0,0)-(1629,539) | 5.797 % | same |
| 77 | `chg_02_..._s77_m10` | 10 | (0,0)-(1919,1079) | 18.22 % | full (first full frame after swap 4; run 54.88 s, pvg +23.37 s) |
| 92 ... 500, `2_t30s`, `3_t60s`, `last_t220s` | PNG | 10/12 | full | 18-41.6 % | full (language panel etc.) |
Quarter lasted from swap 4 (pvg +7.39 s) to at least swap 64 and at most swap 77 (pvg +23.37 s): at most ~16 s. No PNG is saved between them because the change detector saw no big change.
INFERENCE: the extra 3044 pixels in swaps 8..64 (x up to 1630) are the pointer sprite at its true 1920x1080 position: the injected pointer was confirmed by the guest at (1620,465) at run 38.9 s
(`INPUT-POS ... guest_pointer=1620,465`, cboot), i.e. x ~1630 fits, and the cursor-only passes below (84..193) draw it with a 1920x1080 y-down matrix. No PNG of those swaps exists to check the pixels.

## 2. Quad vertices and VS matrix: quarter pass vs full-size pass (both inside one capture, vertex buffer + matrix blobs present)
Matrix = 16 floats at vs buffer idx 2 (column-major; element 0 = sx, 5 = sy, 12 = tx, 13 = ty). Command: `python3 -I tools/capture-quads.py LO HI <dump>`; hex words read from the blobs.

| run | pass / draw | role | pipe | guest vp / sc | quad x | quad y | sx | sy | tx | ty (hex) |
|---|---|---|---|---|---|---|---|---|---|---|
| 1319 | 30 / d53 | full composite (swap 2 buffer) | 95 | 1920x1080 / 1920x1080 | 0..1920 | 0..1080 | 0.0010417 | 0.0018519 | -1 | -1 (bf800000) |
| 1319 | 34 / d60 | full composite (swap 3) | 95 | same | 0..1920 | 0..1080 | same | same | -1 | -1 |
| 1319 | 49 / d84 | glow add, full | 55 | same | -32..1952 | -32..1120 | same | same | -1 | -1 |
| 1319 | 50 / d86 | QUARTER composite (swap 4) | 95 | same | 0..960 | 0..540 | same | same | -1 | -0.0 (80000000) |
| 1509 | 28 / d49, 32 / d56 | full composite | 88 | 1920x1080 / 1920x1080 | 0..1920 | 0..1080 | same | same | -1 | -1 |
| 1509 | 48 / d82 | QUARTER composite (swap 4) | 88 | same | 0..960 | 0..540 | same | same | -1 | -0.0 |
Vertex layout (stride 48): pos(4f) uv(2f, (0,1)(1,1)(1,0)(0,0)) + constants. In the quarter pass the zero-valued fields of the vertex (floats 6,7,10,11) are -0.0 instead of +0.0 (both runs); the full-size passes have +0.0.
Host arithmetic (python, Metal NDC, viewport 1920x1080 Y-flipped as lagfx does): guest (0,0) -> NDC (-1,0) -> pixel (0,540); guest (960,540) -> NDC (0,1) -> pixel (960,0): exactly the top-left 960x540 block, texture v flipped to match.
For the full pass: (0,0) -> pixel (0,1080), (1920,1080) -> pixel (1920,0). So the host plumbing is faithful in both cases (class: 정상 구현, same conclusion as the previous note and the tests that pin viewport/scissor x load op).
What the matrix change means (2 equivalent readings, not decidable from the data): ty = -(t+b)/(t-b) = -0.0 means an ortho y range [-540,540] with the same 1080 extent; or the layer rectangle (0,0,960,540) of a y-up 1080 space translated by +540.
Either way the guest, not the host, moved and halved the rectangle. The layer texture it samples (ref 103 in 1319, 1920x1080 BGRA8 written by pass 42) is full-size, so the quarter is that full-size layer scaled by 1/2 (mean abs diff 0.22/255 between a 2x2 box-downscaled swap 3 and the swap 4 quarter; swap 4 outside the quarter is exactly zero).
Beyond pass 50 (1319) / pass 48 (1509) NO vertex blob exists (`no vtx blob`, capture budget: 128 MiB total / 256 draws), so matrices of later passes cannot be read; only 22x23 restore-patch quads (uv 0..0.0229 x 0..0.0426 = 22/960 and 23/540, ty -0.0) and pointer sprites (pipe 92, ty +1, sy -2/1080, 1920x1080 y-down) are available until pass 80 in 1319.

## 3. What the host reports to the guest (display info, mode, scale, backing)
| item | value in both runs | source | note |
|---|---|---|---|
| display page announce | `advertised=1920x1080 physical_mm=400x225 mode_count=1 mode_index=0 hz=60`, announce_n=1, t=0 | `g7-display-mode: event=announce` (cboot l.172 both runs); written by `devices/pvg_lite.c display_set_page()` | one mode only; no 960x540 mode; no scale/points field is written by us |
| guest ack | `event=guest_ack` t=1 ms (1319) / 2 ms (1509); never re-announced | cboot l.182 | `display_ack()`; the guest's chosen mode/scale is NOT in this command |
| pointer space told to the guest | 1920x1080 (`hv_pvg_lite_mode()`); injector `guest_space=1920x1080`, `app_picture=1920x1080` | `host/ui_runner_vm_clone.c:960`, `INPUT-POS` lines | guest pointer feedback follows the target 1:1 in 1920x1080 units during the quarter phase (1509: target 1524,435 -> guest 1524,435; 1620,465 -> 1620,465). It does not read as target/2 |
| swap surfaces (type 11) | mapping 10 and 12 only, 1920x1080, fourcc `RGhA` (RGBA16Float, mtl 115 / vk 97), created by the guest; no size change event | `g7-pvg-swap` op8#1/#2, `swap_mapping_change` lines (alternating 10/12 every swap) | surface sizes are guest-allocated |
| other guest surfaces | 3840x2160 BGRA8 (VideoToolbox/VTMTS source of the green L), 512x512, 960x24/1920x24/1920x48 strips; 960x540 RGBA16F render textures (refs 128/129, pass 87 in 1319) are created BY THE GUEST | `index.txt` mapped/cap_img lines | no 960x540 object exists before the guest asks for it |
| Retina / backing scale | NOT present anywhere in Henge/lagfx display code (grep `backing|retina|hidpi|scale_factor|ppi` in `libapplegfx-vulkan/src`, `henge/devices/pvg_lite.c`, `henge/host/ui_runner_vm_clone.c`: no value is sent, none is read back) | source | the guest derives density from `physical_mm` only: 1920 px / 400 mm = 122 ppi |
| physical size | Android: default 400x225 mm (the iOS SessionView is the only caller of `hv_pvg_lite_set_size_mm`; Android sets it only with the opt-in `HV_DISPLAY_MM=400x300`, default OFF) | `pvg_lite.c:281-290,316-318`, `G7CloneBoot.java:162,273` | neither run used `HV_DISPLAY_MM` or `--mode` (no `display physical size` / `display mode` line in either cboot) |
| the injector's `display 1920 1080` command | host-side input mapping only (maps tablet coordinates to the picture); it is NOT a PVG display-mode change | `INJECT-CMD: 'display 1920 1080'` (1319 t=42.4 s, 1509 t=37.8 s) | easy to misread as a "display change event"; there is none |
Change events: none at all. `swap_mapping_change` is only the 10/12 flip. Classification: host announcement 정상 구현 (single mode, matches the previous analyses "identical to upstream line by line", ledger 455); the 400x225 mm default (Android differs from the original Mac host's 400x300) = 임시 안전조치 and is NOT shown to be related.

## 4. Does the guest legitimately draw at 960x540? (evidence from the same runs)
Yes in the sense that the guest's own scene is half-sized for a while, then full-sized. Evidence:
- Intermediate targets are halved only in the quarter phase. 1319: passes 87-91 have targets 960x540 / 122x70 (the pass 14-19 / 36-40 chains have 1920x1080 / 242x137); pass 86 has a 1224x804 target (= 960+264 x 540+264; the full chain uses 2184x1344 = 1920+264 x 1080+264). 1509: pass 54/55 scissors 1225x805 and 977x557 on the 2184x1344/1920x1080 targets, pass 60 glow scissor 960x540.
- The same UI element is drawn at 1x then 2x: 1319 pass 97: scissor (463,406,34x34) x3 + one full-screen draw; pass 114: (926,812,68x68) x3 + one full-screen draw (exactly 2x position and size). 1509 pass 65 (463,406,34x34) and pass 83 (926,812,68x68). Pass 131 (943,946,34x34 and 951,954,19x19) is the Get Started button at 1x of the final layout.
- Mixed scales in one frame: pointer draws use a 1920x1080 y-down matrix (pipe 92 in 1319, ty +1, sy -2/1080, quad 22x23 at the pointer) while the background layer is half-size. So the guest's pointer/cursor layer works in 1920x1080 while its root layer content is 960x540.
- Full size returns by itself: in 1509 the guest renders the full-size layer into ref 168 (BGRA8 1920x1080, passes 71, 78, 83: pipe 54/55/116/178 at 1920x1080, 2184x1344) right after the half-size chain (passes 49-66) while both display mappings (ref 1 = mapping 12, ref 101 = mapping 10) still receive only cursor-only passes (pipe 78 + 99, 84..193, one pair per swap; the swap-8/16/32 images are quarter + pointer). The first composite after that is pass 195 (mapping 12, load=Load, pipe 88, 12 vertices = 2 layer quads), then the 800x600 window passes (194/199, 537,221 846x646). INFERENCE (no vertex blob after pass 48): pass 195 is the first full-size composite onto a display mapping.
- 1319: full-size chains reappear at passes 102-109, 119-126 (2184x1344 / 242x137 / 79x53 targets, pipe 55 quad at 1920x1080), the pass-92 960x540 scissor glow draw comes between; swap 21 is full.
- Later windows are laid out at 1x on a 1920x1080 canvas (800x600 pt Setup Assistant window at pass 194/199/205 in 1509: viewport 800x600 targets, window scissor origin (537,221)/(560,240) = centered on 1920x1080). A 2x HiDPI 960x540-point canvas could not hold an 800x600-pt window, so the final state is 1x 1920x1080, not a persistent 2x mode (same argument as ledger 455).
Reading: the guest starts on a 960x540 1x canvas (full scene incl. effect chain and layers), composites it into the top-left of the 1920x1080 drawable, and later relayouts to 1920x1080. This resembles the (480,270) shift seen in earlier Recovery/Language runs, with the same candidates as ledger 455: (1) a transient HiDPI-"960x540 points" interpretation, (2) a boot-time default 960x540 canvas replaced after the first composite, (3) stale-size resources. The data above favours "a 960x540 canvas", not "points vs backing", because the INTERMEDIATE buffers are 960-based (a 2x backing would make them 1920-based like the full chain). That is an inference, not proven.

## 5. What is confirmed / inferred / unknown
Confirmed from data (진단 완료):
- Quarter frames: 1319 swaps 4, 8, 16 (+ `1_t10s`); 1509 swaps 4, 8, 16, 32, 64 (+ `1_t10s`). Full: 1319 swaps 3, 21, 32+; 1509 swaps 3, 77+.
- Pass 50 / pass 48 quad = 0..960 x 0..540 with ty -0.0; full composites 0..1920 x 0..1080 with ty -1; same sx, sy, viewport, scissor (1920x1080), same pipe class.
- Host announces one 1920x1080 mode (400x225 mm), acked, never changed; swap surfaces always 1920x1080 RGBA16F; no host value or event involves 960, 540 or a scale.
- swap 3 and swap 4 images are byte-identical in two runs with different builds.
Inference:
- The guest works on a 960x540 canvas during the quarter phase and relayouts later; the extra pixels at swaps 8-64 in 1509 are the pointer; first full composite is pass 195 in 1509.
- Display-ready full-size layer exists (ref 168) well before it appears on screen in 1509, so the "stay quarter for seconds" part is the guest not recompositing the display (idle) until pass ~195, not a host presentation delay (no host swap was skipped: `surface_unresolved=0`, `gpu_unwritten=0`, written_back = swaps).
Unknown:
- Why the guest picks 960x540 at swap 4 and what makes it switch (a guest timer, the pointer injection, a display-mode/EDID-derived decision at 122 ppi, or a boot default).
- Whether the guest reads any value we provide in a way that yields 960x540 (guest-visible reads of the display page are not logged; `physical_mm` 400x225 vs the original 400x300 has not been A/B tested on S26 with this run).
- Matrices/vertices of passes 51..110 (1319) / 49..193 (1509): not captured.
Host defect found: none reproduced; no source change, no new test.

## 6. What would decide the open points (next capture / run; nothing here forbids it, none was done)
1. Capture vertex + matrix blobs for the transition: `LAGFX_ARM64_DUMP=1 LAGFX_ARM64_EXEC=1 LAGFX_ARM64_DUMP_DATA=1` with the draw filter / budget moved to cover the pass after the half-size chain and pass ~195 (1509) / ~102-131 (1319), for example `LAGFX_ARM64_DUMP_DATA_DRAWS=` restricted to the pipe-95/88 composite draws only. Compare matrix ty and quad extents in the first full-size composite.
2. A/B on the already existing opt-in `HV_DISPLAY_MM=400x300` (original Mac host value) and, separately, `--mode 1600x900` (candidate 1 vs 2 of ledger 455/457: shift (400,225) for half-scale layout, (320,180) for a fixed 960x540 canvas). These are explicit experiments, default stays 400x225 and 1920x1080.
3. A read-only log of guest reads of the display page after the ack (which words, when) next to `g7-display-mode`, to see if the guest ever reads the physical size before choosing its canvas. Diagnostic only, no value changed.
Forbidden and not done: doubling coordinates, forcing HiDPI off, changing the physical size, scaling surfaces, fallbacks, clamping, colour correction; stride fix 86691a8 and existing fixes untouched; no external code; Reims-vGPU/apple-silicon-anyos/Hamachi/iDroid/Simbox not read.

## 7. Evidence / classification table
| finding | evidence | class |
|---|---|---|
| Quarter = guest-authored quad (0..960 x 0..540) and ty -0.0, full vp/sc, same sx/sy | 1319 pass 50 vs pass 30/34; 1509 pass 48 vs 28/32 (blobs) | 진단 완료 |
| Host viewport/scissor/Y-flip/load-op/NDC plumbing is faithful (top-left 960x540 block from the guest data) | arithmetic here; `cursor-afterimage-unit` S3, `wb-dirty-unit`, previous note section 3-4 | 정상 구현 |
| Quarter is transient; full size follows (1319 swap 21, 1509 swap 77); swaps 3/4 deterministic across runs | PNG md5, bbox tables | 진단 완료 |
| Guest's own scene is half-size in the quarter phase (halved intermediates, 34 -> 68 element, 960x540 scissor) | index.txt cap_pass / cap_coord_lite | 진단 완료 |
| Host announces exactly one 1920x1080 mode, 400x225 mm, no re-announce, no scale field; surfaces 1920x1080 only | `g7-display-mode`, `g7-pvg-swap`, source | 정상 구현 |
| 400x225 mm physical-size default on Android (original Mac 400x300; opt-in A/B exists) | `pvg_lite.c`, `G7CloneBoot.java` | 임시 안전조치 (not shown related) |
| Capture budget stops vertex/matrix capture after pass 48/50 | `no vtx blob` | 임시 안전조치 |
| Why the guest starts on a 960x540 canvas / what switches it | no log | 미구현 (cause unknown; discriminating capture/A-B not done) |
| Extra pixels at swaps 8-64 (1509) are the pointer | bbox + guest_pointer feedback; no pixels | 진단 완료 (origin) / inference (identity) |

Verification state: implementation done = none (analysis + docs + read-only helper `tools/png-content-bbox.py`); host verified = arithmetic/parsing of the captured blobs only (no GPU, no test run, no build); device-verified = none.
