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
* `lagfx_sampler_state_from_mtl` is the complete mapper; the serialized runtime-sampler path (`arm64_sampler.c`, used by arm64_exec_run/arm64_compute, its own state-word layout is INFER) and
  the constexpr path still use their own, narrower mappers (they already share the mirror-clamp capability and unnormalized rules; compare / border-conflict are reported only as
  `COMPARE_IGNORED` there). Routing them through `from_mtl` was not done to avoid touching the shared decode while the state-word layout is unverified.
* Format-dependent legality (linear filtering of the image format, integer border colours, depth-compare format support) is checked at image/sampler pairing time, not here.
* Real Adreno validation (mirror clamp extension, anisotropy limit, unnormalized sampler acceptance by the driver) not done: only llvmpipe.
