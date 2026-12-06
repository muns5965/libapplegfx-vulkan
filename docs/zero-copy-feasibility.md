# Host-memory import ("zero-copy") for the write-back: what we know, what we do not

Status: INVESTIGATION. No production change, nothing implemented, **no device result of any kind is claimed here**. Everything marked "host" ran on lavapipe (Mesa llvmpipe, a CPU
"GPU"); a lavapipe answer is never evidence for Adreno / Turnip (it even accepts a misaligned host pointer, which the spec forbids).

Related: `docs/writeback-audit.md` (what is copied today and how to measure it), `docs/writeback-dirty-region.md`, `docs/memory-coherence-audit.md` (the QEMU-linux `mremap` alias),
`tools/extmem-probe/extmem_probe.c` (the probe, section 2).

## 1. What our code does today (grep, not assumptions)

1. **No import of any kind is wired.** `grep -rn "external_memory\|EXTERNAL_MEMORY\|android_hardware_buffer\|HOST_POINTER" src include` finds nothing. `src/vulkan/instance.c` builds its device
   extension list from a fixed set (dynamic rendering, shader object, EDS3, the KHR 1.1/1.2 shader-feature group, sampler mirror clamp, depth-stencil resolve, spirv 1.4, local read, rasterization order,
   atomic float, BDA, sync2, subgroup size control, filter cubic opt-in ...). `VK_EXT_external_memory_host`, `VK_KHR_external_memory`, `VK_ANDROID_external_memory_android_hardware_buffer` are neither
   queried nor enabled, and `VK_KHR_external_memory_capabilities` is not an instance extension we ask for.
2. **The ARM64 path never holds a host pointer to guest RAM.** Guest surfaces move through `shell->read_memory / write_memory(gpa, ...)` (`src/vulkan/surface_writeback.c`, 16 KiB chunks per page-list entry),
   guest virtual addresses of buffers / textures go through the radix walker (`lagfx_arm64_task_translate`, `lagfx_arm64_task_read/write`, 16 KiB pages) and the mirrors (`o->map`, `ms->stage_map`) are
   library-owned `HOST_VISIBLE | HOST_COHERENT` Vulkan buffers made by `make_buf` (a device without such a type makes the allocation fail; non-coherent staging is not used anywhere). `shell.map_memory` is only
   called by the legacy CmdMapMemory handler (`src/handlers/memory/memory.c`); in the ARM64 path it is a no-op in the tests.
3. **The QEMU-linux path (`src/memory/task.c`) does alias**: one reserved PROT_NONE window per task; `lagfx_task_map_host_memory` does `munmap(target)` then `mremap(host_addr, 0, len, MAYMOVE|FIXED, target)`
   (a duplicate mapping of a MAP_SHARED memfd source), unmap replaces the range with fresh PROT_NONE pages. The task window is therefore host-pointer-addressable and contiguous per mapped range,
   but it is the other platform (QEMU), not the Henge / Android path that produces the 4-5 GB / 10 s.
4. What the audit adds for the missing facts (`LAGFX_WB_AUDIT=1`): per mapped surface the page-list layout (`list_pages`, `list_runs`, `list_max_run`: runs of consecutive guest-physical 16 KiB pages).
   That is the first measurement that can say whether a 1080p surface is ONE contiguous guest-physical range. It is a guest-physical fact; host VA contiguity additionally depends on how the shell maps
   guest RAM (unknown to the library).

## 2. The probe (`tools/extmem-probe/extmem_probe.c`, test `extmem probe runs and prints its summary`)

Separate questions, separate lines (`extmem:` prefix, last line `extmem-summary:`): **support** (extensions, `minImportedHostPointerAlignment`), **types** (`vkGetMemoryHostPointerPropertiesEXT` memory
types and their flags; refusal of a misaligned pointer), **import** (a real `vkAllocateMemory` with `VkImportMemoryHostPointerInfoEXT` + `vkBindBufferMemory` for 4 KiB, 16 KiB, 1 MiB and the 16,588,800
bytes of one 1080p RGBA16F surface), **coherence** (host write -> GPU `vkCmdCopyBuffer` read; GPU `vkCmdFillBuffer` -> host read through the same pointer, after a fence; reports the type's HOST_COHERENT
flag; no flush / invalidate is issued, so a non-coherent type's result is NOT a guarantee), **alias** (memfd MAP_SHARED mapped twice; write through mapping B, GPU reads through an import of mapping A),
**image** (`vkGetPhysicalDeviceImageFormatProperties2` with the HOST_ALLOCATION handle for a colour RGBA16F image, linear and optimal) and, in an Android build only, **ahb** (`AHardwareBuffer_allocate`
1920x1080 R16G16B16A16_FLOAT, `vkGetAndroidHardwareBufferPropertiesANDROID`, dedicated import as an image; the Vulkan part of this block is SOURCE ONLY: syntax-checked against stub headers on a Linux
host, never built with the NDK, never run).

Host result (lavapipe, `gcc ... extmem_probe.c -lvulkan && ./extmem_probe`; host, NOT a device):

```
device=0 name="llvmpipe (LLVM 20.1.2, 256 bits)" api=1.4.318
support VK_EXT_external_memory_host=1 VK_KHR_external_memory=1 ..._fd=1 ..._dma_buf=1 VK_ANDROID_external_memory_android_hardware_buffer=1 (lavapipe lists it; irrelevant on Linux) VK_KHR_dedicated_allocation=1
minImportedHostPointerAlignment=4096
types: memory type 0 flags=DEVICE_LOCAL,HOST_VISIBLE,HOST_COHERENT,HOST_CACHED; misaligned pointer (+4) -> VK_SUCCESS   (the spec requires a refusal: a lavapipe quirk)
import 4096 / 16384 / 1 MiB / 16,588,800 -> VK_SUCCESS (4 of 4)
coherence host->gpu=OK gpu->host=OK memtype=0 coherent_flag=1 (one run)
alias write_via_alias_B -> gpu_read_of_import_of_A: OK (same-process MAP_SHARED memfd; the mremap MAP_FIXED guest layout is NOT reproduced)
image RGBA16F colour attachment, OPTIMAL and LINEAR, HOST_ALLOCATION handle: supported, externalMemoryFeatures=0x4 (importable)
```

On llvmpipe "GPU" memory IS host memory, so every answer is trivially yes. What the run proves is only that the probe works end to end. Packaging as an app-side probe without booting a VM is in the
Henge repository (`docs/research/extmem-probe-packaging.md`: CI snippet, adb command; it follows the `libg7gpucompat.so` pattern but is NOT wired into the app because that needs launcher / manifest
rule changes outside this task's scope).

## 3. The table (one row per resource kind; the four columns are NOT merged)

"support" = the API / extension says it may work; "import" = an actual import succeeded; "coherent" = both directions saw the other side's bytes with the required ordering; "guest-memory" = the
surface / buffer that the guest owns can be connected to it (contiguity, alignment, lifetime). Only the first column can be partly answered from documents; the rest are DEVICE questions.

| resource kind | support (extension / API) | actual import success | bidirectional coherence | guest-memory-connectable | evidence | unknowns | what a device test must show |
|---|---|---|---|---|---|---|---|
| Mapped display surface (type 11, image, BGRA8 / RGBA16F, row pitch with padding, optional first-page offset) imported AS AN IMAGE | host-pointer images: only if `vkGetPhysicalDeviceImageFormatProperties2` accepts the HOST_ALLOCATION handle for that format + tiling (the probe asks; lavapipe: yes) | not known on Adreno / Turnip | not known | **No for optimal tiling**: the guest's bytes are a linear layout with the guest's row pitch; an optimal-tiled image has a driver-defined layout, and a LINEAR image's row pitch is chosen by the driver (`VkSubresourceLayout`), not by us. HyperWin reportedly cannot import dedicated images either (stated by the requester, not verified here) | host: lavapipe accepts both tilings (no meaning for GPUs) | whether any Adreno/Turnip accepts HOST_ALLOCATION for a colour attachment format; linear rowPitch vs guest pitch | image-format query result for RGBA16F + BGRA8, linear and optimal, with the HOST_ALLOCATION handle; if linear is accepted: `rowPitch` of a 1920x1080 image vs the guest's `row_bytes` |
| Same surface via a BUFFER import as the destination of `vkCmdCopyImageToBuffer` (a GPU copy stays; the staging buffer + CPU `memcpy` / `write_memory` go away) | `bufferRowLength` is in texels (needs `row_bytes % bpp == 0`), `bufferOffset = first_offset` (bpp alignment); import needs pointer AND size multiples of `minImportedHostPointerAlignment` (4096 on lavapipe) | not known | not known | **Depends on contiguity**: the page list is a list of 16 KiB guest-physical pages. Contiguous host VA iff the pages are consecutive in guest-physical space (and the shell maps guest RAM flat) or are aliased into one window (task.c does that for the QEMU path only). The surface starts `first_offset` into the first page, so the import starts at the page boundary | the layout of real page lists: UNKNOWN until `list_runs` / `list_max_run` are read from a device log (audit) | `list_runs == 1` for the 1080p surface on the device, or the distribution of run lengths; the shell's GPA -> host VA relation (flat? one mapping?) |
| Guest buffers (MTLBuffer, linear, e.g. compute output) | buffer import (the HyperWin-style path); same alignment rules | not known | not known | same contiguity question per buffer; buffers are mirrored today as `o->map` (library-owned) and copied 16 KiB at a time (`guest_download`); an imported buffer would REPLACE the mirror, which also changes who orders the guest's CPU writes vs GPU reads | none on a device | contiguity of buffer ranges; whether the guest changes a buffer's page mapping while it is in use | the same probe import on the device for buffer-sized ranges (4 KiB .. several MB) and the coherence round trip |
| Task textures (type 2 / 4 with mips, compressed, MSAA, 3D, depth / stencil) | no: the library packs levels into its own mirror layout (`tex_region`); the device image is optimal-tiled, and block-compressed write-back is refused today | n/a | n/a | **No** (layout is ours, not the guest's) | code reading (`tex_region`, `wb_refused`) | none that matter: not a candidate | nothing: keep copying |
| Texture upload round trip (guest -> image -> back to guest with no GPU writer; audit cause `upload_rt`) | none needed: this is redundancy, not an import problem | n/a | n/a | n/a | the audit's `cause=upload_rt` and `identical` counters (host-proven to work, device numbers missing) | how large its share really is | run with `LAGFX_WB_AUDIT=1` and read `g7-wb-audit:` |
| Scanout (AHardwareBuffer) | `VK_ANDROID_external_memory_android_hardware_buffer` (+ ycbcr, queue_family_foreign, dedicated allocation); probe `ahb` block | not known (source-only probe) | CPU lock vs GPU not tried | n/a: this is the shell's display path, not guest memory | none in this repo's logs | whether Turnip exposes the extension at all (the stock Adreno driver does on Android) | `extmem: ... ahb vulkan_import: import_as_image=VK_SUCCESS` on the device, then a lock / GPU write round trip (not in the probe) |

## 4. Alignment and lifetime (analysis, not measurement)

* **Alignment.** Imported pointer and size must be multiples of `minImportedHostPointerAlignment` (4096 on lavapipe; Adreno / Turnip: unknown, 4096 is the common value). Guest pages are 16 KiB and
  page-aligned in guest-physical space, so a whole-page range satisfies a 4096 requirement when the shell's mapping of guest RAM is itself page-aligned (a flat mapping is). The surface does not start on a
  page: `first_offset` (descriptor +0x60) is a byte offset into the first page, so the import covers the whole pages and `bufferOffset` selects the start; the tail page is imported whole, which exposes
  neighbouring guest bytes to GPU writes only within the pages the guest already gave to this surface (the same pages the CPU copy writes today, minus the row-padding the CPU path deliberately skips:
  a GPU row copy with `bufferRowLength` writes `w * bpp` bytes per row and leaves the padding alone, so no extra exposure is expected, but that must be checked on a device).
* **Contiguity.** A scattered page list cannot be imported as one buffer. Options if lists are scattered: one import per run (a copy region per run: `vkCmdCopyImageToBuffer` with several regions
  into several buffers), or no import. Both are design work; neither exists.
* **Lifetime.** The guest may remap a surface (the library already detects a changed page list at the finish: `id_hash`, `mapped_remapped`) and unmap whole tasks (`lagfx_task_unmap` replaces the range with
  PROT_NONE). An import must be torn down BEFORE its range changes and only after the GPU work using it has completed (fence); a driver that pins pages at import (typical for DMA) would keep aliasing the OLD
  physical pages after a `MAP_FIXED` replacement, i.e. a silent stale / foreign-page write. Whether Turnip pins or maps by VA is unknown. In-flight work vs remap needs the same fence discipline the
  library has for `ms->down_pending`.
* **Ordering with the guest.** Today the guest sees a write-back after the library's `write_memory` calls and then the completion stamp / interrupt (monotonic stamps, MSI vector 0). With a GPU write
  straight into guest pages the visibility point is the fence (plus the existing `host_barrier` HOST_READ barrier); whether a signalled fence on Adreno / Turnip implies the written lines are visible to
  the CPU cores that run the guest vCPUs is exactly the coherence question and is UNKNOWN. A write-combined or non-cached import type would also make guest reads of the pages slow or wrong.
* **Cache coherence on Adreno / Turnip.** What the repo knows: the library's own staging allocations require HOST_VISIBLE | HOST_COHERENT and it logs the chosen staging type once
  (`g7-vkdev: staging make_buf memoryTypeIndex=...`, `src/vulkan/devinfo.c`). No log or document in this worktree gives the memory types / flags that an imported host pointer would get on Adreno 730 or
  Turnip. Unknown; the probe's `types` and `coherence` lines are the device test.

## 5. Verdict

* Not claimed: that any of this works on the Tab S8 / Y700. Not claimed: that the 4-5 GB / 10 s can be removed by import.
* The only variant worth a device test first is the BUFFER import as destination of the existing GPU image -> buffer copy (second row), because it keeps the Vulkan image, keeps the guest layout under
  our control via `bufferRowLength` / `bufferOffset`, and drops the staging -> guest CPU copy. It needs three device facts (probe `import` and `coherence` lines; audit `list_runs`) before any design.
* The cheaper, device-independent saving remains writing fewer bytes: `LAGFX_WB_DIRTY=1` (when `LAGFX_WB_DIRTY=2` predicts it and `LAGFX_WB_AUDIT=1` shows redundancy) and never copying a surface
  nothing wrote. Neither is changed here.
