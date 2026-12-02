Real modules restored word for word from the pipeline-build-fail-spv lines of the Y700 (Adreno 730, system driver) log
g7_lagfx_1796166904684.txt. File name = <stage>_<fnv hash>.spv. All validate with spirv-val --target-env vulkan1.1spv1.4.
vs_bff4... and fs_87ecc... are the failing pair of pipeline -13 (vs 1628 B, fs 1272 B). The 412 KB UberShader fs was NOT dumped in the log.
