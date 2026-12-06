# MTLSamplerDescriptor -> Vulkan sampler matrix

Code: `src/vulkan/sampler_map.[ch]` (descriptor mapping + legalisation, pure/host-testable), `src/vulkan/sampler_cache.[ch]` (cache keyed on every field),
`src/protocol/arm64_sampler.c` (serialized runtime sampler decode, pre-existing, own mapping), `src/air2spv/constexpr_sampler.c` (shader-embedded samplers).
Tests: `tests/vulkan-sampler-matrix-unit.c` (every row below + `vkCreateSampler` of ~850 legalised states on a device, self-skips),
`vulkan-sampler-mapping-unit.c`, `vulkan-sampler-cache-unit.c`.

Status legend: **exact** = same sampling result; **degraded(flag)** = approximation, reported in the `LAGFX_SMAP_*` mask, counted (`lagfx_smap_count`) and logged
once per reason; **n/a** = no Vulkan state exists / not needed. "Host" = verified by host unit test (+ llvmpipe vkCreateSampler); "Device" = still needs a real Adreno run.
Capabilities are passed as `lagfx_sampler_caps_t {have_aniso, max_aniso, have_mirror_clamp}`.

| Metal field / value | Vulkan | Device requirement | Fallback when missing | Status |
|---|---|---|---|---|
| minFilter nearest / linear | minFilter NEAREST / LINEAR | none | - | exact, host |
| magFilter nearest / linear | magFilter NEAREST / LINEAR | none | - | exact, host |
| min/mag value >= 2 (not public Metal) | LINEAR | none | LINEAR, `ENUM_OUT_OF_RANGE` | degraded, host |
| mipFilter NotMipmapped | mipmapMode NEAREST, minLod 0, maxLod 0.25 (level 0 only; 0.25 keeps the minification filter selectable); lodMin/MaxClamp ignored | none | - | exact, host |
| mipFilter Nearest | mipmapMode NEAREST | none | - | exact, host |
| mipFilter Linear | mipmapMode LINEAR | none | - | exact, host |
| mipFilter value 3 | NEAREST + level-0 range | none | `ENUM_OUT_OF_RANGE` | degraded, host |
| addressMode ClampToEdge | CLAMP_TO_EDGE | none | - | exact, host (s/t/r) |
| addressMode MirrorClampToEdge | MIRROR_CLAMP_TO_EDGE | `samplerMirrorClampToEdge` (Vulkan 1.2) or `VK_KHR_sampler_mirror_clamp_to_edge` (enabled in instance.c) | MIRRORED_REPEAT, `MIRROR_CLAMP_AS_MIRROR_REPEAT` | exact with ext / degraded without, host |
| addressMode Repeat | REPEAT | none | - | exact, host |
| addressMode MirrorRepeat | MIRRORED_REPEAT | none | - | exact, host |
| addressMode ClampToZero | CLAMP_TO_BORDER + FLOAT_TRANSPARENT_BLACK | none | Metal returns opaque zero (0,0,0,1) for alpha-less formats; not reproducible with a fixed colour. `CLAMP_ZERO_AS_BORDER` | degraded, host |
| addressMode ClampToBorderColor | CLAMP_TO_BORDER + borderColor | none | - | exact, host |
| addressMode value >= 6 | CLAMP_TO_EDGE | none | `ENUM_OUT_OF_RANGE` | degraded, host |
| borderColor TransparentBlack / OpaqueBlack / OpaqueWhite | FLOAT_TRANSPARENT_BLACK / FLOAT_OPAQUE_BLACK / FLOAT_OPAQUE_WHITE | none. Metal has only these 3 colours, so `VK_EXT_custom_border_color` is NOT needed. Integer-format textures need the INT_* variants (format-level, not in this table) | - | exact, host |
| borderColor irrelevant (no axis uses a border) | canonicalised to transparent black so cache keys collapse | none | - | exact, host |
| ClampToZero on one axis + opaque border colour on another | one Vulkan border colour per sampler: descriptor colour wins | none | `BORDER_COLOR_CONFLICT` | degraded, host |
| borderColor value 3 | transparent black | none | `ENUM_OUT_OF_RANGE` | degraded, host |
| lodMinClamp / lodMaxClamp | minLod / maxLod; FLT_MAX default -> VK_LOD_CLAMP_NONE (canonical for the key) | none | NaN / negative / inverted ranges repaired: `LOD_FIXED` | exact, host |
| lodAverage | none | - | ignored, `LOD_AVERAGE_IGNORED` | degraded, host |
| lodBias (descriptor) | none in MTLSamplerDescriptor (bias is a shader-side `bias()` option -> OpImage*Sample Bias; mipLodBias stays 0) | - | - | n/a |
| maxAnisotropy 1 | anisotropyEnable off | none | - | exact, host |
| maxAnisotropy 2..16 | anisotropyEnable, maxAnisotropy | `samplerAnisotropy` feature, `limits.maxSamplerAnisotropy` | above the limit: clamped (`ANISO_CLAMPED`); no feature: 1.0 (`ANISO_DROPPED`) | exact / degraded, host |
| maxAnisotropy > 16 or 0 | clamped to 16 / treated as 1 | - | `ANISO_CLAMPED` for > 16 | host |
| compareFunction Never | compareEnable off | none | - | exact, host |
| compareFunction Less..Always (7 values) | compareEnable + compareOp (same numbering as MTLCompareFunction) | the consuming shader must use depth-compare sampling (`allow_compare`); format must support SAMPLED_IMAGE_DEPTH_COMPARISON-style filtering | not enabled for plain-sample consumers: `COMPARE_DROPPED` (a compare sampler used by a plain sample is invalid Vulkan) | exact when allowed / degraded otherwise, host |
| compareFunction value >= 8 | disabled | - | `ENUM_OUT_OF_RANGE` | degraded, host |
| normalizedCoordinates = true | unnormalizedCoordinates off | none | - | exact, host |
| normalizedCoordinates = false | unnormalizedCoordinates on, with the Vulkan rules below | none (core) | see next rows | exact if legal, else degraded, host |
| ... unnormalized: min != mag filter | filters must be equal; minification filter kept | - | `UNNORM_ADJUSTED` | degraded, host |
| ... unnormalized: mipmapped / lod clamps | mipmapMode NEAREST, minLod = maxLod = 0 | - | `UNNORM_ADJUSTED` | degraded, host |
| ... unnormalized: anisotropy > 1 | off | - | `UNNORM_ADJUSTED` | degraded, host |
| ... unnormalized: compare | off | - | `UNNORM_ADJUSTED` | degraded, host |
| ... unnormalized: Repeat / MirrorRepeat / MirrorClampToEdge on S/T | CLAMP_TO_EDGE (only edge / border exist; W follows U) | - | `UNNORM_ADDR_FORCED` | degraded, host |
| supportArgumentBuffers | none (descriptors are bound through sets; an argument-buffer sampler is just another VkSampler) | - | - | n/a (not a degradation, host-verified identical state) |

## Cache key
`lagfx_sampler_state_t` fields: mag, min, mip mode, addr u/v/w, lodMin, lodMax, anisotropy, compareEnable, compareOp, border, unnormalized. `state_eq` compares all of them.
With `lagfx_sampler_cache_set_caps` each state is legalised for the device **before** keying, so a legalised-equal pair shares one VkSampler. Canonical forms: lodMax >= 1000
-> NONE, anisotropy < 1 -> 1, compareOp -> NEVER when disabled, border -> transparent black when no axis uses a border.

## Not wired / limits
* The serialized runtime-sampler path (`arm64_sampler.c`) now maps through `lagfx_sampler_state_from_mtl` (see "ARM64 wiring"). The constexpr path still builds its state with
  `lagfx_sampler_state_from_constexpr_norm`; its cache is legalised only where `lagfx_sampler_cache_init_caps` is used (NOT yet at the three executed call sites: pipeline.c
  `pipeline_init`, arm64_exec_run.c `cxs_sampler`, arm64_compute.c bind loop still call plain `lagfx_sampler_cache_init`; replacing each by `_init_caps(cache, device, have_sampler_anisotropy,
  phys_props.limits.maxSamplerAnisotropy, have_sampler_mirror_clamp)` is a one-line change outside the sampler files).
* Format-dependent legality (linear filtering of the image format, integer border colours, depth-compare format support) is checked at image/sampler pairing time, not here.
* Real Adreno validation (mirror clamp extension, anisotropy limit, unnormalized sampler acceptance by the driver) not done: only llvmpipe.

## ARM64 wiring (runtime sampler objects: arm64_sampler.c -> from_mtl + legalize)

`lagfx_a64_sampler_decode_ex` (used by `arm64_exec_run` `make_sampler` and `arm64_compute` `table_sampler`) extracts the fields of the guest's 32-bit state word (+ two f32 LOD clamps) exactly as
before, fills a `lagfx_mtl_sampler_desc_t`, and calls `lagfx_sampler_state_from_mtl(allow_compare = false)` (which legalises). The `VkSamplerCreateInfo` is built from the legalised state. The degraded
mask is process-wide counted (`lagfx_smap_count`) and returned by `lagfx_a64_sampler_decode_smap`. The old return flags (`LAGFX_A64_SAMP_*`) and every create-info field are unchanged
(tests/arm64-sampler-wiring-unit.c: the pre-change decoder is the oracle).

### Evidence for the state word
The ONLY real runtime-sampler evidence is the six words captured from our own device dump: `0x84000000` x3, `0x84000005`, `0x04000000`, `0x04000005` (arm64_sampler.h, tests/arm64-draw-decode-unit.c).
There is no `tests/fixtures/bundles` directory in this tree and `../mos-docs` / `../mos` are not reachable here, so no further evidence was available.
What those six words establish: bit 31 toggles and the two words without it behave as unnormalized samplers on the device (CONFIRMED by behaviour); bits 0 and 2 occur together (both set or both
clear); bit 26 is set in all six; every other bit is 0 in all six. Everything else is a position/width taken from public enum ranges and from Henge's decoder (INFER).

| field (state word) | position | status | evidence / needed |
|---|---|---|---|
| normalized coordinates | [31] set = normalized | CONFIRMED (behaviour: 0x04.. words are unnormalized on device) | - |
| min / mag filter | [1:0] / [3:2] | value 0 / "1 on both" CONFIRMED only for the equal-pair words; which bit is min vs mag, the 2-bit width and 2 / 3 meanings INFER | a capture with min != mag (e.g. `0x84000001` / `0x84000004`) |
| address mode S / T / R | [10:8] / [14:12] / [18:16] | value 0 (clamp to edge) CONFIRMED (all six); positions, 3-bit width and values 1..7 INFER | captures with repeat / mirror / clamp-to-border / clamp-to-zero samplers; one with bit 11 / 15 / 19 set to settle 3 vs 4 bits |
| border colour | [21:20] | INFER (always 0 in captures; only meaningful with address 5) | a clamp-to-border sampler with each of the 3 colours |
| mip filter | [25:24] | value 0 CONFIRMED (all six); 1 / 2 / 3 INFER | captures with nearest / linear mip filter |
| max anisotropy | [30:26] | value 1 (only bit 26) CONFIRMED consistent; width 5 bits and encoding "verbatim 1..16" INFER | a sampler with maxAnisotropy 4 / 16 |
| lodAverage | [4] | INFER (always 0) | a lodAverage=YES sampler |
| compare function | [7:5] | INFER (always 0 = never) | a compare sampler (MTLCompareFunction other than never) |
| LOD min / max clamp | payload +20 / +24 (f32) | INFER (offset, and that they are f32; captured values 0 / FLT_MAX are the Metal defaults) | a sampler with explicit lodMinClamp / lodMaxClamp |
| payload size / flags byte | 36 bytes seen; flags byte +16 | size CONFIRMED (36 in all six); flags byte INFER | - |

Decision: the extraction of every INFER field is NOT changed (no guessing). Routing through the shared mapper changes what happens with the extracted values only by reporting them (counters) and legalising
them for the device. Compare sampling is NOT enabled: the compare bits are INFER, and the translator emits no depth-compare sampling for runtime samplers (a compare sampler used by a plain sample is
invalid Vulkan); a non-zero compare field is reported as `COMPARE_DROPPED` (a possible false positive while the field is INFER).

### Exact / degraded / not wired per field (executed runtime-sampler path)

| field | exact | degraded (reason) | not wired (why) |
|---|---|---|---|
| min / mag filter 0 / 1 | yes | - | - |
| min / mag filter 2 / 3 | - | LINEAR, `ENUM_OUT_OF_RANGE` (+ legacy `FILTER_UNKNOWN`, cubic opt-in flags) | real bicubic sampling (LAGFX_CUBIC opt-in only) |
| mip filter 0 / 1 / 2 | yes (0 -> level 0 only, maxLod 0.25) | - | - |
| mip filter 3 | - | nearest-with-LOD as before, `ENUM_OUT_OF_RANGE` (+ `MIP_UNKNOWN`) | - |
| address 0 / 2 / 3 / 5 | yes | - | - |
| address 1 (mirror clamp) | yes with samplerMirrorClampToEdge | MIRRORED_REPEAT without it, `MIRROR_CLAMP_AS_MIRROR_REPEAT` | - |
| address 4 (clamp to zero) | - | CLAMP_TO_BORDER transparent black, `CLAMP_ZERO_AS_BORDER` (newly reported) | opaque-zero for alpha-less formats (not reproducible) |
| address 6 / 7 | - | CLAMP_TO_EDGE, `ENUM_OUT_OF_RANGE` (+ `ADDR_UNKNOWN`) | - |
| border colour 0..2 | yes (only used when an axis is clamp-to-border) | colour 3 -> transparent, `ENUM_OUT_OF_RANGE` (newly reported) | - |
| border: zero on one axis + opaque colour on another | - | descriptor colour wins, `BORDER_COLOR_CONFLICT` (newly reported) | per-axis border colours (Vulkan has one) |
| LOD min / max clamps | yes (FLT_MAX -> VK_LOD_CLAMP_NONE) | NaN / negative / inverted ranges repaired to the OLD defaults (0, 32 for inverted), `LOD_FIXED` (newly reported) | - |
| lodAverage | - | ignored, `LOD_AVERAGE_IGNORED` (newly counted; legacy `LODAVG_IGNORED`) | no Vulkan equivalent |
| max anisotropy 1 | yes | - | - |
| max anisotropy 2..16 | yes (feature on, <= limit) | above the device limit: clamped, `ANISO_CLAMPED`; no feature: off, `ANISO_DROPPED` (both newly counted) | - |
| max anisotropy field > 16 | - | clamped to 16 (Metal range is 1..16; old code used min(field, device limit), differs only on devices with limit > 16) | - |
| compare function | - | never enabled, `COMPARE_DROPPED` (+ legacy `COMPARE_IGNORED`) | field position INFER + no depth-compare sampling emitted: needs a captured compare sampler AND a compare-sampling translator |
| normalized coordinates = false | yes when legal | filters equalised, mips / aniso removed, `UNNORM_ADJUSTED`; repeat / mirror on S/T -> edge, `UNNORM_ADDR_FORCED` (newly counted) | formally Vulkan requires explicit-LOD instructions (unchanged caveat) |

### Behaviour changes versus the previous decoder (documented canonicalisations, the only differences found by the 400k-word sweep)
* D1: border colour no axis uses is transparent black (cache-key canonical form) - e.g. an unnormalized sampler whose border axis was forced to clamp-to-edge. No sampling difference.
* D2: anisotropy field > 16 is clamped to 16 on devices whose limit exceeds 16.
* D3: after clamping lodMax to VK_LOD_CLAMP_NONE, a lodMin above it gave minLod > maxLod (invalid Vulkan); maxLod = minLod now.
* New process-wide counters / one-time log lines (`lagfx_smap_*`) for every degraded reason above.
