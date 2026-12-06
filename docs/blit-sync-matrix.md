# Blit synchronisation matrix and GPU -> guest-CPU visibility

Code: `src/translate/blit_ops.{h,c}` (planner `lagfx_sync_*`, recorders `lagfx_blit_*`). Tests: `tests/blit-sync-order-unit.c` (asserts every mask below, no device), `tests/blit-ops-unit.c` (lavapipe + validation layer). Status: **host-verified only**; nothing here is device-verified (no Adreno run). The ARM64 executor (`src/protocol/arm64_resources.c`) does NOT use the planner: it keeps its own conservative `barrier()` (ALL_COMMANDS memory write -> memory read|write) after every executed blit and keeps every image in `GENERAL`; the planner is the precise, tested form that replaces such a barrier where a caller wants one.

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
