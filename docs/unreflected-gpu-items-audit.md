# Audit: GPU items recorded as known but not carried into the product (ledger 551-562, 2026-12-16)

Scope: Henge `docs/research/followup-ledger.md` entries 551-562 (the ones that record 진단 완료 / 미구현 / 임시 안전조치 / 보류) against lagfx 6477b77 and the Henge pvg_lite.c / pvg_lagfx.c interface. NOT scanned: entries before 551 (the ledger has 562 entries; a full pass is still open). Host-only; nothing here is device-verified.

Three counters are kept apart (planner request): **진단 완료** (cause known), **시험 통과** (a test passes; see the last column of section 2 for what it proves), **제품 결함 해결** (behaviour changed in the product path AND checked beyond the host). Product defects resolved on a device by this change: **0**.

## 1. Items

| # | Known since | What was known | Why it did not reach the product (class) | State after this change | Where |
|---|---|---|---|---|---|
| 1 | 560 (4053) | RGB opt-in (`LAGFX_422F_RGB541=1`) converts twice: black source -> (0,135,0). "원시 값 materialise 실험은 미구현(보류)" | Default-ON was held because Apple's 541 sampling is unmeasured (explicit hold, justified). The separate experimental raw path had no stated block: **implementation omission** (plus work moved to captures/diagnostics) | raw path implemented: `LAGFX_422F_RGB541=raw`, image = (R=Cr, G=Y, B=Cb, A=255); host-verified on lavapipe (object created, readback = guest bytes). **Default stays OFF** | planar422.c `lagfx_p422_raw_rows`, arm64_resources.c `ms_pull_541`, tests arm64-mapped-541-unit (d2), surface-422f-planes-unit |
| 2 | Henge 7b557301 (pvg_metal.m make_iosurface), pvg_lite.c | descriptor is 0x400 bytes; planes at 0x80 + i*0x80 with offset / size / w / h / row / bpe | lagfx header said "plane fields not known" and every call used a 256-byte buffer, so plane 1 (0x100) never arrived: **interface knowledge not shared between the two repos** | 0x400 buffers everywhere the library reads a descriptor; `lagfx_guest_surface_plane_field`; the 422f plane layout comes from the fields when both planes are consistent, else the old assumption (not new guessing). Log `g7-422f-planes` prints the real fields once per surface kind | surface_writeback.c/.h, arm64_resources.c |
| 3 | 562, Adreno P1 run | R32Uint sampled as half: translator declares a float sampled type on an R32_UINT image (invalid in Vulkan); Apple A17 Pro returns low16-as-half, A = half 0x0001 | measurement was done first; no fix candidate existed | candidate behind `LAGFX_SAMPLE_UINT_HALF=1` (default OFF): uint image type + UnpackHalf2x16 per channel; lavapipe: 16/16 texels = Apple rule, 5/5 measured points identical, alpha 5.96e-8 | translate_function.c, tests/p1-r32uint-half-lavapipe.c |
| 4 | 559 / 560 | 541 source skipped -> mapping 9 never written -> ran dispatches read stale mapping 9 -> margin (0,135,0) | cause recorded in docs/s26-skipped-compute-indirect.md; fix depended on 1 and 2 | raw 541 object now exists when the switch is on; whether it removes the green L is NOT shown (needs a device run) | - |
| 5 | 560 (4054) | real device captures (VTMTS constant buffer, sampler state, source planes) | 미구현 | still 미구현; `g7-422f-planes` adds the descriptor's plane fields to the next log at no extra APK feature | - |

## 2. What the existing 541 tests prove

| test | what a PASS means |
|---|---|
| arm64-mapped-541-unit (b0) | the DEFAULT path refuses 541 as designed (a refusal is the expected result) |
| arm64-mapped-541-unit (b, c, writes, e) | the converted RGB opt-in works as that model says (execution, model-only) |
| arm64-mapped-541-unit (d2, new) | with `=raw` the object is created and holds the unconverted (Cr,Y,Cb) bytes (execution) |
| planar422-541-expected-unit | the kernel's colour maths under a raw vs a converted sample (model, no Metal oracle); it shows the converted path is inconsistent with the kernel |
| arm64-compute-vtmts-ycbcr-grid-unit | the real VTMTS kernel = BT.601 full range on a (Cr,Y,Cb) half feed, 294 points (execution, host) |
| p1-r32uint-half-lavapipe (default) | measurement only |
| p1-r32uint-half-lavapipe (candidate) | the candidate reproduces the Apple-measured rule (host) |

## 3. Not done / open
- End-to-end host test of raw 541 -> real VTMTS kernel -> mapping 9/2 (the pieces are tested separately).
- Whether a real guest fills the plane fields consistently, and Apple's real 541 sampling semantics: device-only.
- Default decision for `=raw`; per-binding decision for the P1 candidate (the switch is module-wide).
- Ledger entries 1-550 not audited.
