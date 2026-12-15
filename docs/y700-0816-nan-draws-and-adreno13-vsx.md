# NaN per-draw census and Adreno -13 vertex-interface experiments (Y700 0813 data, host side)

Status classes used here: **정상 구현** (implemented, verified on host) / **임시 안전조치** (temporary safeguard) / **진단 완료** (diagnosed, evidence stated) / **미구현** (not implemented).
Metal semantics are INFER unless stated. Nothing here removes, clamps or replaces a NaN.

## 1. NaN: per-draw state census (pass-166-like passes)

Before: `LAGFX_ARM64_NAN_ATTR=1` took one copy before the pass (only if the load action is not Clear and nothing wrote earlier) and one after it, so a pass of two draws
(draw 1 premultiplied blend, draw 2 framebuffer fetch) could only say "created / propagated / carried" for the pass as a whole.

Now: `LAGFX_ARM64_NAN_ATTR=1 LAGFX_ARM64_NAN_ATTR_DRAWS=1` (optional `LAGFX_ARM64_NAN_ATTR_DRAWS_MAX=1..8`, default 4 draws per pass; the existing NAN_ATTR budgets still apply) splits the pass
at every draw (end render pass, copy, LOAD-op resume; the executor's existing tile suspend/resume) and logs, only when some state of the attachment has NaN:

    g7-nan-step: pass=.. draw=.. state_before=<unknown|copy|clear|prev> ... new=<n> kept=<n> lost=<n> kind=<created|created_unchecked|from_input|carried|cleared|unknown_before> fs=.. fb_fetch=.. blend=.. inputs=..

Meaning (counts are pixels of the attachment, same NaN predicate as the census):
- state before draw 1 = what the load action produced (Clear: no NaN by construction; Load/DontCare: the previous content, copy taken) - answers "was the NaN already in the loaded content".
- after draw 1 / after draw 2 = copies; `new` NaN pixels not NaN before, `kept` NaN before and after, `lost` NaN before, not after (an opaque draw overwrote it).
- `created` = new NaN and no sampled input with NaN; `from_input` = new NaN and a sampled input holds NaN (producer pass named); a framebuffer-fetch draw over NaN content is `carried` where kept.
- Premultiplied blend (ONE, ONE_MINUS_SRC_ALPHA) over a NaN destination keeps the NaN (NaN*0 = NaN even at src alpha 1) - verified in the test, so "NaN survives draw 1" does not mean draw 1 produced it.

Verification (host, `tests/nan-attr-draws-unit.c`, lavapipe, default dynamic rendering and `LAGFX_VK_FORCE_LEGACY_RENDERPASS=1`, validation on): reference triangle 98 px = rasteriser model;
(a) NaN created in draw 1, carried by draw 2; (b) NaN from a loaded target: before = after = 256, new 0, blended draw 1 keeps it; (b2) opaque draw 1 loses 98; (c) clear + red draw 1 + fetch g/g in draw 2 creates NaN exactly where draw 1 wrote;
(d) draw 2 sampling a texture left NaN: `from_input` with the producer pass; (e) off / attr only / draws only (inert) / both: identical bytes (NaN included), identical pass/draw/submit counts; (f) DRAWS_MAX; validation messages 0.

Cost on host (16x16 RGBA16F, 3 draws, noisy 2-core box): off ~1-1.6 ms, NAN_ATTR ~1-1.9 ms (40 copies, 81,920 B), DRAWS ~1.5-1.8 ms (120 copies, 245,760 B, 80 splits) = 1-1.6x NAN_ATTR.
Deterministic: about x draws more copies/bytes plus one render-pass restart per split. Device cost (tile store/load per split at 1920x1080 RGBA16F = 16.6 MB per copy, 64 MiB per-target cap) is NOT measured.

To observe pass 166 on the device: set the two switches, optionally `LAGFX_ARM64_NAN_ATTR_DRAWS_MAX=2`, run once, read `g7-nan-step` for the pass. DRAWS mode changes the render-pass structure (diagnostic only); default off is invariant.

## 2. Adreno 730 -13 class S (vertex shader with two unread Location inputs)

Data (Y700 lagfx.txt, 31 distinct vertex shaders joined with the failing pipelines): 9 distinct VS with 2 unread inputs: all fail (0 pass); 3 distinct VS with 1 unread input pass;
a 0-unread VS passes. Failing and passing pipelines share identical state (attr formats [31@0,29@16,29@24,27@32], stride 48). VS with 4 state attributes but only 2-3 declared inputs pass (8/8, 10/10):
a state attribute WITHOUT a shader declaration builds; the failing factor is the declaration of two unread inputs (certain as a correlation; cause INFER). Variant 4 (removes the two unread inputs from the shader) recovers.
Which Location is unread in the passing one-unread VS is not logged (only counts).

### Host tool: `pipeline-repro <bundle> --vsx`

Rows (one factor each, base = the failing pair, lavapipe or device):
| id | factor | change |
|---|---|---|
| VX0, VXC1 | control | base as is; stub vertex stage with the same state |
| VXN0 | count | both unread declarations removed, state kept (= M22) |
| VXN1a / VXN1b | count | one unread left (the first / the second) |
| VXN3 / VXN3s | count | a third unread vec2 added, with / without a state attribute |
| VXPUURR VXPRRUU VXPURRU VXPRURU VXPURUR | position | Location slots of unread (U) and read (R) inputs permuted, types/offsets/formats unchanged |
| VXL4 VXL2 VXLg13 VXLg7 | Location numbers | 4..7, 0/2/4/6, 0/1/3/4, 0/1/2/7 |
| VXTf1 VXTmix VXTu2 VXTi2 | type | unread inputs float scalar / mixed / uvec2 (state UInt2) / ivec2 (state Int2) |
| VXS2 | state vs declaration | state attributes of the unread removed, declarations kept |
| VXS3 | state vs declaration | both removed (declared == attributes) |
| VXS4 | state vs declaration | state Float narrower than the vec2 declaration |

Env: `LAGFX_PIPELINE_VSX_FS=real|stub` (default stub fragment; use real to include the bundle's fragment), `_DUMP=<dir>` (rewritten modules + manifest.tsv), `_ONLY=a,b`, `_REPEAT=n`.
Host result (lavapipe): 23 rows, all BUILT; every rewritten module passes spirv-val. This is the host answer only; the interesting data is which rows FAIL on the Adreno.

How to read a device result (INFER, to be decided by the data):
- VX0 FAIL, VXC1 BUILT: confirms the vertex stage is the factor. VXN0/VXS3 BUILT: removing the declarations is enough (already known via variant 4).
- VXS2 BUILT (state removed, declarations kept): the driver does not like declared-but-unread inputs WITH a matching attribute; VXS2 FAIL: it dislikes declared-but-unread inputs regardless.
- VXN1a/VXN1b: whether the count (2 vs 1) or the particular Location matters; VXN3 FAIL/VXN3s FAIL show monotonic count dependence.
- VXP*: position dependence (e.g. adjacent unread, unread in the middle); VXL*: Location number dependence; VXT*: type dependence (scalar/int paths).
- All FAIL except VXN0/VXS3: the count of declared unread inputs is the factor, not their placement or type.

## 3. Class U (-13 with the uber A2Xghfc fragment, runtime specialised modules)

From lagfx.txt (23 `g7-spec-rt` lines): 20 spec-rt modules (6.5-14 KB) build vk=0; 3 modules of about 48 KB (pipe 64 line 9080 48484 B; pipe 33 line 9609 48012 B; pipe 64 line 19746 48828 B) fail vk=-13 and are exactly the three
NOT_DRAWN draws (pass 17, 25, 171 draw 5). The three failing configs share the prefix bytes `0000000005010600000003000101ff...`, which no passing config has.
Host regeneration of all 23 configs (scratch tool, outside the repo; fixture `uber_a2xghfc_231501.air.bc`, byte-identical to the bundle fs.bc): host size = device size minus a constant 104-124 B (binding conform is applied after translation).
Failing three: loops 14, calls 6, ptr-chains 27, instrs 3007-3050, blocks 306-308, selects 85-86, img_sample 7, fconvert 23-24. Passing 20: loops 0, calls 0-1, ptr-chains 0-2, instrs 419-884, blocks 30-95.
Size, loops, calls, pointer chains and block count are perfectly confounded: no discriminating split can be made from these 23 samples (diagnosed: a size/loop-class split, cause undetermined).
Defects: the spvfeat log line shows the 286 KB original for spec-rt builds, so the log cannot show the features of the specialised module (미구현: attribute spvfeat to the module actually built). The pipefail bundles of the failing draws
contain the original fs.spv, not the 48 KB spec module (the spec module is not captured when the build path differs), so `--reduce` on the bundle does not exercise it (미구현: capture the spec-rt module in the bundle).
Offline `air-specialize.sh` yields 2.6-4.8 KB modules: not the runtime path.

## 4. Status
| item | class |
|---|---|
| per-draw NaN census (switch, steps, tests, cost on host) | 정상 구현 (diagnostic, default off) |
| NaN origin of pass 166 | 진단 완료 on the tool side; the device run is pending |
| VX rows (`--vsx`), spv_vsx rewriter, unit test | 정상 구현 (diagnostic) |
| class S: unread-input declaration correlation (9/9 fail, 1-unread 3/3 pass) | 진단 완료 (correlation; driver cause INFER) |
| variant 4 recovery | 임시 안전조치 (unchanged) |
| class U 48 KB spec-rt modules (3/3 fail, 20/20 pass), confounded features | 진단 완료 (partial) |
| spec-rt spvfeat attribution; spec-rt module in the bundle | 미구현 |
| per-draw cost on the device | 미구현 (unmeasured) |

## 5. Device questions / experiment rows for the Y700
1. `pipeline-repro <pipefail bundle ac57a54d...> --vsx` once with `LAGFX_PIPELINE_VSX_FS=stub` and once with `real`, `_REPEAT=3`; report the `summary` line (BUILT / FAIL lists) and each FAIL row's vk code.
2. Log the Location of the unread inputs of the three passing one-unread vertex shaders (775460cc, f96f26ca, 168ce363) - needed to separate count from position.
3. For class U: run the reduction ladder (`--reduce`) on one of the three 48 KB spec-rt modules once they are captured in a bundle; until then the host-regenerated module is the best proxy.
4. NaN: run pass 166 with `LAGFX_ARM64_NAN_ATTR=1 LAGFX_ARM64_NAN_ATTR_DRAWS=1` and report the `g7-nan-step` lines (state before draw 1 incl. load action, after draw 1, after draw 2) and the frame time with and without.
