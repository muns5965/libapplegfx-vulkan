target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare i32 @llvm.expect.i32(i32, i32)
declare i1 @llvm.expect.i1(i1, i1)
declare void @llvm.assume(i1)
declare i32 @llvm.vector.reduce.add.v4i32(<4 x i32>)
declare float @llvm.vector.reduce.fadd.v4f32(float, <4 x float>)
declare i32 @llvm.vector.reduce.smax.v4i32(<4 x i32>)
declare i32 @llvm.vector.reduce.umin.v4i32(<4 x i32>)
declare i32 @llvm.vector.reduce.and.v4i32(<4 x i32>)
declare i32 @llvm.vector.reduce.or.v4i32(<4 x i32>)
declare i32 @llvm.vector.reduce.xor.v4i32(<4 x i32>)
declare float @llvm.vector.reduce.fmax.v4f32(<4 x float>)
declare float @llvm.vector.reduce.fmin.v4f32(<4 x float>)
declare i32 @llvm.vector.reduce.mul.v4i32(<4 x i32>)
declare i32 @llvm.smul.fix.sat.i32(i32, i32, i32)
define void @matrix_llvm_misc(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr i32, ptr addrspace(1) %c, i64 %o_t
  %v1 = add i32 %tid, 1
  %v2 = add i32 %tid, 4
  %r3 = call i32 @llvm.expect.i32(i32 %v1, i32 %v2)
  %v4 = icmp ugt i32 %tid, 6
  %v5 = icmp ugt i32 %tid, 9
  %r6 = call i1 @llvm.expect.i1(i1 %v4, i1 %v5)
  %v7 = zext i1 %r6 to i32
  %v8 = xor i32 %r3, %v7
  %v9 = icmp ugt i32 %tid, 6
  call void @llvm.assume(i1 %v9)
  %v10 = add i32 %tid, 1
  %v11 = insertelement <4 x i32> poison, i32 %v10, i32 0
  %v12 = add i32 %tid, 2
  %v13 = insertelement <4 x i32> %v11, i32 %v12, i32 1
  %v14 = add i32 %tid, 3
  %v15 = insertelement <4 x i32> %v13, i32 %v14, i32 2
  %v16 = add i32 %tid, 4
  %v17 = insertelement <4 x i32> %v15, i32 %v16, i32 3
  %r18 = call i32 @llvm.vector.reduce.add.v4i32(<4 x i32> %v17)
  %v19 = xor i32 %v8, %r18
  %v21 = add i32 %tid, 1
  %v22 = call float @air.convert.f.f32.u.i32(i32 %v21)
  %v23 = fmul float %v22, 0x3FB0000000000000
  %v24 = fadd float %v23, 0x3FD0000000000000
  %v26 = add i32 %tid, 4
  %v27 = call float @air.convert.f.f32.u.i32(i32 %v26)
  %v28 = fmul float %v27, 0x3FB0000000000000
  %v29 = fadd float %v28, 0x3FD0000000000000
  %v30 = insertelement <4 x float> poison, float %v29, i32 0
  %v32 = add i32 %tid, 5
  %v33 = call float @air.convert.f.f32.u.i32(i32 %v32)
  %v34 = fmul float %v33, 0x3FB0000000000000
  %v35 = fadd float %v34, 0x3FD0000000000000
  %v36 = insertelement <4 x float> %v30, float %v35, i32 1
  %v38 = add i32 %tid, 6
  %v39 = call float @air.convert.f.f32.u.i32(i32 %v38)
  %v40 = fmul float %v39, 0x3FB0000000000000
  %v41 = fadd float %v40, 0x3FD0000000000000
  %v42 = insertelement <4 x float> %v36, float %v41, i32 2
  %v44 = add i32 %tid, 7
  %v45 = call float @air.convert.f.f32.u.i32(i32 %v44)
  %v46 = fmul float %v45, 0x3FB0000000000000
  %v47 = fadd float %v46, 0x3FD0000000000000
  %v48 = insertelement <4 x float> %v42, float %v47, i32 3
  %r49 = call float @llvm.vector.reduce.fadd.v4f32(float %v24, <4 x float> %v48)
  %v50 = bitcast float %r49 to i32
  %v51 = xor i32 %v19, %v50
  %v52 = add i32 %tid, 1
  %v53 = insertelement <4 x i32> poison, i32 %v52, i32 0
  %v54 = add i32 %tid, 2
  %v55 = insertelement <4 x i32> %v53, i32 %v54, i32 1
  %v56 = add i32 %tid, 3
  %v57 = insertelement <4 x i32> %v55, i32 %v56, i32 2
  %v58 = add i32 %tid, 4
  %v59 = insertelement <4 x i32> %v57, i32 %v58, i32 3
  %r60 = call i32 @llvm.vector.reduce.smax.v4i32(<4 x i32> %v59)
  %v61 = xor i32 %v51, %r60
  %v62 = add i32 %tid, 1
  %v63 = insertelement <4 x i32> poison, i32 %v62, i32 0
  %v64 = add i32 %tid, 2
  %v65 = insertelement <4 x i32> %v63, i32 %v64, i32 1
  %v66 = add i32 %tid, 3
  %v67 = insertelement <4 x i32> %v65, i32 %v66, i32 2
  %v68 = add i32 %tid, 4
  %v69 = insertelement <4 x i32> %v67, i32 %v68, i32 3
  %r70 = call i32 @llvm.vector.reduce.umin.v4i32(<4 x i32> %v69)
  %v71 = xor i32 %v61, %r70
  %v72 = add i32 %tid, 1
  %v73 = insertelement <4 x i32> poison, i32 %v72, i32 0
  %v74 = add i32 %tid, 2
  %v75 = insertelement <4 x i32> %v73, i32 %v74, i32 1
  %v76 = add i32 %tid, 3
  %v77 = insertelement <4 x i32> %v75, i32 %v76, i32 2
  %v78 = add i32 %tid, 4
  %v79 = insertelement <4 x i32> %v77, i32 %v78, i32 3
  %r80 = call i32 @llvm.vector.reduce.and.v4i32(<4 x i32> %v79)
  %v81 = xor i32 %v71, %r80
  %v82 = add i32 %tid, 1
  %v83 = insertelement <4 x i32> poison, i32 %v82, i32 0
  %v84 = add i32 %tid, 2
  %v85 = insertelement <4 x i32> %v83, i32 %v84, i32 1
  %v86 = add i32 %tid, 3
  %v87 = insertelement <4 x i32> %v85, i32 %v86, i32 2
  %v88 = add i32 %tid, 4
  %v89 = insertelement <4 x i32> %v87, i32 %v88, i32 3
  %r90 = call i32 @llvm.vector.reduce.or.v4i32(<4 x i32> %v89)
  %v91 = xor i32 %v81, %r90
  %v92 = add i32 %tid, 1
  %v93 = insertelement <4 x i32> poison, i32 %v92, i32 0
  %v94 = add i32 %tid, 2
  %v95 = insertelement <4 x i32> %v93, i32 %v94, i32 1
  %v96 = add i32 %tid, 3
  %v97 = insertelement <4 x i32> %v95, i32 %v96, i32 2
  %v98 = add i32 %tid, 4
  %v99 = insertelement <4 x i32> %v97, i32 %v98, i32 3
  %r100 = call i32 @llvm.vector.reduce.xor.v4i32(<4 x i32> %v99)
  %v101 = xor i32 %v91, %r100
  %v103 = add i32 %tid, 1
  %v104 = call float @air.convert.f.f32.u.i32(i32 %v103)
  %v105 = fmul float %v104, 0x3FB0000000000000
  %v106 = fadd float %v105, 0x3FD0000000000000
  %v107 = insertelement <4 x float> poison, float %v106, i32 0
  %v109 = add i32 %tid, 2
  %v110 = call float @air.convert.f.f32.u.i32(i32 %v109)
  %v111 = fmul float %v110, 0x3FB0000000000000
  %v112 = fadd float %v111, 0x3FD0000000000000
  %v113 = insertelement <4 x float> %v107, float %v112, i32 1
  %v115 = add i32 %tid, 3
  %v116 = call float @air.convert.f.f32.u.i32(i32 %v115)
  %v117 = fmul float %v116, 0x3FB0000000000000
  %v118 = fadd float %v117, 0x3FD0000000000000
  %v119 = insertelement <4 x float> %v113, float %v118, i32 2
  %v121 = add i32 %tid, 4
  %v122 = call float @air.convert.f.f32.u.i32(i32 %v121)
  %v123 = fmul float %v122, 0x3FB0000000000000
  %v124 = fadd float %v123, 0x3FD0000000000000
  %v125 = insertelement <4 x float> %v119, float %v124, i32 3
  %r126 = call float @llvm.vector.reduce.fmax.v4f32(<4 x float> %v125)
  %v127 = bitcast float %r126 to i32
  %v128 = xor i32 %v101, %v127
  %v130 = add i32 %tid, 1
  %v131 = call float @air.convert.f.f32.u.i32(i32 %v130)
  %v132 = fmul float %v131, 0x3FB0000000000000
  %v133 = fadd float %v132, 0x3FD0000000000000
  %v134 = insertelement <4 x float> poison, float %v133, i32 0
  %v136 = add i32 %tid, 2
  %v137 = call float @air.convert.f.f32.u.i32(i32 %v136)
  %v138 = fmul float %v137, 0x3FB0000000000000
  %v139 = fadd float %v138, 0x3FD0000000000000
  %v140 = insertelement <4 x float> %v134, float %v139, i32 1
  %v142 = add i32 %tid, 3
  %v143 = call float @air.convert.f.f32.u.i32(i32 %v142)
  %v144 = fmul float %v143, 0x3FB0000000000000
  %v145 = fadd float %v144, 0x3FD0000000000000
  %v146 = insertelement <4 x float> %v140, float %v145, i32 2
  %v148 = add i32 %tid, 4
  %v149 = call float @air.convert.f.f32.u.i32(i32 %v148)
  %v150 = fmul float %v149, 0x3FB0000000000000
  %v151 = fadd float %v150, 0x3FD0000000000000
  %v152 = insertelement <4 x float> %v146, float %v151, i32 3
  %r153 = call float @llvm.vector.reduce.fmin.v4f32(<4 x float> %v152)
  %v154 = bitcast float %r153 to i32
  %v155 = xor i32 %v128, %v154
  %v156 = add i32 %tid, 1
  %v157 = insertelement <4 x i32> poison, i32 %v156, i32 0
  %v158 = add i32 %tid, 2
  %v159 = insertelement <4 x i32> %v157, i32 %v158, i32 1
  %v160 = add i32 %tid, 3
  %v161 = insertelement <4 x i32> %v159, i32 %v160, i32 2
  %v162 = add i32 %tid, 4
  %v163 = insertelement <4 x i32> %v161, i32 %v162, i32 3
  %r164 = call i32 @llvm.vector.reduce.mul.v4i32(<4 x i32> %v163)
  %v165 = xor i32 %v155, %r164
  %v166 = add i32 %tid, 1
  %v167 = add i32 %tid, 4
  %r168 = call i32 @llvm.smul.fix.sat.i32(i32 %v166, i32 %v167, i32 8)
  %v169 = xor i32 %v165, %r168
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
!20 = !{ptr @matrix_llvm_misc, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
