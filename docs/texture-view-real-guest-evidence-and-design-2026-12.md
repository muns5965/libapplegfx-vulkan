# Texture views: what the real macOS guest runs show, and a minimal lagfx design (December 2026)

Status: DOCS ONLY. Nothing under `src/` or `tests/` changed. No build, no run, no new APK. Task 1 is evidence from files already on this host (read-only); task 2 is a design.
Labels: [log-shows file:line] = read in a raw log; [source-says] = read in code (lagfx worktree commit 5cfa904, Henge checkout branch `cw`, read-only); [inferred] = reasoning from those, not shown by a run; [not checked] = not verified; [spec] = Vulkan / Metal rule from memory of the specifications, not re-read.
Correction of my earlier audit (`texture-view-swizzle-input-audit-2026-12.md` section 4, "no capture or log file is on this host"): that was wrong for the runs of 12-08 and later. The raw `g7_lagfx_*` / `g7_cboot_*` logs and the export zips ARE on this host under `/mnt/user-data/uploads/` (zips unpacked by me into the new directory `/tmp/tv-x/`; cited below by upload file name, the line numbers are those of the upload). The Nov 26 / 27 runs R1 / R2 (`/tmp/x231501`, `/tmp/x230109`) are still absent.

## 0. Answer

1. Is there ANY existing record of a guest draw skipped because it bound a refused view (`c_type > 0`)? NO. In all 7 runs with raw logs the counters that would show it are zero: no `texwhy[...]` list printed at all (it is printed only when non-zero), `desc ... unbound=0(... tex=0 texview=0 ...)`, no `g7-gpu-tex-unbound` line, `draws_skipped == no_pipeline` in every run (no draw was skipped for a descriptor reason), `g7-draw-acct` `bind_failed=0 other=0` (section 1.3). The builds of all 7 runs contain the `texwhy` split (commit a514b11, 2026-11-26) and the pre-pass mirroring of unlisted sampled textures (d14341b), so a refused type-8 view bound by a draw would have printed `texwhy[c_type=N]` (section 1.2).
2. What the zeros do NOT show: that the guest never creates views. A view that is created but never bound by a tag-114 / 129 texture record leaves no trace; `linear_unsupported` / `bad_object` (`arm64_resources.c:1711-1714`) are not printed by any diagnostic line; the lagfx log has no per-object tag histogram. So the verdict is: **no draw in 7 runs is known to have bound a refused view; whether the real guest creates views at all is "evidence absent"** (section 1.6).
3. Devices: Adreno 840 (1 run, 12-08 14:57) and Adreno 730 (6 runs). The vkdev line only says the GPU; the labels S26 Ultra (840) and Y700 (730) are [inferred] from the corner-analysis document's naming (`corner-artifact-analysis-2026-12.md` line 9: "12-13 Y700 log (e1aef4a0)", Adreno 730 in that log). No S23 Ultra (Adreno 740) run exists in this material.
4. The lost draws that DO exist (169 of 64,501 executed draws over the runs) are all pipeline-build failures (`-13` on fragment shaders of 286,428 / 3,208 / 3,060 / 2,256 / 1,272 bytes, spec-module variants); none is a texture or view problem (section 1.4, 1.5).
5. Design (section 2): view object = a small record `{parent key (task, ref, generation), Metal format, type, level range, slice range, swizzle}`; the VkImageView lives in a cache of the PARENT object (so it is destroyed with the parent's image), keyed by `(vk format, view type, ranges, mapping)`; the executor asks `sample_view_for` with the view's key; sRGB / BGRA views need MUTABLE_FORMAT at parent creation. Smallest first step is observation only (count + raw record bytes of refused view tags) and needs an APK: NOT approved now.

## 1. Evidence

### 1.1 Material searched

| source | what | result for views |
|---|---|---|
| `/mnt/user-data/uploads/*g7_lagfx_*.txt` (7 files, 1,154 to 237,628 lines) | lagfx logs, runs 12-08 .. 12-13 | no `texwhy[`, no `c_type`, no `g7-gpu-tex-unbound`, no `g7-blit-reject` (greps over all 7; count 0) |
| `/mnt/user-data/uploads/*g7_cboot_*.txt` (7 files) | VM logs that also carry the `g7-gpu-*` lines | same, count 0 |
| 13 zips (`g7_run_*`, `g7_export_*`), unpacked in `/tmp/tv-x/` | same logs again, `perf`, `dump/index.txt` (4 exports with a GPU dump: 12-08 14:57, 12-08 20:20, 12-11, 12-12 02:45), `aircapture/` (3 exports) | dump index: section 1.6 |
| `/mnt/user-data/uploads/*attachment.txt` (199 files) | planner / reviewer reports pasted as text (Korean), not logs | second hand; they repeat the "20 not comparable" and "implementation gap" statements (e.g. `bc1d7a5e-attachment.txt:5`), no raw guest data |
| Henge `docs/research/census.md`, `followup-ledger.md`, `format-audit.md`, `unnorm-usage-gaps-data.md` | R1 / R2 (Nov 26) numbers, second hand | R1 texwhy `not_mirrored=30, slot_unbound=3`, no `c_type` (`census.md:131`, `unnorm-usage-gaps-data.md:40`); O05 "0 seen" (`census.md:127`) |
| lagfx `docs/corner-artifact-analysis-2026-12.md`, `black-frame-after-gap-2026-12.md`, `spec-nomatch-*.md` | my earlier readings of the same logs | cited where used |
| capture / replay files | `cap_*.bin` in 4 exports | the capture format has no view fields (`src/protocol/arm64_capture.h:56-90`, per my earlier audit); not opened again |

Not on this host: R1 / R2 raw logs and dumps, any S23 run, the 12-11 .. 12-13 `g7_run_*` frames of runs other than those listed.

### 1.2 What a refused view would have looked like in the logs [source-says]

* A type-8 texture entry with payload tag 7 / 8 / 0x1b goes to `MKFAIL(TEXWHY_C_TYPE); goto bad_linear` (`arm64_resources.c:1691`), memoised per (task, ref, 12 entry bytes) in `m->fail[128]` (`:3181`). A draw whose tag-114 / 129 texture record names that ref finds no object and `tex_miss` counts `desc_unbound_why[3]` and `desc_tex_why[c_type]` (`arm64_exec_run.c:1408`, `:1285-1290`); the skip is `draws_skipped++` WITHOUT `no_pipeline++` (`:1709`).
* Printed as `texwhy[... c_type=N]` appended to the `g7-gpu-pipe` line, only when non-zero (`src/protocol/diag.c:547`), plus one `g7-gpu-tex-unbound: why=c_type ... entry_type=8 kind=linear_texture mtl_format=0 size=0x0` line per distinct texture (first 8; `arm64_exec_run.c:1293`). For a view tag the diagnostic peek leaves format and extent 0 (`arm64_resources.c:3155-3162`), so a view would be recognisable by `entry_type=8 mtl_format=0 size=0x0`.
* Unlisted sampled refs are made before the pass opens (`lagfx_a64_res_prepare_sampled`, commit d14341b, 2026-11-26 23:16): so a refused view is memoised as `c_type`, not reported as `not_mirrored`. A host test asserts exactly this counter path (`tests/arm64-pipe-unit.c:790`: `desc_tex_why[TEXWHY_C_TYPE] == 1`, there for an unsupported texture type), so the counter works.
* The same path as a drawn skip for other consumers: blit (`g7-blit-reject`, `arm64_resources.c:2053`), compute (`g7-gpu-compute ... skipped[unbound=...]`), tile (`g7-gpu-tile ... skipped[unbound=...]`). All zero where printed (section 1.3).
* Coverage limit [not checked]: textures reached through paths other than tag 114 / 129 records (argument buffers / gathered buffers: `g7-gpu-ext buf[gathered=717 ...]` is non-zero in the 12-13 09:50 run) are not covered by this counter path; whether the guest puts texture handles there was not checked.

### 1.3 Final counters per run [log-shows]

"Final" = the last `g7-gpu-run` / `g7-gpu-pipe` line in the file (cumulative since run start; a run ended by quit may have drawn after its last periodic line). GPU = from the `g7-vkdev` line.

| run id | GPU | lagfx build | line cites (upload file) | draws / skipped / no_pipeline | `desc unbound(... tex texview ...)`, texwhy, tex-unbound lines | pipe `build_failed` | `g7-draw-acct` lost [none_set unresolved build_failed bind_failed other] |
|---|---|---|---|---|---|---|---|
| 20261208-145711-397 | Adreno 840 | e61b466 | `3f84941a-...1796709431397.txt:7394` (run), `:7403` (pipe) | 599 / 0 / 0 | `unbound=0(buf=0 input=0 simg=0 tex=0 texview=0 samp=0)`, none, 0 | 0 | line absent (older build) |
| 20261208-202042-381 | Adreno 730 | e61b466 | `45016286-...1796728842381.txt:148129`, `:148140`, spec `:148133` | 14293 / 105 / 105 | same zeros, none, 0 | 2 | absent; `legacy[draws_dropped=105]`, `cfg_no_exact_match=76` |
| 20261211-001843-269 | Adreno 730 | c0c489e | acct `db1f7e97-...1796915923269.txt:1154`; run / pipe from cboot `93754f4a-...:3674`, `:3684` | 2286 / 24 / 24 | same zeros (cboot snapshot), none, 0 | 2 | lost=24 [0 0 24 0 0] |
| 20261212-024528-602 | Adreno 730 | 6742522 | acct `df7f68e5-...1797011128602.txt:1195`; pipe from cboot `8b46dfc0-...:6440` (a snapshot, the cboot has 7,379 lines) | 9743 executed / lost 5 | same zeros at the snapshot, none, 0 | 2 | lost=5 [0 0 5 0 0] |
| 20261212-090856-294 | Adreno 730 | 6742522 | `dbfa2916-...1797034136294.txt:7853`, `:7864`, `:7868` | 821 / 0 / 0 | same zeros, none, 0 | 2 | lost=0 |
| 20261213-024144-876 | Adreno 730 | dbe3525 | `e1aef4a0-...1797097304876.txt:237607`, `:237618`, `:237626` | 35952 / 31 / 31 | same zeros, none, 0 | 2 | lost=31 [0 0 31 0 0] |
| 20261213-095021-273 | Adreno 730 | 6b16e98 | `f7ed1f12-...1797123021273.txt:35533`, `:35551`, `:35561` | 807 / 4 / 4 | same zeros, none, 0 | 6 | lost=4 [0 0 4 0 0] |

Quoted fragments: `desc[sets=701 unbound=0(buf=0 input=0 simg=0 tex=0 texview=0 samp=0) ...]` (`f7ed1f12...:35551`); `draws=807 draws_skipped=4 ... no_pipeline=4 ... obj_unsupported=0` (`:35533`); `obj_made[tex=483 other=693]` (`:35551`). `g7-gpu-tile ... skipped[... unbound=0 ...]` is zero in the 5 cboot files that print it with a skip block (a 6th prints it too, 12-13 09:50, also zero); `g7-gpu-compute ... skipped[no_pipe=0 unbound=0 ...]` is printed only in the 12-13 09:50 cboot (zero); for the other runs compute / tile skips are [not checked] beyond that. Totals: 64,501 executed draws, 169 skipped, all 169 `no_pipeline`.
`obj_unsupported=0` in all 7 final run lines. Caution: that counter is for samplers / serialized objects the exec table cannot build and linear render targets, NOT for a refused view tag inside a texture entry (`arm64_exec_run.c:486, 559, 1823`; my earlier audit section 4). It is no evidence for views. `obj_table lookup_miss` (61 .. 301) is also no evidence: it counts every failed lookup (`arm64_resources.c:3117`).

### 1.4 The lost draws, exact lines and causes [log-shows]

* "4 lost draws" and "pipeline failures 4 (total 6)" = run 20261213-095021-273 (`f7ed1f12-...:35533`, `:35551`, `:35561`). The pasted report line is `08192b5c-attachment.txt:154`: "특화 파이프라인 생성 실패는 여전히 4건이고 전체 파이프라인 생성 실패는 6건입니다" (specialised pipeline creation failures 4, all pipeline creation failures 6). The log counters: `g7-spec-fs: ... pipeline_create_failed=4 ... cfg_no_exact_match=48` (`:35537`), `built=111 build_failed=6` (`:35551`), `legacy[pipes_refused=0 draws_dropped=4 gap_passes=0]` (`:35551`), `g7-draw-acct: ... lost=4 [none_set=0 unresolved=0 build_failed=4 bind_failed=0 other=0]` with `key=4500000000000000{... lost=3}` and `key=4300000000000000{... lost=1}` (`:35561`). Cause given: `vkCreateGraphicsPipelines` returned `VK_ERROR_UNKNOWN(-13)` (`pipeline-build-fail: result=VK_ERROR_UNKNOWN(-13) ...`, first at `:482`; fragment sizes 1272 / 3208 / 286428 / 2256 / 3060 bytes, `distinct_failures=1..8`). The four draws were lost at +50..+60 s (first `draws_skipped=4` at `:19135`, `g7-gpu: t=+60s` at `:19128`); `black-frame-after-gap-2026-12.md` section 6 and `followup-ledger.md:3649` agree ("the 4 lost draws and 4 pipeline failures fall in 10-60 s").
* 31 lost: run 20261213-024144-876: `lost=31 [... build_failed=31 ...]`, `key=2600... lost=29`, `key=2800... lost=2` (`e1aef4a0-...:237626`), `cfg_no_exact_match=31`, `draws_dropped=31`; both pipelines are vs=VfxXgh / fs=A2Xghfc (286,428 byte fragment module) (`corner-artifact-analysis-2026-12.md` section 2).
* 24 lost: run 20261211-001843-269: `lost=24 [... build_failed=24 ...]` keys 0x27 (4) and 0x2b (20) (`db1f7e97-...:1154`); `cfg_no_exact_match=24` (cboot `:3677`). 5 lost: run 20261212-024528-602: `lost=5 [... build_failed=5 ...]` key 0x1f (`df7f68e5-...:1195`) = the "5 lost draws, 3 masked keys" of `spec-nomatch-y700-2026-12.md`. 105 lost: run 20261208-202042-381, `no_pipeline=105`, `draws_dropped=105` (`45016286-...:148129`, `:148140`); `cfg_no_exact_match=76` (`:148133`); how the remaining 29 split between spec no-match and the 2 failed builds is [not checked] (that build has no `g7-draw-acct`).
* 0 lost: runs 12-08 14:57 and 12-12 09:08.
* The black-L corner and black-frame notes: `corner-artifact-analysis-2026-12.md:9` (the user's photo has no matching run export), `:39` (item 1: guest swizzle and view objects "Not applied ... Effect on the HUD: [unproven]"), `:49` (a missing view / swizzle feature is listed as one of three unproven candidates); the black frame after the gap has "all draws executed, no lost draw in the window" (`black-frame-after-gap-2026-12.md:35`). None of these is tied to a view by any log line.

### 1.5 Cause category -> could it be a view problem?

| cause / symptom | seen in | counter that shows it | view-related? |
|---|---|---|---|
| pipeline build `-13` (A2Xghfc / Vfx 286,428-byte FS, fbfetch variants, small FS) -> `build_failed` | all Adreno 730 runs (2 constant + 4 in the last run) | `build_failed`, `pipeline-build-fail`, draw-acct `build_failed` | NO. Pipeline creation takes shader modules and layouts, no image view [source-says]; `fbfetch-vs-minus13.md` / `pipe13-analysis.md` (Henge) tie it to input-attachment reads |
| spec-module no exact match (`cfg_no_exact_match`) | 76 / 24 / 19 / 31 / 48 | `g7-spec-fs` | NO (shader config byte mask) |
| `pipeline_create_failed` of a specialised module | last run, 4 | `g7-spec-fs` | NO |
| no pipeline set / unresolved / bind failed | 0 in all runs | draw-acct `none_set unresolved bind_failed` | NO |
| texture slot unresolved (`tex`, split by `texwhy`) | 0 in all 7 runs; R1 (Nov 26): 33 = not_mirrored 30 + slot_unbound 3 | `desc tex`, `texwhy[...]`, `g7-gpu-tex-unbound` | YES, this is the one counter a refused view would raise (`c_type`); zero in all runs here. R1 numbers are second hand and predate d14341b; their tex-unbound lines carried readable linear formats (`format-audit.md:22-23`), which a view tag would not (peek leaves 0) |
| view creation failed (`texview`, `desc_unbound_why[4]`) | 0 | `desc ... texview=` | YES (view of an existing texture), zero |
| descriptor / unaligned / feedback skips | 0 | `desc ... unaligned feedback failed` | `feedback` could be a view case later (section 2.5), zero now |
| view swizzle / pixel-format view IGNORED (v2 description +0x23..+0x26, or a view accepted as something else) | unknown | NO counter (the bytes are never read, `arm64_resources.c:1618-1621`) | YES, and invisible: wrong colour, not a lost draw |
| black L on window / HUD corners | frames of 12-12 02:45 | none | UNPROVEN (`corner-artifact-analysis-2026-12.md:49`) |
| black frame after the 30 s gap | 12-13 09:50 | none | NO lost draw there; content unproven |

### 1.6 The dump indexes [log-shows], and "evidence absent"

`dump/index.txt` of the four exports with a GPU dump has `res task=.. ref=.. type=.. size=.. tag=0x..` lines for resource-list entries of types 1, 2, 8, 9, 19 (`src/protocol/arm64_dump.c:295`). Tally of `res type=`: 12-08 14:57: 67 x type 1, 19 x type 2; 12-08 20:20: 248 / 63; 12-11: 313 / 42; 12-12 02:45: 363 / 46. **No `type=8` and no `type=9` line in any of the four** (so no linear texture and no view entry was in a dumped resource list), and the logged draws are only 16 per run (`draw n=...` lines), so the dump neither proves nor refutes views bound outside the resource lists (the d14341b case). A tally of the 16-draw `ftex[]` refs against the `res` lines left 3 to 6 of 8-10 sampled refs per run with unknown entry type.

Verdict: **raw capture of the texture-view records (tag 7 / 8 / 0x1b bytes) is absent.** No file on this host contains the bytes of a type-8 view entry, and no lagfx build logs the tag of a refused entry. What a future run would need to contain to answer "does the real guest create or bind views":
1. Existing-build material (no code change): the `g7_lagfx_*` / `g7_cboot_*` logs with the `g7-gpu-pipe` line (`texwhy[...]`, `desc ... tex= texview=`), `g7-gpu-tex-unbound` lines, `g7-gpu-run`, `g7-draw-acct`; and the GPU data dump ON (`dump/index.txt` `res type=8 tag=...` lines, listed entries only). A workload beyond the macOS installer / language-list phase of these runs is what could differ [not checked what the guest draws later].
2. Not available from any current build (needs a code change = APK, not approved): one record per refused type-8 entry with the payload tag and the raw 12 + 40 record bytes; a count of type-2 entries whose v2 description bytes +0x23..+0x26 are non-zero; a count of type-8 entries created but never sampled.

## 2. Design: minimal view support in lagfx (no code)

### 2.1 Input (guest record) [source-says Henge `devices/pvg_metal.m:648-662`]

Type-8 entry, payload `{tag, size, ref, parent ref, format u16, type u16, levels {u64 base, u64 count}, slices {u64 base, u64 count}, swizzle[4]}`; tag 7 = pixel format only (whole texture, same type), tag 8 = + type / levels / slices, tag 0x1b = + swizzle. Henge's rules: all-zero or any value > 5 in the swizzle field = identity (`safe_swizzle`, `:296-311`); the view shares the parent's surface (`o->surface = parent->surface`, `:654`). The layout has never been seen in guest data [not checked, section 1.6].

### 2.2 Object model and aliasing

* Decoder: in `obj_make` replace `MKFAIL(TEXWHY_C_TYPE)` for tags 7 / 8 / 0x1b (`arm64_resources.c:1691`) by a view decoder: size check (>= 12 + 4 + 4 + 8 + 16 + 16 + 4 bytes), parent lookup by `(task, parent ref)`, range checks against the parent (as `lagfx_a64_res_make_sub_view` already does, `:2905-2927`), format class check (2.4), type check (2D, 2D array only at first; cube / 1D / 3D / MSAA / depth-stencil parents refused with a NEW counted reason, never a silent identity).
* The object stores a KEY, not a pointer: `{parent task, parent ref, parent generation, Metal format, vk format, view type, base mip, mip count, base layer, layer count, VkComponentMapping}`; `kind = LAGFX_A64_TEXTURE` with a `view_of` marker, no image, no memory, no upload pages. A view of a view is flattened at creation (compose ranges: base = parent base + view base; compose swizzle: apply the outer selectors to the inner mapping).
* The VkImageView itself is created lazily by the executor and CACHED IN THE PARENT (a small array on the parent object next to `mview` / `aview` / `view3`, `arm64_resources.h:104-108`), keyed by `(vk format, VkImageViewType, ranges, mapping, usage)`. Reason: the existing lifetime machinery (`obj_free` destroys every cached view, then the image, `arm64_resources.c:490-510`; `forget_views` first removes framebuffers that reference a view, `:481-488`) then covers views of views without a child list: a Vulkan view can never outlive its image.
* Same image, same memory: sampling a view reads what upload / blit / render wrote into the parent (the helper's documented aliasing, comment at `:2905`). All coherence bookkeeping stays on the PARENT: a view bind must run the parent's first-use upload, `life.rd_n`, linear re-pull (`lagfx_a64_res_linear_fresh`, `arm64_exec_run.c:1415`) and `host_valid` logic; `lagfx_a64_res_sample_view` takes the object it is given (`arm64_resources.c:2867`), so the view path must forward to the root object first.

### 2.3 Lifetime and ownership

* Parent destroyed before the view (guest 0x25 forget, task drop, replaced table entry: `obj_rel[replaced forget_0x25 drop_task]`): the view record becomes stale. At bind time the executor resolves the parent through `(task, ref)` and compares the generation; mismatch -> a new counted reason (`view_parent_stale`), the draw is skipped and counted like any unresolved texture. This also covers resource recycling: the object table re-uses slots (`obj_table ... reused=1076` in `f7ed1f12-...:35551`), and a Metal ref can name a new texture after the old one is gone.
* Parent in limbo (device not provably idle, `arm64_resources.c:513-520`): the whole parent incl. its cached views stays; nothing new.
* Mirrored / shared textures: a type-11 mapped texture's image is owned by the shared surface (`o->ms`, `msurf_unref`, `:494-498`); a view of it is sampled-only and aliases that image; the view record needs no own refcount because the image outlives every cached view of its parent object. A view must not mark the surface dirty: no render / storage / blit-destination use of a view in the first version (refuse with a counted reason; Metal allows render to a view, [not checked] whether the guest does).
* IOSurface-backed images: on the arm64 path the mapped image is created by the same `create_image` as every guest texture (single `vkCreateImage` site, `arm64_resources.c:828`, `:831`), so MUTABLE_FORMAT there is the same change as for ordinary textures. `src/vulkan/iosurface.c` (x86 path, maps only 70 / 80) is not involved [source-says: `arm64_resources.c:407`]. How the shell frame consumer uses the mapped image's format is [not checked].
* The failure memo `m->fail[128]` (`:3181`) is keyed by (task, ref, 12 entry bytes); a view that failed because its parent was not yet created must not be memoised as permanent (retry when the parent exists).

### 2.4 Format and flag rules

* Pixel-format views need the PARENT image created with `VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT` (+ `VkImageFormatListCreateInfo` where available, core 1.2 / `VK_KHR_image_format_list`) [spec]. Today only the BGRA8 storage surrogate has it (`st_surr`, `arm64_resources.c:815-826`). The view formats are known only when the view record arrives, which can be AFTER the parent exists. Options: (a) set MUTABLE_FORMAT on every 8-bit RGBA / BGRA texture whose usage permits (cost: lost compression on some GPUs, [not checked] on Adreno / Mali); (b) a decided-at-creation list from the guest usage bit (not checked whether the guest sets one); (c) refuse the format view of an existing image and count it. Smallest first version: (c) + same-format views only; format views as a second step with (a) behind a device answer from `vkGetPhysicalDeviceImageFormatProperties2`, as the surrogate does.
* Compatibility: 32-bit class: R8G8B8A8_UNORM / _SRGB, B8G8R8A8_UNORM / _SRGB are mutually viewable; R8_UNORM / R8_SRGB (8-bit class); RG8 (16-bit class) [spec]. The Metal table has them as distinct formats (`src/vulkan/pixfmt.c:32-33`: 70 / 71 / 80 / 81, 10 / 11, 30 / 31). A view whose format is outside the parent's class is refused and counted. Usage of an sRGB view: no STORAGE (use `VkImageViewUsageCreateInfo` restricted to SAMPLED; `view_usage()` at `:2813-2817` already does this for the surrogate and must be generalised).
* `VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT`: only for compressed <-> uncompressed views; none of the 20 fixtures needs it; not used.
* Device facts [log-shows]: Adreno 730 reports `api=1.1.128`, so core 1.2 `VkImageFormatListCreateInfo` is not core there; whether `VK_KHR_image_format_list` / `VK_KHR_maintenance2` are advertised is [not checked]. Adreno 840 / Turnip reports api 1.4.368.

### 2.5 Component mapping, A8, border colour

* Metal swizzle raw values (0 zero, 1 one, 2 r, 3 g, 4 b, 5 a; same numbering as `VW[]` in `tests/metal-ref-views-lavapipe.c:53`) map to `VK_COMPONENT_SWIZZLE_ZERO / ONE / R / G / B / A`. Henge's identity rule for all-zero / > 5 is applied first.
* A8Unorm interaction: lagfx already gives an A8 texture the fixed mapping (0,0,0,R) on an R8 image (`arm64_resources.c:2840`, `:2858-2860`, `:2924`). A guest view over an A8 texture applies its selectors to Metal's RESULT (0,0,0,a): composed table for selector s: ZERO -> ZERO, ONE -> ONE, R / G / B -> ZERO, A -> R (Vulkan selector on the R8 image). Formats with missing channels otherwise behave the same in Metal and Vulkan (R8 -> (r,0,0,1)), so the Metal selector passes through. [inferred from Metal semantics; case 8 `r8-swz-000r` equals `read-a8unorm.bin` byte for byte, measured in my earlier audit section 5]
* Border colour: `docs/metal-sampling-border-vs-vulkan-2026-12.md:97-100`: a custom border colour or opaque-black border with a non-identity view swizzle is undefined in the base specification; `VK_EXT_border_color_swizzle` is the remedy and is advertised by Turnip, unknown for the Qualcomm proprietary driver. With views the number of such combinations grows from "A8 only" to "any view with a swizzle", so the first version should either (i) apply a non-identity view swizzle only for samplers whose address mode is not clamp-to-border / clamp-to-zero, counting the rest, or (ii) require the extension. `tests/corner-boundary-lavapipe.c` (section A in `corner-artifact-analysis-2026-12.md`) is the host check; the device check needs the probe of `android-sampling-probe-2026-12.md` (APK, not approved).

### 2.6 Executor binding

* Keep the descriptor shape: a sampled image descriptor `{VK_NULL_HANDLE, view, GENERAL}` (`arm64_exec_run.c:1429`). The change is only WHICH view `lagfx_a64_res_sample_view_for(x, t, dim3, arr, base_only, &flags)` returns for a view object `t`: the parent's cached view for `t`'s key, type chosen from the shader's declared dimensionality as today (a mismatch keeps counting `ext_tex_dim_mismatch`, `:1419`); a sampler with unnormalised coordinates needs one level / one layer (`base_only`, today `LAGFX_A64_SV_MIPS_DROPPED`), the view's own range then clamps to its first level.
* Descriptor-set cache key: `MIX(t->gen)` (`:1430`) must also mix the parent's generation and the view key, otherwise a recycled parent re-uses a set that points at a destroyed view.
* Feedback check `fb |= t == r->rts[k]` (`:1410`) must compare the ROOT object: sampling a view of an attachment being rendered into is the same feedback hazard.
* `lagfx_a64_res_make_sub_view` (`:2905-2927`) stays the single builder; it gains optional `vk format` and `VkComponentMapping` inputs and keeps its host-tested refusals. Unit consumers: `tests/arm64-exec-texview-unit.c:336-440` already puts a helper-made view into the object's slot and draws through the real path.

### 2.7 Existing tests that cover the pieces

| piece | existing test |
|---|---|
| sub-range view, real draw path, whole chain / array | `tests/arm64-exec-texview-unit.c` (helper at `:336-440`, validation layer when `LAGFX_VK_VALIDATION=1`) |
| unresolved texture reasons incl. `c_type` | `tests/arm64-pipe-unit.c:770-795` (the assertion `desc_tex_why[TEXWHY_C_TYPE] == 1` must be kept for a still-refused type and a view case added) |
| format table, class, sRGB flag | `tests/arm64-texfmt-unit.c`, `src/vulkan/pixfmt.c` checks |
| surrogate with MUTABLE_FORMAT / view usage | `tests/spv-storage-swizzle-lavapipe.c`, `tests/arm64-exec-texview-unit.c` |
| object table, release, limbo, record scanning | `tests/arm64-exec-res-unit.c`, `tests/resource-unit.c`, `tests/object-resolver-scan-unit.c` (a view's parent ref is in the payload, not in the exec's resource list: the scanner must not drop it) |
| mapped textures / write-back | `tests/arm64-surface-writeback-unit.c`, `tests/sync-mapped-wb-lavapipe.c` |
| MSAA refusal | `tests/arm64-msaa-guest-unit.c` |
| A8 + border | `tests/corner-boundary-lavapipe.c` |
| the 20 Apple cases | `tests/metal-ref-views-lavapipe.c` (rows 1-10 currently `mr_case_nc`, `:128-130`) |

### 2.8 Stepwise test plan with the 20 Apple fixtures (`tests/metal-ref-views-lavapipe.c`)

Marked: T = test-side only, S = needs `src/` (not approved).

| step | change | expected |
|---|---|---|
| T0 (T) | add `mr_put_view(ref, vpn, parent, tag, fmt, type, levels, slices, swizzle[4])` to `tests/metal-ref-exec.h` (forges the type-8 entry; model: `mr_put_tex` `:17`); in the views test run each of the 10 views as a forged tag-0x1b record bound with tag 114 on the product as it is today | `texwhy[c_type]` = 1, `linear_unsupported` +1, draw skipped, readback unchanged; the table prints "product refuses the view record" for 20 cases instead of "no lagfx input" |
| T1 (T) | format aliases for rows 8, 9, 10 (A8 / BGRA8 / sRGB texture holding the same bytes; audit section 6A) in their own column | rows 9 exact, row 10 within abs:2e-3; reported "format alias, not the view path" |
| S1 | decoder accepts tag 0x1b with identity swizzle and same format (rgba8-base through a REAL view record) | `view-rgba8-base-sample|read` through the view path equal to the existing base result (the two compared cases, must not regress) |
| S2 | swizzle: rows 1-8 (`rgba8-swz-*`, `r8-swz-*`) | 16 cases flip from `nc` to compared (class documented for sample, observed-hardware for read, tolerance abs:1e-6) |
| S3 | A8 composition: R8 view of an A8 texture with each selector | equals the model table of 2.5 and, for `000r`, `read-a8unorm.bin` |
| S4 | pixel-format views (rows 9, 10) with MUTABLE_FORMAT on the parent | 4 cases compared (sRGB abs:2e-3); negative control: parent created without the flag -> refused, counted, no pixels |
| S5 | negative controls / mutations: `LAGFX_TEST_MUTATION=2` ignores the swizzle -> rows 1-8 must FAIL (registered like mutation 1, `:34`); view with out-of-range level / slice, cube type, MSAA parent, format outside the class -> counted refusal, no Vulkan error |
| S6 | lifetime: view bound after parent 0x25; parent ref re-used by another texture (stale generation); task drop; limbo path; run with `LAGFX_VK_VALIDATION=1`, validation message count must be 0 |
| S7 | border x swizzle on lavapipe (extend `corner-boundary-lavapipe.c`) | documents DIFFER rows; device answer is [not checked] (probe APK) |
| D | one device run (APK) with the observation counters of 3.1 | not approved |

### 2.9 Risks

1. The record layout is Henge's reading, never seen in guest bytes: a wrong offset silently builds a wrong view. Mitigation: observation step first (3.1), strict size and range checks, counted refusal on any doubt.
2. MUTABLE_FORMAT on all 8-bit textures can cost bandwidth / compression on Adreno / Mali [not checked]; on Adreno 730 (api 1.1) the format list struct may be unavailable.
3. Border colour undefined with a non-identity swizzle on drivers without `VK_EXT_border_color_swizzle`; grows beyond A8.
4. Stale views after ref re-use (the table re-uses slots heavily: `reused=1076`) -> generation compare is mandatory; descriptor-set cache key must include it.
5. Feedback loops through a view of an attachment; a view written as render target / storage / blit destination is out of scope and must be refused, not ignored.
6. Views of linear (buffer-backed) textures: the re-pull logic keys on the object that owns the buffer link; the view must forward.
7. Write-back / display surfaces: a view of a mapped texture must never mark the surface dirty or change its published format.
8. The v2 description per-texture swizzle (+0x23..+0x26) is a separate input with the same composition rule; doing views without it leaves wrong colours that no counter shows.
9. The benefit is unproven: 7 runs show no draw that bound a refused view (section 1). The work could be wasted for the workload tested; the guest may use views in other phases [not checked].
10. Per-draw cost: a hash lookup of the parent's view cache per bound view; negligible against pipeline builds, [not measured].

## 3. Smallest first step

### 3.1 Observation only (REQUIRES A NEW APK: NOT APPROVED NOW)

In `obj_make`'s refusal branch (`arm64_resources.c:1691`) and in the v2 description branch (`:1618-1621`): a per-tag counter (7 / 8 / 0x1b / 0x15 / 0x38 / other), a counter of type-2 entries with non-zero swizzle bytes, and ONE bounded log line for the first 8 distinct (task, ref, tag) with the 12 + 40 raw record bytes (hex) and the parent's type and Metal format; printed in the existing `g7-gpu-pipe` / `g7-gpu-ext` block so the usual log export carries it. No behaviour change. A host unit test with a forged record proves the line. Cost: small, but it is a `src/` change and a device run, hence not done here.

### 3.2 Real implementation (not before the observation says "views exist")

Order: decoder + parent-keyed object + same-format identity view (S1) -> swizzle (S2, S3) -> pixel-format views with MUTABLE_FORMAT (S4) -> v2 description swizzle -> border policy. Each step keeps the previous counted refusals as the fallback.

### 3.3 What is NOT done here

No `src/` or `tests/` change; no build or test run (the one analysis was greps and a `python3 -I` tally of dump index files); no APK; the Henge repository was only read. [not checked]: R1 / R2 raw logs, any S23 run, the guest's serialisation of `makeTextureView`, textures reached through argument buffers, behaviour of the guest after the language-list phase, MUTABLE_FORMAT cost on Adreno / Mali, `VK_KHR_image_format_list` on Adreno 730, whether the guest renders into texture views.
