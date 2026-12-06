# GPU feature matrix (by area) — implementation vs verification

One row per area; counts come from code or tests where a number is given, and "not inventoried" where nobody has counted yet. Implementation, host test and device
verification are separate columns: a CI success or a host test does not make a device row green. Lavapipe (CPU) results prove translation semantics, not Adreno/Turnip behaviour.

| Area | Implemented (code) | Host test | Adreno default driver | Turnip | Notes |
|---|---|---|---|---|---|
| Vertex formats | 51 of 53 public MTLVertexFormat values (1-42, 45-53); refused: 0, 43, 44 (invalid), 54 FloatRG11B10, 55 FloatRGB9E5 | table unit (all 51 + refusals), 11 formats rendered through lavapipe, mixed signed/unsigned shader rewrite + spirv-val | observed in device dumps: 3, 9, 27, 29; no confirmed correct-output run for the rest | none | integer attribute read by a float input: SCALED format if the device has it, else integer + OpConvertU/SToF in the vertex shader, else explicit refusal (x86 draw path has no shader to rewrite) |
| Vertex format support probe | 63 Vulkan formats probed per device (64-bit mask in lagfx_vk_state / descriptor / bundle / capture) | per-device mask tests, capture round trip, replay adoption | `vtxfmt[<device>]:` log line, never run on device | never run | replay adopts the replaying device's mask; `LAGFX_REPLAY_VTXFMT=original` keeps the captured one |
| Shader (AIR -> SPIR-V) | not inventoried | 276 host tests incl. GEP (typed + opaque pointers) | partial | partial | opaque-pointer struct buffer args fixed (0090563); real-capture before/after comparison not done (no captured AIR on the build host) |
| Render | not inventoried | pixel-hash tests (Dynamic and Legacy render pass) | Dynamic/Legacy comparison on framebuffer-fetch path missing | missing | |
| Texture / Sampler | not inventoried | format tables | partial | partial | |
| Compute | opcodes 200/202/203/204/206/208 with ASSUMED layouts | 7 ordering cases (lavapipe + sync validation) | never run with texture access | never run | gated by LAGFX_ARM64_EXEC + LAGFX_ARM64_COMPUTE (+ _TEX) |
| Blit | 300-303, 306, 319 | unit | no capture with 304/307/318/320/321 | | layouts of the unimplemented opcodes unknown: waiting for a capture, not guessed |
| Synchronization | barriers + exec serialization + write-back flags | lavapipe only | GPU -> guest CPU visibility unproven | | |
| Display / PVG | | | | | not part of this survey |
| Driver compatibility | | | S26 default driver partially working | Tab S8 / Y700 ordinary Turnip: broken output; S26 A8xx: DEVICE_LOST | giant shader -13 cause unknown |

Update this file together with the code that changes a row; keep the three verification columns separate.
