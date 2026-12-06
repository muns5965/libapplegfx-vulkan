target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare i32 @llvm.uadd.sat.i32(i32, i32)
declare i16 @llvm.uadd.sat.i16(i16, i16)
declare <4 x i32> @llvm.uadd.sat.v4i32(<4 x i32>, <4 x i32>)
declare i8 @llvm.uadd.sat.i8(i8, i8)
declare i32 @llvm.usub.sat.i32(i32, i32)
declare i16 @llvm.usub.sat.i16(i16, i16)
declare <4 x i32> @llvm.usub.sat.v4i32(<4 x i32>, <4 x i32>)
declare i8 @llvm.usub.sat.i8(i8, i8)
declare i32 @llvm.sadd.sat.i32(i32, i32)
declare i16 @llvm.sadd.sat.i16(i16, i16)
declare <4 x i32> @llvm.sadd.sat.v4i32(<4 x i32>, <4 x i32>)
declare i8 @llvm.sadd.sat.i8(i8, i8)
declare i32 @llvm.ssub.sat.i32(i32, i32)
declare i16 @llvm.ssub.sat.i16(i16, i16)
declare <4 x i32> @llvm.ssub.sat.v4i32(<4 x i32>, <4 x i32>)
declare i8 @llvm.ssub.sat.i8(i8, i8)
define void @matrix_llvm_sat(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr i32, ptr addrspace(1) %c, i64 %o_t
  %v1 = add i32 %tid, 1
  %v2 = add i32 %tid, 4
  %r3 = call i32 @llvm.uadd.sat.i32(i32 %v1, i32 %v2)
  %v5 = add i32 %tid, 1
  %v4 = trunc i32 %v5 to i16
  %v7 = add i32 %tid, 4
  %v6 = trunc i32 %v7 to i16
  %r8 = call i16 @llvm.uadd.sat.i16(i16 %v4, i16 %v6)
  %v9 = zext i16 %r8 to i32
  %v10 = xor i32 %r3, %v9
  %v11 = add i32 %tid, 1
  %v12 = insertelement <4 x i32> poison, i32 %v11, i32 0
  %v13 = add i32 %tid, 2
  %v14 = insertelement <4 x i32> %v12, i32 %v13, i32 1
  %v15 = add i32 %tid, 3
  %v16 = insertelement <4 x i32> %v14, i32 %v15, i32 2
  %v17 = add i32 %tid, 4
  %v18 = insertelement <4 x i32> %v16, i32 %v17, i32 3
  %v19 = add i32 %tid, 4
  %v20 = insertelement <4 x i32> poison, i32 %v19, i32 0
  %v21 = add i32 %tid, 5
  %v22 = insertelement <4 x i32> %v20, i32 %v21, i32 1
  %v23 = add i32 %tid, 6
  %v24 = insertelement <4 x i32> %v22, i32 %v23, i32 2
  %v25 = add i32 %tid, 7
  %v26 = insertelement <4 x i32> %v24, i32 %v25, i32 3
  %r27 = call <4 x i32> @llvm.uadd.sat.v4i32(<4 x i32> %v18, <4 x i32> %v26)
  %v28 = extractelement <4 x i32> %r27, i32 0
  %v29 = extractelement <4 x i32> %r27, i32 1
  %v30 = xor i32 %v28, %v29
  %v31 = extractelement <4 x i32> %r27, i32 2
  %v32 = xor i32 %v30, %v31
  %v33 = extractelement <4 x i32> %r27, i32 3
  %v34 = xor i32 %v32, %v33
  %v35 = xor i32 %v10, %v34
  %v37 = add i32 %tid, 1
  %v36 = trunc i32 %v37 to i8
  %v39 = add i32 %tid, 4
  %v38 = trunc i32 %v39 to i8
  %r40 = call i8 @llvm.uadd.sat.i8(i8 %v36, i8 %v38)
  %v41 = zext i8 %r40 to i32
  %v42 = xor i32 %v35, %v41
  %v43 = add i32 %tid, 1
  %v44 = add i32 %tid, 4
  %r45 = call i32 @llvm.usub.sat.i32(i32 %v43, i32 %v44)
  %v46 = xor i32 %v42, %r45
  %v48 = add i32 %tid, 1
  %v47 = trunc i32 %v48 to i16
  %v50 = add i32 %tid, 4
  %v49 = trunc i32 %v50 to i16
  %r51 = call i16 @llvm.usub.sat.i16(i16 %v47, i16 %v49)
  %v52 = zext i16 %r51 to i32
  %v53 = xor i32 %v46, %v52
  %v54 = add i32 %tid, 1
  %v55 = insertelement <4 x i32> poison, i32 %v54, i32 0
  %v56 = add i32 %tid, 2
  %v57 = insertelement <4 x i32> %v55, i32 %v56, i32 1
  %v58 = add i32 %tid, 3
  %v59 = insertelement <4 x i32> %v57, i32 %v58, i32 2
  %v60 = add i32 %tid, 4
  %v61 = insertelement <4 x i32> %v59, i32 %v60, i32 3
  %v62 = add i32 %tid, 4
  %v63 = insertelement <4 x i32> poison, i32 %v62, i32 0
  %v64 = add i32 %tid, 5
  %v65 = insertelement <4 x i32> %v63, i32 %v64, i32 1
  %v66 = add i32 %tid, 6
  %v67 = insertelement <4 x i32> %v65, i32 %v66, i32 2
  %v68 = add i32 %tid, 7
  %v69 = insertelement <4 x i32> %v67, i32 %v68, i32 3
  %r70 = call <4 x i32> @llvm.usub.sat.v4i32(<4 x i32> %v61, <4 x i32> %v69)
  %v71 = extractelement <4 x i32> %r70, i32 0
  %v72 = extractelement <4 x i32> %r70, i32 1
  %v73 = xor i32 %v71, %v72
  %v74 = extractelement <4 x i32> %r70, i32 2
  %v75 = xor i32 %v73, %v74
  %v76 = extractelement <4 x i32> %r70, i32 3
  %v77 = xor i32 %v75, %v76
  %v78 = xor i32 %v53, %v77
  %v80 = add i32 %tid, 1
  %v79 = trunc i32 %v80 to i8
  %v82 = add i32 %tid, 4
  %v81 = trunc i32 %v82 to i8
  %r83 = call i8 @llvm.usub.sat.i8(i8 %v79, i8 %v81)
  %v84 = zext i8 %r83 to i32
  %v85 = xor i32 %v78, %v84
  %v86 = add i32 %tid, 1
  %v87 = add i32 %tid, 4
  %r88 = call i32 @llvm.sadd.sat.i32(i32 %v86, i32 %v87)
  %v89 = xor i32 %v85, %r88
  %v91 = add i32 %tid, 1
  %v90 = trunc i32 %v91 to i16
  %v93 = add i32 %tid, 4
  %v92 = trunc i32 %v93 to i16
  %r94 = call i16 @llvm.sadd.sat.i16(i16 %v90, i16 %v92)
  %v95 = zext i16 %r94 to i32
  %v96 = xor i32 %v89, %v95
  %v97 = add i32 %tid, 1
  %v98 = insertelement <4 x i32> poison, i32 %v97, i32 0
  %v99 = add i32 %tid, 2
  %v100 = insertelement <4 x i32> %v98, i32 %v99, i32 1
  %v101 = add i32 %tid, 3
  %v102 = insertelement <4 x i32> %v100, i32 %v101, i32 2
  %v103 = add i32 %tid, 4
  %v104 = insertelement <4 x i32> %v102, i32 %v103, i32 3
  %v105 = add i32 %tid, 4
  %v106 = insertelement <4 x i32> poison, i32 %v105, i32 0
  %v107 = add i32 %tid, 5
  %v108 = insertelement <4 x i32> %v106, i32 %v107, i32 1
  %v109 = add i32 %tid, 6
  %v110 = insertelement <4 x i32> %v108, i32 %v109, i32 2
  %v111 = add i32 %tid, 7
  %v112 = insertelement <4 x i32> %v110, i32 %v111, i32 3
  %r113 = call <4 x i32> @llvm.sadd.sat.v4i32(<4 x i32> %v104, <4 x i32> %v112)
  %v114 = extractelement <4 x i32> %r113, i32 0
  %v115 = extractelement <4 x i32> %r113, i32 1
  %v116 = xor i32 %v114, %v115
  %v117 = extractelement <4 x i32> %r113, i32 2
  %v118 = xor i32 %v116, %v117
  %v119 = extractelement <4 x i32> %r113, i32 3
  %v120 = xor i32 %v118, %v119
  %v121 = xor i32 %v96, %v120
  %v123 = add i32 %tid, 1
  %v122 = trunc i32 %v123 to i8
  %v125 = add i32 %tid, 4
  %v124 = trunc i32 %v125 to i8
  %r126 = call i8 @llvm.sadd.sat.i8(i8 %v122, i8 %v124)
  %v127 = zext i8 %r126 to i32
  %v128 = xor i32 %v121, %v127
  %v129 = add i32 %tid, 1
  %v130 = add i32 %tid, 4
  %r131 = call i32 @llvm.ssub.sat.i32(i32 %v129, i32 %v130)
  %v132 = xor i32 %v128, %r131
  %v134 = add i32 %tid, 1
  %v133 = trunc i32 %v134 to i16
  %v136 = add i32 %tid, 4
  %v135 = trunc i32 %v136 to i16
  %r137 = call i16 @llvm.ssub.sat.i16(i16 %v133, i16 %v135)
  %v138 = zext i16 %r137 to i32
  %v139 = xor i32 %v132, %v138
  %v140 = add i32 %tid, 1
  %v141 = insertelement <4 x i32> poison, i32 %v140, i32 0
  %v142 = add i32 %tid, 2
  %v143 = insertelement <4 x i32> %v141, i32 %v142, i32 1
  %v144 = add i32 %tid, 3
  %v145 = insertelement <4 x i32> %v143, i32 %v144, i32 2
  %v146 = add i32 %tid, 4
  %v147 = insertelement <4 x i32> %v145, i32 %v146, i32 3
  %v148 = add i32 %tid, 4
  %v149 = insertelement <4 x i32> poison, i32 %v148, i32 0
  %v150 = add i32 %tid, 5
  %v151 = insertelement <4 x i32> %v149, i32 %v150, i32 1
  %v152 = add i32 %tid, 6
  %v153 = insertelement <4 x i32> %v151, i32 %v152, i32 2
  %v154 = add i32 %tid, 7
  %v155 = insertelement <4 x i32> %v153, i32 %v154, i32 3
  %r156 = call <4 x i32> @llvm.ssub.sat.v4i32(<4 x i32> %v147, <4 x i32> %v155)
  %v157 = extractelement <4 x i32> %r156, i32 0
  %v158 = extractelement <4 x i32> %r156, i32 1
  %v159 = xor i32 %v157, %v158
  %v160 = extractelement <4 x i32> %r156, i32 2
  %v161 = xor i32 %v159, %v160
  %v162 = extractelement <4 x i32> %r156, i32 3
  %v163 = xor i32 %v161, %v162
  %v164 = xor i32 %v139, %v163
  %v166 = add i32 %tid, 1
  %v165 = trunc i32 %v166 to i8
  %v168 = add i32 %tid, 4
  %v167 = trunc i32 %v168 to i8
  %r169 = call i8 @llvm.ssub.sat.i8(i8 %v165, i8 %v167)
  %v170 = zext i8 %r169 to i32
  %v171 = xor i32 %v164, %v170
  store i32 %v171, ptr addrspace(1) %o_p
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
!20 = !{ptr @matrix_llvm_sat, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
