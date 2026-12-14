target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare half @air.asinh.f16(half)
declare half @air.acosh.f16(half)
declare half @air.atanh.f16(half)
declare half @air.fast_asinh.f16(half)
declare half @air.fast_acosh.f16(half)
declare half @air.fast_atanh.f16(half)
declare half @air.precise_asinh.f16(half)
declare half @air.precise_acosh.f16(half)
declare half @air.precise_atanh.f16(half)
define void @mathx_07(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %t64 = zext i32 %tid to i64
  %v1 = add i32 %tid, 0
  %v2 = and i32 %v1, 1023
  %v3 = add i32 %v2, 0
  %v4 = zext i32 %v3 to i64
  %p5 = getelementptr i32, ptr addrspace(1) %c, i64 %v4
  %v6 = load i32, ptr addrspace(1) %p5, align 4
  %v8 = bitcast i32 %v6 to float
  %v7 = fptrunc float %v8 to half
  %r9 = call half @air.asinh.f16(half %v7)
  %v10 = bitcast half %r9 to i16
  %v11 = zext i16 %v10 to i32
  %v12 = add i32 %tid, 0
  %v13 = shl i32 %v12, 2
  %v14 = add i32 %v13, 0
  %v15 = zext i32 %v14 to i64
  %p16 = getelementptr i32, ptr addrspace(1) %o, i64 %v15
  store i32 %v11, ptr addrspace(1) %p16, align 4
  %v17 = add i32 %tid, 0
  %v18 = and i32 %v17, 1023
  %v19 = add i32 %v18, 0
  %v20 = zext i32 %v19 to i64
  %p21 = getelementptr i32, ptr addrspace(1) %c, i64 %v20
  %v22 = load i32, ptr addrspace(1) %p21, align 4
  %v24 = bitcast i32 %v22 to float
  %v23 = fptrunc float %v24 to half
  %r25 = call half @air.acosh.f16(half %v23)
  %v26 = bitcast half %r25 to i16
  %v27 = zext i16 %v26 to i32
  %v28 = add i32 %tid, 1024
  %v29 = shl i32 %v28, 2
  %v30 = add i32 %v29, 0
  %v31 = zext i32 %v30 to i64
  %p32 = getelementptr i32, ptr addrspace(1) %o, i64 %v31
  store i32 %v27, ptr addrspace(1) %p32, align 4
  %v33 = add i32 %tid, 0
  %v34 = and i32 %v33, 1023
  %v35 = add i32 %v34, 0
  %v36 = zext i32 %v35 to i64
  %p37 = getelementptr i32, ptr addrspace(1) %c, i64 %v36
  %v38 = load i32, ptr addrspace(1) %p37, align 4
  %v40 = bitcast i32 %v38 to float
  %v39 = fptrunc float %v40 to half
  %r41 = call half @air.atanh.f16(half %v39)
  %v42 = bitcast half %r41 to i16
  %v43 = zext i16 %v42 to i32
  %v44 = add i32 %tid, 2048
  %v45 = shl i32 %v44, 2
  %v46 = add i32 %v45, 0
  %v47 = zext i32 %v46 to i64
  %p48 = getelementptr i32, ptr addrspace(1) %o, i64 %v47
  store i32 %v43, ptr addrspace(1) %p48, align 4
  %v49 = add i32 %tid, 0
  %v50 = and i32 %v49, 1023
  %v51 = add i32 %v50, 0
  %v52 = zext i32 %v51 to i64
  %p53 = getelementptr i32, ptr addrspace(1) %c, i64 %v52
  %v54 = load i32, ptr addrspace(1) %p53, align 4
  %v56 = bitcast i32 %v54 to float
  %v55 = fptrunc float %v56 to half
  %r57 = call half @air.fast_asinh.f16(half %v55)
  %v58 = bitcast half %r57 to i16
  %v59 = zext i16 %v58 to i32
  %v60 = add i32 %tid, 3072
  %v61 = shl i32 %v60, 2
  %v62 = add i32 %v61, 0
  %v63 = zext i32 %v62 to i64
  %p64 = getelementptr i32, ptr addrspace(1) %o, i64 %v63
  store i32 %v59, ptr addrspace(1) %p64, align 4
  %v65 = add i32 %tid, 0
  %v66 = and i32 %v65, 1023
  %v67 = add i32 %v66, 0
  %v68 = zext i32 %v67 to i64
  %p69 = getelementptr i32, ptr addrspace(1) %c, i64 %v68
  %v70 = load i32, ptr addrspace(1) %p69, align 4
  %v72 = bitcast i32 %v70 to float
  %v71 = fptrunc float %v72 to half
  %r73 = call half @air.fast_acosh.f16(half %v71)
  %v74 = bitcast half %r73 to i16
  %v75 = zext i16 %v74 to i32
  %v76 = add i32 %tid, 4096
  %v77 = shl i32 %v76, 2
  %v78 = add i32 %v77, 0
  %v79 = zext i32 %v78 to i64
  %p80 = getelementptr i32, ptr addrspace(1) %o, i64 %v79
  store i32 %v75, ptr addrspace(1) %p80, align 4
  %v81 = add i32 %tid, 0
  %v82 = and i32 %v81, 1023
  %v83 = add i32 %v82, 0
  %v84 = zext i32 %v83 to i64
  %p85 = getelementptr i32, ptr addrspace(1) %c, i64 %v84
  %v86 = load i32, ptr addrspace(1) %p85, align 4
  %v88 = bitcast i32 %v86 to float
  %v87 = fptrunc float %v88 to half
  %r89 = call half @air.fast_atanh.f16(half %v87)
  %v90 = bitcast half %r89 to i16
  %v91 = zext i16 %v90 to i32
  %v92 = add i32 %tid, 5120
  %v93 = shl i32 %v92, 2
  %v94 = add i32 %v93, 0
  %v95 = zext i32 %v94 to i64
  %p96 = getelementptr i32, ptr addrspace(1) %o, i64 %v95
  store i32 %v91, ptr addrspace(1) %p96, align 4
  %v97 = add i32 %tid, 0
  %v98 = and i32 %v97, 1023
  %v99 = add i32 %v98, 0
  %v100 = zext i32 %v99 to i64
  %p101 = getelementptr i32, ptr addrspace(1) %c, i64 %v100
  %v102 = load i32, ptr addrspace(1) %p101, align 4
  %v104 = bitcast i32 %v102 to float
  %v103 = fptrunc float %v104 to half
  %r105 = call half @air.precise_asinh.f16(half %v103)
  %v106 = bitcast half %r105 to i16
  %v107 = zext i16 %v106 to i32
  %v108 = add i32 %tid, 6144
  %v109 = shl i32 %v108, 2
  %v110 = add i32 %v109, 0
  %v111 = zext i32 %v110 to i64
  %p112 = getelementptr i32, ptr addrspace(1) %o, i64 %v111
  store i32 %v107, ptr addrspace(1) %p112, align 4
  %v113 = add i32 %tid, 0
  %v114 = and i32 %v113, 1023
  %v115 = add i32 %v114, 0
  %v116 = zext i32 %v115 to i64
  %p117 = getelementptr i32, ptr addrspace(1) %c, i64 %v116
  %v118 = load i32, ptr addrspace(1) %p117, align 4
  %v120 = bitcast i32 %v118 to float
  %v119 = fptrunc float %v120 to half
  %r121 = call half @air.precise_acosh.f16(half %v119)
  %v122 = bitcast half %r121 to i16
  %v123 = zext i16 %v122 to i32
  %v124 = add i32 %tid, 7168
  %v125 = shl i32 %v124, 2
  %v126 = add i32 %v125, 0
  %v127 = zext i32 %v126 to i64
  %p128 = getelementptr i32, ptr addrspace(1) %o, i64 %v127
  store i32 %v123, ptr addrspace(1) %p128, align 4
  %v129 = add i32 %tid, 0
  %v130 = and i32 %v129, 1023
  %v131 = add i32 %v130, 0
  %v132 = zext i32 %v131 to i64
  %p133 = getelementptr i32, ptr addrspace(1) %c, i64 %v132
  %v134 = load i32, ptr addrspace(1) %p133, align 4
  %v136 = bitcast i32 %v134 to float
  %v135 = fptrunc float %v136 to half
  %r137 = call half @air.precise_atanh.f16(half %v135)
  %v138 = bitcast half %r137 to i16
  %v139 = zext i16 %v138 to i32
  %v140 = add i32 %tid, 8192
  %v141 = shl i32 %v140, 2
  %v142 = add i32 %v141, 0
  %v143 = zext i32 %v142 to i64
  %p144 = getelementptr i32, ptr addrspace(1) %o, i64 %v143
  store i32 %v139, ptr addrspace(1) %p144, align 4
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
!20 = !{ptr @mathx_07, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
