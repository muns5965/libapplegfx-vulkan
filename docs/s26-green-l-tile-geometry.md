# S26 green L: exact geometry measured on the existing capture (run 20261216-080257-161, OFF/before raw 541)

Status words: implementation done / host verified / device-verified. Classes: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현.
No source change. Data: `cap_img id=78` (blob 62, 2184x1344 RGBA16F, mirror layout, valid area from (8,8), 1920x1080; row 17472, first 23482368 bytes; the blob carries 12288 extra bytes).

## 1. Measured (진단 완료, host-computed from the stored texture, not a Metal output)
- Green pixels (G>80/255, R,B<30/255): 231424 = 1920x1080 - 1792x1024 - 128x56.
- Shape: rows 0..55 x 0..1791 (100352 = 56x1792), plus columns 1792..1919 for rows 56..1079 (131072 = 128x1024). The 128x56 corner at the top right is NOT green. Nothing is green outside these two strips; the inside (1792x1024 region) is exactly 0 in this run (541 sources were skipped).
- Constant colour in the strips: (-30.3, 140.7, -10.6)/255 (negative R and B, i.e. a value, not a clamped one).
- Arithmetic of a 3840x2160 source in 512x512 tiles: full tiles 7x4 = 28, remainder 256 x 112; half size 128 x 56. The strip widths match exactly. 3584/2 = 1792, 2048/2 = 1024 also match the inner region. (Orientation: the stored texture has the strips at the top and right, the displayed frame at the bottom and right; y is flipped.)
## 2. What this does and does not show
- The L is built BEFORE any Android display step (the stored texture already has it). 진단 완료.
- In this OLD run the 541 source texture did not exist, yet the strips already carry the constant above. So the strips are not produced by the 541 data of the first stage. Reading together with `docs/s26-vtmts-margin-and-skip-tex.md` (exec 31: source = mapping 9, a 512x512 BGRA8 surface described as fmt 53 R32Uint ShaderRead, sampled as `texture2d<half>`), the second stage is the candidate. INFERENCE, not shown.
- Report of the NEW run (reviewer, from an export this session does not hold): the same strip geometry, with (-29,133,-10)/255 at (1800,500) and (1919,540). A near-equal constant with and without valid first-stage data would fit "the second stage returns the same sample regardless of the data" (P1: R32Uint sampled as half, `docs/p1-r32uint-half.md`, default OFF `LAGFX_SAMPLE_UINT_HALF`). It does not prove it: the values differ by ~7 in G. UNVERIFIED.
## 3. Not yet known (미구현 / open)
- Which of the 8 VTMTS functions is the second stage, its spec values and its sampler (the new `g7-gpu-compute-kernel` / spec-value logs exist from lagfx 2e2e7d0 on, but are not in any APK that ran).
- Whether the Vulkan binding of the fmt 53 source is an R32_UINT view of the BGRA8 image or a float view; whether the half read returns 0.
- Why the top-right 128x56 corner is not green (written by the 12th partial tile but not read by the 11 second-stage dispatches? or simply black input).
- All per-dispatch numbers of the new run (28 direct / 12 intermediate / 11 second stage x4 = 204) are the reviewer's, not re-derived here.

## 4. Added 12:30 (host/source reading only)
- Existing export index: the 8 `fn task=3` records are ALL `VTMTSComputeFunction(stage=3,bc=9184)` with the same library hash 001f7eb4d1e963ee. There is ONE kernel function; the "first / second stage" are different pipelines (spec values) and bindings of it. The old capture holds no spec values, so the stages cannot be told apart from it. The spec values (`g7-gpu-compute-pipe-local`, `spec_values_hash`) are logged from lagfx 2e2e7d0/eb1e46c on and need the next product APK run. 진단 완료 (identity) / 미확인 (stage semantics).
- Source (`arm64_resources.c` `lagfx_a64_res_mapped_view*`): a fmt 123 (RGBA32Uint) write on a 512x512 BGRA8 surface is NOT a reinterpreting view: it is a separate R32G32B32A32_UINT image of (w/4)xh, copied in from / out to the surface through a scratch buffer before/after every dispatch; the byte mapping (16-byte texel = 4 BGRA pixels, memory order) is logged as ASSUMED. Only img_class 1 (texture2d<uint>) is accepted. A later fmt 53 read of the same surface is a different path (sampled BGRA8 colour view, float class; P1 would change the sampled type module-wide). The two paths agree only if the R32Uint texel Metal means (little-endian 32-bit) equals the BGRA bytes the first path wrote. Not tested at 3840x2160 / tile 512 yet.

## 5. Host characterisation: stage-2 source description fmt 53 vs fmt 80 (tests/arm64-compute-vtmts-541-e2e-unit.c, new phase)
Same real VTMTS kernel, stage 1 = 541 raw -> 123 view of a BGRA8 surface, stage 2 reads that surface through a description of Metal format 80 (the old control) or 53 (what the S26 log shows; 64x16 description over the 64x16 surface = the 512x512/512x512 shape at small size).
Result (10 points, lavapipe + validation): 53 and 80 give BYTE-IDENTICAL stage-2 output, both dispatches run, no skip, no validation message. So lagfx takes the Vulkan format of a mapped texture from the surface (BGRA8 UNORM, sampled as float), and the description's Metal format (53, R32Uint) changes nothing. 진단 완료 (host); the existing control was not wrong about execution but did not represent what the guest declares. What Apple returns for fmt 53 read by this kernel (P1 measured: low 16 bits of the texel as a half, A = half 0x0001) is NOT what the host returns (BGRA8 UNORM float of the 4 bytes): the two differ by construction. Whether the S26 stage 2 is meant to read it that way is not known (one kernel function, specialised). 미구현: any fmt 53 specific path (a per-binding decision, not P1 module-wide).
Not done: 128x512 write / 512x512 read at real size, tile structure 28+12+11, raw-byte comparison between write and read.

## 6. Byte-match plan status (T1..T7) and what the arithmetic already says (12:40)
| step | what | status |
|---|---|---|
| T1/T2 | UINT image raw bits right after the 123 write / after the scratch-buffer copy | not tested directly; the existing e2e reads the BGRA surface (T3) |
| T3 | BGRA8 surface bytes after stage 1 | host verified indirectly: each stage-1 pixel reads back as (B,G,R,A=255) in memory order (e2e `read_view`, 10 points) |
| T4 | image view used at stage-2 read | host: BGRA8 UNORM colour view regardless of description fmt 53 (section 5) |
| T5 | value the shader samples | host: BGRA8 UNORM floats of the 4 bytes (identical output for fmt 53 and 80) |
| T6 | half interpretation Apple was MEASURED to give (P1: low 16 bits of the R32Uint texel as half, A = half 0x0001) | arithmetic below, not run |
| T7 | final VTMTS pixel | host: as T5 |
T6 arithmetic: a stage-1 pixel with bytes (B,G,R,A) is the little-endian uint A<<24|R<<16|G<<8|B; the low 16 bits are G<<8|B. For the black (0,128,128) input stage 1 writes (0,0,0,255) -> low16 = 0 -> half 0; for (0,0,0) -> (0,135,0,255) -> low16 = 0x8700 -> half about -1.07e-4. So under the P1 reading the second stage would see (almost) zero in r and exactly 0 in g, b for most stage-1 pixels with G < 0x3c, i.e. nothing like the colour image the BGRA8 float read gives. The two readings cannot both be right for the same kernel input; only a measurement of the real stage 2 (spec values + what Apple returns for the real binding) decides. This is an inference from the P1 measurement (5 texels), not a Metal guarantee.
Caveat on the strip colour: id=78 is a pass INPUT texture (pass 15), a composite of layers, not the raw kernel output; solving the strip colour (-30.3,140.7,-10.6)/255 through the BT.601 relation gives a kernel input of about (r,g,b) = (0.415, 0.483, 0.477), NOT zero, so "second stage read zeros" does not fit by itself. 미확인.
Tile matrix requested by the reviewer (2048x1536, 2000x1400, 3584x2048, 3840x2048, 3584x2160, 3840x2160): not implemented; needs the guest's real dispatch coordinates (not captured: reads are not recorded) to be more than a self-made tiling.
