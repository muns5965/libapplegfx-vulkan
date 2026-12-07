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

ABI (ledger 347/348): the translator numbers bindings only for arguments it can model, and an opaque-pointer buffer argument the body never touches has no
type, so after Buffer0 folding it lost its binding and `lagfx_a64_map_stage_bindings` (n-th reflected binding of a kind = n-th Metal argument of that kind)
would have fed Buffer0 to the Buffer1 struct. `LAGFX_KEEP_UNUSED_BUFFER_ARGS=1` (`lagfx_air2spv_set_keep_unused_buffer_args`, default OFF, read by
air-translate / air-pair-translate only) keeps such an argument as a `{ u32[] }` block. `air-pair-translate` now prints the resolver contract
(`contract binding N kind K metal_index M`): original vs specialized differ only in two constexpr samplers (matched by binding, metal_index -1) and the input
attachment binding numbers (matched by InputAttachmentIndex). Pixel equivalence: `spv-pixel-equiv <bundle> vs.spv fs.spv vs.spv <spec fs> --cfg0 <hex> --allow-subset`.
NOT product wiring: nothing in the resolver selects a specialized module yet.

## Match mask (cff0666 successor)
`air-fold-config.py` writes `<prefix>.mask.hex`: the 52-byte mask of Buffer0 bytes whose loads were replaced by constants. A specialized module is valid for every config that agrees with the captured one on the masked bytes (every other byte is still loaded from the buffer at run time). In the A2Xghfc module bytes 49..51 are never folded (S26 logs show them as 00 00 00 / 00 80 3f / 00 02 00 with identical modules; spv-pixel-equiv 60/60 identical). `gen-spec-fs-data.py <out.c> <vs> <fs> name=cfg:mask:fs.spv ...` stores cfg+mask and shares one SPIR-V array between entries with identical modules (`canon`).
