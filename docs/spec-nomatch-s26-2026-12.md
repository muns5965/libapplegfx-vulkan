# spec_fs "nomatch" on the Galaxy S26 Ultra run (2026-12-11)

## Mechanism
The A2Xghfc pair (vertex hash b3ff20dfe0a6ec31 / fragment hash a08c83bfa8c53891, pso 38 and 40) fails vkCreateGraphicsPipelines with -13 on **both** the Y700 (Adreno 730) and the S26 Ultra (Adreno 840).
SSA variant 5 also runs and also fails on the S26 ("340 of 353 locals promoted ... also failed"). The pair only gets vk=0 through spec_fs: when the original pipeline fails, the 52-byte fragment Buffer0 config
(binding 16, host mirror only, host_valid and not gpu_dirty) is compared on the masked bytes with a table of AIR-specialized fragment modules. If no entry matches, the draw is skipped (`no_pipeline`).
(Earlier statement "the pair succeeds on S26" was wrong; the second pair 636d180b/3213e6a3 is the one that differs between the devices: -13 on Y700, ok on S26.)

## Why nomatch
S26 run: 3818 draws, 3804 executed, 14 skipped = `no_pipeline=14` = `g7-spec-fs cfg_no_exact_match=14`. The 14 log lines carry 9 distinct configs, all pso 38. Each differs from the nearest
table entry (n02, n05, n08, n12) in a single masked byte (byte 0, 1, 16 or 34), i.e. the configs are genuinely not covered; the lookup itself is exact and not at fault.

## Correlation
Skips occur only in passes 406 and 410 (pso 38 at rt0 802x602, the Recovery window texture) plus a pso-38 full-screen 1920x1080 draw in passes 407/411, during the Recovery window transition
(about PVG +103..113 s, run time 120.8..130.9 s). Later passes draw normally and the Recovery menu is rendered correctly at +131 s. The effect looks like brief transient artefacts, not a persistent failure.

## Change
Nine modules were generated offline (tools/spec-config: air-specialize.sh with LAGFX_NARROW_INT64=1, spirv-val, then spv-pixel-equiv --allow-subset against the original uber shader).
The toolchain was first checked to reproduce the stored table and the stored n12 module byte for byte.
- accepted (7): s01, s04..s09: spirv-val OK, no Int64, 18/18 bit-identical pixels each (2 seeds x 3 attachments x pair/FS-only comparisons all identical). Table 33 -> 40 entries, 36 distinct modules (slot limit 48).
- rejected (2): s02, s03 differ from the original in pixels on the fmt97 attachment (up to 1/255), like n03/n14 earlier. Their configs stay unmatched on purpose.
- tests: tests/spec-fs-coverage-unit.c now also covers the 9 S26 configs (7 must match exactly, 2 must not match; single-byte flips of masked bytes must not match); spec-fs-caps-unit.c expects 40 entries.

## Not verified
No device run with the new table; the pin in Henge is unchanged. Whether the 14 skipped draws had a visible effect is not established (captures show nothing conclusive). The two rejected configs still skip.
