# A2Xghfc fragment-shader variants for the Adreno VK -13 pipeline failure

Preserved from the agent C investigation (previously only in /tmp). `variants.tar.xz` holds one directory per variant (fs.spv, vs.spv, fs.bc, vs.bc, state);
`manifest.tsv` has class, 16-hex sha256 prefix, size, id bound, spirv-val result and the exact pass list used to derive each variant from the captured fs.spv
(V00 = unmodified captured module; spirv-opt / spv-ssa / DYN-C / downgrade13 rows are as listed in the `passes` column). `files.sha256` has the full sha256 of every file inside the tar.
Archive sha256: 63a46492172a7802bc345c49611090802d431d7502e85bc8998490f2c820bdf5.

Scope: all rows are host-validated only (spirv-val). NONE has been run on a device and none is wired into the APK: whether any of them builds on Adreno 840 is unknown.
