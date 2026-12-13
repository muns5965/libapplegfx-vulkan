# Metal reference results for differential testing: survey and proposal (2026-12-13)

Status: SURVEY + PROPOSAL. No product, app or test source was changed. Nothing here was run on an Apple GPU. The first test batch in section 6 is a PROPOSAL awaiting the user's approval (the user wants the source-change direction proposed before it is applied).

Evidence labels: [read in source] = read in a file of this or the Henge repo (branch `cw`) in this session; [from a doc] = stated by a repo document, not re-checked by me; [not checked] = not looked at, or a Metal behaviour I did not verify (no Metal behaviour in this document is claimed as verified).

Scope of the survey: lagfx worktree `agent/metal-ref-survey` (from `merge-cursor` f280fbc); Henge `/home/claude/muns5965/henge` (read only: `ios/RefTest/**`, `docs/reftest-stage2.md`, `.github/workflows/build-reftest-ipa.yml`, `docs/research/followup-ledger.md` entries 882-920 and 492/3684).

## 1. Inventory: what exists

### 1.1 Headline finding
**No result from a real Apple GPU is recorded anywhere in either repo, and none is used as an expected value.** [read in source: searched both trees for `*.rgba`, `summary.json`, `reftest` outputs, "real Metal" / "observed on Mac/iPad" wording; the only hits are the RefTest source and the ledger text]. The RefTest app has never been reported as run: its own doc says "Not verified in this environment: Swift compilation, Metal behaviour, anything on a device ... the on-device results are unknown until run" [read in source: `docs/reftest-stage2.md`], and the ledger says "Swift and Metal are CI- and device-unverified" (entry ~920, Korean) [read in source]. Every "Metal" expected value in lagfx is therefore derived from documentation or source reading, not from a device.

### 1.2 RefTest (Henge `ios/RefTest`, HengeRefTest) [read in source unless stated]
- Build: CI workflow `build-reftest-ipa.yml`, runner label `xcode-27`, xcodegen, unsigned build, ad-hoc signed `HengeReferenceTest.ipa`, sideload with AltStore/SideStore/Sideloadly. Deployment target iOS 17.0 (`project.yml`). Path filter already covers `ios/RefTest/**`, so a new file under it triggers the build. Shaders are shipped as `App/Shaders/*.metal.txt` and compiled at run time with `MTLDevice.makeLibrary(source:options:nil)` (no Metal toolchain needed at build time).
- Stage 1 (`MetalCheck.swift`, 4.7 KB): clear colour into BGRA8 (pixel (32,32) = 255,128,0), a full-target triangle with `half4(0.25,0.5,0.75,1)` into BGRA8 and RGBA16Float (tolerance 1/255 and 0.002). Also prints device name, `hasUnifiedMemory`, `supportsFamily(.apple7)`. Plus the USB stream tests (not GPU).
- Stage 2 (`StockRun.swift`, 14 KB; `RunSession.swift`; `FailureImport.swift`; C core `Core/rt_bundle.c`): imports an Android failure ZIP; runs the five stock MSL files (`clear`, `color_fill`, `blit`, `composite_over`, `cursor`, byte copies of lagfx `src/shaders/msl`) into a 64x64 RGBA8Unorm target, `loadAction = clear` to (0,0,0,0), `storeAction = store`, `storageMode = .shared`, one draw each, readback by `getBytes`. Exports `summary.json`, `stock/*.png|.rgba`, `bundleN/draw.*` in a ZIP through the share sheet. A captured blob is run only if it is a metallib (MTLB) AND has functions with the bundle's `vs_fn`/`fs_fn` names; it is drawn with 3 vertices and nothing bound. Raw AIR bitcode and SPIR-V are never run.
- Expected values: `StockRun.catalog[].expect` and the `ok = near(...)` checks are computed from the shader source (comments say so: "expected computed from the shader source, not from another GPU"). Tolerances in the code: +-2 (clear, color_fill, cursor), +-3 (composite_over), +-16 on R/G (blit: "within one step of 8,8"). The summary records only `matches_expected`, `center_rgba`, `stats` and the full `.rgba`; nothing is compared with Android pixels ("Nothing here is compared with Android pixels").
- What it does NOT cover (from the code): no fixed-function blending (composite_over blends in the shader), no non-RGBA8 target except the Stage 1 BGRA8/RGBA16F triangle, no readback of float or integer formats, no multiple render targets, no framebuffer fetch, no viewport/scissor calls, no load/store-action variants (only clear+store), no compute, no buffer readback, no texture formats other than RGBA8 (16x16 test textures), no swizzle/views, no samplers other than nearest, no depth/stencil, no vertex-descriptor stride variation beyond the two fixed layouts, no hashing or recorded provenance (OS version is in `summary.json` `device`, but no MSL hash, no compile options).
- Known weakness [read in source]: shaders are compiled with `options: nil`, so the fast-math / math mode and language version are the OS defaults and are not recorded. Any numeric test must set and record them.
- Licence note [read in source]: the five lagfx MSL files carry `SPDX-License-Identifier: AGPL-3.0-or-later` headers while the repo README says upstream MIT and `tests` carry MIT; this is a pre-existing inconsistency, not touched here, but new test shaders for this plan are authored fresh under MIT (section 5).

### 1.3 lagfx tests: how they get "Metal" expected values [read in source / from a doc]
| Test / doc | Expected values come from | Real Metal data? |
|---|---|---|
| `viewport-scissor-pixels-lavapipe.c` (23 cases, 5888 px) | formulas written in the test from Metal's documented viewport/scissor definition; cases avoid pixel-centre ties | no |
| `corner-boundary-lavapipe.c` (sampler A: 240 points; fill rule B) | Apple's documented `clampToZero`/border definitions quoted in `docs/corner-artifact-analysis-2026-12.md` 6.2 [from a doc]; tie rule: "Metal's rule is undocumented [unproven]" | no |
| `pipeline-mrt-blend-lavapipe.c` | "worked out by hand from Vulkan blend semantics" (header) | no (and not Metal blend) |
| `air-ref-pixels*-lavapipe.c` | CPU reference from the public premultiplied source-over formula in the MSL spec | no |
| `air2spv-oracle-lavapipe.c`, matrix tests | CPU/LLVM reference from the LLVM or Metal definition; `air.simd_*` rows compared to "hand-computed Metal semantics" [from a doc: `air-translation-matrix.md`] | no |
| `air2spv-simd-semantics-lavapipe.c` | CPU reference following MSL spec section 6.10.2; fixtures hand-written AIR | no |
| `spv-lower-int64-*-equiv-unit.c`, `air-int64-narrow-unit.c` | equality of lowered vs original SPIR-V on lavapipe | no (self-consistency) |
| `arm64-tile-unit.c` | real Apple AIR `tile_simd_blur_15` run on lavapipe, compared to a CPU model of the kernel | AIR is Apple output; results are not Metal results |
| `tests/gpu-validation/expected-results.md` (Henge) | lavapipe run; the file itself says "llvmpipe ... not a real GPU" | no |
| `docs/spec-audit.md` atomics tables | levels A (real AIR seen), B (lavapipe), C (real Metal): "C: NO for everything" | explicitly none |
| `docs/gpu-feature-matrix.md`, `metal-vulkan-compatibility.md` | "equivalence with real Metal NO" wording | none |

So: expected values are either (a) derived from public Metal documentation quoted in comments, (b) derived from Vulkan semantics, or (c) CPU models. Where a lagfx document says "Metal does X" for an unspecified or undocumented point (tie rule, DontCare content, A8 border alpha) it is [unproven] in that document's own labels.

Other Metal-adjacent evidence that is NOT a Metal measurement: Henge `devices/pvg_metal.m` is read as "ground truth" for command layouts [from a doc: `agx-tag-correspondence.md`]; that is the host code that forwards a guest command stream to Metal and says what the guest sends, not what the GPU returns. Its licence/authorship is flagged unresolved in `docs/research/license-audit.md` (Henge) [from a doc].

## 2. Open lagfx items: what real Metal would answer

Notation. "RefTest today" = can the Stage 2 app already answer it (answer: no for every item, see 1.2; the closest partial cases are noted). "Where" = iPad (the user's sideload path), Mac, or either; Mac availability is UNKNOWN (question Q1 in section 7). "Form" = what the app would export and how lagfx would compare. Unless noted, tests are fully authored MSL + Swift driver code written for this purpose, run through the public Metal API, and read back through `getBytes` / `MTLBuffer.contents`.

Common harness requirements for every test: set `MTLCompileOptions` explicitly and record `fastMathEnabled`/`mathMode`, `languageVersion`; record `device.name`, OS version, `supportsFamily` results, `maxThreadsPerThreadgroup`, `threadExecutionWidth`; write MSL sha256 and input bytes into the manifest; run each case twice and record whether the two results are bit-identical (detects non-determinism before a result is trusted).

### 2.1 Black L corner / window-edge hairline (outline, mask, blend)
- Question [from a doc: corner-artifact-analysis 6.0-6.7]: the L is a 1 px hairline whose square corner is 0 while the straight edge is about 1 (premultiplied (0,0,0,221) shadow texel over background 21 in an RGBA16F surface, converted to 8 bit by lagfx). What does a real Metal composite of an ideal shadow-ring texture (arc ring, hairline column with alpha ~221, clamp_to_zero unnormalised sampler, 1:1 integer quads, ONE / ONE_MINUS_SRC_ALPHA) produce at the corner: an arc, a square corner, a 0 or a 1? Does fixed-function blend into RGBA16F, then 8-bit conversion, round the way lagfx's chain (Vulkan blend on Adreno/lavapipe, then round(clamp*255)) does?
- RefTest today: no (no fixed-function blend, no RGBA16F readback, no sampler address modes, no ring texture).
- Minimal new test (T2b "ring replica"): synthetic 64x64 RGBA16Float target pre-filled with a constant background by a first pass; a synthetic premultiplied RGBA8 (or BGRA8) texture with a rounded-rectangle shadow ring (arc, alpha 0..224, hairline alpha 221, interior alpha 0; generated from an analytic formula in the app, NOT the captured guest texture), drawn as 1:1 integer-coordinate quads (top/left/right/bottom bands as in the captured pass, [from a doc] 6.1) with blend ONE / ONE_MINUS_SRC_ALPHA, write mask RGBA, sampler: normalized coords, nearest and linear, clamp_to_zero. Also the same on RGBA8Unorm and BGRA8Unorm targets. Read back raw halfs / bytes.
- Output form: RGBA16F raw (8 bytes/pixel x 64x64 = 32 KB per variant) and RGBA8 (16 KB); exact bytes plus sha256; the lagfx test also checks the derived hairline values (corner 0 vs edge 1 after `round(clamp*255)`).
- Where: iPad is enough (Apple GPU is the one in question). Mac adds nothing here.
- What it can NOT tell: which guest draw produces the square-cornered hairline, or the guest's real pipeline state (blend, mask, load actions). That needs the Android swap-range capture of corner-artifact-analysis section 5 (LAGFX_ARM64_DUMP_DATA with the pass range), not a Metal test. A negative result (Metal also gives an arc, no L, for the ideal inputs) narrows the cause to the guest draw / lagfx decode / Adreno; a positive result (Metal gives the same square 0 corner) would make the L expected behaviour of the composite and move the question to display conversion.
- Optional Mac-only observation (not a test): zoom on a real macOS window corner / HUD corner on a Mac screen to see whether the L exists there. [not checked whether feasible; depends on Q1]

### 2.2 Framebuffer fetch, repeated read/write
- Question: for a fragment shader with `[[color(n)]]` inputs, does Metal give strictly in-order per-pixel visibility across overlapping primitives of one draw, across instances, and across draws in one pass (what `fbf_draw_split` assumes it must reproduce with per-primitive sub-draws and a self-dependency barrier [from a doc: metal-vulkan-compatibility.md issue 11])? Does a second read of the same `color(n)` input in one invocation return the same value? With MRT, reading color(0) and color(1) while writing only one? With blending enabled on top of a fetching shader, what is the order (fetch value, shader output, blend with destination)? What does `[[primitive_id]]` and `[[instance_id]]` look like across sub-draws (lagfx documents that sub-draws restart `gl_PrimitiveID`)?
- RefTest today: no.
- Minimal test (T5): R32Uint target (exact integers) 8x8, cleared to 1; one draw of 64 overlapping full-target triangles (instanced, then non-instanced primitives in one draw), shader `out = in * 3u + (id + 1u)` (non-commutative, so any reordering shows). Variants: two draws in one pass; MRT (R32Uint + RG32Uint) reading both writing one; blend enabled with the same shader; shader reading `color(0)` twice and writing the sum; shader writing primitive_id/instance_id into a second R32Uint target. Readback exact uint32.
- Output form: 64 uint32 per variant (256 B each); exact. lagfx compares by running the equivalent through `fbf_draw_split` on lavapipe (lavapipe cannot exhibit mis-ordering per the doc, so the lavapipe comparison checks value semantics, not the ordering hazard; the hazard needs Adreno).
- Where: iPad (Apple GPU). A non-Apple-GPU Mac would not be the target.
- Cannot answer: ordering on Adreno (hardware).

### 2.3 Texture swizzle / texture view
- Question: does a texture view with `MTLTextureSwizzleChannels` apply to `sample`, `read`, `gather`, and `write` alike; what do `zero`/`one` return for integer vs float formats; does swizzle compose through a view of a view; how does a pixel-format view (RGBA8 <-> BGRA8 <-> sRGB) reinterpret bytes? lagfx currently does not apply the guest's own swizzle bytes or view tags 7/8/0x1b [from a doc: corner 3 item 1].
- RefTest today: no (RGBA8 only, no views).
- Minimal test (T3, part): compute kernel that reads each texel of a 4x4 RGBA8 source texture through (a) the base texture, (b) 24 swizzle permutations incl. `.zero/.one`, (c) a BGRA8 and sRGB view, with `read()` and with `sample()` (nearest, clamp_to_edge), writing float4 results into a device buffer; host reads buffer.
- Output form: float4 bit patterns (uint32) per (variant, texel); exact for k/255 values. lagfx test builds the equivalent Vulkan view/swizzle (`arm64_resources.c` sub-view) and compares exactly; for sRGB, tolerance chosen after the first data (proposal: 1 LSB of the 8-bit output).
- Where: either (public API, iOS 13+/macOS 10.15+ for swizzle [not checked]).

### 2.4 A8 / R8 (and RG8, R16F) channel return values
- Question [from a doc: corner 3 item 1; 6.2]: what does Metal return for `A8Unorm` (the doc assumes (0,0,0,A)), `R8Unorm` ((R,0,0,1)), `RG8Unorm` ((R,G,0,1)), `R16Float`, and RGBA8, for `sample` and `read` inside the texture and outside with `clamp_to_zero`, `clamp_to_border` (transparentBlack / opaqueBlack / opaqueWhite), and with the A8 view = R8 + swizzle? The host test found 51 points where Vulkan differs from the Metal definition [from a doc: corner 6.2]; real Metal would show whether the documented definition is what the hardware does.
- RefTest today: no.
- Minimal test (T3, part): same compute kernel as 2.3 over formats {A8Unorm, R8Unorm, RG8Unorm, R16Float, RGBA8Unorm} x {inside texel centre, 1.5 texels outside in 4 directions, far outside, exactly on the edge (linear 50/50), on the corner (linear 25%)} x address modes {clampToZero, clampToBorderColor with 3 border colours (border colours need `MTLSamplerDescriptor.borderColor`, iOS 14+ [not checked])} x {nearest, linear}. Same 10 sample points as the lagfx test so the comparison is point-for-point.
- Output form: 240+ float4 per format (about 4 KB per format); exact for nearest; linear on exact edge/corner points: tolerance proposal 1e-3 absolute until the data show Metal's linear weights (Apple GPUs may use fixed-point weights [not checked]).
- Where: either.
- Note: the A8 renderability is [not checked]; the kernel reads only, so no render to A8 is needed.

### 2.5 Alpha blending
- Question: numeric result of every `MTLBlendFactor` (documented 0..14 + dual-source) and `MTLBlendOperation` for RGBA8Unorm, BGRA8Unorm, RGBA16Float, incl. unorm8 rounding of the blend result, clamping/extended range in RGBA16F, SRC_ALPHA_SATURATE, constant colour/alpha, write mask, and alpha-less or alpha-having format interactions (R8, RG8: the blend alpha factor when the format has no alpha is [not checked]). lagfx maps the guest numbers 0..14 one-to-one to Vulkan and approximates source-1 factors by ONE/ONE_MINUS_SRC_ALPHA on attachment 0 [from a doc: corner 3 item 3]; the numeric equality of Apple and Vulkan blend results has never been measured.
- RefTest today: no fixed-function blend (composite_over is shader math, which tests only sample + float math).
- Minimal test (T1): for each format, a pass that first writes a 16x16 grid of destination colours (blend off) then a second draw of 256 one-pixel quads (positions from vertex id, colours from a buffer) with blend config under test. Configs: source factor x 14 (dest factor ZERO), dest factor x 14 (source factor ZERO... or ONE), 5 operations with ONE/ONE, constant-colour variants with `setBlendColor`. Source/destination values: a table of 16 values each chosen to hit rounding ties (k/255 +- half step, alpha 0, 1/255, 221/255, 254/255, 1, and for RGBA16F values > 1 and < 0).
- Output form: per config 256 pixels x 4 B (unorm8) or x 8 B (RGBA16F); about 100 configs: about 100 KB raw. Compare: lavapipe and, on the device later, Adreno, against the fixture with a stated tolerance, decided after the first data (proposal: unorm8 +-1 LSB, RGBA16F +-1 half ULP per channel; the host doc already records Adreno-vs-lavapipe differences of <=1/255 in replay [from a doc: corner 1.4]).
- Where: iPad.

### 2.6 Viewport / scissor boundaries and ties
- Question: coverage set of pixels for viewport/scissor rects offset, partial, oversize, fractional origin/size (Metal viewport is double), negative origin, empty; coverage when primitive edges pass exactly through pixel centres (tie rule: lagfx's Vulkan top-left rule vs Apple's, [unproven] in the doc); the sub-pixel snapping (at what 1/64 px step does a pixel flip: tells Apple's sub-pixel precision).
- RefTest today: no.
- Minimal test (T2a): 16x16 RGBA8 target, one-colour quads/triangles; cases from the existing lagfx test (23 cases, so results line up) plus (i) tie cases: quad with edges at x.5/y.5 in all four directions and a diagonal through pixel centres, (ii) sub-pixel sweep: an edge moved from x=2.40 to 2.60 in steps of 1/64 (13 cases) for left, right, top, bottom edges, (iii) viewport partly outside the target, (iv) zero-size viewport. Do NOT submit a scissor rectangle larger than the target: Metal validation may reject or abort [not checked]; that case stays a documentation-only question.
- Output form: 16x16 coverage bitmap per case (256 B as bytes, or a 32 B bitmap). Exact. Fixture classes: `documented` cases (non-tie) exact-assert; tie and sub-pixel snapping cases `observed-hardware` (report-only until a guest draw with a tie is shown; the captured window/shadow draws have integer vertices, so no tie [from a doc: corner 6.3]).
- Where: iPad.

### 2.7 FP16 rounding (RTE)
- Question: is the float32 -> half conversion (`half(x)`, `as_type`, store to half buffer/texture) round-to-nearest-even in Metal on this GPU, including ties, subnormal boundary, overflow near 65520, +-inf, NaN payload, -0; and half arithmetic (`+`, `*`, `fma`, `dot`) rounding after each op or computed in float32 and rounded at the end? lagfx emits `OpFConvert` without rounding decoration; on lavapipe the K-B module differs by up to 1 half step (214 of 2048 values) from the original module [from a doc: shader-open-items addendum].
- RefTest today: no (Stage 1 returns exactly-representable half values only).
- Minimal test (T6a): compute kernel; input buffer: about 600 float32 bit patterns (exact midpoints between adjacent halves around 1.0, 0.5, 2^-14, 2^-24, 65504/65520, plus +-0, inf, NaN, denormal floats) and about 300 half pairs for add/mul/fma; output: ushort bit patterns. Compile twice: fast-math on and off (record both: guest AIR was produced under unknown flags).
- Output form: ushort arrays, about 2-3 KB; EXACT (bit ops). lagfx compares the equivalent SPIR-V (with and without `RoundingModeRTE` / decoration experiments) exactly on the host; NaN payloads compared as "is NaN" only (payload is observed-only).
- Where: either. Note it measures Apple's behaviour; it cannot show Adreno's rounding-mode support (property query on the device).

### 2.8 Dynamic vertex stride
- Question: semantics of `setVertexBuffer(_:offset:attributeStride:index:)` (iOS 17 / macOS 14 [not checked]) vs the vertex descriptor stride; stride 0; stride smaller than the attribute extent; interaction with step function (per-vertex, per-instance with rate, constant). lagfx tags 165/166 are only PARTIAL (stride compared and counted, dynamic vertex-input stride itself not done) [from a doc: agx-tag-correspondence].
- RefTest today: no (two fixed layouts; the existing code builds a vertex descriptor only for color_fill/composite_over).
- Minimal test (T7): 8x1 RGBA8 target, 8 points; one vertex buffer holding 16-byte records interleaved with decoy values; draw with (descriptor stride 16, no override), (override 32 with a 32-byte-record buffer), (override 0), (override 8 with 8-byte records), per-instance with step rate 2.
- Output form: 8 pixels per case, exact bytes. Where: iPad (iOS 17 deployment target is already in `project.yml`).

### 2.9 Tile shader / imageblock
- Question: tile function dispatch semantics: threadgroup/tile dimensions (a hardware property), imageblock memory layout of members, order of tile-function execution relative to draws in a pass, behaviour of `threadgroup_position_in_grid`, simd lane ids inside tile kernels. lagfx emulates tile kernels by compute (`arm64_tile.c`, tested only with the real Apple kernel `tile_simd_blur_15` on lavapipe) and refuses `air.imageblock` kernel arguments [from a doc: shader-open-items, rank 2: "the memory model and tile layout are not specified"].
- RefTest today: no.
- Minimal test (T8): render pass with a tile pipeline (`MTLTileRenderPipelineDescriptor`) writing, per thread, (tile x, tile y, thread index, simd lane, threadgroup count) into an RGBA32Uint/RGBA16Uint colour attachment through imageblock, then store; then a draw that adds a known pattern and a second tile dispatch that reads it (suspend/resume order). Record `MTLRenderCommandEncoder.tileWidth/tileHeight` equivalents (property names [not checked]).
- Output form: attachment bytes (exact ints) but tile sizes are device facts: store as `observed-hardware`, device-tagged, not asserted against lavapipe. Where: iPad (tile shading requires an Apple-family GPU; an Intel/AMD Mac cannot).
- Limit: this reveals semantics, not the AIR spelling (see 4 and Q4).

### 2.10 SIMD active lane
- Question [from a doc: shader-open-items rank 1]: for `simd_is_first`, `simd_ballot`, `simd_all/any`, `simd_active_threads_mask`, `simd_broadcast_first`, `quad_all/any`: result value and width/type under divergent `if/else`, loops with early exit, and `discard`. The blocker listed by the repo is the exact AIR spelling and the mask type, plus dispatcher interaction with divergence.
- RefTest today: no (no compute).
- Minimal test (T9): compute kernel, 64 threads (2 SIMD groups on a 32-wide device; `threadExecutionWidth` recorded), writes per thread a uint64 of each function's result inside (a) uniform flow, (b) `if (lane & 1)` / `else`, (c) nested divergence, (d) loop with per-lane trip count and early `break`, (e) after `return` of some lanes.
- Output form: uint64 per thread per scenario (about 3 KB), exact; `observed-hardware` for scenario (e) and any case the MSL spec leaves unspecified [not checked which]. Where: either (Apple GPUs; a non-Apple Mac GPU has different SIMD width and would be a different observation).

### 2.11 Layer / ViewportIndex
- Question: `[[render_target_array_index]]` and `[[viewport_array_index]]` from the vertex stage: selection of slice / viewport + scissor from `setViewports`/`setScissorRects` arrays; behaviour for an index beyond the array length (undefined? [not checked]). lagfx: multiple viewports and `[[viewport_array_index]]` are not handled, rect 0 only [from a doc: spec-audit.md:115; agx-tag-correspondence 118]; the SPIR-V builder only has the ViewportIndex builtin constant [read in source].
- RefTest today: no.
- Minimal test (T10): RGBA8 2D-array texture, 4 slices of 16x16 (`renderTargetArrayLength` 4); 4 instances; vertex shader writes layer = instance_id and viewport index = instance_id with 4 different viewports and scissors; fragment writes slice-specific colour. Read each slice. Do NOT test an out-of-range index except as `observed-hardware` after approval (undefined behaviour must not become the standard).
- Output form: 4 x 16x16 RGBA8 = 4 KB, exact. Where: iPad (viewport arrays need a GPU family that supports them [not checked]).

### 2.12 Argument buffers
- Question: encoded length, alignment and member offsets of an argument buffer holding {texture, sampler, buffer pointer, constants, array of textures, nested argument buffer} on tier 1 vs tier 2 (`device.argumentBuffersSupport`), and what the bytes of resource references look like (tier 2 `gpuResourceID` 64-bit values are device/driver-assigned and opaque). lagfx has a `gpuResourceID` registry with no consumer and keeps `ArgumentBuffersTier` 1 [from a doc: shader-open-items rank 3].
- RefTest today: no.
- Minimal test (T11): build the AB through `MTLArgumentEncoder` (from a compiled function), print `encodedLength`, `alignment`, member offsets via reflection (`MTLStructType`), dump raw bytes, then run a kernel that dereferences it and writes the sampled values (proves semantics of the layout).
- Output form: JSON of lengths/offsets (exact, `documented` API values) + raw bytes (observed-only; never pinned: IDs differ per run/device). Where: either; record tier (iPad and Mac may differ).
- What it can not do: tell what bytes a macOS guest wrote into its own argument buffers (that is guest data).

### 2.13 Heap texture aliasing
- Question: sizes returned by `heapTextureSizeAndAlign(descriptor:)` for the formats the guest creates (heap textures are refused by lagfx, `TEXWHY_C_TYPE`, and `heap-tex-size-unit.c` exists [read in source]); whether data written through one placement texture is visible through an aliasing texture of the same format/size after `makeAliasable()`.
- RefTest today: no.
- Minimal test (T12): placement heap, texture A (RGBA8 8x8) filled by `replace`, `makeAliasable`, texture B at the same offset read back; plus a differently-formatted alias. Sizes/alignments for a list of descriptors.
- Output form: sizes/alignments exact (device-specific, informational); alias content `observed-only`: the public docs, as I recall, make contents of re-aliased resources undefined [not checked], so a device observation must never be adopted as the standard. Where: either. Low priority.

### 2.14 Load / Store / DontCare
- Question: (documented part) exact result of `clear` with clear colours across formats (BGRA8, RGBA8, RGBA8_sRGB, RGB10A2, RGBA16F, R8, RG8, R32Uint?) including rounding of double clearColor to unorm8 and sRGB conversion; `load` after a prior pass; `store` vs `multisampleResolve` basic cases; partial draw coverage after clear/load. (undefined part) what a DontCare load leaves in uncovered pixels, and what a DontCare store leaves after the pass.
- **DontCare is undefined behaviour. A real-device observation of DontCare content must never become a standard, an expected value, a default, or a reason to change `VK_ATTACHMENT_LOAD_OP_DONT_CARE`/`LAGFX_COLOR_DONTCARE_LOAD`.** The only legitimate uses of such a run: (a) tell whether the Apple GPU in the user's iPad happens to preserve old content (context for why guests might "work" on Apple hardware), (b) fixture class `undefined`, report-only, no assertion anywhere. The lagfx policy for DontCare stays a design decision based on the MSL/Metal documentation (a legal refinement such as LOAD is safe; adopting an observed value is not).
- RefTest today: only clear+store into RGBA8 (Stage 2) and a clear in BGRA8 (Stage 1).
- Minimal test (T4): 8x8 targets for the formats above; pass 1 fills with pattern P (blend off draw); pass 2 with load action {clear c, load, dontCare} x store {store, dontCare} and a draw covering a 4x4 sub-rectangle; read back after each pass; repeat pass 2 with pattern P replaced by Q (to see whether DontCare uncovered pixels follow the previous content).
- Output form: 8x8 per case, exact bytes for clear/load/store; DontCare cases tagged `undefined` in the manifest with a bit "same as previous content?" recorded as text only.
- Where: iPad.

### 2.15 64-bit integer ops
- Question: results of `long`/`ulong` add, sub, mul, `mulhi` (64-bit availability [not checked]), shifts incl. count >= 64, division/modulo incl. by zero and INT64_MIN / -1, `clz`/`ctz`/`popcount`/`reverse_bits`/`rotate`, comparisons, conversions to/from float/half/uint, and 64-bit atomics (`atomic_ulong` min/max/add, device memory; MSL 3.1 Apple8+ [not checked]). The translator has an i64 narrowing path and a lowering path; the unit tests compare lowered vs original SPIR-V and CPU/LLVM references, never Metal [read in source / from a doc].
- RefTest today: no.
- Minimal test (T6b): compute kernel over a table of 32 operand pairs (0, 1, -1, INT64_MIN/MAX, UINT64_MAX, 2^32-1, 2^32, 2^63, carry/borrow edges) x 40 ops; output uint64 per (pair, op); plus atomic cases with 256 threads on one address (min/max exact; add exact).
- Output form: exact uint64 (about 10 KB). Defined-in-MSL results are `documented` (exact assertion); undefined-by-C (division by zero, shift >= 64, float->int overflow) are `observed-hardware` and report-only unless the MSL spec defines them [not checked].
- Where: either (check `supportsFamily` for 64-bit atomics).

## 3. Cross-cutting: what the planner's idea does and does not give

- A Metal fixture is only the EXPECTED side. The actual target of lagfx is Vulkan on Adreno/Turnip, which no CI here has. CI can compare lavapipe against the fixture; Adreno comparison needs a lagfx device test run on Android (the existing `tools/render-replay`, bundle replay and the planned device scripts) and the user's run. So a fixture can prove "lavapipe path equals Metal", and later "Adreno path equals Metal", never the latter from CI.
- Metal tests the questions "what does Metal do for input X". They do not tell what the guest sends (descriptors, view tags, stride arrays) or why a guest frame looks wrong; those remain captured-data questions.

## 4. What no Metal test can establish
1. The exact guest draw that produces the black L, its pipeline descriptor, load/store actions and bound textures: needs the guest capture (corner-artifact-analysis section 5). A Metal test can only supply the control "ideal composite result".
2. Behaviour on Adreno / Turnip drivers (only a lagfx device run).
3. Anything undefined or implementation-defined in the Metal docs (DontCare contents, out-of-range layer index, sub-pixel snapping and tie rules, NaN payloads, division by zero, aliased-resource contents): observations are `observed-hardware`/`undefined`, device-tagged, never normative.
4. Variation across Apple GPU generations and OS versions from one iPad: one data point per (device, OS) and the manifest says so; the guest macOS targets Apple-silicon GPUs but which generation is unknown.
5. AIR spelling and operand layouts of intrinsics (SIMD, imageblock, argument-buffer loads, atomics): `makeLibrary(source:)` on a device returns an opaque `MTLLibrary`; the compiled AIR is not given back [not checked beyond the API shape]. Spellings need either captured guest AIR (blocked per the repo) or a macOS toolchain that compiles our own MSL to AIR/metallib (see Q4: a clean-room and policy decision, not assumed allowed).
6. Whether the AIR the guest compiled used the same fast-math/precision flags as our test shaders.
7. Timing, race conditions, hang/DEVICE_LOST behaviour and memory-coherence of the guest-visible write-back.
8. What the Henge host (`pvg_metal.m`) does to commands before they reach Metal; the RefTest runs Metal directly.

## 5. Constraints (public API and independent observations)
- Public Metal API only (documented MTL* classes, MSL as published); observations of our own authored shaders on a device. No Apple private source or private framework use.
- Do not copy code or data from Reims-vGPU (LGPL), apple-silicon-anyos (GPL), Hamachi (GPL), iDroid, Simbox. Test MSL and Swift are written fresh for each test from the public documentation, with an MIT SPDX header, and without looking at those projects. The five stock `.metal.txt` copies keep their existing headers (see licence note in 1.2).
- macOS-captured AIR / metallib may not load on iPad (lagfx already carries a host workaround that relabels a macOS metallib as an iOS 17 library [from a doc: metallib-upstream-review-2026-12.md]); therefore the tests use MSL source compiled at run time on the device, as Stage 2 does.
- The captured guest textures/blobs are Apple-derived data from the user's guest; test inputs here are synthetic and analytic, not copies of captured guest content.
- Fixtures contain only outputs of our own shaders on our own inputs.
- Sideload path: the user installs the CI-built IPA (AltStore/SideStore/Sideloadly). Anything needing a Mac, Xcode, Metal frame capture, API validation layers or `xcrun metal` is a separate dependency listed under Q1 and Q4.

## 6. Priority order, size, and path to a permanent lagfx fixture

### 6.1 Order (smallest set that most reduces current uncertainty)
Rationale: the two live uncertainties are the black L / hairline (boundary, blend, rounding, sampling, DontCare) and "pixel-equivalence unverified" for blend, framebuffer fetch, sampling. All five tests below render or sample into 8x8 to 64x64 targets, reuse the Stage 2 harness idea (`draw` + `getBytes`), and need no new Apple frameworks.

| # | Test | Reduces which uncertainty | Est. size (Swift + MSL lines, outputs) | iPad/Mac |
|---|---|---|---|---|
| 1 | T1 blend + clear-value matrix (2.5, part of 2.14) + T2b ring replica (2.1) | blend / rounding / alpha as the L candidate; pixel equivalence of blending; the control for "ideal composite shows an L?" | about 330 Swift + 60 MSL; about 130 KB raw out | iPad |
| 2 | T3 sampling: formats A8/R8/RG8/R16F, border and clamp_to_zero, swizzle and views (2.3, 2.4) | the 51 known host-vs-definition differences; A8 swizzle; missing guest swizzle/view support | about 280 Swift + 70 MSL; about 40 KB | either |
| 3 | T4 load/store/clear/DontCare observation (2.14) | whether uncovered-pixel (DontCare) hypotheses are even possible on Apple hardware; clear conversions | about 180 Swift + 30 MSL; about 10 KB | iPad |
| 4 | T2a coverage: viewport/scissor, ties, sub-pixel sweep (2.6) | boundary behaviour left [unproven] (tie rule) | about 200 Swift + 30 MSL; about 6 KB | iPad |
| 5 | T5 framebuffer-fetch order (2.2) | pixel equivalence of the sub-draw split | about 150 Swift + 40 MSL; about 3 KB | iPad |
| 6 | T6 FP16 rounding + 64-bit integer ops (2.7, 2.15) | exact bit-level questions with cheap exact answers | about 200 Swift + 120 MSL; about 15 KB | either |
| 7 | T7 dynamic stride (2.8), T10 layer/viewport index (2.11) | feature gaps that are partial or untranslated | about 120 + 130 Swift; about 5 KB | iPad |
| 8 | T9 SIMD active lane (2.10), T8 tile/imageblock (2.9), T11 argument buffers (2.12), T12 heap aliasing (2.13) | semantics only; the repo says the blocker is the AIR spelling, so these do not unblock by themselves | 100-200 Swift each | either / iPad |

Tests 1 to 5 form the proposed first batch (section 8); 6 can ride along because it is small and exact; 7-8 later.

### 6.2 From one-off result to permanent lagfx fixture
Proposal (not implemented):
- Location in lagfx: `tests/fixtures/metal-ref/<test-id>/` with `manifest.json` + one binary file per case (`<case>.bin`, raw readback bytes, little-endian). Small cases may be `.hex`. Repo already stores binary fixtures (`*.air.bc`, `a2xghfc-*`) [read in source].
- Manifest fields: test id and version, case id, class (`documented` | `observed-hardware` | `undefined`), data layout (format, width, height, bytes per row, element type), tolerance (`exact`, `abs:<x>`, `ulp:<n>`, `lsb:<n>`), device name, OS version, GPU family flags, MSL sha256, compile options, input sha256, date, RefTest build id, determinism check (two runs identical: true/false), the lagfx doc section that asked the question.
- lagfx test: a new `tests/metal-ref-<id>-lavapipe.c` per area, which builds the equivalent Vulkan scenario with the real lagfx function under test (as `viewport-scissor-pixels-lavapipe.c` does), loads the fixture, and compares per the manifest class. SKIP (exit 77) when the fixture directory is absent, like the existing fixture-dependent tests.
- Tolerance policy: integer and bit operations, coverage masks, copy/clear/nearest-sample unorm outputs: EXACT. Float results: stated tolerance in the manifest (proposals only, to be fixed after the first data and recorded with the fixture: unorm8 blend/filter +-1 LSB; RGBA16F +-1 half ULP; float32 arithmetic +-2 ULP; linear filter weights absolute 1e-3). A fixture whose class is `undefined` or `observed-hardware` is report-only: the test prints the comparison and never fails the build.
- Provenance rule: a fixture is added to the repo only with its manifest, from a run the user has seen, in a commit that names the device and OS; the ledger records it as "Metal data from device X", not as a standard, until a repo document ties it to Metal documentation.
- Matching Adreno: the same manifests can drive a device-side lagfx replay later; until then the claim is limited to lavapipe.

## 7. Questions for the user (not assumed)
- Q1. Is any Mac available (Apple silicon or Intel)? It would allow `xcrun metal` AIR inspection, Xcode Metal API validation and GPU frame capture, and a zoomed look at a real macOS window/HUD corner; every test above except those is designed to run on the iPad alone.
- Q2. Which iPad (chip, iPadOS version) will run it? The manifest records it, and 64-bit atomics, viewport arrays, tile size depend on GPU family.
- Q3. Approve the stage 3 batch in section 8 (files and direction) before any code is written?
- Q4. May our own MSL be compiled with Apple's public toolchain on the CI macOS runner (`xcode-27` label [read in source]; tool availability [not checked]) and the resulting AIR text read to learn intrinsic spellings, given the clean-room posture? This is a policy decision, not assumed allowed.
- Q5. For the black L: is a Metal control (T2b) worth running before the Android swap-range capture of corner-artifact-analysis section 5, or only after it?

## 8. PROPOSAL (awaiting user approval): RefTest stage 3, first iPad test batch
Nothing below is implemented. It extends Stage 2 without changing existing files beyond the listed hooks.

New files under `ios/RefTest/App/` (all MIT, authored fresh):
- `Stage3/S3Harness.swift` (about 250 lines): device/OS/GPU-family info, explicit `MTLCompileOptions` (recorded), target creation for RGBA8/BGRA8/RGBA8_sRGB/RGB10A2/RGBA16F/R8/RG8/R32Uint, render-pass helper with load/store actions, readback to bytes for every format, SHA-256 (CryptoKit, a system framework: no library installs), manifest JSON writer, run-twice determinism check.
- `Stage3/S3Blend.swift` (about 330 lines) + `Shaders/s3_blend.metal.txt` (about 60 lines): T1 and T2b.
- `Stage3/S3Sample.swift` (about 280 lines) + `Shaders/s3_sample.metal.txt` (about 70 lines): T3 compute read/sample kernels.
- `Stage3/S3LoadStore.swift` (about 180 lines) + `Shaders/s3_fill.metal.txt` (about 30 lines): T4.
- `Stage3/S3Coverage.swift` (about 200 lines) + `Shaders/s3_cover.metal.txt` (about 30 lines): T2a.
- `Stage3/S3FbFetch.swift` (about 150 lines) + `Shaders/s3_fbf.metal.txt` (about 40 lines): T5.
- (optional, ride-along) `Stage3/S3Bits.swift` (about 200 lines) + `Shaders/s3_bits.metal.txt` (about 120 lines): T6.
- `docs/reftest-stage3.md` (about 40 lines): what each test answers and what it cannot.

Hook edits (small): `RunSession.swift` (+30 lines: stage 3 switch, results into `stage3/<id>/*.bin` and `stage3/manifest.json` inside the existing results ZIP), `HengeRefTestApp.swift` (+20 lines: a "Stage 3 reference batch" button next to the existing run button). `project.yml` and the workflow need no change: `App` is already a source path and `ios/RefTest/**` already triggers the CI build [read in source]; `*.metal.txt` resources are picked up as the existing ones are [read in source: `StockRun.source`; the resources-listing in project.yml was not examined in detail, [not checked]].

Totals: about 1,400 lines of Swift + MSL (about 1,200 without the optional T6), results ZIP under 300 KB raw, run time expected in seconds (not measured). The existing host test (`ios/RefTest/tests/run.sh`) covers only the C ZIP/bundle core; the new Swift/Metal code can only be verified by CI compile and by the user's device run, which will be stated plainly in the commit message (Swift and Metal behaviour unverified here, as for Stage 2).

Risks to state up front: the Swift code cannot be compiled on this Linux host (CI only); a mistake in the test harness would produce confident-looking but wrong "Metal" fixtures, so every fixture needs the two-run determinism check, a positive control (a result the documentation fixes exactly, e.g. clear to 0 and to 1) and a manifest naming the harness build; and the first data decides the tolerances, so section 6.2 numbers are placeholders.

## 9. Not done / not claimed
- No Apple GPU run; no Swift compile; no MSL compile; Metal API names, availability (iOS versions, GPU family requirements) and default compile options marked [not checked] above were not verified.
- No claim about the black L cause; the survey only states which Metal observation could and could not narrow it.
- No fixture was created; no lagfx or Henge source was changed.
