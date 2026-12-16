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
