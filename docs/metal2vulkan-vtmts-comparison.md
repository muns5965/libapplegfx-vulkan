# metal2vulkan standalone CLI vs lagfx on the VTMTS kernel (SPIR-V level only)

Scope (user-approved, limited): public repository read for README / build docs / licence; isolated build of the standalone CLI; same-AIR conversion; SPIR-V analysis. NOT done: no code copied or ported, nothing linked, nothing in any APK, no implementation source read to change our code. Only the README, licence, the CLI help, the generated SPIR-V and the generated `--emit-meta` JSON were read.

- Repository: steelbrain/metal2vulkan, licence GPL-2.0-or-later OR LGPL-3.0-or-later.
- Commit chosen: `44bce65f9cdfee14d434065ddfd622a77eeaf33d` (2026-12-15, head of the default branch at clone time). Reason: newest commit, so the README's documented CLI matches the tree; no older commit was evaluated.
- Build: isolated copy (`git archive`) in /tmp, pinned nightly toolchain could NOT be installed (rust-lang host not allowed); built with stable 1.97 and `--ignore-rust-version` (tree declares 1.98), release, `-p metal2vulkan --features cli`, 3 min. The CLI works; the effect of the toolchain deviation on output is unknown.
- Input: the guest's own metallib `lib_001f7eb4d1e963ee` (14180 bytes, magic MTLB), function `VTMTSComputeFunction`, profile `gate-lavapipe-x86_64.json` shipped with the tool (a lavapipe description, NOT the S26 device).

## Result
Conversion succeeds (`PASS`, spirv-val vulkan1.2 and vulkan1.4 PASS; same with `lavapipe.json`). 655 disassembly lines against our 471.

Same as lagfx (observed in the SPIR-V): sampled image `OpTypeImage %float 2D 0 0 0 1 Unknown`; `OpImageSampleExplicitLod ... Lod 0`; `OpFConvert` to half; shuffle (1,2,0); three `OpDot`; `OpFConvert` to float; `PackUnorm4x8`; destination storage image `%uint 2D ... 2 Unknown`; `OpImageWrite` of a uint4. Meta: texture 0 `sampled_type Float`, texture 1 `sampled_type Uint` storage write.
=> The kernel arithmetic core is the same. At this level metal2vulkan does NOT treat the sampled image as uint for this kernel either.

Different from lagfx:
- Between the sample and the half conversion it applies a texel-format-dependent step (FMul, FSub, FClamp, FMul/FAdd, then an `OpSelect` on a runtime condition). So the converter expects a per-texture runtime format descriptor and corrects the sampled value by it. lagfx has nothing like it for fmt 53/541; lagfx picks the view format on the host instead.
- Before `OpImageWrite` it applies a format-derived mask via shifts and `UMin`, i.e. the written words are bounded by a runtime per-format bit width.
- Textures are indexed through descriptor arrays by identity resource ids (64k images/samplers), buffers via PhysicalStorageBuffer addresses; spec constants 0-7 (local size and workgroup size, `MultiRegion`, `DeepThreadgroup`), push constants 104 bytes. Float controls: SignedZeroInfNanPreserve, RoundingModeRTE. Precision notes reported: HalfTexelConversion, DeviceHalfDenormals, NativeNanEncoding etc.

## What this does and does not show
- Shows: a second independent translator emits the same sample->half->BT.601->pack core, with an extra runtime format correction on read and a bit-width bound on write. This supports "the VTMTS maths is not the suspect" and puts the weight on how the texel BYTES/FORMAT reach the sampler, which is exactly the fmt 53 / 541 question.
- Does NOT show: that it computes the right pixels. No execution was done: running the generated module needs the runtime's resource-id/descriptor set-up (a harness of our own) and the real stage inputs. No Apple comparison was made. Whether its runtime correction reproduces the P1 observation (R32Uint sampled as half = low 16 bits) is UNKNOWN; that can only be decided by running it.
- Nothing here changes the product. No dual-backend decision.
