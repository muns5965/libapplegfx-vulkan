# GPU coverage from the existing device logs (30 GPU-ON runs, 34 lagfx logs deduplicated by name)

Source: last `g7-gpu-run` / `g7-gpu-unsup` / `g7-draw-summary` / `g7-gpu-blit` / `g7-gpu-tile` / `g7-seg-census` line of every `g7_lagfx_*.txt` (analysis only, nothing executed). "Executed" = counted by the library as run; it is NOT a statement that the pixels are right. Runs are split by whether `VK_ERROR_DEVICE_LOST seen` appears: after it every mirror image creation fails (mapped_unsupported site 8) and every draw is `no_target`, so those counts describe the lost device, not a missing feature.

| feature | no DEVICE_LOST (20 runs) | DEVICE_LOST (10 runs) | note |
|---|---|---|---|
| render draws executed / seen | 33382 / 66820 = 50.0% | 236 / 29174 = 0.8% | not-executed with no DEVICE_LOST: no_pipeline 32573 (97.4%: Uber pair -13 / translate refusal on stock drivers), other 865 |
| render segments | 34575 | 10611 | tag census: 0 render tags counted `unsupported` in any run (partial: tags 1,3,6,7,26,116,162) |
| compute segments (type 1) | 1326 in 9 runs vs 45186 render segments = 2.9% of compute+render | executed 0 (never, LAGFX_ARM64_COMPUTE is off by default) | 51 / 153 / 204 per run |
| info segments (type 4) | 867 refused in old runs | - | implemented since follow-up 60, 0 refused in newer builds |
| mapped textures refused, site 0 (422f descriptor) | 1040 in 9 runs (40-160 each) | - | handled by the 422f path since; no new log yet |
| mapped textures refused, site 8 (create_image) | - | 12712 | consequence of DEVICE_LOST |
| blit seen / done / rejected | build without the blit line | 1796 / 2 / 1794 | 14425 of 14425 BLITOP lines in all logs are tag 0x12c (buffer->texture); the rejections follow DEVICE_LOST |
| tile (Qualcomm-style) | dispatches 2428, pipelines 62 built / 2 failed (missing cap 0x1) | | skipped: no_sg32 1220 (old build), rt 22-28 |
| MSAA | 0 runs print a `g7-gpu-msaa` line, msaa_refused=0 | | no multisampled attachment seen in any log |
| AIR atomics | 0 atomic refusals, no atomic spelling in any log | | |
| Int64 narrowing refusals (stock A730, old builds) | 49 events: constexpr sampler word 0x807bff0000080092 / ...0a49 in 3 shaders (A2Xghfc, UberCompositeFragment, TimgA2Xhfcn_IsrcCcl) | | current translator: the 8 distinct captured vs/fs modules (aircap zips, incl. the 255 KB Uber fs) all translate with narrowing ON (Uber fs 412424 B, no Int64 capability) |

Compute segment shape (g7-seg-census, 153 segments): per segment tag 200 x1 (56 B), 203 x4 (28 B), 204 x0.78 (20 B), 206 x2 (20 B), 208 x1 (12 B), 219 x1 (12 B). Samples: 208 {10}, 203 {0,1,7,0,0}, 204 {0,1,2}, 206 {0,1,12}, 200 {4,8,1 / 32,32,1} (and a zero-sized {0,0,1 / 0,0,1}). Before this change the decoder tainted on 204/206, so 0 of 153 census-shaped segments reached the executor; now 153 of 153 (tests/arm64-compute-unit.c). That is the walk, not a device run.
