# Experimental: config-driven specialization of the A2Xghfc uber-shader (measurement only)

Not part of the translation path. `fold-config-loads.py <fs.spvasm> <out.spvasm> <52-byte Buffer0 hex>` replaces every load from Buffer0 (FragmentShaderConfig:
images[2] u8 / v4u8 / v2u8 members and the top-level u8 members) by a constant taken from the captured bytes. `fold-u8-ops.py` then folds 8-bit integer compare / and / or
over known constants (spirv-opt does not fold 8-bit integer ops). Usage: `spirv-dis --raw-id fs.spv -o fs.spvasm`, both scripts, `spirv-as --target-env spv1.4`,
`spirv-opt --target-env=vulkan1.2 -O`, `spirv-val`. Pixel equivalence is NOT checked here (spv-pixel-equiv randomizes Buffer0). Result (S26 pass 60 draw 6, blend 3 / texture 1):
fs.spv 15,745 instr -> 15,323; after -O (inlined) 46,915 -> 46,033. Branch count unchanged: the remaining dispatch reads data other than Buffer0 (colour-program words, Buffer1).

Corrected measurement (418140e, fixed-point fold -> spirv-opt -O loop, 8-bit width-correct): draw 6 inlined -O 46,915 -> 45,158 instr (-3.7%), OpBranchConditional 1,817 -> 1,759, 878,624 -> 843,728 B. The earlier 46,033 figure under-folded (fold-u8-ops hard-coded type ids that do not hold after spirv-opt renumbering; OpConstantNull and OpSelect/OpLogical were not folded). Inlined form only; the real failing module is the NON-inlined 276,936 B fs.spv, not measured here.
