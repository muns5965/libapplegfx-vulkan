# Greeting ("Hello") stroke distortion, S26 run 20261215-131921-619 (lagfx a1fac7a) and Y700 run 13:13

Data (read-only): `/tmp/s26-1319` (lagfx.txt, cboot.txt, export/dump = GPU dump, capture covers passes 1..143 of 1882 only) and `/tmp/y700-1313` (log only). Labels: [log-shows], [dump-shows], [source-says], [host-verified], [inferred], [unproven]. Nothing here is device-verified: no Adreno run of the fix exists. Classes: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현.

## 0. Result in one paragraph

The stroke pipelines (vs hash 68a71aaf17b46e7b / fs 74b6708211257ddd, log ids vs=43d3b13b fs=4cd952bb; PSO 105, 103, 81, 214) were built with a Vulkan vertex binding **stride of 32 while the PSO's vertex layout is Float2@0 + Half4@8, stride 16**. Vertex i was therefore fetched from byte 32*i, i.e. from guest vertex 2*i, and the second half of every draw read past the guest's vertices. Every line segment connected the wrong vertices (diagonal streaks, gaps in the horizontal fill) and the second half took position and *colour/alpha* from unrelated memory. [host-verified] on lavapipe with the device's real shader pair, including the exact device byte sizes; [log-shows] that the descriptor reaching the builder is the one reproduced; [unproven] that this is the whole visible defect on the device. The cause is in `src/vulkan/pipeline_build.c` (stride floor computed from reflected component counts); minimal fix + regression tests are in this branch.

## 1. The shaders (task 1) [dump-shows, host-verified]

The log does not carry their hashes in the capture window (first use at pass 192 = 33.9 s, window ends at pass 143), but the PSO *objects* and their libraries are in the dump: `index.txt` `pso task=2 ref=105 function_refs=[53,132] vertex_attrs=[fmt29@0/buf1 fmt27@8/buf1] stride=16`, `fn ref=53` = `lib_b605a5897db1eb46.bin` (air.vertexFetchFunction), `fn ref=132` = `lib_8dfc23eaa056a4d9.bin` (TcmaA2LlnXhfcu). `examples/dump-pairhash` translates the pair exactly like the resolver and prints `vs[bytes=1448 hash=68a71aaf17b46e7b] fs[bytes=1468 hash=74b6708211257ddd]` for refs 105/103/81/214, the same hashes and sizes as the device's `g7-pipe-spvfeat` (pipe 105 / 83 / 110). So the translated modules are byte-identical to what ran on the device. (`/tmp/y700-1313/export/aircapture` holds only pipefail bundles of other pipelines: vs 32379a23d866b2cc, not these.)

**Vertex shader** (82 SPIR-V instructions, no loops): inputs loc0 = float4 (fed from the Float2 attribute, z/w from the Metal defaults), loc1 = float4 (the Half4 attribute at offset 8 of buffer 1, `lagfx.vin.o8.s8.b1`). Position = M * (x, y, z, w) with M = four float4 columns in storage buffer 0 (`OpAccessChain %7 0..3`). Outputs: gl_Position, loc0 = position copy, loc1 = colour as half converted to float. **No PointSize, no VertexIndex/InstanceIndex, no line-to-quad expansion, no instance stepping, no offset/stride arithmetic**: the vertex shader is a plain per-vertex transform and colour pass-through, so all of its data comes from the vertex fetch, i.e. from the binding the host builds.

**Fragment shader** (85 instructions): reads only loc1; `out.rgb = half(c.rgb) * half(c.a)`, `out.a = c.a` (premultiply), nothing else: **no coverage, no distance field, no discard**. The storage buffer at binding 16 (config) is declared but never read. So the stroke colour/alpha are exactly the guest's per-vertex half4 values (rgb scaled by a). Nothing in the shaders can create a value larger than the vertex colour unless the vertex colour/alpha itself is > 1.

## 2. Topology and line width (task 2)

Known:
- [log-shows] `g7-gpu-pipe ... topo[0 8 0 77 0]` (point, **line list 8**, strip, triangle list 77, tri strip 0 builds); `g7-pipe-final ... topo=1` (VK LINE_LIST) for pipe 105, 103, 81, 214 [source-says: `topology_plus1 = guest prim + 1`, `arm64_exec_run.c:990`, `prim = d.prim` decoded from the draw record, MTL 1 = Line]. So the guest does issue `MTLPrimitiveTypeLine` for these PSOs; it is not a host mistake. (The capture window has only `prim=3` draws: 276 draws, none of these pipelines.)
- [source-says] Vulkan: `lineWidth = 1.0f` fixed (pipeline_build.c:674, pipeline.c:466/1131), no `VkPipelineRasterizationLineStateCreateInfo` chained, so `lineRasterizationMode = DEFAULT`. Metal has no line width either (Metal lines are 1 px).
- [dump-shows] The swap-48 frame (`g7_frame_pvg_surface_chg_04_..._s48_m10`) shows the glyph interior as many horizontal 1-pixel rows plus a few long thin diagonal lines in **green/blue** (vertex colours of mis-paired endpoints). That is what a **line-per-pixel-row fill** looks like when endpoints are paired wrongly; with the correct pairing 1-px lines side by side do make a solid thick shape. [inferred] that the guest draws the stroke body as horizontal spans (the guest vertex data is not in the capture, pass > 143).
- So: a 1-px line list **can** produce the observed thick stroke if the guest emits one span per row, and nothing indicates that the guest expects wide lines.

Unknown: how Adreno 840 (extension list shows `VK_KHR_line_rasterization` / `VK_EXT_line_rasterization`, features not logged) vs lavapipe rasterize the line ends/diagonals (strictLines, Bresenham vs rectangular). Our code does not select a mode. Axis-aligned spans through pixel centres, which the regression test uses, are insensitive to that; diagonal edge pixels are not covered by any evidence [unproven]. Not changed.

## 3. How a G of 7756 can arise (task 3)

Pipeline state [log-shows, g7-pipe-final]: attachment 0 `en=1 rgb=1/7/0 a=1/7/0 wm=0xf` = ONE / ONE_MINUS_SRC_ALPHA / ADD (premultiplied source-over), format 97 = R16G16B16A16_SFLOAT; attachment 1 `en=0 wm=0x0`, `unwritten=0x2` (never written); PSO 110 (the draw without blend) `en=0 rgb=1/0/0`. **The hypothesis "accumulated additive blending of streak geometry" is refuted by the state**: there is no ONE/ONE factor; with source alpha in [0,1] each layer satisfies |dst'| <= |src| + |dst|(1-a) and cannot exceed the vertex colour.

What does amplify: blending with a source alpha **outside [0,1]**. dst' = src.rgb*1 + dst*(1 - a); for a = 100 the old value is multiplied by -99 per overlapping fragment. That requires an alpha (and colour) far from the guest's; and the stride defect supplies exactly that: half the vertices are read from unrelated bytes, where a 16-bit word is an arbitrary half. The observed raw pixel `a028936f9a2b003c` decodes (LE halves) to R=0x28a0=0.036, G=0x6f93=7756, B=0x2b9a=0.059, A=0x3c00=1.0, i.e. a pixel with an exponent-27 half (0x6f93 is a plausible random 16-bit word), alpha 1 (a + 1*(1-a) = 1 for an opaque dst, any a).
Host experiment [host-verified, scratch test, not committed: tests/stroke-line-stride-lavapipe.c with the vertex buffer tail filled with random floats and `LAGFX_VTX_STRIDE=32`, the test geometry (48 vertices), same target, N identical draws in one pass]:

| stride | draws | max abs channel (seed 3) |
|---|---|---|
| PSO 16 | 1 / 4 / 16 | 1.0 / 1.0 / 1.0 |
| forced 32 | 1 | 17.06 (G; alpha 4.1) |
| forced 32 | 4 | 386.25 (G) |
| forced 32 | 16 | 65504 (all channels; saturated) |

Seeds 1 and 2 (tail words that decode to alphas <= 1) stay <= 1.0. NaN/Inf were not produced in these runs; the device log's NaN/Inf = 0 does not contradict it. This shows the *mechanism* (growth over repeated draws of an out-of-range alpha, one channel dominating by chance of the garbage word); it does **not** show that the device's tail bytes are such values [unproven]. Whether the guest accumulates into the offscreen (load = Load) or clears every frame is not logged for pass 258/192 [unproven]; it only changes how fast, not whether, an alpha > 1 grows. The later decay (swap 128: max 1.03) and the persistence through language changes cannot be explained from these logs [unproven].

## 4. The defect (host reproduction, task 4) [host-verified]

`lagfx_pipeline_vertex_input_ex` keeps a "sanity floor" `tight` for the decoded stride: `off += c*4` per reflected input, i.e. **reflected float components, not the bytes of the attribute**. PSO 105 reflects two float4 inputs (loc0 float4 from Float2@0, loc1 float4 from Half4@8): tight = 16 + 16 = 32 > decoded stride 16, the decoded stride was rejected, the fallback `round8(tight)` = 32 became the binding stride. `dump-vtxattrs` over the whole S26 dump lists exactly four PSOs where the Vulkan stride (32) differs from the decoded stride (16): **105, 103, 81, 214, the four stroke pipelines; no other PSO** (after the fix: none). Device evidence for the inputs: `g7-vin-elim: input 0 (loc0, 4 comp) ... a0 (fmt=29 off=0)`, `g7-pipe-built ... vtx_inputs=2 pso_attrs=2 vtx_stride=16` (that field is the *descriptor* stride, not the binding's), `g7-pipe-spvfeat ... in_loc=2`. The existing diagnostics could not see it: `g7-vb-stride` compares the guest stride with the descriptor stride (16 == 16) and the run has no `g7-gpu-vbstride` line (tags 165/166 unused).
Timeline [source-says, git]: commit d9d15cd (2026-11-29, "pair the one input with no traced source ... fixes the 4cd952bb pipelines refused on Adreno 840") made these pipelines *build*; before it their 1,980 draws were skipped. The stroke appears (swap 34, first stroke draw 33.9 s in the S26 log) exactly when they became drawable, and the fix's own unit test checked formats/offsets but not the stride.

Reproduction: `tests/stroke-line-stride-lavapipe.c` (fixtures `stroke_vs_lib_b605a589.bin`, `stroke_fs_lib_8dfc23ea.bin`, `vtxdesc_pso_105.bin` copied from the dump). Real shaders translated as the resolver does (sizes asserted = device log 1448/1468 B), LINE_LIST, {Float2@0, Half4@8} stride 16, 24 horizontal segments through pixel centres, guest blend (ONE, ONE_MINUS_SRC_ALPHA, ADD) into R16G16B16A16_SFLOAT cleared to 0, independent CPU model (half-precision premultiply, then the blend identity), compared bit for bit (segment end pixels excluded; every other pixel, including those that must stay untouched, is compared; no clamping, no tone mapping, no NaN replacement).

| | stride in binding | interior stroke pixels wrong (of 1296) | stray pixels outside segments |
|---|---|---|---|
| before (a1fac7a) | 32 | 1296 | 12 |
| after | 16 | 0 | 0 |

## 5. The fix (minimal)

`src/vulkan/pipeline_build.c`, `vin_build`: also track `bext[stream]` = max(offset + size of the attribute actually fetched; Metal format size from `lagfx_mtl_vfmt_info` when the attribute came from the PSO, else the reflected size as before). The decoded-stride floor becomes `min(bext, tight)`: it can only relax the old floor where the real extent is smaller than the reflected sum (the defect case); a decoded stride below the real extent is still refused (fallback unchanged); a wider attribute read by fewer components keeps the old floor; multi-stream layouts use the same rule per stream; no env override or spec/mask is touched.

## 6. Tests (host)

- `stroke-line-stride-lavapipe` (new): before FAIL (3 checks: stride 32, 1296 wrong pixels, 12 stray), after OK.
- `vertex-fetch-offset-pairing-unit` (extended: stride 16 for the elimination case; decoded 8 below the real extent -> legacy 32; decoded 24 -> 24): before FAIL (2), after PASS.
- `arm64-vertex-desc-real-unit` (extended with the real PSO 105 object): before FAIL, after PASS.
- 60-test subset (vertex/vtx/stride/pipeline/pipefail/stroke names): 58 OK, 2 SKIP (needs external env: LAGFX_PIPEFAIL_CHECK_DIR / LAGFX_DCE_SAMPLE), 0 FAIL. The whole suite was not run.

## 7. Findings, classified

| # | Finding | Class | Implemented / host-verified / device-verified |
|---|---|---|---|
| 1 | Stroke PSOs got binding stride 32 instead of 16 (reflected-component floor) | 정상 구현 (after the fix) | yes / yes (lavapipe, real shaders, CPU model) / **no** |
| 2 | LINE_LIST is what the guest uses (topo counter, g7-pipe-final); stroke body = line-per-row fill [inferred]; 1-px lines suffice | 진단 완료 | n/a / n/a / no |
| 3 | lineWidth 1.0, no line-state chain; Adreno vs lavapipe line rules unknown | 진단 완료 (Adreno behaviour unproven); selecting `VK_KHR_line_rasterization` mode: 미구현, no evidence that it is needed | no / no / no |
| 4 | Additive-accumulation hypothesis refuted by the pipeline state; out-of-range alpha in premultiplied src-over amplifies (mechanism reproduced on host) | 진단 완료 | no change / mechanism yes / no |
| 5 | Diagnostics blind to the binding stride (`g7-vb-stride` compares the descriptor, `vtx_stride=16` in g7-pipe-built is the descriptor's) | 미구현 (proposal: log the VkVertexInputBindingDescription stride in g7-pipe-built and compare guest stride with it) | no / no / no |
| 6 | The A2Xghfc/VfxXgh pipelines (pipe 31, 63; vs b3ff20df fs a08c83bf, pipefail bundles pso 27/67) are also built with `topo=1` (guest prim 1). They have no stage-in (vertex pulling), so finding 1 does not apply to them | 진단 완료 (open question for the green L glow work, not analysed here) | no / no / no |

## 8. Open questions

1. Run the fixed build on the S26: do the stroke spans become solid, and does the swap 34..147 streak/blob disappear? (user device test)
2. The stroke draws' vertex data (stride 16, first 4 vertices of a draw, buffer length) is not captured (pass > 143). A capture window that includes pass 192 would settle [inferred] items (row spans, alpha values, load action of the target). `LAGFX_` capture options `pass_lo/pass_hi` exist in the cap config (`cap_window_cfg`).
3. Does the Adreno driver use rectangular or Bresenham line rasterization for these spans (not logged)? Only matters for diagonal pixels.
4. Pipes 31/63 etc. drawn with prim 1 (finding 6): intended guest behaviour or a decode issue? Not examined.
