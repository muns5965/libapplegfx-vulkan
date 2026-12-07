# Experimental: config-driven specialization of the A2Xghfc uber-shader (measurement only)

Not part of the translation path. `fold-config-loads.py <fs.spvasm> <out.spvasm> <52-byte Buffer0 hex>` replaces every load from Buffer0 (FragmentShaderConfig:
images[2] u8 / v4u8 / v2u8 members and the top-level u8 members) by a constant taken from the captured bytes. `fold-u8-ops.py` then folds 8-bit integer compare / and / or
over known constants (spirv-opt does not fold 8-bit integer ops). Usage: `spirv-dis --raw-id fs.spv -o fs.spvasm`, both scripts, `spirv-as --target-env spv1.4`,
`spirv-opt --target-env=vulkan1.2 -O`, `spirv-val`. Pixel equivalence is NOT checked here (spv-pixel-equiv randomizes Buffer0). Result (S26 pass 60 draw 6, blend 3 / texture 1):
fs.spv 15,745 instr -> 15,323; after -O (inlined) 46,915 -> 46,033. Branch count unchanged: the remaining dispatch reads data other than Buffer0 (colour-program words, Buffer1).

Corrected measurement (418140e, fixed-point fold -> spirv-opt -O loop, 8-bit width-correct): draw 6 inlined -O 46,915 -> 45,158 instr (-3.7%), OpBranchConditional 1,817 -> 1,759, 878,624 -> 843,728 B. The earlier 46,033 figure under-folded (fold-u8-ops hard-coded type ids that do not hold after spirv-opt renumbering; OpConstantNull and OpSelect/OpLogical were not folded). Inlined form only; the real failing module is the NON-inlined 276,936 B fs.spv, not measured here.

## AIR-level specialization (host experiment, ledger 347)

`air-specialize.sh <fs.bc> <52B hex> <out.air.bc> <out.spv>` = `air-fold-config.py` (Buffer0 loads -> captured constants) + InstCombine/SCCP/SimplifyCFG/DCE
(LLVM 18) + fold of `air.any.vNi1(zeroinitializer)` -> false (the only Apple-intrinsic rule; any() of an all-false vector is false) + GlobalDCE + the real
`air-translate`. Reproduces d5/d6/d8/d32 byte-identically (spv 2,392 / 3,660 / 2,848 / 3,504 B vs 276,936 B original).

KNOWN ABI BREAK (do not ship as-is): the translator numbers bindings only for arguments the module still uses, and `lagfx_a64_map_stage_bindings` matches
the n-th reflected binding of a kind to the n-th Metal argument of that kind. After Buffer0 folding, Buffer0 is unused, so SPIR-V binding 16 holds the
224-byte Buffer1 struct but the resolver would feed it Buffer0. Use `air-pair-translate` (product binding ranges) and keep bindings for ALL arguments
before wiring this into the pipeline path. `air-translate` alone numbers bindings from 0 (not the product ABI).
