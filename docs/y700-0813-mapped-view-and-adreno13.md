# Y700 run 20261215-081320 (APK 0.2 + b90edc2): mtl_format 123 ShaderWrite mappings, the 541 'f224' descriptor, Adreno -13 with the first failing bundles

Provenance: device logs from `/tmp/y700-0813` (lagfx.txt, cboot.txt, export/aircapture/pipefail_*), treated as DATA; only short excerpts are quoted here and the logs are not copied into the repository. Diagnostics were OFF in that run (`pipeline_matrix=ON`, `draw_diag=ON`, `compute=ON` with `LAGFX_ARM64_COMPUTE=1 LAGFX_ARM64_COMPUTE_TEX=1`, `rgb541=OFF`, write-back immediate). Tags: [log] read from the device log, [src] read in this tree (base 927be09), [H] reproduced on the host (lavapipe), [INFER] inference, Metal semantics are INFERRED unless stated: no Metal oracle exists.

Status classes used for every item: **정상 구현** / **임시 안전조치** / **진단 완료** / **미구현**.

## 1. Task A: mtl_format 123 (RGBA32Uint, INFER) ShaderWrite mappings

### 1.1 What the log says [log]

`grep g7-mapdesc` shows five type-11 objects with `mtl_format 123 usage 0x2 [ShaderWrite]`:

| task / ref / mapping | description | surface | fourcc, row |
|---|---|---|---|
| 3 / 13 / 6 | 960x2160 | 3840x2160 | 0x42475241, 16384 |
| 3 / 6 / 10 | 128x512 | 512x512 | 0x42475241, 2048 |
| 3 / 6 / 5 | 960x2160 | 3840x2160 | same |
| 3 / 8 / 16 | 960x2160 | 3840x2160 | same |
| 3 / 10 / 20 | 128x512 | 512x512 | same |

The same mapping ids also carry sampled twins: `task 2 ref 90 mapping 6 fmt 80 ShaderRead 3840x2160` (= the surface), `task 2 ref 129 mapping 5 fmt 80 3840x2160`, and for the 512 pair `task 3 ref 12 mapping 10 fmt 53 ShaderRead 512x512`, `task 3 ref 7 mapping 20 fmt 53 512x512` (53 = R32Uint, INFER). So a 123 object is a second, narrower view of a display surface that a render pass later samples as BGRA8 (80). 960 x 16 B = 3840 x 4 B per row: a 16-byte texel is four BGRA pixels. Both 123 pairs have the exact shape "description width = surface width / 4, same height" [log].

The surfaces DECODE (they are BGRA, not undecoded): the 123 objects are NOT what `mapped_unsupported=240` counts (see 1.4).

### 1.2 What lagfx does with such an object [src]

`mapped_make` (arm64_resources.c): the pixel format u16 is read from the description (v1 +2, v2 +1) but only used for `fmt == 81` (sRGB) and for the Y / CbCr plane selection of a '422f' surface; the description's type / usage / width / height / mips are **not** parsed (field-audit-display-surface.md section 3). The image is created from the SURFACE descriptor: `VK_FORMAT_B8G8R8A8_UNORM`, extent = surface (3840x2160), one image per `(mapping, w, h, fourcc, plane)`, shared by every ref of that mapping (`mapped_shared`), colour attachment + sampled + transfer + (when the device allows) storage. `create_image`: on a device that refuses `STORAGE` for B8G8R8A8 (Adreno 730) the image is created with MUTABLE_FORMAT + EXTENDED_USAGE and `st_surr = true` (an R8G8B8A8 storage view), and the compute executor refuses it (`do_dispatch`: `o->linear || o->st_surr` -> `skip_tex`). On a device that allows BGRA8 storage (lavapipe [H]) the kernel gets a view of the full 3840x2160 BGRA8 image.

A kernel that does `dst.write(uint4(...), uint2(x, y))` for `x < 960, y < 2160` on such a binding would therefore, where it runs:
- store to pixel `(x, y)` of the 3840x2160 BGRA8 image (the top-left quarter of the width) instead of pixels `4x..4x+3` of row `y`;
- store a 32-bit-per-channel unsigned value through an 8-bit UNORM image (SPIR-V sampled type uint vs a float-class format: a Vulkan numeric-class mismatch, undefined result);
- leave 3/4 of the surface unwritten and then write the whole mis-written image back to the guest surface (the exec marks the surface written, flag 4 or the compute path's `tex_written`).
That is wrong by construction (source reading, no Metal knowledge needed) [src].

### 1.3 Does it run on the Y700? [log + INFER]

`g7-gpu-compute: segments=153 ... pipes=8 pipe_failed=0 dispatches=0 groups=0 skipped[no_pipe=0 unbound=0 unaligned=0 local=0 nonuniform=0 tgmem=0 pipe_build=0 desc=0 bad_rec=0]` and `g7-exec-census ... compute_dispatches=0 compute_segments=153`. Eight kernels resolve, none dispatches and none of the printed skip counters moved. The only skip counter that was not printed is `skip_tex` (it exists in state.h and `do_dispatch` increments it at every texture-binding refusal; the `g7-gpu-compute` line did not list it). By elimination the 153 segments were refused at a texture binding, and for the 123 surfaces the code path above (`st_surr`) explains it, but **the log cannot prove it**: nothing prints skip_tex, the kernel names, or which binding refused. Other `skip_tex` causes exist (`lagfx_a64_res_prepare_sampled` failure, the same-object read+write check, a null view). Segment dumps (`export/aircapture/segdump_t1_*.bin`) carry one dispatch of 4x8x1 groups of 32x32x1 threads with texture table 206 `{0 -> ref 8, 1 -> ref 7}` and sampler table 204 `{0 -> ref 3}` (decoded by hand from `segdump_t1_04aa3bea24f4fbba.bin`; the layouts are the ASSUMED ones of arm64_compute.h).

Consequence on the device (INFER): the compute output of these kernels never reaches the surfaces (they keep whatever the guest or an earlier pass wrote), and every exec that names them with a write flag round-trips an unchanged 33 MB (3840x2160x4) image through the staging buffer. Whether this is the visible defect is not established.

### 1.4 `mapped_unsupported=240` is the 541 / 'f224' surfaces, not the 123 ones [log + src]

`g7-gpu-unsup: ... mapped_unsupported=240 by_site[0=240 ...]`; site 0 = "descriptor does not decode / not BGRA" (arm64_resources.c: MAPUNS(p, 0)). The only `g7-mapdesc-undecoded` kinds in this log are mapping 5 and 7 with `fourcc 0x34323266 mtl_format 541` (count 1 / 10 / 100 ... of that kind). Those are '422f' surfaces asked for with Metal format 541, which names neither plane (`ms_plane_for(541) == 0`), so the object is refused and a draw sampling it is skipped. The 123 mappings do not appear in the undecoded list.

### 1.5 Mapping 5 (mtl_format 541, fourcc 0x34323266 = bytes `66 32 32 34` = "f224", i.e. the '422f' constant) [log]

First 32 of 256 descriptor bytes: `e9 c4 08 00 | 66 32 32 34 | 00 x16 | 00 00 08 00 00 00 00 00`. Decoded with the layout in surface_writeback.c (+0 page list, +4 fourcc, +0x18 alloc, +0x20 w, +0x28 h, +0x30 row, +0x60 first):
- +0: `0x0008c4e9`: bit 0 set (list present), list GPA `(v & ~1) << 12 = 0x8c4e8000` (= 16 KiB pfn 0x23138). Mapping 7 (first sighting later): `0x000c1c89` -> GPA `0xc1c88000`.
- +4: fourcc 0x34323266 ('422f').
- +0x18: u64 alloc = `0x80000` = 524288 B = 512 x 512 x 2: exactly one 4:2:2 biplanar 8-bit surface of 512x512 (Y 512x512 + CbCr 256x512x2 interleaved, INFER) [consistent with the description].
- +0x20 / +0x28 / +0x30 / +0x60 (width, height, row, first) lie beyond the 32 bytes the log prints: **not decodable from this log**.
The v1 description of the same object is logged by `ms_541_note` (`g7-422f-desc541`): `usage 0x1 [ShaderRead] 512x512x1 mips 1 samples 1 array 1 options 0x10 plane_index 0`, bytes `42 01 1d 02 00 02 00 00 00 02 00 00 01 00 ...` (format u16 at +2 = 0x021d = 541, width +4 = 512, height +8 = 512, depth +12 = 1). So the 541 texture is **sampled only**, 512x512, over a '422f' surface whose allocation matches 512x512 4:2:2 biplanar exactly.
Does it need a decoder? The descriptor already decodes (`lagfx_guest_surface_decode_422f_plane` handles it; `decode_rc -1` in the log is the "541 names no plane" marker, not a layout failure). What is missing is the **pixel-format decision** (541 = a 2-plane 8-bit 4:2:2 video format sampled as RGB by Metal; lagfx has the opt-in `LAGFX_422F_RGB541=1` conversion with ASSUMED semantics). The next evidence needed is one run with `LAGFX_422F_RGB541=1` and the full 0x70 descriptor bytes printed (one line, the numbers +0x20..+0x60). Docs only; no code changed for it.

### 1.6 Verdict

| Question | Result |
|---|---|
| Are the 123 mappings created correctly (surface size, BGRA8, shared image)? | The image is created as designed (**정상 구현** for the display path: render passes, sampling, write-back, the geometry tests in field-audit-display-surface.md). |
| Is a compute / ShaderWrite kernel that writes uint4 at (x<960, y<2160) handled correctly? | **No** [src, H]: there is no view of the surface with the description's format and extent. **미구현** (typed reinterpretation of a display surface). |
| Does it harm on the Y700? | Unverifiable: dispatches=0 and `skip_tex` was not printed. By source reading the Adreno `st_surr` refusal explains it [INFER]. |
| Is the mapping-5 541 descriptor undecodable? | No: it decodes as '422f'; the pixel format 541 is the open question. **진단 완료** for the decode (alloc = 512x512x2 matches), **미구현** for 541 sampling without the env. |

### 1.7 Change made (product commit)

`do_dispatch` (arm64_compute.c): a compute STORAGE-image binding of a mapped (type 11) texture whose description width / height are both known and differ from the image (surface) extent is refused and counted (`skip_tex` and the new `skip_mapped_view`) instead of being bound as a view of the full image. `mapped_make` now stores the description's own width / height (`mdesc_w`, `mdesc_h`; v2 +7 / +11, v1 +4 / +8, same positions as `ms_541_note`). The `g7-gpu-compute` line now prints `tex=` and `mapped_view=` (the counters existed but were not printed). Not changed: render passes, sampled bindings, a description equal to the surface, a description that was not read, every non-mapped texture, every other format. Status: **임시 안전조치** (a refusal that prevents a wrong write and a wrong write-back; it does NOT implement the 16-byte-texel view). On the Y700 the observable behaviour is unchanged (the dispatch was already refused at `st_surr`); on a device that does allow BGRA8 storage it replaces a silent wrong write.

Test: `tests/arm64-compute-mapped-view-unit.c` (lavapipe, validation on): the hand-written AIR kernel `cmp_tex_scale` (not Apple output) writes `0.5 * src` into a mapped BGRA 8x8 surface (mapping 7, one guest page, immediate write-back).
- Case A (control, description 80 = 8x8 = the surface): the dispatch runs; the guest bytes equal an independent model (`clamp(0.5 * texv)` to unorm8, byte order B G R A = channels 2 1 0 3, +-1).
- Case B (description 123, 2x8 over the 8x8 surface): must be refused; the guest surface must keep its sentinel bytes.
Before (fix reverted, same test): A pass; B: `dispatches=1 simg_binds=1 skip_tex=0 bad=256` (all 256 guest bytes overwritten). After: A unchanged; B `dispatches=0 simg_binds=0 skip_tex=1 skip_mapped_view=1 bad=0`. The expected value of B is "nothing is written", not a Metal result; it is NOT a verification of any Metal behaviour and nothing here is marked verified.

### 1.8 Next steps and device questions (task A)

1. Print `skip_tex` (done) and, per refusal, the binding index + object type in one bounded line (not done): which of the causes hit on the Y700.
2. Print the full 0x70 bytes of the first '422f' descriptor (width, height, row, first) once; confirm 512x512 and the Y / CbCr offset (alloc = 0x80000).
3. Which kernel is it? Log the kernel function name for the 8 resolved compute pipelines (the probe does this for the decode; it was not in this log).
4. For a real fix (view of the surface as 16-byte texels): a texel-buffer / SSBO alias of the staging buffer is the only Vulkan-portable representation (a BGRA8 image cannot be viewed as RGBA32UI with 4x1 texels); that is a design decision for the maintainers, not done here.
5. Whether the guest's 123 write and the 53/80 read of the same mapping happen in ONE dispatch (an in-place kernel). The existing "same texture read and written by one dispatch" check compares object pointers (`stored[a] == sampled[b]`); two refs of one mapping are two objects over ONE image, so that check does not see an in-place pair. Observed, not changed.

### 1.9 RGBA32Uint (mtl_format 123) view of a BGRA8 mapped surface: implemented (follow-up of 1.7 / 1.8 item 4)

Tags: [src] read in this tree, [H] lavapipe, [INFER] Metal semantics are inferred (no Metal oracle: "passes" below means "equals an independent CPU model of the documented inference", not "Metal does this"), [dev] nothing was run on a device.

**Design decision.** Candidates against Vulkan 1.1 / Adreno 730:

| Design | Verdict |
|---|---|
| Storage texel buffer view (rgba32ui) over the mapped staging buffer | Format support is mandatory (R32G32B32A32_UINT STORAGE_TEXEL_BUFFER) and 960 x 2160 = 2 073 600 texels is far below maxTexelBufferElements, but the translated kernel binds a 2D storage IMAGE (`OpTypeImage Dim2D`), so a texel buffer needs a different shader (Dim Buffer, 1D index y * 960 + x) and the staging buffer is not the live copy of the surface (render passes write the image; the staging buffer is only synchronised at transfers). Rejected: shader change plus a second source of truth. |
| SSBO alias with byte addressing | Same two objections (kernel is an image kernel; staging is not live), plus a manual uint4 emulation of `imageStore`. Rejected. |
| Plain image view of the BGRA8 image as RGBA32UI | Not allowed: 32-bit vs 128-bit texel class are not view-compatible (no MUTABLE_FORMAT pair), and vkCmdCopyImage between them is invalid. Impossible. |
| **Separate R32G32B32A32_UINT image of the description's extent, filled from the surface image before the dispatch and copied back after it, through a tight scratch buffer (chosen)** | Needs no shader change, no texel-buffer / SSBO limits, and no storage-image feature of the BGRA8 image (so it also works where `st_surr` applies, i.e. on Adreno 730). vkCmdCopyImageToBuffer / vkCmdCopyBufferToImage are bytes-in-memory-order, which is exactly the INFERRED mapping (texel x of row y = bytes 16x .. 16x+15 of the tight row = pixels 4x..4x+3, little-endian words). The surface image stays the one truth, so render passes, sampling and the guest write-back are untouched. Cost: two whole-surface image -> buffer -> image round trips per dispatch (3840x2160: 33 MB each way, plus 33 MB image and 33 MB scratch buffer per surface, allocated on first use). |

Row stride and padding: the surface image has no padding (tight, `width * 4`); the guest row stride (16384) and the 1024 padding bytes per row exist only in the guest pages and are handled by the existing write-back / pull (`lagfx_guest_surface_xfer`) by address maths, never by shrinking the width. The view's texel row is therefore the tight 15360 bytes. Barriers: global memory barriers around every copy, UNDEFINED -> GENERAL on the view image each time (its contents are fully overwritten by the copy-in), `lagfx_cx_record`'s existing barriers around the dispatch; the surface image stays in GENERAL as everywhere else.

**Supported configuration (MV_OK).** Type-11 object, `mtl_format == 123`, description width * 4 == surface width, description height == surface height, plain BGRA8 UNORM surface (not a '422f' plane, not sRGB, not half float), kernel storage image of class unsigned int (`texture2d<uint, write>`, new `lagfx_a64_bind_t::img_class`), the device has R32G32B32A32_UINT storage + transfer and the memory. **Refused and counted** (`skip_tex`, `skip_mapped_view` and one reason counter): float / int kernel (`mv_refuse_class`), non-BGRA8-UNORM surface (`mv_refuse_format`), any other description that differs from the surface, i.e. another format or another ratio (`mv_refuse_geometry`), the same surface named twice in one dispatch: two views, or a view plus a sampled / plain storage binding of the same mapping (`mv_refuse_alias`; no defined order against the copy-in / copy-out), device or allocation failure (`mv_refuse_device`, sticky per surface). Unchanged: a description equal to the surface or not read, every non-mapped texture, every other format, render passes, sampled bindings. The log line `g7-gpu-compute-mapview: binds= created= copy_in= copy_out= refused[...]` is printed with the compute line whenever the path was used or a view was refused; `g7-mapped-view:` is logged once per surface when its view image is created.

**Test** `tests/arm64-compute-mapped-view-rgba32uint-unit.c` (lavapipe, validation requested, CPU models, mutation-checked: removing the copy-in or the copy-out fails 6 / 11 checks): every byte of every guest page is compared. A 8x8 row 32 mode 0 (half the texels written, the others keep the guest's BGRA bytes); B 16x8 row 80 (padding preserved), mode 0 then mode 1 through two descriptions (two refs) of one mapping, one view image; C 8x8 row 48, first offset 16284 so the page boundary falls inside texel 0 of row 2, modes 0 + 1, then an fmt-80 ShaderRead (sampled) of the same mapping in a third dispatch whose RGBA8 output equals the model (GPU write -> read ordering, guest write-back included); D 64x4 row 16384 (the Y700 stride), first offset 40, four guest pages; E two descriptions in one dispatch refused; F description 3x8 refused; G float kernel refused (and the older `arm64-compute-mapped-view-unit` case B still refuses); H redefinition of the object to another mapping (new payload address) between two execs: surface B written through its own view image, surface A untouched.

| Item | Status |
|---|---|
| 123 view over BGRA8 UNORM, 4:1 width, uint kernel, lavapipe | **정상 구현** (implemented; host-tested against independent models) |
| Same on Adreno 730 / the Y700 | **정상 구현** on the host only; on the device UNVERIFIED: implemented, never run there (`dispatches=0` there); no storage image feature of BGRA8 is used, so `st_surr` should not block it [INFER]; R32G32B32A32_UINT storage / transfer support and the 66 MB per big surface on that device are untested |
| Byte order / 4:1 mapping equals Metal's | **진단 완료** as an inference only (nothing can verify it without a Metal oracle) |
| Float / int kernel, non-BGRA8 surface, other description ratio or format | **임시 안전조치** (refusal + counter, as in 1.7) |
| Two views / view + sampled twin of one mapping in ONE dispatch | **임시 안전조치** (refused; Metal's result for an in-place alias is undefined, and 1.8 item 5 is still unobserved) |
| Root change (task re-defined into another address space) for a view | not tested here, no status claimed (redefinition of the object entry is tested) |
| sRGB / half-float / '422f' surfaces with a 123 description | **미구현** |

Not verified: the kernel on the real device and whether it ever binds a 123 object with a uint kernel (the log cannot say), performance of the full-surface round trips at 3840x2160 on Adreno, Vulkan validation of the barriers beyond what the lavapipe layer run reports (no synchronisation-validation run), the memory pressure of 66 MB extra per big surface.

## 2. Task B: Adreno 730 -13 with the first failing bundles

Source: `lagfx.txt` (103 `g7-pipe-spvfeat` lines: 53 vk=0, 50 vk=-13), `export/aircapture/pipefail_*` (8 bundles), `docs/adreno730-pipeline-13-analysis.md` (classes S and U).

### 2.1 Correction to the task description and one logging defect

`g7-pipe-spvfeat` prints for PASSING pipelines as well (the hand-over note for this task assumed it printed failures only): 35 distinct passing fragment modules are in this log.
**Logging defect (diagnostic only, not fixed):** `spv_feat_log` describes `desc->vertex_spv / fragment_spv`. A pipeline built from a runtime-specialised fragment module (`g7-spec-rt`) keeps the ORIGINAL SPIR-V in those fields while the VkShaderModule is the specialised one. Three `vk=0` rows therefore show the 286 428 B module (lines 981, 9043, 29491: pipes 33 / 64 / 64) although the preceding line says `g7-spec-rt: pipeline_ref=33 uses a runtime-specialized fragment module (6500 bytes ...)` / `(10556 bytes)` / `(7672 bytes)`. They are NOT passing 286 KB modules and do not contradict the size / loop hypothesis. All other vk=0 rows were checked and describe the built module. A reader who joins spvfeat rows without the spec-rt line would conclude the 16217-instruction module builds.

### 2.2 Classification of every distinct failing pipeline [log]

| pipe_ref | class | VS (hash, B) | FS (hash, B) | FS features |
|---|---|---|---|---|
| 33, 64 | U (Uber) | a45d15bc84a67bd0, 7996 | 9db3095d2225882b, 286428 | 16217 instrs, 56 fn, calls=162, loops=14, ptrchain=72, extinst=415, img_sample=72, img_rw=2, img_query=48 |
| 59, 53, 156, 203 | S | ac57a54d18374262, 1628 | 87ecc05959232c29, 1272 | 77 instrs, loop-free, no calls |
| 160, 205 | S | same | 82b64223a3cdb30d, 2256 | 123 instrs, img_rw=1 |
| 61 | S | same | 7681f866453c6470, 3208 | 182 instrs |
| 200 | S | same | c5603f90c2c6570c, 3060 | 176 instrs |

Total 10 distinct pipe_refs (2 U + 8 S), 6 failing pipelines in the final census (`pso_build_failed=6`, pso_resolved=58, pso_built=80 in the last census line; the counters count first-attempt builds, not refs). All 8 class-S pipelines were recovered by fallback variant 4 ("the original failed; BUILT with unread Location inputs removed", `g7-pipe-built ... variant=4`, 5-42 ms). Both Uber pipelines render through `g7-spec-rt` modules of 6500 / 7672 / 9420 / 10556 B (build_ms 9-19); the original builds always return -13 (`pipeline-fallback: SSA-promoted fragment variant also failed to build (340 of 353 locals promoted)` x6).

### 2.3 Is there a small loop-free pipeline that still fails? Yes, but only through the VS (class S)

Breaking the size / loop hypothesis for the FRAGMENT stage would need a small, loop-free FS that fails with a VS that passes elsewhere. None exists in this log. The failing small FS modules (1272 B and up) all pair with VS `ac57a54d` (or a variant of it) only. New, stronger discriminator from the full vk=0 / vk=-13 tables (77 distinct (vs, fs, result) rows):

| VS `in_loc_unread` | vk=0 | vk=-13 |
|---|---|---|
| 0 | 15 (2 of them are the spec-rt-misattributed Uber rows of 2.1) | 22 (all with the 286 KB Uber FS or a stub VS + real FS = matrix row M11b, "inconclusive" by the matrix's own text) |
| 1 | 21 | 0 |
| 2 | 0 | 19 |

So in this log "exactly two unread Location inputs" (Locations 1 and 2, `desc.vtx_in_src_unfed 0 1 1 0`) fails 19 / 19, including with a 128-byte stub FS (matrix M11a for pipe 59) and with FS variants of 424 / 552 B, and "one unread input" passes 21 / 21 (VS `168ce363`, 2048 B, 4 inputs, 15 builds; `775460cc` and `f96f26ca` too). That refines the 12-05 conjecture ("dead inputs are sufficient") to "two unread inputs", or to something that correlates with them (two adjacent v2float inputs): which Locations the passing one-unread VSs leave unread is NOT in the log (spvfeat prints the count only). Class S is therefore still a VS-side effect, independent of FS size. VS variants with FConvert=0 (`c552ba52`, `726a805d`) also fail, so the half round trip is not needed.

Loops alone are not the Uber trigger: pipes 99 and 118 build with FS `13d666f5` / `3ae79297` (8548 / 8196 B, 523 / 504 instrs, **loops=2**, from the `block-dispatch loop` lowering, `g7-air-cfg ... nontrivial_sccs=2`). Calls = 0 and ptrchain = 0 in those, so size, calls, 14 loops and ptrchain=72 of the Uber FS remain confounded as before (nothing new splits them).

### 2.4 Matrix rows on the real device (first time with this APK) [log]

Uber pair (vs a45d15bc / fs 9db3095d): M0, M2 (1.3), M3a/b, M4a/b, M6a, M9g/h/j, M11b, M17..M23 incl. the `*v` / `*f` scope rows all FAIL; **BUILT = M11a (real VS + stub FS) and M16 (stub + stub)**. So the failure needs the real fragment stage; the real VS builds alone. Pair `ac57a54d / 87ecc059`: M11a FAIL (real VS + stub FS fails: the VS alone is enough), M16 BUILT, **M22, M22n, M23 BUILT** (unread inputs removed). These agree with ledger 248 and the 12-05 doc; the Y700 now reproduces them with APK 0.2+b90edc2.

### 2.5 Host reproduction of the bundles [H]

All eight bundles: `spirv-val --target-env vulkan1.1spv1.4` accepts vs.spv and fs.spv of every bundle (0 messages). `examples/pipeline-repro <bundle>` on lavapipe: "AS-IS REBUILD x3: OK, OK, OK -> does NOT reproduce (recorded -13)" for all eight (layouts 2 / 3 / 32 bindings, binding-table keys equal the bundle's). So there is **no host-reproducible cause** (no invalid SPIR-V, no host-visible state error). The bundle `state` files record `dev.name Adreno (TM) 730`, `driver_info Driver Build: 700cfb7ebe`, caps_enabled 18086046; for pipe 59 `desc.vtx_in_src_unfed 0 1 1 0` and the SPIR-V declares Locations 0..3 with Locations 1 / 2 never loaded (confirmed in `spirv-dis`). No speculative translator change is proposed.

### 2.6 Concrete remaining device questions

1. Which two Locations are unread in the passing one-unread VS (`168ce363`, `775460cc`, `f96f26ca`)? (extend spvfeat with the unread-location list; only the count is logged today.)
2. M22-inverse (ledger "next device question 3"): a VS with exactly ONE unread Location that today passes, plus one more dead input: does it flip to -13? Decides "two" vs "adjacent / v2float" vs "count".
3. Does the failure follow the VERTEX INPUT STATE (attrs 29@16 and 29@24 declared but unread) or the shader declaration? M22 removes the shader variables and keeps the state and builds, so the shader declaration is the trigger; M22n also drops the decoded attributes and builds as well.
4. Uber: run `pipeline-repro` on the Y700 with the 8 bundles (never run on a device) and the never-run reduction rows (loop skip LKALL, YSINK, FBKDL) to separate loops / size / calls / ptrchain. The 2-loop 8 KB FS that builds (99 / 118) is the small-loop control.
5. Fix the spvfeat attribution for spec-rt (log the module that was built) so that the next log has no ambiguous vk=0 rows.

### 2.7 Status

| Item | Status |
|---|---|
| Class S, fallback variant 4 recovery (8 of 8 pipelines in this log) | **임시 안전조치** (works; the mechanism is not understood) |
| Class U, spec-rt fallback (2 pipelines, 4 spec modules) | **임시 안전조치** |
| Class U root cause (size / loops / calls / ptrchain) | **진단 완료** as far as host data allows: not reproducible on lavapipe, SPIR-V valid, confounded features; **미구현** (no fix) |
| Class S discriminator "two unread inputs" | **진단 완료** (19/19 fail, 21/21 pass with one; Location identity unknown) |
| spvfeat rows for spec-rt-built pipelines | **진단 완료**: defect found, not fixed |
