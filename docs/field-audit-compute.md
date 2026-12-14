# Compute dispatch (type-1 segments, tags 200..230): field-level audit

Executor: `src/protocol/arm64_compute.c` (decoder `lagfx_a64_cmp_decode`, state walk `lagfx_a64_cmp_walk`, dispatch `do_dispatch`) and `src/protocol/compute_exec.c` (Vulkan pipeline / descriptor / `vkCmdDispatch`). Gates: `LAGFX_ARM64_EXEC=1` and `LAGFX_ARM64_COMPUTE=1`
(textures / samplers / storage images additionally `LAGFX_ARM64_COMPUTE_TEX=1`); without them a type-1 segment is counted and censused only. Host evidence only (lavapipe, validation layer on); nothing here is a statement about a device.
The other file under `src/handlers/compute/` (`compute_inner_ops.c`) is a parse-and-trace table of **render** opcodes and records no compute dispatch; it is not part of this audit.

Marks: **[S]** read in this repository's source, **[A]** the layout is an ASSUMPTION the repository itself labels as such (`arm64_compute.h`: only "56 bytes total" is documented for tag 200 / 202; the one device sample of tag 203 is consistent with the assumed shape),
**[API]** public Metal API documentation by name (not checked against hardware), **INFER** inferred, not established. The test builders write the same offsets the decoder reads, so a wrong offset would be symmetric:
the layouts are only as good as their basis.

## 1. Dispatch records

| Tag | Field | Layout | Basis | Parsed | Used | Refused / counted | Non-default test (`arm64-compute-fields-unit`) |
|---|---|---|---|---|---|---|---|
| 200 dispatchThreadgroups | group counts x / y / z | u64 x 3 @0 | [A] | yes | `vkCmdDispatch(gx, gy, gz)` | 0 in any axis, > 32 bits, or above `maxComputeWorkGroupCount`: `skip_local` | 3x2x2, 2x3x1, 1x2x3, 5x1x1; zero y; 2^32+1; limit+1 |
| 200 | threadsPerThreadgroup x / y / z | u64 x 3 @24 | [A] | yes | specialization constants SpecId 0 / 1 / 2 (workgroup size) | 0, > 32 bits, per-axis or product above the device limits: `skip_local` | 4x2x2, 8x4x2, 1x1x4, 16x1x1, 1x1x1; 0 in z; 2048; 33x33; 2^32+1 |
| 202 dispatchThreads | thread counts x / y / z | u64 x 3 @0 | [A] | yes | groups = ceil(threads / tg) | a grid that is not a multiple of the threadgroup in any axis: `skip_nonuniform` (see below) | 12x4x2/4x2x2, 8x8x1/4x4x1; non-uniform in x, y and z; zero x |
| 202 | threadsPerThreadgroup | u64 x 3 @24 | [A] | yes | as 200 | as 200 | as 200 |
| 201 indirect threadgroups, 230 indirect threads | - | no layout known | - | no (`UNSUPPORTED`) | not executed | `rec_unsupported`, per-tag histogram; **does not taint**: the next direct dispatch runs | tested, both tags |
| 219 dispatch type | u32 (0 serial, 1 concurrent) | documented (pvg-vulkan oracle + Henge notes in `arm64_compute.h`) | yes | recorded in the state, **not used**: every dispatch is serial and bracketed by full memory barriers, a valid refinement of concurrent | - | concurrent run gives the same result |
| (checks) | dispatch without a pipeline, or after a TAINT record | - | - | - | `skip_no_pipe` / `skip_bad_rec` | tested for the taint case by `arm64-compute-unit` |

* **Non-uniform dispatchThreads is refused, not run as groups.** Metal executes exactly N threads; Vulkan runs whole groups, and a kernel that does not bounds-check would write out of range. Making it exact needs a translator change (a grid-size guard) that is out of scope here.
  Counted `skip_nonuniform`; nothing runs, the target keeps its previous bytes (tested: sentinel intact in all three axes).
* **A zero-sized grid runs nothing** (Metal: no-op, **INFER**); here it is *counted* as `skip_local` together with the real refusals, so a guest that legitimately dispatches empty grids inflates `skip_local`. Behaviour is right, the counter name is not exact. Not changed.
* Thread / group id built-ins: the test kernel reads `GlobalInvocationId`, `NumWorkgroups`, `LocalInvocationIndex`; the model assumes Metal's `thread_index_in_threadgroup = (z * ly + y) * lx + x` (**INFER**; also what Vulkan defines). Matches in all grid shapes tested.

## 2. Bindings

| Tag | Field | Layout | Basis | Used | Refused / counted | Test |
|---|---|---|---|---|---|---|
| 203 set buffers | first, count | u32, u32 | [A] (device sample `0,1,7,0,0` reads as first 0 count 1 ref 7 offset 0) | the slots `first .. first+count` of the 31-entry table | `first`, `count` or their sum above 31, or a short record: `rec_bad` **and taints the state** | batch of 2; rebinding between dispatches |
| 203 | per entry buffer ref (u32), offset (u64) | `{ref, off}` x count | [A] | descriptor `buffer + offset`, range = rest of the buffer (capped by `maxStorageBufferRange`) | ref 0 = unbound; ref not a buffer / unresolved, or offset >= length: `skip_unbound`; offset not a multiple of the device's `minStorageBufferOffsetAlignment`: `skip_unaligned` | offsets 0x40, 0x100, 0x400, 0x800, 0xc00, 0x1000, 0x2000; offset == length; ref 0 after a bind; offsets 4 and 16 (the outcome follows the device alignment: lavapipe 16 -> 4 refused, 16 runs) |
| 207 set buffer offset | index u32 @0, offset u64 @4 | **[S]** the layout is the one `compute-inner-buffer-offset-unit` pins for 0x6f / 0x7e and the decoder cites from Apple's host | yes | replaces the offset of an ALREADY BOUND slot | index >= 31: `rec_bad`; slot not bound: dropped, counted `rec_ignored` (a 207 before the bind does not stick to a later bind) | override of 203; unbound slot; 207 before 203 |
| 204 sampler table / 206 texture table | first, count, refs | [A] shape, meaning from the S23 census (204 = samplers, 206 = textures) | yes (only with `..._COMPUTE_TEX=1`) | per Metal index | missing entry: `skip_unbound`; the full texture / sampler / storage-image behaviour is in `arm64-compute-tex-unit`, `arm64-compute-real-kernel-unit`, `arm64-compute-real-kernel-sampler-unit` (existing tests, not repeated here) | not re-tested |
| 208 set pipeline | ref u32 | [A] | yes | selects the kernel (cache of 8 kernels per exec, 16 pipelines: a full cache refuses, never evicts) | unresolvable / refused kernel (imageblock argument, image bindings without the gate): `pipe_failed`, `skip_no_pipe` | two kernels in one segment |
| 209, 210, 217, 218, 205 | stage-in region, indirect form, unknown | no layout | - | **taint**: later dispatches are skipped (`skip_bad_rec`) | tested (`arm64-compute-unit`) | - |
| 212..215, 227 | fences, barriers, compressed flush | - | - | no-ops (`rec_ignored`) | - | - |
| 216 imageblock w / h | u32, u32 | documented (Apple's host) | recorded; **no dispatch consumes it**; a kernel with `air.imageblock` is refused (`pipe_imageblock`) | out-of-range sizes ignored like Apple's host | `arm64-compute-unit` | - |

## 3. Threadgroup memory (tag 211)

Layout `{u64 length (bytes), u32 index}` is documented in `arm64_compute.h` (pvg-vulkan oracle + Henge notes); the kernel side is the translator's `lagfx.tgarg.<metal index>.<element bytes>` specialization constant (SpecId = array length in ELEMENTS).

| Case | Result | Counter |
|---|---|---|
| length multiple of the element size, kernel argument at that index | length / element -> spec constant; the pipeline is cached per (kernel, local size, lengths) | - |
| two dispatches with different lengths in one segment | two pipelines, each correct | - |
| length 0, not a multiple of the element size, > 2^32 elements, no tag 211 for a kernel that has the argument, a length at another index, an index >= 31 (malformed record) | dispatch refused | `skip_tgmem` (+ `rec_bad` for the malformed index) |
| length above `maxComputeSharedMemorySize` | pipeline cannot be built, refused (never clamped) | `skip_pipe_build` |
| tag 211 for a kernel without a threadgroup argument | ignored, kernel runs | - |

Metal's own rule that a length is a multiple of 16 bytes (**[API]**, not checked) is not enforced: anything the element size accepts is passed on. The tested element is 4 bytes; larger elements (a `float4*` argument with a length that is not a multiple of 16) take the same refusal path by construction, not tested.
Threadgroup memory declared inside the kernel (not an argument) is part of the module and needs no record.

## 4. Result

* **No defect reproduced** in the dispatch fields: 44 independent cases (`tests/arm64-compute-fields-unit.c`, hand-written SPIR-V, expected words computed in the test; mutating the model's local-index order fails 4 cases and its length term fails 3) agree with the executor,
  and every refusal leaves the guest buffer untouched and is counted under its own name.
* **Refusals that are product limits, not Metal behaviour:** non-uniform `dispatchThreads`; indirect dispatches (no layout); a kernel with imageblock memory; offsets the device's storage-buffer alignment cannot express (`minStorageBufferOffsetAlignment` is 16 on lavapipe, up to 256 on real devices; Metal accepts 4-byte aligned compute buffer offsets **[API]**,
  so a guest offset of 4 or 8 is refused on such a device, counted `skip_unaligned`; a fix would need dynamic offsets with a shader-side base, a translator change).
* **Gaps in the evidence:** all layouts of 200 / 202 / 203 / 208 are [A]; `skip_local` also counts empty grids; the g7-gpu-compute counters of the log line are not asserted by any test other than through `p->diag2.exec.cmp`.
* **Not covered here:** texture / sampler binding fields (existing tests above), real guest segments with 3D grids (the census carries 1D / 2D shapes only: not established).
