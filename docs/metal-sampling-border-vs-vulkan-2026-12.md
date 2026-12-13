# Metal sampling border behaviour per format: Apple A17 Pro observations vs Vulkan (lagfx), December 2026

Status: analysis and comparison tests only. No product code was changed. Nothing here is an Adreno, Mali or other-driver result.

Evidence labels: [Apple-1] one device, one OS (Apple A17 Pro GPU, iPad16,1, iPadOS 27.3, MSL 3.0, fast-math off), class `observed-hardware`, report-only
(`tests/fixtures/metal-ref/a17pro-ipados27.3/README.md`). [lavapipe] run on the host's llvmpipe/lavapipe through lagfx's own decoder.
[source-says] read from the code. [not checked] not verified in this session. [recalled] from memory of the Vulkan specification, not re-read.

## 1. Apple observations (a)

Test (reference test source, `S3Sample`): 4x4 texture, texel value `10*(3x+5y+1)`, normalised coordinates, 20 points (5 inside, 15 on/outside the edges and corners,
one of them half-way), nearest and linear, sampled by a compute kernel into float32. Address index: 0 clampToZero; 1/2/3 clampToBorderColor with transparentBlack / opaqueBlack / opaqueWhite.

First fully outside point (texel coords (-1.5, 1.5)), RGBA, nearest filter (the linear result at this point is the same, all four taps being outside):

| format | 0 clampToZero | 1 border transparentBlack | 2 border opaqueBlack | 3 border opaqueWhite |
|---|---|---|---|---|
| A8Unorm | 0 0 0 0 | 0 0 0 0 | 0 0 0 0 | 0 0 0 1 |
| R8Unorm | 0 0 0 1 | 0 0 0 1 | 0 0 0 1 | 1 0 0 1 |
| RG8Unorm | 0 0 0 1 | 0 0 0 1 | 0 0 0 1 | 1 1 0 1 |
| R16Float | 0 0 0 1 | 0 0 0 1 | 0 0 0 1 | 1 0 0 1 |
| RGBA8Unorm | 0 0 0 0 | 0 0 0 0 | 0 0 0 1 | 1 1 1 1 |

Readings that follow from the bytes (not from the CPU model):

* clampToZero and border transparentBlack are byte-identical in all 10 (format, filter) pairs [Apple-1]. So on this device clampToZero is "transparent black applied per existing component".
* For A8 / R8 / RG8 / R16Float, border opaqueBlack is byte-identical to transparentBlack/clampToZero too (identical file hashes for addr 0, 1, 2, nearest and linear); only opaqueWhite differs.
* Rule that reproduces every row [Apple-1, inferred from 5 formats, not documentation]: the border colour is applied to the channels the format stores; missing G and B are 0, a missing A is 1;
  for A8 (a single stored channel) R, G, B are 0 and A takes the border's red value (0 for transparent black and opaque black, 1 for opaque white). The A8 opaqueBlack row is the evidence for the last
  part: the colour's own alpha is 1, but Apple returns alpha 0, so the A8 channel gets the colour's R component, i.e. as if the border were taken in the stored (R) channel and then moved to alpha, the same
  as the (0,0,0,R) view swizzle lagfx uses. On alpha-less formats opaque black returns alpha 1 because alpha is missing, not because the colour's alpha was used.
* The CPU model of the reference test (its reading of the public documentation: alpha-less formats return alpha 1 for clampToZero, border colours returned as given) was wrong for 16 of the 40 outside cases
  (the mismatching cases in the manifest, all class observed-hardware). The model, not the device, was what failed.
* Inside points (10 cases, class documented) all match. The 5 inside points are compared again by the new test.

## 2. How lagfx maps address mode / border / format / swizzle (b) [source-says]

Two sampler paths feed Vulkan, both ending in the shared mapper `src/vulkan/sampler_map.c`.

Runtime sampler (serialized state word, payload tag 3):
* `src/protocol/arm64_sampler.c:23-` `lagfx_a64_sampler_decode_smap` extracts address S/T/R `(st>>8/12/16)&7` and border `(st>>20)&3` (line 44 `md.border = bc`). Field positions and widths are INFER
  (`src/protocol/arm64_sampler.h`; `docs/sampler-matrix.md` says the border field was 0 in every capture).
* `src/vulkan/sampler_map.c:50-63` `lagfx_smap_address`: 4 (clampToZero) -> `VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER` (flag cz), 5 (clampToBorderColor) -> CLAMP_TO_BORDER (flag cb).
* `sampler_map.c:45-48` `lagfx_smap_border`: 0 -> `VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK`, 1 -> `FLOAT_OPAQUE_BLACK`, 2 -> `FLOAT_OPAQUE_WHITE`.
* `sampler_map.c:104-` `lagfx_sampler_state_from_mtl`: lines 115-121 set the border colour only when an axis is clampToBorderColor (`any_bc`), otherwise transparent black (so clampToZero = transparent black);
  a mixed zero/border-colour sampler reports `LAGFX_SMAP_BORDER_COLOR_CONFLICT`; `sampler_map.c:100` and `src/vulkan/sampler_cache.c:98` canonicalise the colour to transparent black when no axis uses a border.
* Integer-format textures would need the `INT_*` colours; the mapper always emits `FLOAT_*` (`docs/sampler-matrix.md:28`).

Constexpr sampler (word named in the shader, e.g. 0x807bff0000088a00 used by the Shadow* shaders):
* `src/vulkan/sampler_cache.c:101-110` `lagfx_cxs_map_address`: 0 (clamp_to_zero) -> CLAMP_TO_BORDER, fidelity `LAGFX_CXS_APPROX`, comment "transparent-black border (alpha-less formats: INFER)"; 4 -> CLAMP_TO_BORDER, colour
  fixed to transparent black. `sampler_cache.c:175` builds the state; `src/protocol/arm64_exec_run.c:1126-1134` `cxs_sampler` creates the VkSampler (always normalised).

Format and view components (what decides which channels the border applies to):
* `src/vulkan/pixfmt.c:25` MTLPixelFormat 1 A8Unorm -> `VK_FORMAT_R8_UNORM` with `LAGFX_PIXF_SWIZZLE`. R8 / RG8 / R16Float map 1:1 to `R8_UNORM` / `R8G8_UNORM` / `R16_SFLOAT` (no swizzle).
* `src/protocol/arm64_resources.c:2836-2844` `mk_sampled_view`, `:2853-2865` `base_sample_view`, `:2924` `lagfx_a64_res_make_sub_view`: for `mtl_format == 1` (A8) the sampled view has
  `components = {ZERO, ZERO, ZERO, R}`; every other format uses identity components (`.components` left zero). Comment at 2856: "From Metal's documentation, not checked against a device."
* A different convention exists for glyph surfaces: `src/vulkan/iosurface.c:150-158` gives an R8 IOSurface image a broadcast view `{R,R,R,R}` and `src/handlers/compute/draw_resources.c:440-484`
  builds A8 glyph atlases as `R8_UNORM` with an "rrrr view". These two paths do not use the A8 (0,0,0,R) swizzle, so a border colour on them would give rrrr, not (0,0,0,a). [source-says; usage with a border mode not checked]
* `src/vulkan/pipeline.c:1324` (cursor sampler, clamp to edge + transparent black) is unrelated to Metal sampler words.

## 3. Comparison A: Apple vs lavapipe through lagfx (c)

Test: `tests/metal-ref-sampling-lavapipe.c` (ctest names in section 7). It builds the sampler with `lagfx_a64_sampler_decode_ex` from a state word (address 4 for clampToZero, 5 + colour field 0/1/2 for the borders),
creates a real VkImage per format (A8 = `R8_UNORM` + view swizzle (0,0,0,R) exactly as `arm64_resources.c` does, the other formats identity), and samples all 20 points with the existing hand-assembled compute shader
(`tests/corner-boundary-sample-vk.h`, `OpImageSampleExplicitLod` lod 0). Every one of the 5 formats x {nearest, linear} x 4 address modes = 40 outside cases (15 points each) and 10 inside cases (5 points each) is compared
against the committed Apple float32 files, tolerance = the manifest's (abs 1e-6 nearest-inside, 2e-3 otherwise). Host device: `llvmpipe (LLVM 20.1.2, 256 bits)`.

Result [lavapipe, Apple-1]: 650 sample points compared, 0 differ. 10/10 documented-class (inside) cases and 40/40 observed-hardware (outside) cases agree. First fully outside point:

| format | filter | address | VkBorderColor chosen by lagfx | Apple RGBA | lavapipe RGBA | same |
|---|---|---|---|---|---|---|
| A8 (R8+swz) | both | clampToZero / transparent / opaqueBlack | TRANSPARENT / TRANSPARENT / OPAQUE_BLACK | 0 0 0 0 | 0 0 0 0 | yes |
| A8 (R8+swz) | both | opaqueWhite | FLOAT_OPAQUE_WHITE | 0 0 0 1 | 0 0 0 1 | yes |
| R8 | both | clampToZero / transparent / opaqueBlack | TRANSPARENT / TRANSPARENT / OPAQUE_BLACK | 0 0 0 1 | 0 0 0 1 | yes |
| R8 | both | opaqueWhite | OPAQUE_WHITE | 1 0 0 1 | 1 0 0 1 | yes |
| RG8 | both | clampToZero / transparent / opaqueBlack | (as above) | 0 0 0 1 | 0 0 0 1 | yes |
| RG8 | both | opaqueWhite | OPAQUE_WHITE | 1 1 0 1 | 1 1 0 1 | yes |
| R16Float | both | clampToZero / transparent / opaqueBlack | (as above) | 0 0 0 1 | 0 0 0 1 | yes |
| R16Float | both | opaqueWhite | OPAQUE_WHITE | 1 0 0 1 | 1 0 0 1 | yes |
| RGBA8 | both | clampToZero / transparent | TRANSPARENT | 0 0 0 0 | 0 0 0 0 | yes |
| RGBA8 | both | opaqueBlack | OPAQUE_BLACK | 0 0 0 1 | 0 0 0 1 | yes |
| RGBA8 | both | opaqueWhite | OPAQUE_WHITE | 1 1 1 1 | 1 1 1 1 | yes |

Linear cases (taps blending texel and border, 50/50 on the edge, 25/75 at corners) also agree within 2e-3, including R16Float values up to 2.8.

Consequence for the earlier host test: `tests/corner-boundary-lavapipe.c` and `docs/corner-artifact-analysis-2026-12.md` section 6.2 reported 51 sample points where the host "differs from the Metal definition"
(transparentBlack on R8/RG8 returning alpha 1; opaqueBlack on an A8 view returning alpha 0). That comparison used the same documentation reading as the CPU model. Against the Apple data those 51 points
are NOT differences: Apple returns the same values as Vulkan. That test is unchanged and still reports them as differences from a documentation reading; read them as "documentation reading vs device".
(Its clampToZero rows and the RGBA8 rows were always in agreement.)

### Why this is not an Adreno result

* lavapipe (llvmpipe) is one software implementation. The Vulkan rule it follows: the sampler's `borderColor` is a 4-component value; for an image whose format lacks components, the sampled result takes the format's
  missing-component defaults (0 for G/B, 1 for A) [recalled; spec text on "texel replacement / conversion to RGBA" not re-read here]. A hardware driver may realise the border by writing a 4-component border
  colour into a table and applying the view swizzle afterwards, or by converting it into the format's own representation first. For a format without alpha, "transparent black has alpha 0" and "missing alpha is 1"
  conflict, and drivers are known to resolve it differently. This is exactly the case where Apple (alpha 1) and a driver could differ.
* The A8 cases are the swizzle-sensitive ones. Per the VK_EXT_border_color_swizzle reference page (https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_border_color_swizzle.html) the base
  specification left two cases undefined: a custom border colour sampler used with a non-identity image view swizzle, and an opaque-black border sampler used with a non-identity swizzle. lagfx's A8 view
  (0,0,0,R) is a non-identity swizzle, and opaqueBlack on A8 is the second case. On lavapipe it returned alpha 0 (matching Apple). On a driver without the extension the result is outside the specification,
  so Adreno / Mali may legitimately differ. VK_EXT_border_color_swizzle is advertised by Turnip (per the mesa-commit list entry "turnip: advertise VK_EXT_border_color_swizzle"); whether stock Qualcomm
  drivers on S23 / S26 / Y700 expose it is [not checked].

Classification of the agreement:
* Spec-defined (should be implementation-independent): all RGBA8 rows; inside points; nearest/linear weighting; clampToZero == transparent black as a sampler setup.
* Driver-dependent (agreement on lavapipe is not transferable): every alpha-less format with a border (R8/RG8/R16F alpha = 1 under transparent/opaqueBlack; opaqueWhite R/G channels with missing channels) and
  every A8 row that goes through a non-identity swizzle with a border (A8 transparent/opaqueBlack/opaqueWhite).

## 4. Minimal candidate product changes, NOT implemented (d)

None is justified by the lavapipe result: on the host, lagfx's existing mapping already reproduces all 650 Apple points. A change would only be motivated by a measured Adreno (or other) difference. If one is
measured, the smallest candidates, in increasing cost:

1. Nothing (measure first). The comparison test and a native probe (section 6) answer whether any change is needed.
2. A8 + border on a driver that returns a different alpha: keep the (0,0,0,R) view but also request `VK_EXT_border_color_swizzle` (`borderColorSwizzleFromImage`) when advertised, or create A8 images as
   R8 with the swizzle only on views used with CLAMP_TO_BORDER samplers. Both stay inside `arm64_resources.c` / the sampler cache; no shader change.
3. Alpha-less format with transparent border on a driver that returns alpha 0 instead of 1: pick the border colour per (sampler, format): since Apple's results for A8/R8/RG8/R16F make transparent- and
   opaque-black identical, a view-aware cache key (sampler state x format class) could substitute `OPAQUE_BLACK` for those formats. This needs the sampler cache key to include the paired image format,
   which today it does not (`sampler_cache.c:state_eq` has no format field; the VkSampler and the view are paired late at descriptor time, `docs/sampler-matrix.md` line 60).
4. Last resort: shader-side fix-up of the sampled value for missing channels (select alpha 1 / G,B 0 when the sampled coordinate is outside the image). That is a translator change in `src/air2spv`
   (the sampling instruction is emitted per shader, the format is only known at pipeline-bind time), so it also needs a per-format shader variant. Highest cost; not recommended without evidence.

If the AIR translator is involved: constexpr samplers are named in the shader and decoded at pipeline creation (`arm64_exec_run.c:1126`), so option 3 would also apply there; options 2 and 3 do not touch the translator.

## 5. What must be established first (e)

* Whether a real guest draw uses a texture of format A8 / R8 / RG8 / R16Float together with clampToZero or clampToBorderColor. [source-says, partial] The only clamp_to_zero sampler in the captured
  material is the constexpr word 0x807bff0000088a00 of the Shadow* fragment shaders (`docs/corner-artifact-analysis-2026-12.md` section 6.2); the captured shadow texture is BGRA8 (ref 140, 846x646), a format with
  alpha, where Apple, Vulkan and the Metal documentation agree. Four constexpr words were captured (`tests/vulkan-sampler-mapping-unit.c:123`): ...88a00 is clamp_to_zero (the Shadow* word); ...88000, ...80092 (the test labels ...80092 repeat) and ...80a49 (the test labels ...80049 clamp_to_edge) look like non-border address modes [inferred from the test's T2/T3 labels, not decoded again here]; only the first uses a
  border. Runtime samplers: the border field was 0 and address 0 in all six captured samplers (`docs/sampler-matrix.md` lines 74-82), i.e. no captured runtime sampler used clampToBorderColor at all.
* [not checked] whether any captured draw pairs an A8 glyph atlas (R8 + rrrr, or R8 + (0,0,0,R)) with a clamp_to_zero / border sampler; the dumps in this session were not re-scanned.
* [not checked] whether other captured shaders embed a clamp_to_zero constexpr sampler on alpha-less formats (the census lists three shaders with words ...0092 / ...0a49, which by the labels above are not border modes [inferred]).
* Without such a pair, the Apple finding is a correctness note for a path no capture reaches; it should not motivate product work.

## 6. How to run the same cases on Android (f) - design only

Existing pieces (nothing was built or run for this section):
* `tools/gpu-compat/gpucompat.c` is a standalone C program (own `main`, options `-d device -t ms -v`) with no lagfx code; Henge packages it as `libg7gpucompat.so` (system driver) and `libg7gpucompat_tu.so`
  (Turnip through libadrenotools) and launches it from `G7GpuCompat.java` with one child process (`runTool(nativeLibDir, vk, exeOverride, args, ...)`, `G7GpuCompat.java:59-64`), printing PASS/FAIL lines
  (`docs/g7-adreno7xx-compat.md` row "probe app (no lagfx)"). `tools/extmem-probe/extmem_probe.c` follows the same pattern but is deliberately NOT wired into the app (`docs/research/extmem-probe-packaging.md` in the Henge repo: CI step,
  OPTIONAL list of the native manifest check, a Java wrapper, launcher-source rules that allow exactly one ProcessBuilder). The pipeline-repro program is similarly packaged (Henge tests `G7PipeRepro*Test.java`).
* Smallest way to test sampling on S23 (stock Adreno 730, Vulkan 1.1), S26 (Adreno 840, stock and Turnip A8xx) and Y700: a tiny native program `tools/sampler-border-probe/sampler_border_probe.c`, no lagfx code, reusing the
  already assembled SPIR-V in `tests/corner-boundary-sample-vk.h` (SPIR-V 1.0, compute, no capabilities beyond Shader) and the case logic of `metal-ref-sampling-lavapipe.c`. It builds samplers directly
  (`CLAMP_TO_BORDER` + `FLOAT_TRANSPARENT/OPAQUE_BLACK/OPAQUE_WHITE`, the A8 view with (0,0,0,R) swizzle; a second run with `VK_EXT_border_color_swizzle` enabled when advertised) and prints one text line per case:
  `sbp: <format> <filter> <addr> pt<N> r g b a` as float hex, plus an `sbp-summary:` line with the device name, driverID, and whether `VK_EXT_border_color_swizzle` / `VK_EXT_custom_border_color` are present.
  Nothing needs to be linked to the Apple data on the device: the host compares the printed lines to the committed fixtures (a 15-line script, or the existing comparison code fed from a file), so the device program stays
  ~300 lines and has no fixture dependency.
* Launch without touching the APK: `adb push` the NDK build to `/data/local/tmp/` and run it, exactly as the extmem probe note describes; the output file is the evidence. To ship it in the app instead, follow
  the gpucompat pattern (CI link step, add to the OPTIONAL list, one more `runTool` call) - that is an app-side change in another repository and is out of scope here.
* Link-through-lagfx variant (to also test the real decoder): compile `src/protocol/arm64_sampler.c`, `src/vulkan/sampler_map.c`, `src/vulkan/sampler_cache.c` into the probe with two log stubs, as this session did for
  the host build. This answers "does lagfx's sampler setup give Apple's values on this driver", the direct variant answers "what does this driver do for this Vulkan state". Run both; a difference between them would be a lagfx bug.
* Expected output per device is to be read as: device value vs Apple value vs lavapipe value, three columns, with the driver identity. Unverified until run: no Android device result exists in this repository
  for this question (the S8/S23/S26 logs referenced by the compat docs predate this probe).

## 7. Ring cases: why 24 of 4096 half-float channel values are 2 ULP off (item 5, Henge repo read-only)

Source: `ios/RefTest/Core/rt_s3.c` `rt_s3_ring_expect` (lines 244-257), `rt_f16_from_double` (lines 49-57), fragment `s3r_fragment` (returns `t.sample(s, uv)`), blend ONE / ONE_MINUS_SRC_ALPHA, target
RGBA16Float cleared to half(21/255), texture 24x24 RGBA8 with (0,0,0,a). The four `ring-*-rgba16f` files have one identical hash, so one comparison covers all four.

Model: `a = alpha_byte/255` in double; `r = bgs*(1-a)` in double; one rounding of `r` to half at the end (`bgs` = half(21/255) as double). Alpha channel `a + (1-a)` is exactly 1.0.

Findings (recomputed independently from the manifest's rule and the Apple file):
* 264 of 4096 half values differ in bits from the model: 240 by 1 ULP (inside the manifest tolerance, 80 each in R, G, B) and 24 by 2 ULP. Alpha never differs.
* The 24 values are R, G, B at 8 pixels, (y,x) = (10,11) (10,20) (11,10) (11,21) (20,10) (20,21) (21,11) (21,20), all with texture alpha byte 213 (the anti-aliased corner of the rounded rectangle).
  Model 0x22f2, Apple 0x22f0: Apple is 2 ULP smaller, every time.
* Cause: operand rounding, not result rounding. Two variants of the model were tried against the Apple file:
  - source alpha rounded to half, then (1 - a) computed and rounded to half, then multiplied with the half destination and rounded to half: 0 differing values of 4096 (bit-exact).
  - source alpha rounded to half but (1 - a) kept in float32, single final rounding: 36 values differ by 1 ULP, none by 2. So the blend factor (1 - source alpha) is itself a half value, and that matters for alpha < 0.5.
  - float32 arithmetic with unrounded alpha, single final rounding: same 24 two-ULP differences as the original model.
  So the device behaves as if the fragment output (alpha) is quantised to the half render-target format before blending and the factor and the product are half precision. 213/255 = 0.83529 is not representable
  in half (spacing 2^-11 there), and 1 - a magnifies the quantisation error (1 - a = 0.1647, so the absolute quantisation error of a becomes a larger relative error), which at the products near 0.0136 amounts to 2 half ULP.
* "Rounding after vs before the blend": the model rounds once after an exact double blend; the device rounds the source value (and the factor) before the multiply. Rounding order of the result is not the cause. [Apple-1] One device;
  half-float blend precision is documented as unspecified, which is why the manifest already classed these `observed-hardware`.
* No Henge code was changed. A model that rounds the source alpha and the factor to half before the multiply would reproduce this device's file exactly, but that is a fit to one device and should stay class observed.

## 8. Tests and fixtures added

* `tests/fixtures/metal-ref/a17pro-ipados27.3/` (README.md + unmodified `stage3/`, 270 files, 412,506 bytes; `sha256sum -c stage3/hashes.txt` passes 266/266).
* `tests/metal-ref-sampling-lavapipe.c`, registered in `tests/meson.build`: `Apple A17 Pro reference vs lavapipe through lagfx (sampling, address modes, border colours per format; report-only for observed-hardware)`
  and two `... MUTATION 1/2 must fail` rows (A8 view without swizzle; border colour field forced to 0). Observed-hardware differences are reported; they fail the test only with `LAGFX_METALREF_STRICT=1`
  (the mutation rows set it implicitly). A documented-class (inside point) difference always fails. Result here: 1 pass, 2 expected-fail; the existing `corner boundary` test still passes (51 doc-reading differences reported as before).
* Not covered by this test and not claimed: texture views (swizzle, BGRA8, sRGB, 22 cases), `read()` cases, blend, clear, coverage, load/store, framebuffer fetch families in the same archive.
