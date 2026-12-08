# A2Xghfc fragment-shader variants for the Adreno VK -13 pipeline failure

Preserved from the agent C investigation (previously only in /tmp). `variants.tar.xz` holds one directory per variant (fs.spv, vs.spv, fs.bc, vs.bc, state);
`manifest.tsv` has class, 16-hex sha256 prefix, size, id bound, spirv-val result and the exact pass list used to derive each variant from the captured fs.spv
(V00 = unmodified captured module; spirv-opt / spv-ssa / DYN-C / downgrade13 rows are as listed in the `passes` column). `files.sha256` has the full sha256 of every file inside the tar.
Archive sha256: 63a46492172a7802bc345c49611090802d431d7502e85bc8998490f2c820bdf5.

Scope: all rows are host-validated only (spirv-val). NONE has been run on a device and none is wired into the APK: whether any of them builds on Adreno 840 is unknown.

## Compile probe (a2x-variant-compile, lagfx_a2x_variant_probe)

`probe-state-system-failure.txt` is the `state` of the system-driver failure bundle /tmp/ex3/dump/pipefail_4b95d8a33a01af32 (result -13, RT0=44 RT1=97, blend off, 1 sample, rasterization-order access, VS hash 32379a23d866b2cc,
FS hash c2ebe44761ab1eb9; sha256 205c50e085287170d282eee2b0593a507a599ba1ee35d23d56f75028c749cd0b). Against the Turnip slow-build SUCCESS bundle (pipefail_b946157736dbe1d2) it differs only in result, origin ref, caps_enabled and the dev.* lines.
The tar's own `state` files are the 97/97 bundle (ref=35): the probe test copies this file over each folder's `state` so the PSO conditions are the 44/97 ones. Host (lavapipe) results of the probe say nothing about Adreno.
