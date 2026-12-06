target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
define void @matrix_llvm_atomic_fn(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr i32, ptr addrspace(1) %c, i64 %o_t
  %v1 = add i32 %tid, 1
  %v2 = add i32 %tid, 4
  %u2_1 = alloca i32, align 4
  store i32 %v2, ptr %u2_1, align 4
  %u3_3 = atomicrmw xchg ptr %u2_1, i32 %v1 monotonic
  %u4_2 = load i32, ptr %u2_1, align 4
  %res6 = xor i32 %u3_3, %u4_2
  %v7 = add i32 %tid, 1
  %v8 = add i32 %tid, 4
  %u8_1 = alloca i32, align 4
  store i32 %v8, ptr %u8_1, align 4
  %u9_3 = atomicrmw add ptr %u8_1, i32 %v7 monotonic
  %u10_2 = load i32, ptr %u8_1, align 4
  %res12 = xor i32 %u9_3, %u10_2
  %v13 = xor i32 %res6, %res12
  %v14 = add i32 %tid, 1
  %v15 = add i32 %tid, 4
  %u15_1 = alloca i32, align 4
  store i32 %v15, ptr %u15_1, align 4
  %u16_3 = atomicrmw sub ptr %u15_1, i32 %v14 monotonic
  %u17_2 = load i32, ptr %u15_1, align 4
  %res19 = xor i32 %u16_3, %u17_2
  %v20 = xor i32 %v13, %res19
  %v21 = add i32 %tid, 1
  %v22 = add i32 %tid, 4
  %u22_1 = alloca i32, align 4
  store i32 %v22, ptr %u22_1, align 4
  %u23_3 = atomicrmw and ptr %u22_1, i32 %v21 monotonic
  %u24_2 = load i32, ptr %u22_1, align 4
  %res26 = xor i32 %u23_3, %u24_2
  %v27 = xor i32 %v20, %res26
  %v28 = add i32 %tid, 1
  %v29 = add i32 %tid, 4
  %u29_1 = alloca i32, align 4
  store i32 %v29, ptr %u29_1, align 4
  %u30_3 = atomicrmw nand ptr %u29_1, i32 %v28 monotonic
  %u31_2 = load i32, ptr %u29_1, align 4
  %res33 = xor i32 %u30_3, %u31_2
  %v34 = xor i32 %v27, %res33
  %v35 = add i32 %tid, 1
  %v36 = add i32 %tid, 4
  %u36_1 = alloca i32, align 4
  store i32 %v36, ptr %u36_1, align 4
  %u37_3 = atomicrmw or ptr %u36_1, i32 %v35 monotonic
  %u38_2 = load i32, ptr %u36_1, align 4
  %res40 = xor i32 %u37_3, %u38_2
  %v41 = xor i32 %v34, %res40
  %v42 = add i32 %tid, 1
  %v43 = add i32 %tid, 4
  %u43_1 = alloca i32, align 4
  store i32 %v43, ptr %u43_1, align 4
  %u44_3 = atomicrmw xor ptr %u43_1, i32 %v42 monotonic
  %u45_2 = load i32, ptr %u43_1, align 4
  %res47 = xor i32 %u44_3, %u45_2
  %v48 = xor i32 %v41, %res47
  %v49 = add i32 %tid, 1
  %v50 = add i32 %tid, 4
  %u50_1 = alloca i32, align 4
  store i32 %v50, ptr %u50_1, align 4
  %u51_3 = atomicrmw max ptr %u50_1, i32 %v49 monotonic
  %u52_2 = load i32, ptr %u50_1, align 4
  %res54 = xor i32 %u51_3, %u52_2
  %v55 = xor i32 %v48, %res54
  %v56 = add i32 %tid, 1
  %v57 = add i32 %tid, 4
  %u57_1 = alloca i32, align 4
  store i32 %v57, ptr %u57_1, align 4
  %u58_3 = atomicrmw min ptr %u57_1, i32 %v56 monotonic
  %u59_2 = load i32, ptr %u57_1, align 4
  %res61 = xor i32 %u58_3, %u59_2
  %v62 = xor i32 %v55, %res61
  %v63 = add i32 %tid, 1
  %v64 = add i32 %tid, 4
  %u64_1 = alloca i32, align 4
  store i32 %v64, ptr %u64_1, align 4
  %u65_3 = atomicrmw umax ptr %u64_1, i32 %v63 monotonic
  %u66_2 = load i32, ptr %u64_1, align 4
  %res68 = xor i32 %u65_3, %u66_2
  %v69 = xor i32 %v62, %res68
  %v70 = add i32 %tid, 1
  %v71 = add i32 %tid, 4
  %u71_1 = alloca i32, align 4
  store i32 %v71, ptr %u71_1, align 4
  %u72_3 = atomicrmw umin ptr %u71_1, i32 %v70 monotonic
  %u73_2 = load i32, ptr %u71_1, align 4
  %res75 = xor i32 %u72_3, %u73_2
  %v76 = xor i32 %v69, %res75
  %v77 = add i32 %tid, 1
  %v78 = add i32 %tid, 4
  %u78_1 = alloca i32, align 4
  store i32 %v78, ptr %u78_1, align 4
  %u79_3 = atomicrmw uinc_wrap ptr %u78_1, i32 %v77 monotonic
  %u80_2 = load i32, ptr %u78_1, align 4
  %res82 = xor i32 %u79_3, %u80_2
  %v83 = xor i32 %v76, %res82
  %v84 = add i32 %tid, 1
  %v85 = add i32 %tid, 4
  %u85_1 = alloca i32, align 4
  store i32 %v85, ptr %u85_1, align 4
  %u86_3 = atomicrmw udec_wrap ptr %u85_1, i32 %v84 monotonic
  %u87_2 = load i32, ptr %u85_1, align 4
  %res89 = xor i32 %u86_3, %u87_2
  %v90 = xor i32 %v83, %res89
  %v92 = add i32 %tid, 1
  %v93 = call float @air.convert.f.f32.u.i32(i32 %v92)
  %v94 = fmul float %v93, 0x3FB0000000000000
  %v95 = fadd float %v94, 0x3FD0000000000000
  %v97 = add i32 %tid, 4
  %v98 = call float @air.convert.f.f32.u.i32(i32 %v97)
  %v99 = fmul float %v98, 0x3FB0000000000000
  %v100 = fadd float %v99, 0x3FD0000000000000
  %u100_1 = alloca float, align 4
  store float %v100, ptr %u100_1, align 4
  %u101_3 = atomicrmw fadd ptr %u100_1, float %v95 monotonic
  %u102_2 = load float, ptr %u100_1, align 4
  %res104 = fadd float %u101_3, %u102_2
  %v105 = bitcast float %res104 to i32
  %v106 = xor i32 %v90, %v105
  %v108 = add i32 %tid, 1
  %v109 = call float @air.convert.f.f32.u.i32(i32 %v108)
  %v110 = fmul float %v109, 0x3FB0000000000000
  %v111 = fadd float %v110, 0x3FD0000000000000
  %v113 = add i32 %tid, 4
  %v114 = call float @air.convert.f.f32.u.i32(i32 %v113)
  %v115 = fmul float %v114, 0x3FB0000000000000
  %v116 = fadd float %v115, 0x3FD0000000000000
  %u116_1 = alloca float, align 4
  store float %v116, ptr %u116_1, align 4
  %u117_3 = atomicrmw fsub ptr %u116_1, float %v111 monotonic
  %u118_2 = load float, ptr %u116_1, align 4
  %res120 = fadd float %u117_3, %u118_2
  %v121 = bitcast float %res120 to i32
  %v122 = xor i32 %v106, %v121
  %v124 = add i32 %tid, 1
  %v125 = call float @air.convert.f.f32.u.i32(i32 %v124)
  %v126 = fmul float %v125, 0x3FB0000000000000
  %v127 = fadd float %v126, 0x3FD0000000000000
  %v129 = add i32 %tid, 4
  %v130 = call float @air.convert.f.f32.u.i32(i32 %v129)
  %v131 = fmul float %v130, 0x3FB0000000000000
  %v132 = fadd float %v131, 0x3FD0000000000000
  %u132_1 = alloca float, align 4
  store float %v132, ptr %u132_1, align 4
  %u133_3 = atomicrmw fmax ptr %u132_1, float %v127 monotonic
  %u134_2 = load float, ptr %u132_1, align 4
  %res136 = fadd float %u133_3, %u134_2
  %v137 = bitcast float %res136 to i32
  %v138 = xor i32 %v122, %v137
  %v140 = add i32 %tid, 1
  %v141 = call float @air.convert.f.f32.u.i32(i32 %v140)
  %v142 = fmul float %v141, 0x3FB0000000000000
  %v143 = fadd float %v142, 0x3FD0000000000000
  %v145 = add i32 %tid, 4
  %v146 = call float @air.convert.f.f32.u.i32(i32 %v145)
  %v147 = fmul float %v146, 0x3FB0000000000000
  %v148 = fadd float %v147, 0x3FD0000000000000
  %u148_1 = alloca float, align 4
  store float %v148, ptr %u148_1, align 4
  %u149_3 = atomicrmw fmin ptr %u148_1, float %v143 monotonic
  %u150_2 = load float, ptr %u148_1, align 4
  %res152 = fadd float %u149_3, %u150_2
  %v153 = bitcast float %res152 to i32
  %v154 = xor i32 %v138, %v153
  %v155 = add i32 %tid, 1
  %v156 = add i32 %tid, 4
  %u156_1 = alloca i32, align 4
  store i32 %v156, ptr %u156_1, align 4
  %u157_3 = cmpxchg ptr %u156_1, i32 %v155, i32 77 seq_cst seq_cst
  %u158_4 = extractvalue { i32, i1 } %u157_3, 0
  %u159_5 = extractvalue { i32, i1 } %u157_3, 1
  %u160_6 = load i32, ptr %u156_1, align 4
  %u161_7 = zext i1 %u159_5 to i32
  %u162_8 = xor i32 %u158_4, %u160_6
  %res164 = add i32 %u162_8, %u161_7
  %v165 = xor i32 %v154, %res164
  %v166 = add i32 %tid, 1
  %u166_1 = alloca i32, align 4
  store atomic i32 %v166, ptr %u166_1 release, align 4
  %res168 = load atomic i32, ptr %u166_1 acquire, align 4
  %v169 = xor i32 %v165, %res168
  store i32 %v169, ptr addrspace(1) %o_p
  ret void
}
!llvm.module.flags = !{!0}
!air.version = !{!1}
!air.language_version = !{!2}
!0 = !{i32 1, !"wchar_size", i32 4}
!1 = !{i32 2, i32 7, i32 0}
!2 = !{!"Metal", i32 3, i32 2, i32 0}
!3 = !{}
!air.kernel = !{!20}
!20 = !{ptr @matrix_llvm_atomic_fn, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
