# Blit synchronisation matrix and GPU -> guest-CPU visibility

Code: `src/translate/blit_ops.{h,c}` (planner `lagfx_sync_*`, recorders `lagfx_blit_*`), `src/protocol/arm64_blit_glue.{h,c}` (the ARM64 dispatcher's connection to both, section 4). Tests: `tests/blit-sync-order-unit.c` (asserts every mask below, no device), `tests/blit-ops-unit.c` (lavapipe + validation layer), `tests/arm64-blit-glue-equiv-unit.c` (old dispatcher logic vs the recorders, bytes compared), `tests/blit-sync-planner-unit.c` (conservative vs planner mode, synchronization validation). Status: **host-verified only**; nothing here is device-verified (no Adreno run). The ARM64 executor keeps its conservative `barrier()` (ALL_COMMANDS memory write -> memory read|write) after every executed blit by DEFAULT and keeps every image in `GENERAL`; `LAGFX_SYNC_PLANNER=1` replaces only the barriers between the commands of one Blit segment (section 4). The default must not be flipped before a device run.

## 1. Domains and the access sets the planner uses

| domain | stages | write accesses | read accesses |
|---|---|---|---|
| RENDER | COLOR_ATTACHMENT_OUTPUT, EARLY/LATE_FRAGMENT_TESTS, VERTEX_SHADER, FRAGMENT_SHADER (writes) ; + DRAW_INDIRECT, VERTEX_INPUT (reads) | COLOR_ATTACHMENT_WRITE, DEPTH_STENCIL_ATTACHMENT_WRITE, SHADER_WRITE | INDIRECT_COMMAND_READ, INDEX_READ, VERTEX_ATTRIBUTE_READ, UNIFORM_READ, SHADER_READ, COLOR_ATTACHMENT_READ, DEPTH_STENCIL_ATTACHMENT_READ, INPUT_ATTACHMENT_READ |
| COMPUTE | COMPUTE_SHADER, DRAW_INDIRECT (indirect dispatch arguments) | SHADER_WRITE | SHADER_READ, UNIFORM_READ, INDIRECT_COMMAND_READ |
| BLIT | TRANSFER (copy, fill, blit, resolve, clear) | TRANSFER_WRITE | TRANSFER_READ |
| HOST | HOST | HOST_WRITE | HOST_READ |

## 2. Transition table (what `lagfx_sync_enter` emits; asserted in `blit-sync-order-unit`)

Rule: src stage = every stage of the previous group; src access = the previous group's WRITE accesses, or 0 if it only read (write-after-read needs an execution dependency only); dst stage / access = every stage / read|write access of the next group. A barrier is emitted for same-domain neighbours too (the planner is per stream, not per resource: blit->blit copy-then-copy of one resource, compute->compute serial dispatches, render->render when a pass samples the previous attachment). The first group has no barrier. Toward HOST the destination access is HOST_READ only.

| from -> to | srcStageMask | srcAccessMask | dstStageMask | dstAccessMask |
|---|---|---|---|---|
| (none) -> any | no barrier (an image's first use: layout-only barrier from TOP_OF_PIPE, src access 0) | | | |
| RENDER -> BLIT | COLOR_ATTACHMENT_OUTPUT, EARLY/LATE_FRAGMENT_TESTS, VERTEX_SHADER, FRAGMENT_SHADER, DRAW_INDIRECT, VERTEX_INPUT | COLOR_ATTACHMENT_WRITE, DEPTH_STENCIL_ATTACHMENT_WRITE, SHADER_WRITE | TRANSFER | TRANSFER_READ, TRANSFER_WRITE |
| BLIT -> COMPUTE | TRANSFER | TRANSFER_WRITE | COMPUTE_SHADER, DRAW_INDIRECT | SHADER_READ, UNIFORM_READ, INDIRECT_COMMAND_READ, SHADER_WRITE |
| COMPUTE -> RENDER | COMPUTE_SHADER, DRAW_INDIRECT | SHADER_WRITE | all RENDER stages (incl. VERTEX_INPUT, DRAW_INDIRECT) | all RENDER read + write accesses (incl. VERTEX_ATTRIBUTE_READ, INDEX_READ, INDIRECT_COMMAND_READ, COLOR_ATTACHMENT_READ) |
| RENDER -> COMPUTE | all RENDER stages | RENDER writes | COMPUTE_SHADER, DRAW_INDIRECT | COMPUTE reads + SHADER_WRITE |
| COMPUTE -> BLIT | COMPUTE_SHADER, DRAW_INDIRECT | SHADER_WRITE | TRANSFER | TRANSFER_READ, TRANSFER_WRITE |
| BLIT -> RENDER | TRANSFER | TRANSFER_WRITE | all RENDER stages | all RENDER read + write accesses |
| X -> X (same domain) | that domain's stages | its write accesses | its stages | its read + write accesses |
| any -> HOST | the previous group's stages | its write accesses | HOST | HOST_READ |
| read-only group -> any | its stages | **0** | next group's stages | next group's accesses |

Layouts (callers that use optimal layouts; `lagfx_sync_layout_for`): colour attachment -> COLOR_ATTACHMENT_OPTIMAL, depth/stencil attachment -> DEPTH_STENCIL_ATTACHMENT_OPTIMAL, sampled -> SHADER_READ_ONLY_OPTIMAL, storage image and host read -> GENERAL, transfer source / destination -> TRANSFER_SRC / TRANSFER_DST_OPTIMAL. `lagfx_sync_enter_image` puts the layout change into the same vkCmdPipelineBarrier as the dependency. The ARM64 executor's policy is `GENERAL` for everything (all recorders accept GENERAL as a transfer layout), so it needs no layout transitions.

Operation-level rules:
- generateMipmaps (`lagfx_mipgen_record`, 2D and 3D): level 0 -> TRANSFER_SRC, 1.. -> TRANSFER_DST (ALL_COMMANDS -> TRANSFER), per level a TRANSFER_WRITE -> TRANSFER_READ barrier on the level just written, then every level back to the entry layout with memory read|write (TRANSFER -> ALL_COMMANDS). Entry layout must not be UNDEFINED.
- resolve (`lagfx_blit_resolve_image`): a BLIT-domain write of the destination; the multisampled source must have been finished by RENDER (RENDER -> BLIT table row).
- synchronizeResource / synchronizeTexture (`lagfx_blit_synchronize`): ALL_COMMANDS / MEMORY_WRITE -> HOST / HOST_READ. For a texture the image -> buffer copy the host reads must already be recorded by the caller (an image is not host readable).
- optimizeContentsForGPU/CPUAccess (`lagfx_blit_optimize_contents`): **documented no-op**. It is a hint about Apple's compression / tiling; here every image is a plain Vulkan image in GENERAL, so there is no state to change and a transition would only stall.
- blit fence update / wait (tags 316/317): covered by the structure (one command buffer per exec, in-order, barrier between groups), see `docs/blit-coverage.md`.

## 3. GPU -> guest-CPU visibility rule (and the reverse)

Assumptions: guest-visible buffers are host-visible mappings. Memory types may or may not be HOST_COHERENT (`VkPhysicalDeviceLimits::nonCoherentAtomSize` applies if not).

GPU -> guest CPU (a buffer the guest reads after the work):
1. The last GPU write must be made available to the host domain INSIDE the command buffer: a barrier whose dstStage is HOST and dstAccess HOST_READ (source = the writing stage and access: TRANSFER / TRANSFER_WRITE for copies and fills, COMPUTE_SHADER / SHADER_WRITE for kernels). `lagfx_sync_enter(.., LAGFX_DOM_HOST, ..)` or `lagfx_blit_synchronize` records it. A fence wait alone is an execution dependency only.
2. Submit, then wait on the fence (or queue idle).
3. If the memory is NOT host-coherent: `vkInvalidateMappedMemoryRanges` over the range AFTER the wait and BEFORE the host reads (`lagfx_blit_invalidate_for_host`; range rounded OUT to `nonCoherentAtomSize`, end clamped to VK_WHOLE_SIZE at the allocation end: `lagfx_blit_mapped_range`). Coherent memory: no call.
4. Images are never read by the host directly: copy the image to a host-visible buffer first (blit domain, TRANSFER_READ), then 1-3 on that buffer. The ARM64 executor's `host_barrier()` is step 1 for transfer writes.

Guest CPU -> GPU (guest wrote memory the GPU reads):
1. Non-coherent memory: `vkFlushMappedMemoryRanges` over the range BEFORE the submit (`lagfx_blit_flush_from_host`).
2. vkQueueSubmit makes host writes made before it visible to the submitted work (spec: host writes before submission are visible to the device with no barrier); a HOST -> X barrier is only needed when the host writes AFTER a submit that is still running, which the executor does not do (one exec in flight).
3. Writes through a second mapping of the same pages (guest pages aliased by mremap) are covered by 1-2 as long as the aliasing is one allocation; a different allocation needs the guest-side memory-model argument in `docs/memory-coherence-audit.md`.

Not covered / not verified: behaviour on Adreno (turnip), non-coherent memory types (lavapipe exposes coherent host memory only, so steps 3 and the flush path are tested as the range computation plus the coherent no-op), cross-queue ownership transfer (a single graphics queue is used).

## 4. What the ARM64 executed path uses (wired / not wired)

### 4.1 Recorders (always on, no switch)
`lagfx_a64_blit_op` (src/protocol/arm64_resources.c) validates and records tags 300 / 301 / 302 / 303 / 306 / 319 through `arm64_blit_glue.c` -> `blit_ops.c`:

| tag | operation | recorder | what is new vs the old dispatcher code |
|---|---|---|---|
| 300 / 302 | buffer <-> texture | `lagfx_blit_plan_buffer_image` (validation + `VkBufferImageCopy`), recorded by the glue | block sizes of compressed formats (BC / ETC2 / EAC / ASTC) by format, not `bpp`; single-aspect depth / stencil textures (D16, D32, S8) when the mirror image has the transfer usage (300 only: the mirror gives depth images TRANSFER_DST, not TRANSFER_SRC, so 302 stays refused); a row / image pitch >= 2^31 bytes is refused (the old code recorded it, which is invalid Vulkan: VUID `bufferRowLength-09108`, found by the equivalence test) |
| 303 | texture -> texture | `lagfx_blit_plan_image` | copy-compatible format pairs (same texel size, e.g. UNORM <-> SRGB) in place of "formats equal"; overlap decided by image handle |
| 301 | buffer -> buffer | `lagfx_blit_copy_buffer` | none (same checks) |
| 306 / 319 | fill (byte / 32-bit pattern) | `lagfx_blit_fill_buffer` for the 4-aligned middle, `lagfx_blit_copy_buffer` from the 8-byte staging buffer for head / tail | none (same split) |

Everything the old code accepted stays accepted with the same recorded commands, except the pitch >= 2^31 case above; everything it refused stays refused with the same refusal class (`rej_why[...]` counters unchanged on the existing exec tests). Combined depth/stencil formats stay refused: which aspect a copy means rides in the wire's `options` word, whose encoding is unverified.

**Not wired (unchanged):** 304 / 307 / 318 / 320 / 321 (record layouts unknown, need captures), 305 / 312 / 313 (indirect command buffers). 308-311 (optimize) and 314 / 315 (synchronize) stay counted no-ops: `lagfx_blit_optimize_contents` is a documented no-op as well (same effect), but 314 / 315 are NOT replaced by `lagfx_blit_synchronize` because the executed path already provides the GPU -> host visibility (`host_barrier` after every image -> guest-buffer copy plus the exec's write-back flags) and `lagfx_blit_synchronize` would add an ALL_COMMANDS -> HOST barrier whose effect on a managed resource nobody has captured; 316 / 317 / 322 / 323 stay no-ops (covered by the one in-order command buffer; compressed textures are not mirrored).

### 4.2 `LAGFX_SYNC_PLANNER` (default off = the old behaviour, byte for byte)
| | off (default) | `LAGFX_SYNC_PLANNER=1` |
|---|---|---|
| after each executed blit command | ALL_COMMANDS / MEMORY_WRITE -> ALL_COMMANDS / MEMORY_READ\|WRITE | none while the command is *tracked* inside a Blit segment |
| between two commands of a segment | (the barrier above) | a planned TRANSFER / TRANSFER_WRITE -> TRANSFER / TRANSFER_READ\|WRITE barrier (`lagfx_sync_plan(BLIT, wrote, BLIT)`) only if the command's source / destination VkBuffer / VkImage handles hit a RAW / WAW / WAR hazard against an earlier command of the segment since the last barrier |
| end of the segment | (nothing extra) | one TRANSFER_WRITE -> ALL_COMMANDS MEMORY_READ\|WRITE barrier (the consumers after the segment are not known there) |
| everything else (uploads, render, compute, linear-texture pull / push, host barriers) | unchanged | unchanged and still conservative |

Fail-safe rules: a command that did not announce its accesses (`lagfx_a64g_bsync_pre`), a command outside a segment, and a full tracker (32 handles) fall back to the old ALL_COMMANDS barrier (counted as `barrier_all`). Handle granularity: two commands on the same VkImage / VkBuffer always count as a hazard even if their regions are disjoint. Reasoning for why the first command of a segment needs no entry barrier: the old code has none either; it relies on every earlier group ending in its own barrier, and the planner mode leaves those untouched.

Counters (`lagfx_a64g_sync_stats_get`, and one `g7-blit-sync:` line in the diag summary): `commands`, `barrier_all` (old-style barriers emitted), `barrier_planned`, `barrier_exit`, `elided` (per-command barriers the old path would have emitted that the planner folded), `segments`. Example from the 7-command stream of the test: old mode 7 barriers, planner mode 2 hazard + 1 exit.

**Host verification (done):** `blit-sync-planner-unit` records the same render (clear) -> compute (storage image read, SSBO write) -> blit (7 commands: S1 -> D1 buffer copy, pattern fill, RAW+WAW copy, image -> buffer, RAW copy, unaligned byte fill, copy) -> host stream in both modes on lavapipe with the validation layer and its synchronization validation: bytes identical in both modes and equal to a CPU model, zero validation errors; a negative control (copy of a just-filled buffer, no barrier) is flagged by the layer, a mutation of the planner (hazard detection disabled) is flagged too; 150 seeded random copy / fill sequences (including copies inside one buffer) compare both modes with a CPU model. `arm64-exec-blit-unit` and `arm64-exec-integ-unit` pass in both modes.
**Device verification (NOT done, required before the default can flip):** lavapipe executes commands in order on CPU threads and does not reproduce tile-based / out-of-order GPU hazards; the planner narrows source stages / access masks, which is precisely where a real GPU (Adreno / turnip) can differ. Run a real guest workload with `LAGFX_SYNC_PLANNER=1`, compare screens and read-backs with the default, and read the `g7-blit-sync:` line, before changing the default.
