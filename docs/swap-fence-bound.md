# Display-swap copy fence: bounded wait

Defect (source + host reproduction): the parked display-swap write-back copy (`sw_fence`) had no deadline. `swap_poll` answered PENDING on every timeout, so while the
fence never signalled (and the driver did not report device lost) `lagfx_a64_res_is_pending` stayed true and exec / sync commands stayed held in `drain_impl`. Only exec
fences had the completion-queue hard limit.

Fix: `swap_poll` measures the age of the copy (`sw_t0`); at the exec hard limit (`LAGFX_GPU_HARD_TIMEOUT_MS`, default 30000, 0 = off) it enters the existing GPU FAULT
(`lagfx_arm64_gpu_fault`, counted once as a hard timeout, no-op if already faulted / device lost) and answers FAILED from then on (`sw_dead`), which releases the holds
(they only wait on PENDING). The copy stays parked: fence, command buffer, images and staging are never freed or reused. The surfaces stay owed; the write-back is not
counted as flushed. Counter: `swap_fault`.

Not proven: that this fence ever hangs on a device, or that it caused the 214 s black screen. Needs a device.
