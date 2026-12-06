# AIR -> SPIR-V translation coverage matrix

Generated from `tests/fixtures/gen-matrix-probes.{py,tbl}`: every row is one LLVM instruction, `llvm.*` intrinsic or `air.*` intrinsic (types collapsed; one probe per type).

Statuses:
- **host-tested**: translated, `spirv-val --target-env vulkan1.2` clean, executed on lavapipe and equal to the same IR run natively on the host CPU through LLVM (for `air.simd_*`: equal to hand-computed Metal semantics, see Methodology).
- **oracle-tested** (round 2): translated, `spirv-val --target-env vulkan1.2` clean, executed on lavapipe with BOUNDARY operands (0, -0, inf, NaN, denormals, INT_MIN/MAX, shift amount == width, bit count == width, ...) and every result lane compared with a CPU reference written in C from the Metal / LLVM definition (`tests/air2spv-oracle-lavapipe.c`; tolerances in ULPs stated in the test header and per probe family below). Used for the `air.*` intrinsics that have no host libm binding. A row that is also in the host golden is marked host-tested.
- **implemented**: translated and spirv-val clean, run on lavapipe, but no reference output exists, so only validity and a smoke run are claimed (only `air.simdgroup.barrier`: a void barrier has no value to compare).
- `(new)` after a status: the row was `missing` (or absent from the matrix) at the end of round 1 and was implemented in round 2.
- **missing**: not implemented; the translator refuses the kernel or records the call in the unlowered-call ledger (never a silent OpUndef).
- **blocked-needs-capture**: cannot be implemented faithfully without real captured AIR / device features (reason in the notes).

## Summary (probes = row x type)

| Family | host-tested | oracle-tested | implemented | missing | blocked | of which new in round 2 |
|---|---|---|---|---|---|---|
| LLVM integer binary ops | 78 | 0 | 0 | 0 | 0 | 0 |
| LLVM float binary ops | 24 | 0 | 0 | 0 | 0 | 0 |
| LLVM icmp/fcmp predicates | 54 | 0 | 0 | 0 | 0 | 0 |
| LLVM select | 6 | 0 | 0 | 0 | 0 | 0 |
| LLVM casts | 42 | 0 | 0 | 0 | 0 | 0 |
| LLVM vector ops (extract/insert/shufflevector) | 11 | 0 | 0 | 0 | 0 | 0 |
| LLVM aggregates (extractvalue/insertvalue) | 5 | 0 | 0 | 0 | 0 | 0 |
| LLVM misc (freeze, ...) | 2 | 0 | 0 | 0 | 0 | 0 |
| LLVM control flow (br/switch/phi/select) | 10 | 0 | 0 | 0 | 0 | 0 |
| LLVM getelementptr | 9 | 0 | 0 | 0 | 0 | 0 |
| LLVM atomic instructions (buffer/threadgroup) | 36 | 0 | 0 | 0 | 0 | 3 |
| LLVM float atomics | 2 | 0 | 0 | 0 | 4 | 0 |
| LLVM 64-bit atomics | 2 | 0 | 0 | 0 | 0 | 0 |
| llvm.* float intrinsics | 46 | 31 | 0 | 0 | 0 | 1 |
| llvm.* misc (expect/assume/...) | 13 | 1 | 0 | 0 | 0 | 1 |
| llvm.*.sat | 16 | 0 | 0 | 0 | 0 | 0 |
| llvm.*.with.overflow | 18 | 0 | 0 | 0 | 0 | 0 |
| air.* float math (fast_/precise_/plain) | 0 | 144 | 0 | 0 | 0 | 0 |
| air.* float math, two-operand and misc | 0 | 122 | 0 | 0 | 0 | 3 |
| air.* integer intrinsics | 0 | 96 | 0 | 0 | 0 | 6 |
| air.convert casts | 1 | 36 | 0 | 0 | 0 | 4 |
| air.simd_* / air.quad_* group ops | 82 | 28 | 1 | 0 | 12 | 28 |
| LLVM atomic instructions (function-storage) | 19 | 0 | 0 | 0 | 0 | 0 |
| **total** | 476 | 458 | 1 | 0 | 16 | 46 |

Round 1 closed with host-tested 473, implemented (no oracle) 416, missing 34, blocked 16 (939 probes). Round 2: all 34 missing probes are implemented, 12 probes were added (`air.unpack.unorm10a2`, `air.unpack.unorm4x8_srgb`, and `quad_prefix_exclusive_{sum,product}` for the 5 element types, which round 1 listed only as a prose item), and 415 of the 416 "implemented, no oracle" probes now have a CPU-reference oracle (before: 0 of 416). The remaining one is `air.simdgroup.barrier` (void). 951 probes in total; the 82 host-tested simd probes additionally run through the oracle for the reduction / scan rows (50 simd probes in the oracle in all), their status is unchanged.

### Newly implemented this round (46 probes) versus existing

| Item | Probes | How verified |
|---|---|---|
| `atomicrmw nand` / `uinc_wrap` / `udec_wrap` on device / threadgroup pointers (compare-exchange loop, memory semantics of the ordering operand, scope of the storage class) | 3 | equal to host LLVM (`matrix_golden.txt`, single thread per cell); 1024-invocation contention test (all invocations on ONE cell: final value and old-value histogram equal the sequential chain, 8 runs). Contention was run for device memory; the threadgroup path is the same code and is spirv-val + golden checked only. |
| `air.mad_sat.{s,u}` (i32, v4i32, i16) | 6 | oracle (saturating: wide multiply-add, INT_MIN/MAX operands) |
| `air.frexp`, `air.modf`, `air.ilogb` | 3 | oracle (0, -0, inf, NaN, denormals; frexp/modf return pairs, the oracle checks both members) |
| `air.pack.unorm10a2`, `air.pack.unorm4x8_srgb` and the unpack rows `air.unpack.unorm10a2`, `air.unpack.unorm4x8_srgb` | 4 (2 missing + 2 absent) | oracle (round-to-nearest-even of x * (2^n - 1) in float arithmetic, NaN -> 0, the sRGB conversions within the ULP / absolute tolerance stated in the test) |
| `llvm.is.fpclass` (all 10 mask bits) | 1 (+ 17 oracle-only variants: each single mask bit and two combinations, 4 f16 masks, v4f32) | oracle; the test input of `air2spv-llvm-unlowered-unit` that asserted the refusal now uses `llvm.umul.fix.sat` (still unlowered) |
| `llvm.smul.fix.sat` | 1 (+ 6 oracle-only variants: i32 scale 0 / 1 / 31, i16 scale 0 / 8 / 15) | oracle; scale 0 avoids the undefined full-width shift |
| 16-bit (`i16` / `f16`) simd / quad reductions and scans | 14 | oracle (CPU reference over the subgroup / quad, device subgroup size queried) |
| vector (`v4f32`) exclusive simd scans | 2 | oracle |
| `quad_prefix_exclusive_{sum,product}` | 10 | oracle |
| **total new** | **46** | |

## LLVM integer binary ops

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `add` | host-tested | i32, i64, i16, i8 |
| `sub` | host-tested | i32, i64, i16, i8 |
| `mul` | host-tested | i32, i64, i16, i8 |
| `udiv` | host-tested | i32, i64, i16, i8 |
| `sdiv` | host-tested | i32, i64, i16, i8 |
| `urem` | host-tested | i32, i64, i16, i8 |
| `srem` | host-tested | i32, i64, i16, i8 |
| `shl` | host-tested | i32, i64, i16, i8 |
| `lshr` | host-tested | i32, i64, i16, i8 |
| `ashr` | host-tested | i32, i64, i16, i8 |
| `and` | host-tested | i32, i64, i16, i8 |
| `or` | host-tested | i32, i64, i16, i8 |
| `xor` | host-tested | i32, i64, i16, i8 |
| `add__4_x` | host-tested | i32 |
| `sub__4_x` | host-tested | i32 |
| `mul__4_x` | host-tested | i32 |
| `udiv__4_x` | host-tested | i32 |
| `sdiv__4_x` | host-tested | i32 |
| `urem__4_x` | host-tested | i32 |
| `srem__4_x` | host-tested | i32 |
| `shl__4_x` | host-tested | i32 |
| `lshr__4_x` | host-tested | i32 |
| `ashr__4_x` | host-tested | i32 |
| `and__4_x` | host-tested | i32 |
| `or__4_x` | host-tested | i32 |
| `xor__4_x` | host-tested | i32 |
| `add__2_x` | host-tested | i16 |
| `sub__2_x` | host-tested | i16 |
| `mul__2_x` | host-tested | i16 |
| `udiv__2_x` | host-tested | i16 |
| `sdiv__2_x` | host-tested | i16 |
| `urem__2_x` | host-tested | i16 |
| `srem__2_x` | host-tested | i16 |
| `shl__2_x` | host-tested | i16 |
| `lshr__2_x` | host-tested | i16 |
| `ashr__2_x` | host-tested | i16 |
| `and__2_x` | host-tested | i16 |
| `or__2_x` | host-tested | i16 |
| `xor__2_x` | host-tested | i16 |

## LLVM float binary ops

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `fadd_float` | host-tested | - |
| `fsub_float` | host-tested | - |
| `fmul_float` | host-tested | - |
| `fdiv_float` | host-tested | - |
| `frem_float` | host-tested | - |
| `fneg_float` | host-tested | - |
| `fadd__4_x_float_` | host-tested | - |
| `fsub__4_x_float_` | host-tested | - |
| `fmul__4_x_float_` | host-tested | - |
| `fdiv__4_x_float_` | host-tested | - |
| `frem__4_x_float_` | host-tested | - |
| `fneg__4_x_float_` | host-tested | - |
| `fadd_half` | host-tested | - |
| `fsub_half` | host-tested | - |
| `fmul_half` | host-tested | - |
| `fdiv_half` | host-tested | - |
| `frem_half` | host-tested | - |
| `fneg_half` | host-tested | - |
| `fadd__2_x_half_` | host-tested | - |
| `fsub__2_x_half_` | host-tested | - |
| `fmul__2_x_half_` | host-tested | - |
| `fdiv__2_x_half_` | host-tested | - |
| `frem__2_x_half_` | host-tested | - |
| `fneg__2_x_half_` | host-tested | - |

## LLVM icmp/fcmp predicates

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `icmp_eq` | host-tested | i32, v4i32, i64 |
| `icmp_ne` | host-tested | i32, v4i32 |
| `icmp_ugt` | host-tested | i32, v4i32 |
| `icmp_uge` | host-tested | i32, v4i32 |
| `icmp_ult` | host-tested | i32, v4i32 |
| `icmp_ule` | host-tested | i32, v4i32 |
| `icmp_sgt` | host-tested | i32, v4i32 |
| `icmp_sge` | host-tested | i32, v4i32 |
| `icmp_slt` | host-tested | i32, v4i32, i8 |
| `icmp_sle` | host-tested | i32, v4i32 |
| `fcmp_false` | host-tested | f32, v4f32 |
| `fcmp_oeq` | host-tested | f32, v4f32 |
| `fcmp_ogt` | host-tested | f32, v4f32 |
| `fcmp_oge` | host-tested | f32, v4f32 |
| `fcmp_olt` | host-tested | f32, v4f32 |
| `fcmp_ole` | host-tested | f32, v4f32 |
| `fcmp_one` | host-tested | f32, v4f32 |
| `fcmp_ord` | host-tested | f32, v4f32 |
| `fcmp_ueq` | host-tested | f32, v4f32 |
| `fcmp_ugt` | host-tested | f32, v4f32 |
| `fcmp_uge` | host-tested | f32, v4f32 |
| `fcmp_ult` | host-tested | f32, v4f32 |
| `fcmp_ule` | host-tested | f32, v4f32 |
| `fcmp_une` | host-tested | f32, v4f32 |
| `fcmp_uno` | host-tested | f32, v4f32 |
| `fcmp_true` | host-tested | f32, v4f32 |

## LLVM select

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `select_scalar` | host-tested | i32, v4f32 |
| `select_vec` | host-tested | v4i32, v2f32 |
| `select` | host-tested | i64, i1 |

## LLVM casts

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `trunc` | host-tested | i32, i64, i32, i8 |
| `trunc__4_x` | host-tested | i32, i32 |
| `uitofp` | host-tested | i1, i32, i64 |
| `sitofp` | host-tested | i1, i32 |
| `uitofp__4_x` | host-tested | i1, i32 |
| `zext` | host-tested | i16, i32, i1 |
| `zext__2_x` | host-tested | i16 |
| `zext__4_x` | host-tested | i1 |
| `sext` | host-tested | i16, i32, i1 |
| `sext__2_x` | host-tested | i16 |
| `fptoui_float_to` | host-tested | i32 |
| `fptosi_float_to` | host-tested | i32 |
| `fptoui__4_x_float__to__4_x` | host-tested | i32 |
| `fptosi__4_x_float__to__4_x` | host-tested | i32 |
| `sitofp__2_x` | host-tested | i16 |
| `fptrunc_float_to_half` | host-tested | - |
| `fpext_half_to_float` | host-tested | - |
| `fptrunc__4_x_float__to__4_x_half_` | host-tested | - |
| `fpext__4_x_half__to__4_x_float_` | host-tested | - |
| `bitcast` | host-tested | i32, i32, i64 |
| `bitcast_float_to` | host-tested | i32 |
| `bitcast__4_x_float__to__4_x` | host-tested | i32 |
| `bitcast__2_x` | host-tested | i16 |
| `bitcast__2_x_float__to` | host-tested | i64 |
| `bitcast__2_x_half__to` | host-tested | i32 |
| `bitcast__4_x` | host-tested | i32, i8 |
| `bitcast_half_to` | host-tested | i16 |

## LLVM vector ops (extract/insert/shufflevector)

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `extractelt_dyn` | host-tested | - |
| `insertelt_dyn` | host-tested | - |
| `extractelt_i64idx` | host-tested | - |
| `shuffle_swizzle` | host-tested | - |
| `shuffle_two_src` | host-tested | - |
| `shuffle_widen` | host-tested | - |
| `shuffle_narrow` | host-tested | - |
| `shuffle_poison_lane` | host-tested | - |
| `shuffle_zeroinit_mask` | host-tested | - |
| `shuffle_widen_pair` | host-tested | - |
| `shuffle_i16x4` | host-tested | - |

## LLVM aggregates (extractvalue/insertvalue)

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `insertvalue_struct` | host-tested | - |
| `extractvalue_struct` | host-tested | - |
| `extractvalue_nested` | host-tested | - |
| `extractvalue_array` | host-tested | - |
| `insertvalue_vec_member` | host-tested | - |

## LLVM misc (freeze, ...)

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `freeze` | host-tested | i32, v4f32 |

## LLVM control flow (br/switch/phi/select)

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `switch` | host-tested | i32, i8, i64 |
| `switch_shared_target` | host-tested | - |
| `phi_vec_diamond` | host-tested | - |
| `phi` | host-tested | i1, i64 |
| `phi_const_incoming` | host-tested | - |
| `loop_counted` | host-tested | - |
| `unreachable_branch` | host-tested | - |

## LLVM getelementptr

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `gep_array_struct` | host-tested | - |
| `gep_dyn_array_local` | host-tested | - |
| `gep_vector_elem` | host-tested | - |
| `gep_global` | host-tested | i32 |
| `load_store_vec_global` | host-tested | - |
| `load_store` | host-tested | i8 |
| `load_store` | host-tested | i16 |
| `load_store` | host-tested | i64 |
| `load_store_half_global` | host-tested | - |

## LLVM atomic instructions (buffer/threadgroup)

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `atomicrmw_xchg` | host-tested | i32 |
| `atomicrmw_add` | host-tested | i32 |
| `atomicrmw_sub` | host-tested | i32 |
| `atomicrmw_and` | host-tested | i32 |
| `atomicrmw_nand` | host-tested (new) | i32 |
| `atomicrmw_or` | host-tested | i32 |
| `atomicrmw_xor` | host-tested | i32 |
| `atomicrmw_max` | host-tested | i32 |
| `atomicrmw_min` | host-tested | i32 |
| `atomicrmw_umax` | host-tested | i32 |
| `atomicrmw_umin` | host-tested | i32 |
| `atomicrmw_uinc_wrap` | host-tested (new) | i32 |
| `atomicrmw_udec_wrap` | host-tested (new) | i32 |
| `atomicrmw_add_acquire` | host-tested | - |
| `atomicrmw_add_release` | host-tested | - |
| `atomicrmw_add_acq_rel` | host-tested | - |
| `atomicrmw_add_seq_cst` | host-tested | - |
| `atomicrmw_add_singlethread` | host-tested | - |
| `atomicrmw_volatile` | host-tested | - |
| `cmpxchg_strong` | host-tested | - |
| `cmpxchg_success_flag` | host-tested | - |
| `cmpxchg_weak` | host-tested | - |
| `cmpxchg_acq_rel` | host-tested | - |
| `cmpxchg_seq_cst` | host-tested | - |
| `cmpxchg_whole_pair` | host-tested | - |
| `load_atomic` | host-tested | i32 |
| `load_atomic_acquire` | host-tested | - |
| `load_atomic_seq_cst` | host-tested | - |
| `store_atomic` | host-tested | i32 |
| `store_atomic_release` | host-tested | - |
| `store_atomic_seq_cst` | host-tested | - |
| `fence_acquire` | host-tested | - |
| `fence_release` | host-tested | - |
| `fence_acq_rel` | host-tested | - |
| `fence_seq_cst` | host-tested | - |
| `fence_singlethread` | host-tested | - |

## LLVM float atomics

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `atomicrmw_fadd` | host-tested | f32 |
| `atomicrmw_fsub` | host-tested | f32 |
| `atomicrmw_fmax` | blocked-needs-capture | f32 |
| `atomicrmw_fmin` | blocked-needs-capture | f32 |
| `load_atomic` | blocked-needs-capture | f32 |
| `store_atomic` | blocked-needs-capture | f32 |

## LLVM 64-bit atomics

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `atomicrmw_add` | host-tested | i64 |
| `cmpxchg` | host-tested | i64 |

## llvm.* float intrinsics

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `llvm_fabs` | host-tested | f32, v4f32, f16 |
| `llvm_sqrt` | host-tested | f32, v4f32, f16 |
| `llvm_floor` | host-tested | f32, v4f32, f16 |
| `llvm_ceil` | host-tested | f32, v4f32, f16 |
| `llvm_trunc` | host-tested | f32, v4f32, f16 |
| `llvm_rint` | host-tested | f32, v4f32, f16 |
| `llvm_nearbyint` | host-tested | f32, v4f32, f16 |
| `llvm_round` | host-tested | f32, v4f32, f16 |
| `llvm_roundeven` | host-tested | f32, v4f32, f16 |
| `llvm_exp` | oracle-tested | f32, v4f32, f16 |
| `llvm_exp2` | mixed | f32:oracle-tested, v4f32:oracle-tested, f16:host-tested |
| `llvm_exp10` | oracle-tested | f32, v4f32, f16 |
| `llvm_log` | oracle-tested | f32, v4f32, f16 |
| `llvm_log2` | mixed | f32:oracle-tested, v4f32:oracle-tested, f16:host-tested |
| `llvm_log10` | oracle-tested | f32, v4f32, f16 |
| `llvm_sin` | mixed | f32:oracle-tested, v4f32:oracle-tested, f16:host-tested |
| `llvm_cos` | mixed | f32:oracle-tested, v4f32:oracle-tested, f16:host-tested |
| `llvm_tan` | oracle-tested | f32, v4f32, f16 |
| `llvm_canonicalize` | oracle-tested | f32, v4f32, f16 |
| `llvm_copysign` | host-tested | f32, v4f32, f16 |
| `llvm_minnum` | host-tested | f32, v4f32, f16 |
| `llvm_maxnum` | host-tested | f32, v4f32, f16 |
| `llvm_minimum` | host-tested | f32, v4f32, f16 |
| `llvm_maximum` | host-tested | f32, v4f32, f16 |
| `llvm_pow` | oracle-tested | f32, v4f32, f16 |
| `llvm_powi` | oracle-tested | f32 |
| `llvm_is_fpclass` | oracle-tested (new) | f32 |

## llvm.* misc (expect/assume/...)

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `llvm_expect` | host-tested | i32, i1 |
| `llvm_assume__void` | host-tested | i1 |
| `llvm_vector_reduce_add` | host-tested | v4i32 |
| `llvm_vector_reduce_fadd` | host-tested | v4f32 |
| `llvm_vector_reduce_smax` | host-tested | v4i32 |
| `llvm_vector_reduce_umin` | host-tested | v4i32 |
| `llvm_vector_reduce_and` | host-tested | v4i32 |
| `llvm_vector_reduce_or` | host-tested | v4i32 |
| `llvm_vector_reduce_xor` | host-tested | v4i32 |
| `llvm_vector_reduce_fmax` | host-tested | v4f32 |
| `llvm_vector_reduce_fmin` | host-tested | v4f32 |
| `llvm_vector_reduce_mul` | host-tested | v4i32 |
| `llvm_smul_fix_sat` | oracle-tested (new) | i32 |

## llvm.*.sat

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `llvm_uadd_sat` | host-tested | i32, i16, v4i32, i8 |
| `llvm_usub_sat` | host-tested | i32, i16, v4i32, i8 |
| `llvm_sadd_sat` | host-tested | i32, i16, v4i32, i8 |
| `llvm_ssub_sat` | host-tested | i32, i16, v4i32, i8 |

## llvm.*.with.overflow

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `llvm_uadd_with_overflow` | host-tested | i32, i16, i64 |
| `llvm_usub_with_overflow` | host-tested | i32, i16, i64 |
| `llvm_sadd_with_overflow` | host-tested | i32, i16, i64 |
| `llvm_ssub_with_overflow` | host-tested | i32, i16, i64 |
| `llvm_umul_with_overflow` | host-tested | i32, i16, i64 |
| `llvm_smul_with_overflow` | host-tested | i32, i16, i64 |

## air.* float math (fast_/precise_/plain)

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `air_fabs` | oracle-tested | f32, v4f32, f16 |
| `air_floor` | oracle-tested | f32, v4f32, f16 |
| `air_ceil` | oracle-tested | f32, v4f32, f16 |
| `air_trunc` | oracle-tested | f32, v4f32, f16 |
| `air_fract` | oracle-tested | f32, v4f32, f16 |
| `air_sqrt` | oracle-tested | f32, v4f32, f16 |
| `air_rsqrt` | oracle-tested | f32, v4f32, f16 |
| `air_exp` | oracle-tested | f32, v4f32, f16 |
| `air_exp2` | oracle-tested | f32, v4f32, f16 |
| `air_log` | oracle-tested | f32, v4f32, f16 |
| `air_log2` | oracle-tested | f32, v4f32, f16 |
| `air_sin` | oracle-tested | f32, v4f32, f16 |
| `air_cos` | oracle-tested | f32, v4f32, f16 |
| `air_sign` | oracle-tested | f32, v4f32, f16 |
| `air_saturate` | oracle-tested | f32, v4f32, f16 |
| `air_round` | oracle-tested | f32, v4f32, f16 |
| `air_fast_fabs` | oracle-tested | f32, v4f32, f16 |
| `air_fast_floor` | oracle-tested | f32, v4f32, f16 |
| `air_fast_ceil` | oracle-tested | f32, v4f32, f16 |
| `air_fast_trunc` | oracle-tested | f32, v4f32, f16 |
| `air_fast_fract` | oracle-tested | f32, v4f32, f16 |
| `air_fast_sqrt` | oracle-tested | f32, v4f32, f16 |
| `air_fast_rsqrt` | oracle-tested | f32, v4f32, f16 |
| `air_fast_exp` | oracle-tested | f32, v4f32, f16 |
| `air_fast_exp2` | oracle-tested | f32, v4f32, f16 |
| `air_fast_log` | oracle-tested | f32, v4f32, f16 |
| `air_fast_log2` | oracle-tested | f32, v4f32, f16 |
| `air_fast_sin` | oracle-tested | f32, v4f32, f16 |
| `air_fast_cos` | oracle-tested | f32, v4f32, f16 |
| `air_fast_sign` | oracle-tested | f32, v4f32, f16 |
| `air_fast_saturate` | oracle-tested | f32, v4f32, f16 |
| `air_fast_round` | oracle-tested | f32, v4f32, f16 |
| `air_precise_fabs` | oracle-tested | f32, v4f32, f16 |
| `air_precise_floor` | oracle-tested | f32, v4f32, f16 |
| `air_precise_ceil` | oracle-tested | f32, v4f32, f16 |
| `air_precise_trunc` | oracle-tested | f32, v4f32, f16 |
| `air_precise_fract` | oracle-tested | f32, v4f32, f16 |
| `air_precise_sqrt` | oracle-tested | f32, v4f32, f16 |
| `air_precise_rsqrt` | oracle-tested | f32, v4f32, f16 |
| `air_precise_exp` | oracle-tested | f32, v4f32, f16 |
| `air_precise_exp2` | oracle-tested | f32, v4f32, f16 |
| `air_precise_log` | oracle-tested | f32, v4f32, f16 |
| `air_precise_log2` | oracle-tested | f32, v4f32, f16 |
| `air_precise_sin` | oracle-tested | f32, v4f32, f16 |
| `air_precise_cos` | oracle-tested | f32, v4f32, f16 |
| `air_precise_sign` | oracle-tested | f32, v4f32, f16 |
| `air_precise_saturate` | oracle-tested | f32, v4f32, f16 |
| `air_precise_round` | oracle-tested | f32, v4f32, f16 |

## air.* float math, two-operand and misc

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `air_log10` | oracle-tested | f32, v4f32, f16 |
| `air_exp10` | oracle-tested | f32, v4f32, f16 |
| `air_rint` | oracle-tested | f32, v4f32, f16 |
| `air_tan` | oracle-tested | f32, v4f32, f16 |
| `air_asin` | oracle-tested | f32, v4f32, f16 |
| `air_acos` | oracle-tested | f32, v4f32, f16 |
| `air_atan` | oracle-tested | f32, v4f32, f16 |
| `air_sinh` | oracle-tested | f32, v4f32, f16 |
| `air_cosh` | oracle-tested | f32, v4f32, f16 |
| `air_tanh` | oracle-tested | f32, v4f32, f16 |
| `air_radians` | oracle-tested | f32, v4f32, f16 |
| `air_degrees` | oracle-tested | f32, v4f32, f16 |
| `air_normalize` | oracle-tested | f32, v4f32, f16, v3f32 |
| `air_length` | oracle-tested | f32, v4f32, f16 |
| `air_fmin` | oracle-tested | f32, v4f32, f16 |
| `air_fmax` | oracle-tested | f32, v4f32, f16 |
| `air_pow` | oracle-tested | f32, v4f32, f16 |
| `air_powr` | oracle-tested | f32, v4f32, f16 |
| `air_atan2` | oracle-tested | f32, v4f32, f16 |
| `air_fmod` | oracle-tested | f32, v4f32, f16 |
| `air_step` | oracle-tested | f32, v4f32, f16 |
| `air_copysign` | oracle-tested | f32, v4f32, f16 |
| `air_fdim` | oracle-tested | f32, v4f32, f16 |
| `air_distance` | oracle-tested | f32, v4f32, f16 |
| `air_reflect` | oracle-tested | f32, v4f32, f16 |
| `air_fma` | oracle-tested | f32, v4f32, f16 |
| `air_mix` | oracle-tested | f32, v4f32, f16 |
| `air_smoothstep` | oracle-tested | f32, v4f32, f16 |
| `air_fmin3` | oracle-tested | f32, v4f32, f16 |
| `air_fmax3` | oracle-tested | f32, v4f32, f16 |
| `air_median3` | oracle-tested | f32, v4f32, f16 |
| `air_fast_clamp` | oracle-tested | f32, v4f32, f16 |
| `air_clamp` | oracle-tested | f32, v4f32, f16 |
| `air_faceforward` | oracle-tested | f32, v4f32, f16 |
| `air_isnan` | oracle-tested | f32, v4f32, f16 |
| `air_isinf` | oracle-tested | f32, v4f32 |
| `air_isfinite` | oracle-tested | f32, v4f32 |
| `air_isnormal` | oracle-tested | f32 |
| `air_signbit` | oracle-tested | f32 |
| `air_isunordered` | oracle-tested | f32 |
| `air_length_squared` | oracle-tested | v4f32 |
| `air_ldexp` | oracle-tested | f32 |
| `air_ilogb` | oracle-tested (new) | f32 |
| `air_frexp` | oracle-tested (new) | f32 |
| `air_modf` | oracle-tested (new) | f32 |
| `air_dot` | oracle-tested | v4f32, v3f32 |
| `air_cross` | oracle-tested | v3f32 |
| `air_refract` | oracle-tested | v3f32 |

## air.* integer intrinsics

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `air_min_s` | oracle-tested | i32, v4i32, i16 |
| `air_min_u` | oracle-tested | i32, v4i32, i16 |
| `air_max_s` | oracle-tested | i32, v4i32, i16 |
| `air_max_u` | oracle-tested | i32, v4i32, i16 |
| `air_clamp_s` | oracle-tested | i32, v4i32, i16 |
| `air_median3_s` | oracle-tested | i32, v4i32, i16 |
| `air_mad_sat_s` | oracle-tested (new) | i32, v4i32, i16 |
| `air_hadd_s` | oracle-tested | i32, v4i32, i16 |
| `air_rhadd_s` | oracle-tested | i32, v4i32, i16 |
| `air_mul_hi_s` | oracle-tested | i32, v4i32, i16 |
| `air_add_sat_s` | oracle-tested | i32, v4i32, i16 |
| `air_sub_sat_s` | oracle-tested | i32, v4i32, i16 |
| `air_abs_s` | oracle-tested | i32, v4i32, i16 |
| `air_absdiff_s` | oracle-tested | i32, v4i32, i16 |
| `air_clamp_u` | oracle-tested | i32, v4i32, i16 |
| `air_median3_u` | oracle-tested | i32, v4i32, i16 |
| `air_mad_sat_u` | oracle-tested (new) | i32, v4i32, i16 |
| `air_hadd_u` | oracle-tested | i32, v4i32, i16 |
| `air_rhadd_u` | oracle-tested | i32, v4i32, i16 |
| `air_mul_hi_u` | oracle-tested | i32, v4i32, i16 |
| `air_add_sat_u` | oracle-tested | i32, v4i32, i16 |
| `air_sub_sat_u` | oracle-tested | i32, v4i32, i16 |
| `air_abs_u` | oracle-tested | i32, v4i32, i16 |
| `air_absdiff_u` | oracle-tested | i32, v4i32, i16 |
| `air_popcount` | oracle-tested | i32, v4i32, i16 |
| `air_reverse_bits` | oracle-tested | i32, v4i32, i16 |
| `air_clz` | oracle-tested | i32, v4i32, i16 |
| `air_ctz` | oracle-tested | i32, v4i32, i16 |
| `air_rotate` | oracle-tested | i32, v4i32, i16 |
| `air_extract_bits_u` | oracle-tested | i32, v4i32, i16 |
| `air_insert_bits_u` | oracle-tested | i32, v4i32, i16 |
| `air_select` | oracle-tested | v4f32, i32 |
| `air_bitselect` | oracle-tested | i32 |

## air.convert casts

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `air_convert_f` | mixed | f32:oracle-tested, f32:host-tested, v4f32:oracle-tested, v4f32:oracle-tested, f16:oracle-tested, f32:oracle-tested, v4f16:oracle-tested, f32:oracle-tested, f32:oracle-tested, f16:oracle-tested, v2f32:oracle-tested |
| `air_convert_s` | oracle-tested | i32, v4i32, i16, i32, i64, v2i32 |
| `air_convert_u` | oracle-tested | i32, v4i32, i8, i64, i32, i64 |
| `air_pack_unorm4x8` | oracle-tested | v4f32 |
| `air_pack_snorm4x8` | oracle-tested | v4f32 |
| `air_unpack_snorm4x8` | oracle-tested | v4f32 |
| `air_unpack_unorm4x8` | oracle-tested | v4f32 |
| `air_pack_unorm2x16` | oracle-tested | v2f32 |
| `air_pack_snorm2x16` | oracle-tested | v2f32 |
| `air_unpack_unorm2x16` | oracle-tested | v2f32 |
| `air_unpack_snorm2x16` | oracle-tested | v2f32 |
| `air_pack_half2x16` | oracle-tested | v2f32 |
| `air_unpack_half2x16` | oracle-tested | v2f32 |
| `air_pack_unorm10a2` | oracle-tested (new) | v4f32 |
| `air_pack_unorm4x8_srgb` | oracle-tested (new) | v4f32 |
| `air_unpack_unorm10a2` | oracle-tested (new) | v4f32 |
| `air_unpack_unorm4x8_srgb` | oracle-tested (new) | v4f32 |

## air.simd_* / air.quad_* group ops

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `air_simd_shuffle` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_simd_shuffle_up` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_simd_shuffle_down` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_simd_shuffle_xor` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_simd_broadcast` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_simd_broadcast_first` | blocked-needs-capture | f32, i32, f16, i16, v4f32 |
| `air_quad_broadcast` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_quad_shuffle` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_quad_shuffle_xor` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_quad_shuffle_up` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_quad_shuffle_down` | host-tested | f32, i32, f16, i16, v4f32 |
| `air_simd_sum` | mixed | f32:host-tested, i32:host-tested, f16:oracle-tested (new), i16:oracle-tested (new), v4f32:host-tested |
| `air_simd_product` | mixed | f32:host-tested, i32:host-tested, f16:oracle-tested (new), i16:oracle-tested (new), v4f32:host-tested |
| `air_simd_prefix_inclusive_sum` | mixed | f32:host-tested, i32:host-tested, f16:oracle-tested (new), i16:oracle-tested (new), v4f32:host-tested |
| `air_simd_prefix_exclusive_sum` | mixed | f32:host-tested, i32:host-tested, f16:oracle-tested (new), i16:oracle-tested (new), v4f32:oracle-tested (new) |
| `air_simd_prefix_inclusive_product` | mixed | f32:host-tested, i32:host-tested, f16:oracle-tested (new), i16:oracle-tested (new), v4f32:host-tested |
| `air_simd_prefix_exclusive_product` | mixed | f32:host-tested, i32:host-tested, f16:oracle-tested (new), i16:oracle-tested (new), v4f32:oracle-tested (new) |
| `air_quad_sum` | mixed | f32:host-tested, i32:host-tested, f16:oracle-tested (new), i16:oracle-tested (new), v4f32:host-tested |
| `air_quad_prefix_inclusive_sum` | mixed | f32:host-tested, i32:host-tested, f16:oracle-tested (new), i16:oracle-tested (new), v4f32:host-tested |
| `air_quad_prefix_exclusive_sum` | oracle-tested (new) | f32, i32, f16, i16, v4f32 |
| `air_quad_prefix_exclusive_product` | oracle-tested (new) | f32, i32, f16, i16, v4f32 |
| `air_simd_min` | host-tested | f32, i32 |
| `air_simd_max` | host-tested | f32, i32 |
| `air_simd_min_s` | host-tested | i32 |
| `air_simd_max_u` | host-tested | i32 |
| `air_simd_and` | host-tested | i32 |
| `air_simd_or` | host-tested | i32 |
| `air_simd_xor` | host-tested | i32 |
| `air_simd_all_` | blocked-needs-capture | i1 |
| `air_simd_any_` | blocked-needs-capture | i1 |
| `air_simd_ballot_` | blocked-needs-capture | i64 |
| `air_simd_is_first_` | blocked-needs-capture | i1 |
| `air_quad_all_` | blocked-needs-capture | i1 |
| `air_quad_any_` | blocked-needs-capture | i1 |
| `air_simd_active_threads_mask_` | blocked-needs-capture | i64 |
| `air_simdgroup_barrier__void_` | implemented | - |
| `air_wg_barrier__void` | host-tested | i32 |

## LLVM atomic instructions (function-storage)

| Opcode / intrinsic | Status | Per type |
|---|---|---|
| `atomicrmw_fn_xchg` | host-tested | - |
| `atomicrmw_fn_add` | host-tested | - |
| `atomicrmw_fn_sub` | host-tested | - |
| `atomicrmw_fn_and` | host-tested | - |
| `atomicrmw_fn_nand` | host-tested | - |
| `atomicrmw_fn_or` | host-tested | - |
| `atomicrmw_fn_xor` | host-tested | - |
| `atomicrmw_fn_max` | host-tested | - |
| `atomicrmw_fn_min` | host-tested | - |
| `atomicrmw_fn_umax` | host-tested | - |
| `atomicrmw_fn_umin` | host-tested | - |
| `atomicrmw_fn_uinc_wrap` | host-tested | - |
| `atomicrmw_fn_udec_wrap` | host-tested | - |
| `atomicrmw_fn_fadd` | host-tested | - |
| `atomicrmw_fn_fsub` | host-tested | - |
| `atomicrmw_fn_fmax` | host-tested | - |
| `atomicrmw_fn_fmin` | host-tested | - |
| `cmpxchg_fn` | host-tested | - |
| `load_store_atomic_fn` | host-tested | - |

## Methodology

1. **Probe generation.** `tests/fixtures/gen-matrix-probes.py` reads `gen-matrix-probes.tbl` and writes one LLVM IR module per probe (a kernel that loads per-thread operands from `tid`, applies the opcode and stores the result and a scratch word), assembled with `llvm-as` into AIR-shaped bitcode. `--family DIR` writes the per-family fixtures `matrix_<family>.ll/.air.bc` used by the tests.
2. **Translation + validation.** Each probe goes through `lagfx_air2spv_translate_*` as a compute kernel; the module must pass `spirv-val --target-env vulkan1.2` and must not appear in the unlowered-call ledger (`lagfx_air2spv_unlowered_calls`).
3. **Differential execution.** host-tested probes were run on Mesa lavapipe and compared word for word with the same IR compiled with clang for the host CPU. Only 1-ulp differences were seen (`llvm.exp/exp2/exp10`, lavapipe vs libm); those are counted as host-tested.
4. **simd/quad ops**: the 82 host-tested rows were checked against the Metal definition by hand (sum/product/prefix over lanes 1..N, quad = 4 consecutive lanes, exclusive scan lane 0 = identity). Round 2 turned that hand check into code for the reductions and scans (`ref_simd` in the oracle test, device subgroup size queried; 50 probes). The names `air.simd_*` / `air.quad_*` follow the MSL function names and the vertex-language/air intrinsic list; no device capture of them exists, which is why the divergent-control-flow forms are blocked.
5. **Oracle (round 2).** `tests/fixtures/gen-oracle-probes.py` writes `tests/fixtures/oracle/oracle_NN.air.bc` (14 modules, 597 probes): every probe reads its operands from a buffer that the test fills with boundary lists (two 32-entry lists. floats: +-0, +-1, +-0.5, +-1.5, +-2.5, +-inf, quiet and signalling NaN with payload and sign, +-FLT_MAX, FLT_MIN, denormals, 1 +- ulp, 2^23 and 2^23 + 1, 0.1, 0.3, pi, 100.5, 1e10, 123456; integers: 0, 1, 2, 3, 7, 8, 15, 16, 31, 32, 33, 63, 64, 127, 128, 255, 256, 0x7fff, 0x8000, 0xffff, 0x10000, INT_MAX, INT_MIN, INT_MIN + 1, -1, -2, INT_MAX - 1, patterns 0x5555.. / 0xaaaa.., 100000; so shift amounts and bit counts of width - 1, width and width + 1 occur for every width) and stores the COMPLETE result (up to 4 words). The test computes the reference per lane in C (double precision math for float functions, 128-bit integers for the integer ones) and compares: integers, bit operations and conversions bit-exact; exact float functions (floor, ceil, trunc, fabs, copysign, min/max ...) bit-exact except the sign of zero where Metal does not define it; float arithmetic within 2 ULP; sqrt / rsqrt class 2 ULP precise, 4 ULP fast_ / plain; transcendental functions within 8 ULP for the precise spelling and 16 ULP for fast_ / plain, plus an absolute 2^-20 (f16: 2^-10) near zero (f16 results are compared in half ULPs with the same counts) except where the Vulkan numerical-precision table is wider and the test says so (`pow` = 3 + 2 |y log2 x| plus the log2 error scaled by y, inverse trigonometric 4096 ULP, `powi` 8 + |n| (4 + |log2 x|), `fma` also an absolute error of the unfused product). Metal fast_ / plain spellings leave inf / NaN / denormal operands of the non-exact functions unspecified: those lanes are skipped, as are operands for which Metal itself is undefined (clamp with lo > hi, extract_bits / insert_bits with offset + bits > width, pow with x < 0 or x == 0 and y <= 0, asin / acos outside [-1, 1], `refract` with a non-normalised N, edge0 == edge1). `fmin` / `fmax` with a NaN operand are checked twice: the default build accepts either answer (SPIR-V FMin / FMax are undefined there), a second run with `lagfx_air2spv_set_nanmax(1)` requires the Metal answer. Result: 597 of 597 probes compared (502,093 lane comparisons), 0 mismatches, 5 documented lavapipe deviations.
6. **Documented deviations (reported, not failed).** `air.convert.f.f32.f.f16`, `air.convert.s.i16.f.f16`, `air.convert.s.i32.f.f16`: the translated module has `OpFConvert %half` followed by `OpFConvert %float` (checked with spirv-dis), but lavapipe's NIR folds the f32 -> f16 -> f32 round trip and returns the unrounded value (416 of 1024 lanes for the first one); `air.asin.f16` / `air.acos.f16`: lavapipe returns NaN for +-1.0 in half precision. These are driver behaviours; the SPIR-V is correct, so they are not translator defects, but a device that does fold the round trip would differ from Metal there.

Host-verified means lavapipe (llvmpipe CPU Vulkan, subgroup size 8). Nothing here has run on Adreno / Turnip: wide subgroups (64-128) take the `t_simd_emul` shuffle path, which was exercised on lavapipe only with logical widths <= its subgroup size.

## Not done / blocked

Blocked (need captured AIR or device features not tracked in `src/vulkan/caps.c`, which is out of scope for this area):

- `air.simd_ballot`, `air.simd_active_threads_mask`, `air.simd_is_first`, `air.simd_all/any`, `air.quad_all/any`, `air.simd_broadcast_first`: depend on the active-lane mask under divergence and a ballot capability, and the AIR return types (64-bit mask) have never been captured.
- `atomicrmw fmin/fmax` and `load atomic` / `store atomic` on float buffers: need `shaderBufferFloat32AtomicMinMax` / float atomic load-store device features, which `caps.c` does not track; refused by name rather than emitted.

Missing: none of the round-1 list remains. Not a target: 8-wide vectors (`<8 x i32>`) have no Vulkan representation without Vector16 and do not occur in Metal (max vec4).

Verification gaps (honest list): nothing here has run on a device other than lavapipe; the oracle checks lavapipe's arithmetic, not Adreno's, so the ULP tolerances are the Vulkan numerical-precision limits, not a measured Adreno accuracy; the CAS-loop contention test ran on device memory only; the 5 lavapipe deviations above are open until a second driver is tried.
