# External-memory sharing for the write-back: feasibility, scope and equivalence plan (2026-12)

Status: DESIGN STUDY. No product code changed, no default changed, no diagnostic added. One host-only prototype test was added (`tests/extmem-wb-dest-proto-lavapipe.c`); it is
not product code and it proves nothing about a GPU. **No device result of any kind is claimed.** Builds on `docs/zero-copy-feasibility.md` (read it first; nothing in it is redone here),
`docs/writeback-audit.md`, `docs/writeback-dirty-region.md`, `docs/memory-coherence-audit.md`, `docs/evidence/wb-xfer-coalesce/README.md`, `docs/g1-writeback-findings.md`.

Labels used for every statement: **[spec-says]**, **[public-doc-says]**, **[host-verified]**, **[unknown-needs-device]**. A fifth tag, **[device-listed]**, marks the one kind of
device-derived fact that already sits in this repository (extension lists captured in real device logs, see 1.0); it is not a probe result.

## 0. What I could and could not read (sources)

**Blocked, NOT worked around** (every `WebFetch` returned `PROVENANCE_REQUIRED`: the permission request was not answered, so the page was never fetched; I did not retry, did not use search or curl
instead, and did not substitute memory for the page):

1. https://registry.khronos.org/vulkan/specs/latest/man/html/VK_EXT_external_memory_host.html
2. https://registry.khronos.org/vulkan/specs/latest/man/html/VkImportMemoryHostPointerInfoEXT.html
3. https://registry.khronos.org/vulkan/specs/latest/man/html/VK_EXT_external_memory_dma_buf.html
4. https://registry.khronos.org/vulkan/specs/latest/man/html/VK_ANDROID_external_memory_android_hardware_buffer.html
5. https://github.com/steelbrain/reims-vgpu/blob/main/docs/architecture.md
6. https://github.com/steelbrain/reims-vgpu/blob/main/docs/known-issues.md
7. https://github.com/anshpay/simbox (README)
8. https://github.com/x86sim/metal2vulkan (README/docs)

Consequence: **[public-doc-says] is EMPTY in this report.** I read no Reims-vGPU, Simbox or metal2vulkan text, and I read no source code or patch of any GPL / LGPL / non-commercial project.
Nothing below is attributed to those projects. Whoever needs that column must fetch those pages with approval.

**Read** (all local, none of them a web fetch):

* `/usr/share/vulkan/registry/validusage.json`: the Khronos Vulkan registry's valid-usage export shipped with the installed Vulkan packages (header says api 1.3.275, registry commit
  9b94c27d65dc7d11e50a7c00581b89f1983d34ff). This is the source of every **[spec-says]** statement below that quotes a VUID. It is the registry's normative VU text, not the prose chapters.
* `/usr/include/vulkan/vulkan_core.h` (struct names / extension names only).
* This repository: the docs listed above, `src/vulkan/surface_writeback.c`, `src/protocol/arm64_resources.c` (`ms_record_down`, `ms_finish_down`, `guest_upload`, `guest_download`, `make_buf`),
  `src/protocol/arm64_exec_decode.c` (`lagfx_arm64_task_read/write`), `include/libapplegfx-vulkan.h` (shell callbacks), `tools/extmem-probe/extmem_probe.c`, `tools/caps-profiles/*.json`,
  `docs/g7-adreno7xx-compat.md`.

Anything marked "recalled" below is from my training knowledge of the Vulkan spec prose, was NOT re-read this session and must be checked before it is relied on.

## 1. Per resource kind: which mechanism could apply on Android

### 1.0 Facts that decide the order of everything below

* **[device-listed] `VK_EXT_external_memory_host` is absent from all four captured device extension lists in this repo.** `grep -c external_memory_host tools/caps-profiles/*.json` = 0 for
  `s8-adreno730-stock.json` (Adreno 730, stock Qualcomm driver, api 1.1.128, 90 extensions), `s8-adreno730-turnip.json` (Turnip, Mesa 26.0.0, 144), `adreno7030002-turnip-a8.json` (Turnip,
  "Adreno 725" device id 0x7030002, Mesa 27.0.0-devel, 172) and `a840-stock.json` (Adreno 840, stock driver, api 1.4.295, 186). What they DO list: `VK_KHR_external_memory`,
  `VK_KHR_external_memory_fd`, `VK_ANDROID_external_memory_android_hardware_buffer` in all four; `VK_EXT_external_memory_dma_buf` in the three newer ones but NOT in the stock Adreno 730;
  `VK_EXT_external_memory_acquire_unmodified` only on the 840. Caveats: the profiles are `attribution: NOT_RECORDED` (the file names are conventions: the S26 Ultra logs are only
  "probably" the 840 file, and the Y700's chip is documented in `docs/g7-adreno7xx-compat.md` as an open identity question), a list is per driver build, and which driver the Henge app loads is a
  launcher decision. This is a list printed by a driver, not an import attempt: it says the host-pointer path is not even offered on these builds, not how it would behave if it were.
* **[host-verified] The ARM64 path never holds a host pointer to guest RAM** (code reading, repeated from `zero-copy-feasibility.md` section 1, re-checked): the library only has
  `shell->read_memory(gpa, len, dst)` / `write_memory(gpa, len, src)` (`include/libapplegfx-vulkan.h`). `lagfx_arm64_task_read/write` translate guest virtual -> GPA per 16 KiB page by walking
  guest page tables, then call those callbacks. `shell.map_memory` is not used on this path. **Any import path therefore needs a NEW optional shell callback** (GPA range -> stable host pointer +
  lifetime contract). That is an ABI addition (append at the end of `lagfx_shell_callbacks_t`; check `tests/abi`) and a change in the Henge shell, a repository this study does not touch.
* **[spec-says]** (validusage.json, VUIDs quoted by number):
  * `VkImportMemoryHostPointerInfoEXT-pHostPointer-01749`: `pHostPointer` must be aligned to an integer multiple of `minImportedHostPointerAlignment`.
  * `VkMemoryAllocateInfo-allocationSize-01745`: for a host-pointer import `allocationSize` must be an integer multiple of `minImportedHostPointerAlignment`.
  * `VkImportMemoryHostPointerInfoEXT-handleType-01750`: the pointer must point to `allocationSize` bytes of host memory.
  * `VkMemoryAllocateInfo-memoryTypeIndex-01744`: the memory type must be one returned by `vkGetMemoryHostPointerPropertiesEXT` for that pointer.
  * `VkMemoryAllocateInfo-pNext-02805/02806`: a host-pointer import must not be combined with a dedicated allocation of a buffer or image.
  * `VkMemoryAllocateInfo-memoryTypeIndex-00648`: an fd created outside Vulkan must use a memory type returned by `vkGetMemoryFdPropertiesKHR`.
  * `VkImportMemoryFdInfoKHR-handleType-00669`: an fd import must be OPAQUE_FD or DMA_BUF.
  * `VkMemoryAllocateInfo-pNext-02384`: importing an Android hardware buffer WITHOUT a dedicated image allocation requires the AHB format to be BLOB with usage GPU_DATA_BUFFER (i.e. an
    AHB can back a `VkBuffer` only as a BLOB).
  * `vkCmdCopyImageToBuffer-srcImage-07975` / `-bufferRowLength-09106`: `bufferOffset` must be a multiple of the texel block size; `bufferRowLength` a multiple of the block width
    (so the guest pitch must be a whole number of texels: `row_bytes % bpp == 0`). `-pRegions-00184`: the destination regions must not overlap in memory.
* **[spec-says] (recalled, NOT re-read, verify before use):** the host-pointer allocation does not own the host memory (the application keeps it valid for the lifetime of the `VkDeviceMemory`);
  which property flags an imported type has is reported per pointer by `vkGetMemoryHostPointerPropertiesEXT` and a non-coherent type needs explicit invalidate / flush; a fence signal plus a
  host-read memory barrier makes device writes available to the host only for coherent memory or after an invalidate. The 4 KiB value of `minImportedHostPointerAlignment` is a typical
  implementation value, not a requirement. `VK_EXT_external_memory_dma_buf` only adds the DMA_BUF handle type to the fd interface; whether a dma-buf imported from elsewhere is CPU-coherent
  is outside Vulkan (the dma-buf sync ioctls).

### 1.1 Write-back destination buffer of the existing GPU image -> buffer copy (mapped display surface, type 11) — FIRST CANDIDATE

Today: `ms_record_down` records ONE `vkCmdCopyImageToBuffer` image -> `ms->stage` (library-owned HOST_VISIBLE buffer, tight rows); after the fence `ms_finish_down` re-reads the descriptor,
checks the page-list identity, then `lagfx_guest_surface_xfer_rows(to_guest)` writes it through the shell, one `write_memory` per 16 KiB chunk, skipping absent pages.

* Mechanism that could apply: host-pointer import (`VK_EXT_external_memory_host`) of the guest pages as a `TRANSFER_DST` `VkBuffer`; the same `vkCmdCopyImageToBuffer` with
  `bufferOffset = first_offset + y * row_bytes - run_base`, `bufferRowLength = row_bytes / bpp`. The GPU copy stays; the staging -> guest CPU copy is what would disappear.
* Why it may work: the GPU copy writes only `w * bpp` bytes per row, so padding and the first-offset gap are left alone exactly like the CPU copy leaves them; alignment is satisfiable (16 KiB pages
  are a multiple of 4096) IF the shell's GPA -> host mapping is flat and page-aligned.
* Why it may not: (a) **[device-listed]** the extension is not listed by any captured driver (1.0), which by itself ends the idea on those builds; (b) contiguity: one buffer needs
  consecutive guest-physical pages (see the prototype below); (c) the shell has no pointer API (1.0); (d) coherence / fence visibility of the imported type (unknown); (e) lifetime vs remap and
  vs `unmap_memory` (the import pins or maps a VA range; the library today re-validates the descriptor AFTER the fence and drops the write on a remap, which a GPU write that already happened
  cannot be); (f) every consumer of `ms->stage_map` after the copy (G1 hash baseline, `LAGFX_WB_DIRTY=2` verify, row diff `wsh`, `LAGFX_WB_AUDIT` hashing, `LAGFX_WB_VERIFY`, `LAGFX_GPU_READBACK`)
  reads the staging bytes, so an import mode would have to be mutually exclusive with all of them or keep the staging copy (then nothing is saved).
* **[host-verified] (prototype, lavapipe, NOT a GPU):** `tests/extmem-wb-dest-proto-lavapipe.c` implements the plan above in the test only: rows lying wholly inside ONE run of consecutive
  present guest-physical pages are imported (one import per run) and copied straight into the (fake, flat) guest RAM; every other row (straddles a run boundary, touches an absent page, pitch or
  first offset not a texel multiple, import refused) takes the current staging + real `lagfx_guest_surface_xfer_rows` path. Result: the whole fake guest RAM (padding, first-offset gap, sentinel
  bytes, page list, absent pages, neighbouring pages) is byte-identical to the current path and `bytes / pages_skipped / chunks_skipped` are equal in all 10 equivalence cases; two mutated
  plans (wrong `bufferRowLength`, `bufferOffset` one texel off) are detected as DIFFERENT. Printed coverage (synthetic layouts, 1080p RGhA, row 15,488 B):

  | layout (1080 rows) | rows imported | rows through staging | imports |
  |---|---|---|---|
  | one contiguous run | 1080 | 0 | 1 |
  | 40-page runs in shuffled order | 1055 | 25 | 26 |
  | pages fully shuffled | 75 | 1005 | 75 |
  | contiguous, every 17th page absent | 960 | 120 | 61 |

  What this shows: the copy arithmetic (offset, row length, padding, first offset, bands, absent pages, hybrid fallback) can be made byte-equivalent, and the benefit is entirely a function of
  how contiguous the real page lists are. What it does not show: anything about Adreno / Turnip, cache coherence, pinning, lifetime, or completion / stamp ordering (the prototype has no
  protocol, no fence discipline and no stamps). llvmpipe also accepts a misaligned host pointer that the spec forbids (`zero-copy-feasibility.md`), so alignment handling is checked by the
  test's own guard, not by the driver.
* **[unknown-needs-device]** real page-list contiguity (`list_runs`, `list_max_run` of `LAGFX_WB_AUDIT=1`), the shell's GPA -> host VA relation, everything in (a), (d), (e).

### 1.2 Guest buffers (MTLBuffer-like: compute outputs, vertex / uniform data; mirror `o->map`)

* Today: `o->map` is a library-owned HOST_VISIBLE buffer; `guest_upload` reads the guest pages into it 16 KiB at a time (task VA -> page-table walk -> `read_memory`), `guest_download` writes it back
  the same way. Other code READS `o->map` on the CPU (spec cfg bytes, tile gather, `memcpy(bytes[i], o->map + off, ...)`).
* Mechanism that could apply: host-pointer import replacing the mirror. Problems on top of 1.1: (1) a buffer is addressed by task virtual pages; consecutive virtual pages are NOT consecutive in
  guest-physical space, so one buffer = many imports with no way to bind them as one `VkBuffer` (no sparse binding assumed, descriptors need one range); (2) the mirror is a snapshot (guest CPU
  writes during a GPU execution are not seen until the next upload); an import makes it live shared memory, a semantic change that every existing equivalence test is built on; (3) CPU readers of
  `o->map` would need the same pointer; (4) there is no counter for the page-run layout of buffers (the audit's `list_runs` exists for mapped surfaces only).
* **Verdict: not a first step.** No whole-buffer design is proposed. A write-back-only import of a buffer (destination of a compute-output copy) has the same structure as 1.1 but with the
  per-page translation in front; it is not worth scoping before 1.1 has device facts.

### 1.3 Display surface as an imported IMAGE

* Needs `vkGetPhysicalDeviceImageFormatProperties2` to accept the HOST_ALLOCATION handle for the colour-attachment format. A LINEAR image's row pitch is chosen by the driver
  (`VkSubresourceLayout`), not by the guest descriptor; OPTIMAL has a driver-defined layout. The existing probe already asks (`image ... HOST_ALLOCATION handle` lines).
* **Verdict: not proposed.** Not before 1.1; (a) of 1.1 applies equally.

### 1.4 Textures (type 2 / 4: mips, compressed, MSAA, 3D, depth / stencil; linear textures)

* The library packs levels into its own mirror layout (`tex_region`), block-compressed write-back is refused, the device image is optimal-tiled. **Not a candidate; no whole-texture zero-copy
  is proposed.** (A linear texture's bytes are its buffer's pages and follow 1.2.)

### 1.5 The two Android-native interfaces (dma-buf, AHardwareBuffer)

* They import memory that Vulkan or gralloc did NOT get from the guest. The guest's pages are chosen by the guest OS inside the VM's RAM block, so these mechanisms apply only if the RAM block
  (or the surface's backing) were allocated as a dma-buf / AHB BLOB by the shell and mapped into the VM from there. That is a Henge-shell memory-architecture change (hypervisor memslot over
  a dma-buf mapping, allocator limits, sepolicy), not a library feature. **[unknown-needs-device]** and out of scope here; **[spec-says]** only that an AHB buffer import must be BLOB
  (`-02384`) and an fd import DMA_BUF or OPAQUE_FD (`-00669`). The extension lists in 1.0 say the AHB extension is present on all four drivers and dma_buf on three of four.
* **[public-doc-says]: nothing** (blocked, section 0). In particular I make no statement about how any other project solved this.

## 2. What the existing probe already answers, and the minimum extra device facts

No new diagnostic is proposed. Existing lines (all in `tools/extmem-probe/extmem_probe.c`, also behind the in-app hardware-diagnostic button):

| question | existing line | already answered? |
|---|---|---|
| is the host-pointer extension offered | `extmem: device=N support VK_EXT_external_memory_host=0\|1 ... dma_buf=.. android_hardware_buffer=..` | **[device-listed]** answered NO for 4 captured driver builds (1.0). One line from the app on each real device confirms or refutes it for the build actually loaded. |
| alignment | `minImportedHostPointerAlignment=` | only if support = 1 |
| memory type / flags of an imported pointer, misaligned refusal | `types imported-host-pointer memory type ... flags=...`, `types misaligned pointer (+4) -> ...` | only if support = 1 |
| does an import succeed at 4 KiB .. 16.6 MB | `import size=... -> VK_SUCCESS\|...` and `extmem-summary: ... import=k_of_4` | only if support = 1 |
| coherence round trip (host write -> GPU read, GPU write -> host read, after a fence, no flush) | `coherence host->gpu=.. gpu->host=.. memtype=.. coherent_flag=..` | only if support = 1; a non-coherent type is NOT proven either way (no flush issued) |
| alias (memfd mapped twice) | `alias ...` | relevant to the QEMU-linux mremap layout only |
| image import / AHB | `image ... HOST_ALLOCATION ...`, `ahb ...` | source-only AHB block never built with the NDK |

Minimum extra device facts, in order, stopping at the first NO:

1. `support VK_EXT_external_memory_host=` on S26 Ultra (Adreno 840) and Y700 (Adreno 730), with the driver that Henge really loads (the `g7-identity` / `g7-vkdev` lines name it). If 0 on both: the host-pointer
   route is closed on these devices; the remaining work is the shell-architecture question of 1.5, which no library change can answer.
2. If 1: probe `types`, `import` (all 4 sizes), `coherence` lines on that driver.
3. If 2 passes: `LAGFX_WB_AUDIT=1` `g7-wb-audit:` `list_pages / list_runs / list_max_run` of the 1080p RGhA surface for a few minutes of real use (the contiguity that decides the table in 1.1), plus
   `mapped_bytes_down` and `f_wb` (`g7-gpu-sync`, already existing) as the baseline any gain would be measured against.
4. Not obtainable from any existing counter, needs a code read of the Henge shell (outside this task): how guest RAM is mapped (flat? one VA range? lifetime vs `unmap`), and whether it can
   offer a stable pointer for a GPA range.

## 3. Is any piece implementable and host-testable now?

**Decision: the product wiring is NOT small, so it is NOT implemented; the plan below is the deliverable.** Reasons, from the code:

* New optional shell callback + Henge-side implementation (cannot be tested in this repo beyond a fake shell).
* `instance.c` device extension list: `wanted_dev_exts[24]` is filled partly without a bound check (`docs/g7-adreno7xx-compat.md` counts 23 worst case); one more extension needs a guard review.
* `ms_record_down` / `ms_finish_down` (about 90 lines of interacting state): eligibility must exclude G1, `LAGFX_WB_DIRTY=2`, row diff, audit hashing, verify, readback (all read `stage_map`),
  non-zero plane, RGB541, bands with the dirty tracking, swap-parked copies (`sw_cb`), undo / failed paths (`ms_owe`, `wb_down_pending_cleared_on_fail`), and the remap check would have to move BEFORE
  submission (section 4, E2).
* The very first gate, **[device-listed]** extension absent on every captured driver, means the code would be dead on the target devices unless a device run says otherwise.

What WAS done: the prototype in 1.1 (a design validation of the copy arithmetic; `meson test` name "extmem prototype, imported write-back destination == staging path (lavapipe, design only)";
exit code 77 = skipped when the device lacks the extension). It is a test-only planner and does not exercise any library code except `lagfx_guest_surface_xfer_rows` as the reference.

### 3.1 Scope if a device run ever says "go" (not started)

| item | file(s) | note |
|---|---|---|
| optional shell callback `host_ptr(gpa, len, &ptr, &lifetime_token)`, NULL = feature impossible | `include/libapplegfx-vulkan.h` (append-only; `tests/abi`) | contract: pointer stable until `release`, covers whole 16 KiB pages, flat |
| capability gate: extension listed AND `minImportedHostPointerAlignment` divides 16 KiB AND `LAGFX_WB_IMPORT=1` (default unset = OFF) | `src/vulkan/instance.c` (+ bound check of `wanted_dev_exts`) | no env, no extension, no callback => today's path, unchanged |
| pure planner (page list -> runs -> row regions + fallback rows), no Vulkan | new `src/vulkan/wb_import.{c,h}` | unit-testable without a device; the prototype's planner is the starting point |
| per-copy import / release (per run), fence-bound lifetime, refuse => fall back for that run | same file + `ms_record_down` branch | an import failure must never fail the exec |
| eligibility + remap-before-submit check | `src/protocol/arm64_resources.c` | see E2 |
| tests | extend `tests/wb-dirty-unit.c` harness with an import variant: guest pages byte-identical for import off / on / forced-refusal, stamps in the same order, a remap between record and finish | lavapipe + validation, mutation hooks like `lagfx_a64_test_wbd_mutation` |

Fails-before / passes-after, where meaningful: (1) a mutated plan (already in the prototype) must fail; (2) "remap between record and execution" must FAIL a naive import (old pages written) and
PASS the guarded one; (3) with the callback absent / extension forced absent the run must be byte-identical to mode 0 (this one passes before and after by design: it is the fallback proof).

Risks: silent write to stale or foreign guest pages after a remap (E2); cache incoherence making the guest read stale lines after a signalled fence; a driver that pins pages at import and keeps
aliasing the old physical pages after `MAP_FIXED` replacement; import cost per copy (create + import + destroy per frame might exceed a 16 MB memcpy, unmeasured: a cache of imports keyed by
page-list hash needs its own invalidation); interaction with G1 (already removes whole duplicate copies without any import); stale `stage_map` for the diagnostics.

## 4. Equivalence criterion

The reference is the observable behaviour of the ORIGINAL Henge Metal path at the guest boundary, not code identity with `ms_finish_down`. (I did not read the Henge source for this study; the
Metal-side behaviour below is taken from this repository's own descriptions, `docs/arm64-vmapple-correspondence.md` and `docs/writeback-dirty-region.md`; any point that needs Henge code is marked.)
An import path is acceptable only if, for every surface and every exec:

* **E1 bytes:** at the moment the completion stamp / interrupt for the exec is visible to the guest, every byte the current path writes holds the same value, and every byte it does not write
  (row padding, first-offset gap, rows outside a band, pages of other objects, absent pages) is unchanged. Checked by comparing whole guest RAM, as the prototype does.
* **E2 target pages:** no byte is ever written to a page that is not part of the surface's CURRENT page list at the time of the write. Today a remap seen at the finish drops the write-back
  (`id_*` check, `mapped_remapped`); an import path must revalidate before the GPU write is submitted and must tear the import down before a range changes. A residual window (remap between the
  check and the GPU execution) is a NEW hazard and must be closed by the shell contract (no remap of a surface range while an import is live) or the path stays off. **[unknown-needs-device]
  / needs Henge shell code.**
* **E3 ordering:** the completion stamp is never written before the bytes are guest-visible (fence signalled, host-read barrier, and for a non-coherent type an invalidate); stamps keep their
  monotonic order; one exec's write-back is not interleaved with the next exec's (the existing `m->pending` / `sw_fence` discipline).
* **E4 absent pages:** a missing page is skipped and counted exactly as now (`pages_skipped`, `chunks_skipped`), no fault, the rest of the row still written.
* **E5 failure:** any failure (import refused, GPU copy failed, descriptor unreadable) leaves the surface owed and retried exactly as `ms_owe` does today; never a half-written surface reported as done.
* **E6 guest CPU writes:** an unflagged guest write to rows the current path overwrites is overwritten by the import path too (same row set); rows the current path leaves alone are left alone.
* **E7 allowed differences:** WHEN inside the interval [exec start, stamp visible] the bytes appear may differ (a GPU write lands during execution, the current path writes after the fence); counters
  (`mapped_bytes_down`, `wb_ns`) may differ; both must be documented, not hidden. Whether the original Metal path made rows visible during execution is a Henge-source question.

## 5. Not claimed

* That any import works, or is even offered, on the Y700 (Adreno 730) or S26 Ultra (Adreno 840) as run by Henge. The only device-derived fact is that four recorded driver builds do not list the host-pointer extension.
* That the planner's "50 % copy reduction" is real. It is an assumption: it presumes the staging -> guest CPU copy and the GPU copy cost the same and that the GPU write into imported memory
  is free. Existing numbers (`writeback-dirty-region.md`: `f_wb` 2.9-4.0 s per 10-76 s window, 257.8 GB total; `evidence/wb-xfer-coalesce`: the CPU copy is memory-bandwidth bound on the host) do
  not support any percentage on a device.
* Any statement about cache coherence, pinning, fence visibility or lifetime of imported memory on Adreno / Turnip.
* Any statement from Reims-vGPU, Simbox, metal2vulkan or any other project (not read; section 0).
* Anything about the prose chapters of the Khronos spec beyond the quoted VUIDs (the web pages were blocked; "recalled" items are unverified).
* That the prototype test equals a product implementation: it exercises a test-local planner on lavapipe only, with a flat fake RAM, no protocol, no fences beyond `vkQueueWaitIdle`, no stamps.
* That the identity of the four capture profiles is certain (`attribution: NOT_RECORDED`).
* Completion / stamp ordering equivalence (E3), remap safety (E2), and Metal-path equivalence (E7): designed, not tested.
* Any change of a default, any new diagnostic, any capture feature: none was made.

## 6. Recommendation

1. Run the existing probe on both devices and read ONE line (`support VK_EXT_external_memory_host=`). Expectation from the recorded lists: 0.
2. If 0 on the driver Henge loads: close the host-pointer route; record it here. Further copy reduction stays with what already exists and is host-verified: `LAGFX_WB_DIRTY=1` bands,
   `LAGFX_WB_G1=1`, and (archived, only if per-call shell cost shows up on a device) chunk coalescing.
3. If 1: continue with step 2-4 of section 2 before any wiring; use section 3.1 as the scope.
