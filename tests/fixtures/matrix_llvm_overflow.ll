target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare { i32, i1 } @llvm.uadd.with.overflow.i32(i32, i32)
declare { i16, i1 } @llvm.uadd.with.overflow.i16(i16, i16)
declare { i64, i1 } @llvm.uadd.with.overflow.i64(i64, i64)
declare { i32, i1 } @llvm.usub.with.overflow.i32(i32, i32)
declare { i16, i1 } @llvm.usub.with.overflow.i16(i16, i16)
declare { i64, i1 } @llvm.usub.with.overflow.i64(i64, i64)
declare { i32, i1 } @llvm.sadd.with.overflow.i32(i32, i32)
declare { i16, i1 } @llvm.sadd.with.overflow.i16(i16, i16)
declare { i64, i1 } @llvm.sadd.with.overflow.i64(i64, i64)
declare { i32, i1 } @llvm.ssub.with.overflow.i32(i32, i32)
declare { i16, i1 } @llvm.ssub.with.overflow.i16(i16, i16)
declare { i64, i1 } @llvm.ssub.with.overflow.i64(i64, i64)
declare { i32, i1 } @llvm.umul.with.overflow.i32(i32, i32)
declare { i16, i1 } @llvm.umul.with.overflow.i16(i16, i16)
declare { i64, i1 } @llvm.umul.with.overflow.i64(i64, i64)
declare { i32, i1 } @llvm.smul.with.overflow.i32(i32, i32)
declare { i16, i1 } @llvm.smul.with.overflow.i16(i16, i16)
declare { i64, i1 } @llvm.smul.with.overflow.i64(i64, i64)
define void @matrix_llvm_overflow(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr i32, ptr addrspace(1) %c, i64 %o_t
  %v1 = add i32 %tid, 1
  %v2 = add i32 %tid, 4
  %r3 = call { i32, i1 } @llvm.uadd.with.overflow.i32(i32 %v1, i32 %v2)
  %v4 = extractvalue { i32, i1 } %r3, 0
  %v5 = extractvalue { i32, i1 } %r3, 1
  %v6 = zext i1 %v5 to i32
  %v7 = xor i32 %v4, %v6
  %v9 = add i32 %tid, 1
  %v8 = trunc i32 %v9 to i16
  %v11 = add i32 %tid, 4
  %v10 = trunc i32 %v11 to i16
  %r12 = call { i16, i1 } @llvm.uadd.with.overflow.i16(i16 %v8, i16 %v10)
  %v13 = extractvalue { i16, i1 } %r12, 0
  %v14 = zext i16 %v13 to i32
  %v15 = extractvalue { i16, i1 } %r12, 1
  %v16 = zext i1 %v15 to i32
  %v17 = xor i32 %v14, %v16
  %v18 = xor i32 %v7, %v17
  %v20 = add i32 %tid, 1
  %v19 = zext i32 %v20 to i64
  %v22 = add i32 %tid, 4
  %v21 = zext i32 %v22 to i64
  %r23 = call { i64, i1 } @llvm.uadd.with.overflow.i64(i64 %v19, i64 %v21)
  %v24 = extractvalue { i64, i1 } %r23, 0
  %v26 = trunc i64 %v24 to i32
  %v27 = lshr i64 %v24, 32
  %v28 = trunc i64 %v27 to i32
  %v25 = xor i32 %v26, %v28
  %v29 = extractvalue { i64, i1 } %r23, 1
  %v30 = zext i1 %v29 to i32
  %v31 = xor i32 %v25, %v30
  %v32 = xor i32 %v18, %v31
  %v33 = add i32 %tid, 1
  %v34 = add i32 %tid, 4
  %r35 = call { i32, i1 } @llvm.usub.with.overflow.i32(i32 %v33, i32 %v34)
  %v36 = extractvalue { i32, i1 } %r35, 0
  %v37 = extractvalue { i32, i1 } %r35, 1
  %v38 = zext i1 %v37 to i32
  %v39 = xor i32 %v36, %v38
  %v40 = xor i32 %v32, %v39
  %v42 = add i32 %tid, 1
  %v41 = trunc i32 %v42 to i16
  %v44 = add i32 %tid, 4
  %v43 = trunc i32 %v44 to i16
  %r45 = call { i16, i1 } @llvm.usub.with.overflow.i16(i16 %v41, i16 %v43)
  %v46 = extractvalue { i16, i1 } %r45, 0
  %v47 = zext i16 %v46 to i32
  %v48 = extractvalue { i16, i1 } %r45, 1
  %v49 = zext i1 %v48 to i32
  %v50 = xor i32 %v47, %v49
  %v51 = xor i32 %v40, %v50
  %v53 = add i32 %tid, 1
  %v52 = zext i32 %v53 to i64
  %v55 = add i32 %tid, 4
  %v54 = zext i32 %v55 to i64
  %r56 = call { i64, i1 } @llvm.usub.with.overflow.i64(i64 %v52, i64 %v54)
  %v57 = extractvalue { i64, i1 } %r56, 0
  %v59 = trunc i64 %v57 to i32
  %v60 = lshr i64 %v57, 32
  %v61 = trunc i64 %v60 to i32
  %v58 = xor i32 %v59, %v61
  %v62 = extractvalue { i64, i1 } %r56, 1
  %v63 = zext i1 %v62 to i32
  %v64 = xor i32 %v58, %v63
  %v65 = xor i32 %v51, %v64
  %v66 = add i32 %tid, 1
  %v67 = add i32 %tid, 4
  %r68 = call { i32, i1 } @llvm.sadd.with.overflow.i32(i32 %v66, i32 %v67)
  %v69 = extractvalue { i32, i1 } %r68, 0
  %v70 = extractvalue { i32, i1 } %r68, 1
  %v71 = zext i1 %v70 to i32
  %v72 = xor i32 %v69, %v71
  %v73 = xor i32 %v65, %v72
  %v75 = add i32 %tid, 1
  %v74 = trunc i32 %v75 to i16
  %v77 = add i32 %tid, 4
  %v76 = trunc i32 %v77 to i16
  %r78 = call { i16, i1 } @llvm.sadd.with.overflow.i16(i16 %v74, i16 %v76)
  %v79 = extractvalue { i16, i1 } %r78, 0
  %v80 = zext i16 %v79 to i32
  %v81 = extractvalue { i16, i1 } %r78, 1
  %v82 = zext i1 %v81 to i32
  %v83 = xor i32 %v80, %v82
  %v84 = xor i32 %v73, %v83
  %v86 = add i32 %tid, 1
  %v85 = zext i32 %v86 to i64
  %v88 = add i32 %tid, 4
  %v87 = zext i32 %v88 to i64
  %r89 = call { i64, i1 } @llvm.sadd.with.overflow.i64(i64 %v85, i64 %v87)
  %v90 = extractvalue { i64, i1 } %r89, 0
  %v92 = trunc i64 %v90 to i32
  %v93 = lshr i64 %v90, 32
  %v94 = trunc i64 %v93 to i32
  %v91 = xor i32 %v92, %v94
  %v95 = extractvalue { i64, i1 } %r89, 1
  %v96 = zext i1 %v95 to i32
  %v97 = xor i32 %v91, %v96
  %v98 = xor i32 %v84, %v97
  %v99 = add i32 %tid, 1
  %v100 = add i32 %tid, 4
  %r101 = call { i32, i1 } @llvm.ssub.with.overflow.i32(i32 %v99, i32 %v100)
  %v102 = extractvalue { i32, i1 } %r101, 0
  %v103 = extractvalue { i32, i1 } %r101, 1
  %v104 = zext i1 %v103 to i32
  %v105 = xor i32 %v102, %v104
  %v106 = xor i32 %v98, %v105
  %v108 = add i32 %tid, 1
  %v107 = trunc i32 %v108 to i16
  %v110 = add i32 %tid, 4
  %v109 = trunc i32 %v110 to i16
  %r111 = call { i16, i1 } @llvm.ssub.with.overflow.i16(i16 %v107, i16 %v109)
  %v112 = extractvalue { i16, i1 } %r111, 0
  %v113 = zext i16 %v112 to i32
  %v114 = extractvalue { i16, i1 } %r111, 1
  %v115 = zext i1 %v114 to i32
  %v116 = xor i32 %v113, %v115
  %v117 = xor i32 %v106, %v116
  %v119 = add i32 %tid, 1
  %v118 = zext i32 %v119 to i64
  %v121 = add i32 %tid, 4
  %v120 = zext i32 %v121 to i64
  %r122 = call { i64, i1 } @llvm.ssub.with.overflow.i64(i64 %v118, i64 %v120)
  %v123 = extractvalue { i64, i1 } %r122, 0
  %v125 = trunc i64 %v123 to i32
  %v126 = lshr i64 %v123, 32
  %v127 = trunc i64 %v126 to i32
  %v124 = xor i32 %v125, %v127
  %v128 = extractvalue { i64, i1 } %r122, 1
  %v129 = zext i1 %v128 to i32
  %v130 = xor i32 %v124, %v129
  %v131 = xor i32 %v117, %v130
  %v132 = add i32 %tid, 1
  %v133 = add i32 %tid, 4
  %r134 = call { i32, i1 } @llvm.umul.with.overflow.i32(i32 %v132, i32 %v133)
  %v135 = extractvalue { i32, i1 } %r134, 0
  %v136 = extractvalue { i32, i1 } %r134, 1
  %v137 = zext i1 %v136 to i32
  %v138 = xor i32 %v135, %v137
  %v139 = xor i32 %v131, %v138
  %v141 = add i32 %tid, 1
  %v140 = trunc i32 %v141 to i16
  %v143 = add i32 %tid, 4
  %v142 = trunc i32 %v143 to i16
  %r144 = call { i16, i1 } @llvm.umul.with.overflow.i16(i16 %v140, i16 %v142)
  %v145 = extractvalue { i16, i1 } %r144, 0
  %v146 = zext i16 %v145 to i32
  %v147 = extractvalue { i16, i1 } %r144, 1
  %v148 = zext i1 %v147 to i32
  %v149 = xor i32 %v146, %v148
  %v150 = xor i32 %v139, %v149
  %v152 = add i32 %tid, 1
  %v151 = zext i32 %v152 to i64
  %v154 = add i32 %tid, 4
  %v153 = zext i32 %v154 to i64
  %r155 = call { i64, i1 } @llvm.umul.with.overflow.i64(i64 %v151, i64 %v153)
  %v156 = extractvalue { i64, i1 } %r155, 0
  %v158 = trunc i64 %v156 to i32
  %v159 = lshr i64 %v156, 32
  %v160 = trunc i64 %v159 to i32
  %v157 = xor i32 %v158, %v160
  %v161 = extractvalue { i64, i1 } %r155, 1
  %v162 = zext i1 %v161 to i32
  %v163 = xor i32 %v157, %v162
  %v164 = xor i32 %v150, %v163
  %v165 = add i32 %tid, 1
  %v166 = add i32 %tid, 4
  %r167 = call { i32, i1 } @llvm.smul.with.overflow.i32(i32 %v165, i32 %v166)
  %v168 = extractvalue { i32, i1 } %r167, 0
  %v169 = extractvalue { i32, i1 } %r167, 1
  %v170 = zext i1 %v169 to i32
  %v171 = xor i32 %v168, %v170
  %v172 = xor i32 %v164, %v171
  %v174 = add i32 %tid, 1
  %v173 = trunc i32 %v174 to i16
  %v176 = add i32 %tid, 4
  %v175 = trunc i32 %v176 to i16
  %r177 = call { i16, i1 } @llvm.smul.with.overflow.i16(i16 %v173, i16 %v175)
  %v178 = extractvalue { i16, i1 } %r177, 0
  %v179 = zext i16 %v178 to i32
  %v180 = extractvalue { i16, i1 } %r177, 1
  %v181 = zext i1 %v180 to i32
  %v182 = xor i32 %v179, %v181
  %v183 = xor i32 %v172, %v182
  %v185 = add i32 %tid, 1
  %v184 = zext i32 %v185 to i64
  %v187 = add i32 %tid, 4
  %v186 = zext i32 %v187 to i64
  %r188 = call { i64, i1 } @llvm.smul.with.overflow.i64(i64 %v184, i64 %v186)
  %v189 = extractvalue { i64, i1 } %r188, 0
  %v191 = trunc i64 %v189 to i32
  %v192 = lshr i64 %v189, 32
  %v193 = trunc i64 %v192 to i32
  %v190 = xor i32 %v191, %v193
  %v194 = extractvalue { i64, i1 } %r188, 1
  %v195 = zext i1 %v194 to i32
  %v196 = xor i32 %v190, %v195
  %v197 = xor i32 %v183, %v196
  store i32 %v197, ptr addrspace(1) %o_p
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
!20 = !{ptr @matrix_llvm_overflow, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
