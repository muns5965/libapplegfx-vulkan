# Vulkan device loss: current behaviour, recoverability, and a recommended mode (2026-12, design review)

Scope: review only. No lagfx code changed. Source references are to lagfx `ce4f595` and Henge `cw` (`e1c71d21`).
Not run on a device: nothing here was seen on a real `VK_ERROR_DEVICE_LOST`; the notes about Adreno stock drivers come from existing docs.

## 1. What happens today

Detection and containment already exist and are tested.

* One place sees the loss: `lagfx_vk_queue_submit` / `lagfx_vk_wait_fences` / `lagfx_vk_retire_fence` (`src/vulkan/command.c` ~452-540) set the sticky latch `vk->device_lost` (`lagfx_vk_mark_device_lost`). Other paths that see the result themselves also latch it: `arm64_resources.c:365`, `render_pass.c:436/454`, pipeline builds (`arm64_exec_run.c:1049`, `pipeline_build.c:1079`).
* A fence that never signals (no DEVICE_LOST, observed on Adreno stock drivers) is latched too, after the bounded waits (`arm64_completion.c:73`, default 30 s).
* After the latch no new GPU work is recorded or submitted: `lagfx_vk_queue_submit` returns DEVICE_LOST without submitting, `render_begin` refuses (`render_pass.c:317`), execs are refused (`arm64_exec_run.c:741`, `lost_refuse`), compiles are skipped (`:973`), image creation counts `device_lost` (`arm64_resources.c:762`). The work whose state is unknown has its resources leaked, not freed (`arm64_resources.c:2501`).
* Guest commands that need the GPU complete as failed, so the guest keeps running; it is not hung on a stamp.
* Public query: `lagfx_device_gpu_lost()` (one atomic load, any thread). Henge reads it in `devices/pvg_lagfx.c` (`g_check_lost`): once, it logs `hengevm: lagfx: GPU device LOST ...`, forces a queue poll and calls the lost hook (`pvg_lite` drops its private frame snapshot). The display policy gets `gpu_lost` through `hv_vm_set_gpu_lost_probe` and uses the separate state `PVG_BLACK_GPU_LOST` for a black frame after the loss.
* On a real loss the quarantine records the pipeline(s) of the exec that failed (`arm64_exec_run.c:237-374`, `g7-device-lost` line) and the repro bundle can be captured (`pipeline_bundle.h:41`).
* Test seams that are NOT test flags of the shipped binary: `lagfx_vk_test_inject_submit_result`, `lagfx_vk_test_inject_fence_result` (`command.h`), used by `tests/gpu-lost-unit.c` and the Henge host tests `test_lagfx_lock.c` / `test_lagfx_real.c` (submit and fence injection, "lost hook called exactly once"). So a lost device IS testable on lavapipe by injection; nothing needs to be added.

Result for the user: the guest and the process keep running, the picture freezes (or goes black), and there is no explicit "GPU lost" shown by the app. Gap found: the Android UI and the saved log do not surface it.
* `hengevm: lagfx: GPU device LOST ...` is a plain stderr line. In `G7CloneBoot.periodicLine` (android g7exec source set) it is not in the list of lines kept after the 2 MiB log cap, and the live status line does not read it. Only the `display-policy ... gpu_lost=1` summary (which is kept) shows it indirectly. This is Henge-side, outside this worktree; see section 4.

## 2. Recoverability after a device loss

"Recoverable" means: could be rebuilt on a new VkDevice without the guest's help.

| State | Where it lives | Recoverable | Notes |
|---|---|---|---|
| Guest-memory-backed data (the guest's own RAM, framebuffer pages the host already copied) | guest RAM | yes, it never left the host | Write-back mode 0/1/2 decides how much of the GPU result already reached RAM. |
| GPU-only VkImage/VkBuffer contents (render targets and textures the guest never read back, tile/imageblock data, depth) | device memory | **no** | Lost with the device; the guest expects them to persist (it only wrote them via GPU commands). Replay would need the full command history. |
| VkImage/VkBuffer/VkImageView objects themselves | `gpuResourceID` registry (`arm64_resources.c`), render views | partly | Create descriptors (format, extent, usage) are known so objects can be recreated EMPTY; contents are the problem (row above). No consumer of the registry exists today. |
| Shader modules, pipelines | pipeline table/async cache (`pipeline_async`, `pipeline_build`) | yes, rebuildable | Stored as AIR/SPIR-V plus the PSO descriptor; the on-disk pipeline cache (`pipeline_cache.h`) is saved at device shutdown and after builds >= 1 s. Cost: the same 20-34 s compiles on Turnip. A pipeline recorded in quarantine as the likely cause must NOT be rebuilt (it would lose the device again). |
| Descriptor pools/sets, samplers, pipeline layouts | per run/exec | yes | Rebuilt per exec already. |
| Command buffers, fences, semaphores | per submit | no need | In-flight work is gone; its resources are leaked by design. Fences/pools must be recreated with the device. |
| Write-back state: dirty-region shadow `wsh`, `LAGFX_WB_DIRTY`, G1 | host memory | host copy survives | `wsh` is host memory and stays valid, but the GPU-side copy it was diffed against is gone, so a row-compare after recreation would compare against content that no longer exists. Would have to be reset to "everything dirty / unknown". |
| Display swap / mapping / `pvg_live_buf` | host + device image | the host copy yes; the presented image no | The last frame copied to the CPU buffer can be shown until the guest draws again; the guest only redraws what changed. |
| IOSurface / shared-memory mappings (guest pages mapped for the GPU) | host mmap | yes | Host mappings are independent of the VkDevice. |
| In-flight command streams (stamps pending) | completion queue | yes as failed | Already retired as failed after the latch; the guest sees failure, not a hang. |
| Vulkan instance, physical device, queue family choices | `vk_init` | yes | Device-only recreation re-runs `vk_init` from the device creation point; the extension/feature negotiation (`instance.c`) is deterministic. |

Conclusion: the objects can be recreated, the contents of GPU-only images cannot. A guest that keeps drawing after a recreation would show wrong or empty textures and render targets for everything it does not redraw. That is a guest-visible corruption, not a graceful degradation, and the library cannot know which resources the guest will still sample.

## 3. Candidate modes

| Mode | What it does | Cost | Risk |
|---|---|---|---|
| A. Detect and stop cleanly (current + visible status) | Keep the latch; show "GPU lost, restart" in the app; optionally stop the run. | Henge UI only (small). | None for the guest; the user decides. |
| B. Reset and replay | Recreate the device and replay recorded GPU work. | Needs a command/resource history lagfx does not keep (would be large and memory heavy). | High; not feasible without recording every command since the last known-good state. |
| C. Device-only recreation without replay | New VkDevice, recreate objects empty, rebuild pipelines, reset write-back state. | Large: every holder of vk handles (resources, render views, caches, async pipeline threads, display, cursor) must re-register; in-flight leaked objects must not be freed on the dead device; test requires a way to lose a device twice in one process. | High: silent guest corruption (section 2), repeated loss if the cause is a pipeline, no way to tell the guest. Only worth it if a real device shows loss that is transient (driver reset) AND mostly the guest redraws everything (a login screen). No such evidence exists. |
| D. Full VM restart | Stop the runner, start a new one. | Already possible (runner is a process per VM); needs the app to offer it. | Loses guest state; safest. |

Recommendation: A, then D as the user's choice. C should stay a design item until a real device log shows a DEVICE_LOST that is transient. The pipeline-quarantine record (`g7-device-lost` line, quarantine file) is the more valuable artefact for a loss that comes from a specific shader.

## 4. Suggested small follow-ups (not done here)

1. Henge `G7CloneBoot.periodicLine`: also keep lines starting with `hengevm: lagfx: GPU device LOST` and `g7-device-lost` past the log cap (they are rare and short). Android status line: show "GPU lost" when `display-policy ... gpu_lost=1` or that line is seen. Pure Java, testable with the existing `G7CloneBootTest`. Henge repository change; not made in this worktree.
2. No lagfx change is needed for a deterministic clean path: submit refusal, failed completions and the public query already exist and are covered by `gpu-lost-unit` and the two Henge lock tests. The only lagfx-side hang risk named in the code is the "fence never signals" case, and it is already bounded (30 s default).

## 5. Unverified

* No real DEVICE_LOST was observed in this review; behaviour is from code reading and the existing test seams.
* Whether Turnip/Adreno ever reports DEVICE_LOST here, versus only a never-signalling fence, is documented in `docs/g7-adreno7xx-compat.md` but not re-measured.
* Not checked: leaking objects on the dead device across a hypothetical recreation, and the memory cost of the leak.
* Did not run lagfx tests (docs only).
