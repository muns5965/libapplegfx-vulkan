# Apple GPU reference results: iPad16,1 (Apple A17 Pro GPU), iPadOS 27.3

Raw outputs of a Metal reference test ("stage 3") that was run by the project owner on one physical iPad.
Everything under `stage3/` is the unmodified result archive (270 files, 412,506 bytes: `manifest.json`,
`capability.json`, `summary.txt`, `hashes.txt` and 266 raw `.bin` files). `sha256sum -c stage3/hashes.txt`
run from this directory verifies all 266 `.bin` files. Nothing here was edited, re-encoded or filtered.

## Provenance and conditions

| item | value |
|---|---|
| device | Apple A17 Pro GPU, machine identifier iPad16,1 |
| OS | iPadOS 27.3 |
| Metal Shading Language version | 3.0 (requested explicitly) |
| compile options | `fastMathEnabled=false languageVersion=3.0 macros=[]` (one extra build of the framebuffer-fetch source with macro `S3F_PRIMID=1`) |
| run | 2026-12-13, harness version `s3-1`, app version 1.0 (1), user-run (not run by an automated agent) |
| scope | ONE device, ONE OS version. A data point, not a standard. Nothing here is Metal documentation. |

## Totals (from `manifest.json`)

266 cases: 238 match, 20 mismatch, 8 not compared, 0 skipped. By class: 134 `documented`, 124 `observed-hardware`,
8 `undefined`. All 20 mismatches are class `observed-hardware`; every `documented` case matches.

## Classes

* `documented`: the rule is stated by public documentation. A mismatch would be informative.
* `observed-hardware`: not fixed by documentation. The device value is only recorded.
* `undefined`: documented as undefined (the 8 load/store cases with a "dont care" action). Never compared and
  never an expected value.

## What the "expected" values in the manifest are

The `expected_sha256` / `comparison` / `verdict` fields compare the device output with a CPU model written by
the test authors from public documentation (their own reading of it). They are claims under test, NOT
measurements and NOT Apple data. The 20 mismatches therefore mean "the CPU model disagrees with the device",
not "the device is wrong" and not "the model is right". Only the `.bin` files are Apple measurements.

The mismatching groups are: four `ring-*-rgba16f` cases (identical bytes in all four files; 24 of 4096 half-float
channel values are 2 ULP away from the model, alpha is 1.0) and sixteen `sample-*-outside` cases
(border colour on formats without the full RGBA channel set).

## Rules for using these files in lagfx

1. `observed-hardware` values are REPORT-ONLY. A test may print, tabulate and compare them, but must not turn
   them into a pass/fail gate that replaces a documented expectation, and nothing may silently overwrite a
   documented expected value with an observed one. Promoting an observation to a requirement is a separate,
   explicit decision that names this fixture, the device and the OS version.
2. `undefined` cases (`loadstore-*-dontcare-*`, 8 files with no expected value) are never compared.
3. The data come from one device. Do not generalise them to other Apple GPUs, other OS versions, or to any
   Vulkan implementation.
4. Do not edit files in `stage3/`. If a new run is added, give it its own directory beside this one.

## Layout

`stage3/t1blend` (79 blend cases), `t2acover` (31 coverage), `t2bring` (12 ring), `t3sample` (77 sampling and
read), `t4clear` (47), `t4loadstore` (14, of which 8 undefined), `t5fbfetch` (6). Each case id in the manifest
is the file name without `.bin`. Sampling files: `sample-<format>-<nearest|linear>-addr<N>-outside.bin` is 15
RGBA float32 points; `sample-<format>-<filter>-inside.bin` is 5 points (recorded once, under clampToZero).
Address index N: 0 clampToZero, 1 clampToBorderColor transparentBlack, 2 opaqueBlack, 3 opaqueWhite. Texture:
4x4, normalised coordinates, texel value `10*(3x+5y+1)`; the 20 sample points are given by `rt_s3_sample_points`
of the test source (15 outside points are on and beyond the texture edges and corners).
