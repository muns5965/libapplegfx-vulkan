# Analysis plan for the next S26 run (APK 0.2+a072e42): is the green L margin (B,G,R,A) = (0,135,0,255) really "VTMTS sampled zeros"?

Branch a5m-vtmts-tool, base 7f343e5. Everything here is analysis tooling and tests: no behaviour change, `LAGFX_422F_RGB541` stays off by default, no colour correction / clamping, no new fallback, sampler defaults untouched, no slot limits changed.
Status words: implementation (code exists) / host-verified (lavapipe or CPU model, NO Metal oracle) / device-verified (nothing here is). Every item carries exactly one class: 정상 구현 / 임시 안전조치 / 진단 완료 / 미구현.

## 0. The open question and what is known

Known (host-reproduced, `tests/planar422-541-expected-unit.c`): the VTMTS kernel (the only kernel of the library) computes `v = (g, b - .5, r - .5)` of the sampled texel and applies the full-range BT.601 dots `(1,0,1.4023) (1,-.3438,-.7139) (1,1.7725,0)`, unorm8, alpha 1, memory order B G R A. A sample of exactly (0,0,0) gives (B,G,R,A) = (0,135,0,255) = the green L value. Raw YCbCr "video / full black" (Y 0, Cb = Cr = 128) gives (1,0,1), not green.
NOT known: whether any dispatch of the S26 run really sampled zeros. `s26-vtmts-margin-and-skip-tex.md` shows the kernel never stores outside its extents and never reads `dst.color`, so a green margin must come from some dispatch whose extents covered it (or from a writer outside the captured dispatches); the capture (`docs/vtmts-capture-extension.md`) was added to look.

## 1. Code review: what each path really does (source-read, host-verified where a test is named)

| Path | Behaviour | Where |
|---|---|---|
| fmt 541 source, default (`LAGFX_422F_RGB541` unset / 0) | `ms_desc_for_fmt` cannot decode 541 over '422f' (no plane named) -> `mapped_make` fails -> `lagfx_a64_res_prepare_sampled` false -> `do_dispatch` returns with `skip_tex` reason `prepare_sampled`. The WHOLE dispatch is skipped before anything is bound: it writes nothing, there is no zero-filled placeholder texture. | `arm64_resources.c` (`ms_desc_for_fmt`, `mapped_make`, `lagfx_a64_res_prepare_sampled`), `arm64_compute.c` (site `prepare_sampled`); test `arm64-compute-ccap-unit` case 6 |
| fmt 541 source, `LAGFX_422F_RGB541=1` | One BGRA8 image of the luma size, filled by the host with RGB (BT.601, full range, nearest chroma) from the two planes. A sample is therefore RGB, but the kernel treats the sample as (Y,Cb,Cr) = (g,b,r): double conversion. | `planar422.c/.h`, `arm64_resources.c` (`ms_pull_541`); `planar422-541-expected-unit` |
| Sampler, no table entry for the Metal sampler index | `table_sampler` counts `default_unset` and the default state is LINEAR / CLAMP_TO_EDGE (`lagfx_sampler_state_default`; fixture record `default_unset ... addr_u=2 addr_v=2 addr_w=2 border=0`). | `arm64_compute.c` (`table_sampler`, binding loop), `sampler_map.c` |
| Sampler from the tag-204 table | `lagfx_a64_sampler_decode_smap`: state word at +12, address `(st>>8/12/16)&7`, border `(st>>20)&3`; Metal `clamp_to_zero` (4) -> Vulkan CLAMP_TO_BORDER + FLOAT_TRANSPARENT_BLACK, `clamp_to_border_color` (5) -> CLAMP_TO_BORDER + descriptor border colour. | `arm64_sampler.c`, `sampler_map.c` |
| Counters at the S26 13:19 run | `default_unset` 248 = 2 x 44 ran + 160 skipped; `skip_tex` 160 = `mapped_unsupported` 320 / 2. The 160 skipped dispatches are the ones that carry a tag-204 table; the 44 that ran have NO table: both of their samplers are the default (CLAMP_TO_EDGE). | `s26-vtmts-margin-and-skip-tex.md` section 1 (derived from counters, not observed per dispatch) |

Consequence worth stating before the run (derived, not observed): under the shipped default the dispatches whose guest sampler table exists (and could be `clamp_to_zero`) are exactly the ones that are skipped, and the ones that run use CLAMP_TO_EDGE. So H1 can only matter on a build / config where a table-carrying dispatch runs, or if a ran dispatch has a table the counters did not predict.

New host test (this branch): `tests/arm64-compute-vtmts-sampler-edge-unit.c` runs the real kernel through the compute executor with a uniform non-zero source and samples far outside the texture, per sampler mode, and compares with an independent CPU model: default sampler / clamp_to_edge / repeat return the source colour for out-of-range samples; clamp_to_zero and border colour opaque black return the sample (0,0,0) = (0,135,0,255); border colour opaque white returns (255,120,255); right, left (negative) and bottom edges; plus two layout probes that fix the assignment of the six cbuf-0 floats (a, b, c, d, tx, ty). Host-verified only. Class: 정상 구현 (test); behaviour unchanged.

## 2. What each hypothesis predicts in the capture

Notation: "producer" = a dispatch with `status=ran` whose post snapshot of the destination holds more (0,135,0,255) pixels than the pre snapshot. Only producers are explained by a hypothesis; everything else is `n/a`.

| | Hypothesis | Prediction on a producer dispatch | Contradicted by | Needs (else "cannot tell") |
|---|---|---|---|---|
| H1 | sampler border / clamp-to-zero returned 0 for out-of-range samples | inSmp0 `addr_u` or `addr_v` = 3 (CLAMP_TO_BORDER) with border 0..3 (rgb 0); launch coordinates reach outside [0,1]; the source itself is NOT all zero (else the zero needs no border) | inSmp0 CLAMP_TO_EDGE / REPEAT / MIRROR (`csamp`, incl. `default_unset`), or all launched samples at least half a texel inside [0,1] (cbuf 0 affine) | decoded inSmp0 record, cbuf 0, source size |
| H2 | source plane unmaterialised / zero because fmt 541 was skipped (skip_tex 160 of 204) | A skipped 541 dispatch writes NOTHING (code review above), so H2 cannot explain a skipped dispatch; it can only explain a producer that RAN on an all-zero host source image | source image has any non-zero byte; the dispatch status is `skipped` | complete source snapshot (`csnap pre full`); to separate H2 from H3 the guest bytes behind a mapped source |
| H3 | the source content really is zero raw Y/Cb/Cr | Y plane and CbCr plane bytes all zero (raw 0, which is NOT YCbCr black; black needs Cb = Cr = 128 and would give (1,0,1)); the host image of a non-541 source all zero | any non-zero plane byte / source byte | 541: `raw_y`/`raw_c` snapshots (only with `LAGFX_422F_RGB541=1`); non-541: source snapshot. NOT separable from H2 when only the host image is zero |
| H4 | double conversion: opt-in RGB541 path converts black YCbCr (0,128,128) to RGB (0,0,0), the kernel converts again | `LAGFX_422F_RGB541=1` effective (a 541 dispatch RAN), materialised source ~0 RGB, planes (0,128,128) -> output (0,135,0); with raw planes zero the same path gives (0,255,0), not green | source not a 541 texture; 541 dispatches all skipped (path not active); converted source not ~0 | converted source snapshot; raw planes to prove the origin |

Verdict words printed by the tool: `consistent` = the data fit the prediction (never a proof; when H2 and H3 are both consistent the tool says "NOT DISCRIMINATING"); `inconsistent` = the data contradict the prediction; `cannot tell` = the capture lacks what decides; `n/a` = the dispatch produced no green / did not run. A run with no producer dispatch yields `cannot tell` for all four with the explicit sentence that the capture can neither support nor exclude a hypothesis about the writer. The tool never prints a root cause.

## 3. Tool: `tools/vtmts-ccap-analyze.py`

```
python3 -I tools/vtmts-ccap-analyze.py <dump dir>                 # report for the dump (needs index.txt + ccap_*.bin)
python3 -I tools/vtmts-ccap-analyze.py --self-test                # committed fixtures + synthetic scenarios, no GPU
python3 -I tools/vtmts-ccap-analyze.py --self-test --test-binary <build>/tests/arm64-compute-ccap-unit   # fresh fixtures from the real writer
```
Standard library only (no installs). Per dispatch: status / reason / grid; source texture (mapping, Metal format, size, role, snapshot scope, hash, all-zero, per-channel min / max for RGBA16F / RGBA8 / BGRA8 / RGBA32F, raw 541 plane stats); every sampler record (host Vulkan state, plus the guest state word of `raw_hex` decoded at Metal level, INFER); constant buffers (extents left/right/top/bottom from buffer 1 byte 16, affine from buffer 0 byte 32, launch coordinate envelope); output texture (green counts pre / post / newly written, inside / outside the extents, bbox, margin pixels changed by the dispatch - must be 0 -, sampled colour histograms, kernel model of a uniform source); the four verdicts. Run summary: status counts, sampler sources, 541 effectiveness (a 541 dispatch that ran means `LAGFX_422F_RGB541` was effective), producers, dispatches whose destination already held green, destination changes between captured dispatches (post hash of one != pre hash of the next on the same mapping: another writer touched it), data gaps (budget skips, lost execs, missing planes, missing `cap_end`).
Not done (미구현): per-pixel coordinate mapping of the green region (needs `dst.offset`, a cbuf-0 field not yet located); Metal-oracle comparison.
Self-test: 1) the committed fixtures `tests/fixtures/vtmts-ccap/{ran,skip541}` were written by the real C writer (`arm64-compute-ccap-unit`); 2) the Python synthetic writer is checked against them key by key (format drift guard); 3) synthetic scenarios S1..S9: border sampler + non-zero source + out-of-range coordinates (H1 consistent, H2/H3/H4 inconsistent), border sampler but all coordinates inside (H1 inconsistent), clamp-to-edge + non-zero source + green (everything inconsistent: the tool does not invent a cause), all-zero source (H2/H3 consistent, flagged non-discriminating; H1 inconsistent or cannot tell), default sampler, missing post snapshot (all cannot tell), green already present before the dispatch (not attributed), skipped dispatch (n/a), 541 with RGB541 effective (converted source ~0 -> H4 consistent; raw planes (0,128) -> H3 inconsistent; raw planes zero -> H3 consistent), kernel model values, a 3840x2160 destination (about 1 s).
Meson test: `vtmts ccap analyzer self-test (python)`.

## 4. How to read the next run (decision aid, nothing is changed by it)

1. `cap_end` present / `lost_execs=0`? If not, the tail is missing.
2. Run summary: how many dispatches ran, how many produced green. If none: the green was not written by a captured VTMTS dispatch (earlier guest write, another kernel, a render pass, an uncaptured dispatch): all four hypotheses `cannot tell`, say so. Check "destination ALREADY held green" and the chain-gap line to see where it first appears.
3. For producers: sampler of inSmp0 (default_unset = CLAMP_TO_EDGE; table = see state word), source all-zero?, launch envelope, margin pixels changed by the dispatch (must be 0).
4. Never promote a single `consistent` to a cause: confirm with the discriminating datum named in the table (guest bytes behind the source for H2 vs H3; raw planes for H3/H4; a second run with `LAGFX_422F_RGB541=1` for H4; `LAGFX_ARM64_COMPUTE_SKIP_KERNEL=VTMTS` A/B for "does the L depend on the dispatches at all").

Run settings for the capture (all already documented): `LAGFX_ARM64_DUMP=1 LAGFX_ARM64_DUMP_COMPUTE=vtmts LAGFX_ARM64_DUMP_EXEC_SPV=1`, optionally `LAGFX_ARM64_DUMP_COMPUTE_MAX=268435456` so both pre and post snapshots of the 3840x2160 destination (33 MB each) fit; with the default 128 MiB the later dispatches degrade to head / tail row bands (`scope=rows`), which the tool reports as PARTIAL and which can make the verdicts `cannot tell`.

## 5. Classification

| Item | Class |
|---|---|
| Skipped 541 dispatches write nothing (code review; 160 of 204 on S26) | 진단 완료 (source read + `arm64-compute-ccap-unit` case 6; per-dispatch device observation: not yet) |
| Default compute sampler = LINEAR / CLAMP_TO_EDGE | 정상 구현 (code + fixture record) |
| Out-of-range samples per address mode through the real kernel (new test) | 정상 구현 (host-verified, CPU model) |
| cbuf-0 affine layout a,b,c,d,tx,ty | 진단 완료 (host-verified by the new test; was INFER) |
| `tools/vtmts-ccap-analyze.py` + self-test + meson test | 정상 구현 (host) |
| Hypothesis verdicts on real device data | 미구현 (needs the device run) |
| Which hypothesis (if any) explains the green L | 미구현 |
| `LAGFX_422F_RGB541` default off, raw (Cr,Y,Cb) materialisation instead of RGB | 임시 안전조치 (opt-in, ASSUMED semantics) / 미구현 (raw variant) - untouched here |
| Guest-memory bytes behind a mapped source (H2 vs H3 separation) | 미구현 |

## 6. Tests run (built in /tmp/a5m-build, lavapipe, 2 cores; no full suite)

- `arm64 real VTMTS kernel out-of-range samples per sampler address mode + cbuf-0 affine layout (lavapipe, CPU model)`: PASS (11 cases, 420-512 inside / 496-512 outside pixels checked each; a deliberate wrong expectation in case B fails the test).
- `vtmts ccap analyzer self-test (python)`: PASS (also with `--test-binary` fresh fixtures).
- Unchanged neighbours re-run: `arm64 real VTMTS kernel through the mapped BGRA8 view_ margin untouched (lavapipe, CPU model)`, `arm64 compute dispatch capture (LAGFX_ARM64_DUMP_COMPUTE) + LAGFX_ARM64_COMPUTE_SKIP_KERNEL on the real VTMTS kernel (lavapipe)`, `422f format 541_ independent expected values (...; CPU model)`: PASS.
