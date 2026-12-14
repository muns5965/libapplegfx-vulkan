target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare half @air.atan2.f16(half, half)
declare half @air.dot.f16(half, half)
declare half @air.fast_atan2.f16(half, half)
declare half @air.fast_dot.f16(half, half)
declare half @air.precise_atan2.f16(half, half)
declare half @air.precise_dot.f16(half, half)
define void @mathx_01(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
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
  %v9 = add i32 %tid, 0
  %v10 = and i32 %v9, 1023
  %v11 = add i32 %v10, 1024
  %v12 = zext i32 %v11 to i64
  %p13 = getelementptr i32, ptr addrspace(1) %c, i64 %v12
  %v14 = load i32, ptr addrspace(1) %p13, align 4
  %v16 = bitcast i32 %v14 to float
  %v15 = fptrunc float %v16 to half
  %r17 = call half @air.atan2.f16(half %v7, half %v15)
  %v18 = bitcast half %r17 to i16
  %v19 = zext i16 %v18 to i32
  %v20 = add i32 %tid, 0
  %v21 = shl i32 %v20, 2
  %v22 = add i32 %v21, 0
  %v23 = zext i32 %v22 to i64
  %p24 = getelementptr i32, ptr addrspace(1) %o, i64 %v23
  store i32 %v19, ptr addrspace(1) %p24, align 4
  %v25 = add i32 %tid, 0
  %v26 = and i32 %v25, 1023
  %v27 = add i32 %v26, 0
  %v28 = zext i32 %v27 to i64
  %p29 = getelementptr i32, ptr addrspace(1) %c, i64 %v28
  %v30 = load i32, ptr addrspace(1) %p29, align 4
  %v32 = bitcast i32 %v30 to float
  %v31 = fptrunc float %v32 to half
  %v33 = add i32 %tid, 0
  %v34 = and i32 %v33, 1023
  %v35 = add i32 %v34, 1024
  %v36 = zext i32 %v35 to i64
  %p37 = getelementptr i32, ptr addrspace(1) %c, i64 %v36
  %v38 = load i32, ptr addrspace(1) %p37, align 4
  %v40 = bitcast i32 %v38 to float
  %v39 = fptrunc float %v40 to half
  %r41 = call half @air.dot.f16(half %v31, half %v39)
  %v42 = bitcast half %r41 to i16
  %v43 = zext i16 %v42 to i32
  %v44 = add i32 %tid, 1024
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
  %v57 = add i32 %tid, 0
  %v58 = and i32 %v57, 1023
  %v59 = add i32 %v58, 1024
  %v60 = zext i32 %v59 to i64
  %p61 = getelementptr i32, ptr addrspace(1) %c, i64 %v60
  %v62 = load i32, ptr addrspace(1) %p61, align 4
  %v64 = bitcast i32 %v62 to float
  %v63 = fptrunc float %v64 to half
  %r65 = call half @air.fast_atan2.f16(half %v55, half %v63)
  %v66 = bitcast half %r65 to i16
  %v67 = zext i16 %v66 to i32
  %v68 = add i32 %tid, 2048
  %v69 = shl i32 %v68, 2
  %v70 = add i32 %v69, 0
  %v71 = zext i32 %v70 to i64
  %p72 = getelementptr i32, ptr addrspace(1) %o, i64 %v71
  store i32 %v67, ptr addrspace(1) %p72, align 4
  %v73 = add i32 %tid, 0
  %v74 = and i32 %v73, 1023
  %v75 = add i32 %v74, 0
  %v76 = zext i32 %v75 to i64
  %p77 = getelementptr i32, ptr addrspace(1) %c, i64 %v76
  %v78 = load i32, ptr addrspace(1) %p77, align 4
  %v80 = bitcast i32 %v78 to float
  %v79 = fptrunc float %v80 to half
  %v81 = add i32 %tid, 0
  %v82 = and i32 %v81, 1023
  %v83 = add i32 %v82, 1024
  %v84 = zext i32 %v83 to i64
  %p85 = getelementptr i32, ptr addrspace(1) %c, i64 %v84
  %v86 = load i32, ptr addrspace(1) %p85, align 4
  %v88 = bitcast i32 %v86 to float
  %v87 = fptrunc float %v88 to half
  %r89 = call half @air.fast_dot.f16(half %v79, half %v87)
  %v90 = bitcast half %r89 to i16
  %v91 = zext i16 %v90 to i32
  %v92 = add i32 %tid, 3072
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
  %v105 = add i32 %tid, 0
  %v106 = and i32 %v105, 1023
  %v107 = add i32 %v106, 1024
  %v108 = zext i32 %v107 to i64
  %p109 = getelementptr i32, ptr addrspace(1) %c, i64 %v108
  %v110 = load i32, ptr addrspace(1) %p109, align 4
  %v112 = bitcast i32 %v110 to float
  %v111 = fptrunc float %v112 to half
  %r113 = call half @air.precise_atan2.f16(half %v103, half %v111)
  %v114 = bitcast half %r113 to i16
  %v115 = zext i16 %v114 to i32
  %v116 = add i32 %tid, 4096
  %v117 = shl i32 %v116, 2
  %v118 = add i32 %v117, 0
  %v119 = zext i32 %v118 to i64
  %p120 = getelementptr i32, ptr addrspace(1) %o, i64 %v119
  store i32 %v115, ptr addrspace(1) %p120, align 4
  %v121 = add i32 %tid, 0
  %v122 = and i32 %v121, 1023
  %v123 = add i32 %v122, 0
  %v124 = zext i32 %v123 to i64
  %p125 = getelementptr i32, ptr addrspace(1) %c, i64 %v124
  %v126 = load i32, ptr addrspace(1) %p125, align 4
  %v128 = bitcast i32 %v126 to float
  %v127 = fptrunc float %v128 to half
  %v129 = add i32 %tid, 0
  %v130 = and i32 %v129, 1023
  %v131 = add i32 %v130, 1024
  %v132 = zext i32 %v131 to i64
  %p133 = getelementptr i32, ptr addrspace(1) %c, i64 %v132
  %v134 = load i32, ptr addrspace(1) %p133, align 4
  %v136 = bitcast i32 %v134 to float
  %v135 = fptrunc float %v136 to half
  %r137 = call half @air.precise_dot.f16(half %v127, half %v135)
  %v138 = bitcast half %r137 to i16
  %v139 = zext i16 %v138 to i32
  %v140 = add i32 %tid, 5120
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
!20 = !{ptr @mathx_01, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
