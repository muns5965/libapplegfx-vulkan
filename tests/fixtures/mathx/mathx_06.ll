target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare float @air.asinh.f32(float)
declare float @air.acosh.f32(float)
declare float @air.atanh.f32(float)
declare float @air.fast_asinh.f32(float)
declare float @air.fast_acosh.f32(float)
declare float @air.fast_atanh.f32(float)
declare float @air.precise_asinh.f32(float)
declare float @air.precise_acosh.f32(float)
declare float @air.precise_atanh.f32(float)
define void @mathx_06(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %t64 = zext i32 %tid to i64
  %v1 = add i32 %tid, 0
  %v2 = and i32 %v1, 1023
  %v3 = add i32 %v2, 0
  %v4 = zext i32 %v3 to i64
  %p5 = getelementptr i32, ptr addrspace(1) %c, i64 %v4
  %v6 = load i32, ptr addrspace(1) %p5, align 4
  %v7 = bitcast i32 %v6 to float
  %r8 = call float @air.asinh.f32(float %v7)
  %v9 = bitcast float %r8 to i32
  %v10 = add i32 %tid, 0
  %v11 = shl i32 %v10, 2
  %v12 = add i32 %v11, 0
  %v13 = zext i32 %v12 to i64
  %p14 = getelementptr i32, ptr addrspace(1) %o, i64 %v13
  store i32 %v9, ptr addrspace(1) %p14, align 4
  %v15 = add i32 %tid, 0
  %v16 = and i32 %v15, 1023
  %v17 = add i32 %v16, 0
  %v18 = zext i32 %v17 to i64
  %p19 = getelementptr i32, ptr addrspace(1) %c, i64 %v18
  %v20 = load i32, ptr addrspace(1) %p19, align 4
  %v21 = bitcast i32 %v20 to float
  %r22 = call float @air.acosh.f32(float %v21)
  %v23 = bitcast float %r22 to i32
  %v24 = add i32 %tid, 1024
  %v25 = shl i32 %v24, 2
  %v26 = add i32 %v25, 0
  %v27 = zext i32 %v26 to i64
  %p28 = getelementptr i32, ptr addrspace(1) %o, i64 %v27
  store i32 %v23, ptr addrspace(1) %p28, align 4
  %v29 = add i32 %tid, 0
  %v30 = and i32 %v29, 1023
  %v31 = add i32 %v30, 0
  %v32 = zext i32 %v31 to i64
  %p33 = getelementptr i32, ptr addrspace(1) %c, i64 %v32
  %v34 = load i32, ptr addrspace(1) %p33, align 4
  %v35 = bitcast i32 %v34 to float
  %r36 = call float @air.atanh.f32(float %v35)
  %v37 = bitcast float %r36 to i32
  %v38 = add i32 %tid, 2048
  %v39 = shl i32 %v38, 2
  %v40 = add i32 %v39, 0
  %v41 = zext i32 %v40 to i64
  %p42 = getelementptr i32, ptr addrspace(1) %o, i64 %v41
  store i32 %v37, ptr addrspace(1) %p42, align 4
  %v43 = add i32 %tid, 0
  %v44 = and i32 %v43, 1023
  %v45 = add i32 %v44, 0
  %v46 = zext i32 %v45 to i64
  %p47 = getelementptr i32, ptr addrspace(1) %c, i64 %v46
  %v48 = load i32, ptr addrspace(1) %p47, align 4
  %v49 = bitcast i32 %v48 to float
  %r50 = call float @air.fast_asinh.f32(float %v49)
  %v51 = bitcast float %r50 to i32
  %v52 = add i32 %tid, 3072
  %v53 = shl i32 %v52, 2
  %v54 = add i32 %v53, 0
  %v55 = zext i32 %v54 to i64
  %p56 = getelementptr i32, ptr addrspace(1) %o, i64 %v55
  store i32 %v51, ptr addrspace(1) %p56, align 4
  %v57 = add i32 %tid, 0
  %v58 = and i32 %v57, 1023
  %v59 = add i32 %v58, 0
  %v60 = zext i32 %v59 to i64
  %p61 = getelementptr i32, ptr addrspace(1) %c, i64 %v60
  %v62 = load i32, ptr addrspace(1) %p61, align 4
  %v63 = bitcast i32 %v62 to float
  %r64 = call float @air.fast_acosh.f32(float %v63)
  %v65 = bitcast float %r64 to i32
  %v66 = add i32 %tid, 4096
  %v67 = shl i32 %v66, 2
  %v68 = add i32 %v67, 0
  %v69 = zext i32 %v68 to i64
  %p70 = getelementptr i32, ptr addrspace(1) %o, i64 %v69
  store i32 %v65, ptr addrspace(1) %p70, align 4
  %v71 = add i32 %tid, 0
  %v72 = and i32 %v71, 1023
  %v73 = add i32 %v72, 0
  %v74 = zext i32 %v73 to i64
  %p75 = getelementptr i32, ptr addrspace(1) %c, i64 %v74
  %v76 = load i32, ptr addrspace(1) %p75, align 4
  %v77 = bitcast i32 %v76 to float
  %r78 = call float @air.fast_atanh.f32(float %v77)
  %v79 = bitcast float %r78 to i32
  %v80 = add i32 %tid, 5120
  %v81 = shl i32 %v80, 2
  %v82 = add i32 %v81, 0
  %v83 = zext i32 %v82 to i64
  %p84 = getelementptr i32, ptr addrspace(1) %o, i64 %v83
  store i32 %v79, ptr addrspace(1) %p84, align 4
  %v85 = add i32 %tid, 0
  %v86 = and i32 %v85, 1023
  %v87 = add i32 %v86, 0
  %v88 = zext i32 %v87 to i64
  %p89 = getelementptr i32, ptr addrspace(1) %c, i64 %v88
  %v90 = load i32, ptr addrspace(1) %p89, align 4
  %v91 = bitcast i32 %v90 to float
  %r92 = call float @air.precise_asinh.f32(float %v91)
  %v93 = bitcast float %r92 to i32
  %v94 = add i32 %tid, 6144
  %v95 = shl i32 %v94, 2
  %v96 = add i32 %v95, 0
  %v97 = zext i32 %v96 to i64
  %p98 = getelementptr i32, ptr addrspace(1) %o, i64 %v97
  store i32 %v93, ptr addrspace(1) %p98, align 4
  %v99 = add i32 %tid, 0
  %v100 = and i32 %v99, 1023
  %v101 = add i32 %v100, 0
  %v102 = zext i32 %v101 to i64
  %p103 = getelementptr i32, ptr addrspace(1) %c, i64 %v102
  %v104 = load i32, ptr addrspace(1) %p103, align 4
  %v105 = bitcast i32 %v104 to float
  %r106 = call float @air.precise_acosh.f32(float %v105)
  %v107 = bitcast float %r106 to i32
  %v108 = add i32 %tid, 7168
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
  %v119 = bitcast i32 %v118 to float
  %r120 = call float @air.precise_atanh.f32(float %v119)
  %v121 = bitcast float %r120 to i32
  %v122 = add i32 %tid, 8192
  %v123 = shl i32 %v122, 2
  %v124 = add i32 %v123, 0
  %v125 = zext i32 %v124 to i64
  %p126 = getelementptr i32, ptr addrspace(1) %o, i64 %v125
  store i32 %v121, ptr addrspace(1) %p126, align 4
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
!20 = !{ptr @mathx_06, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
