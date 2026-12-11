# spec_fs "nomatch" on the Y700 internet-on run (2026-12-12 02:45, Henge 78683540 / lagfx 6742522)

Source: `g7_lagfx_1797011128602.txt` (1195 lines) of that run; the bundle used for the pixel tests is the original A2Xghfc pair from the run's own export (fs.bc 75,600 B).

## What the log shows (checked by line)
- 5 draws were lost, final `g7-draw-acct: executed=9743 ... lost=5 ... build_failed=5` (line 1195). All 5 are `TARGET NOT_DRAWN`, pso 31, A2Xghfc, rt0 **1920x1080**, fmt 97:
  pass 3 draw 1 (cfg line 516); pass 2230 draw 19 / draw 21 (lines 1172 / 1174); pass 2231 draw 19 / draw 21 (lines 1182 / 1184).
- Line 1177: `pipeline_ref=31 uses the pre-built specialized fragment module s04` (masked bytes matched): s04 was applied on the Y700. Line 1186 also matched (no module-build line of its own).
- SSA variant 5 failed twice on this run (lines 514, 546, "340 of 353 locals promoted"), as on the S26. **Status: failed on S26 and on Y700; no variant 6.**

## The 5 lost draws are 3 masked keys, not 5 modules
Production mask (identical for every table entry; bytes 49..51 and a few others are never folded) applied with the real `lagfx_specfs_match`:

| line | pass/draw | nearest entry, masked difference | raw difference to other lines | key |
|---|---|---|---|---|
| 516 | 3/1 | n09: byte 0 (0x01 vs 0x00) | - | K-A (new) |
| 1172 | 2230/19 | n02: byte 34 (0x3b vs 0x03) | bytes 49,50 vs 1182 (unmasked) | K-B = s03's key |
| 1182 | 2231/19 | n02: byte 34 | equals the rejected s03 raw config exactly | K-B |
| 1174 | 2230/21 | n08: byte 0 (0x15 vs 0x00) | bytes 50,51 vs 1184 (unmasked) | K-C (new) |
| 1184 | 2231/21 | n08: byte 0 | | K-C |

So 1172/1182 differ only in unmasked bytes (the observation holds: the last 3-4 bytes are not folded), likewise 1174/1184.

## Modules
- **y01 (K-C, lines 1174/1184)**: generated with the existing toolchain (`air-specialize.sh`, `LAGFX_NARROW_INT64=1`), spirv-val OK, no Int64 (caps 0x200e), `spv-pixel-equiv --allow-subset` vs the original: 18/18 bit-identical, 9 non-trivial.
- **y02 (K-A, line 516)**: same procedure, 18/18 bit-identical (also 16/16 with `--seeds 8`), but **only 2 non-trivial comparisons**: for this config the original never writes fmt97 and RT0 is constant for most seeds, so the evidence is weaker than for every other entry. It is a separate commit; drop it if stronger evidence is wanted.
- **K-B (s03 key) stays rejected.** Re-generated on this bundle: 9 of 18 comparisons differ on fmt97, max 0.000488281 (2^-11, one half-float step near 1.0), 3835 of 4096 px, identical to the S26 result. The differing operation is NOT identified (this key's AIR has no `air.any` fold, unlike K-A/K-C); no tolerance change, no mask change.
Table 40 -> 42 entries, 38 distinct modules (slot limit 48 unchanged). Masks, matching code and fallback logic untouched.

## Consequence for the run (unverified)
Integrator note: y02 (line 516) is NOT integrated (only 2 non-trivial comparisons; kept on branch agent/a5d commit 81e696b for later with stronger evidence). With y01 alone, 2 of the 5 lost draws would find a module (K-C, lines 1174/1184); with y01/y02 it would be 3; the 2 draws of K-B (pass 2230/2231, draw 19, full-screen target) would still be skipped. Passes 2230/2231 are late in the run; the lagfx log has no timestamps, so a link to the late stagnation/black screen (runner ~422 / ~445 s) is not established and not claimed. No device run with the new table exists.

## Tests
`spec-fs-coverage-unit` gets the Y700 set (`tests/spec-fs-y700b-cfgs.h`: 3 accepted raw configs must match, the 2 K-B configs must not, plus single-byte flips); `spec-fs-caps-unit` expects 42 entries and no Int64.
