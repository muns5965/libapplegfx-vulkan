target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare float @air.fast_fmod.f32(float, float)
declare float @air.fast_copysign.f32(float, float)
declare float @air.fast_fdim.f32(float, float)
declare float @air.precise_fmod.f32(float, float)
declare float @air.precise_copysign.f32(float, float)
declare float @air.precise_fdim.f32(float, float)
define void @oracle_15(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %t64 = zext i32 %tid to i64
  %v1 = add i32 %tid, 0
  %v2 = and i32 %v1, 1023
  %v3 = add i32 %v2, 0
  %v4 = zext i32 %v3 to i64
  %p5 = getelementptr i32, ptr addrspace(1) %c, i64 %v4
  %v6 = load i32, ptr addrspace(1) %p5, align 4
  %v7 = bitcast i32 %v6 to float
  %v8 = add i32 %tid, 0
  %v9 = and i32 %v8, 1023
  %v10 = add i32 %v9, 1024
  %v11 = zext i32 %v10 to i64
  %p12 = getelementptr i32, ptr addrspace(1) %c, i64 %v11
  %v13 = load i32, ptr addrspace(1) %p12, align 4
  %v14 = bitcast i32 %v13 to float
  %r15 = call float @air.fast_fmod.f32(float %v7, float %v14)
  %v16 = bitcast float %r15 to i32
  %v17 = add i32 %tid, 0
  %v18 = shl i32 %v17, 2
  %v19 = add i32 %v18, 0
  %v20 = zext i32 %v19 to i64
  %p21 = getelementptr i32, ptr addrspace(1) %o, i64 %v20
  store i32 %v16, ptr addrspace(1) %p21, align 4
  %v22 = add i32 %tid, 0
  %v23 = and i32 %v22, 1023
  %v24 = add i32 %v23, 0
  %v25 = zext i32 %v24 to i64
  %p26 = getelementptr i32, ptr addrspace(1) %c, i64 %v25
  %v27 = load i32, ptr addrspace(1) %p26, align 4
  %v28 = bitcast i32 %v27 to float
  %v29 = add i32 %tid, 0
  %v30 = and i32 %v29, 1023
  %v31 = add i32 %v30, 1024
  %v32 = zext i32 %v31 to i64
  %p33 = getelementptr i32, ptr addrspace(1) %c, i64 %v32
  %v34 = load i32, ptr addrspace(1) %p33, align 4
  %v35 = bitcast i32 %v34 to float
  %r36 = call float @air.fast_copysign.f32(float %v28, float %v35)
  %v37 = bitcast float %r36 to i32
  %v38 = add i32 %tid, 1024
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
  %v50 = add i32 %tid, 0
  %v51 = and i32 %v50, 1023
  %v52 = add i32 %v51, 1024
  %v53 = zext i32 %v52 to i64
  %p54 = getelementptr i32, ptr addrspace(1) %c, i64 %v53
  %v55 = load i32, ptr addrspace(1) %p54, align 4
  %v56 = bitcast i32 %v55 to float
  %r57 = call float @air.fast_fdim.f32(float %v49, float %v56)
  %v58 = bitcast float %r57 to i32
  %v59 = add i32 %tid, 2048
  %v60 = shl i32 %v59, 2
  %v61 = add i32 %v60, 0
  %v62 = zext i32 %v61 to i64
  %p63 = getelementptr i32, ptr addrspace(1) %o, i64 %v62
  store i32 %v58, ptr addrspace(1) %p63, align 4
  %v64 = add i32 %tid, 0
  %v65 = and i32 %v64, 1023
  %v66 = add i32 %v65, 0
  %v67 = zext i32 %v66 to i64
  %p68 = getelementptr i32, ptr addrspace(1) %c, i64 %v67
  %v69 = load i32, ptr addrspace(1) %p68, align 4
  %v70 = bitcast i32 %v69 to float
  %v71 = add i32 %tid, 0
  %v72 = and i32 %v71, 1023
  %v73 = add i32 %v72, 1024
  %v74 = zext i32 %v73 to i64
  %p75 = getelementptr i32, ptr addrspace(1) %c, i64 %v74
  %v76 = load i32, ptr addrspace(1) %p75, align 4
  %v77 = bitcast i32 %v76 to float
  %r78 = call float @air.precise_fmod.f32(float %v70, float %v77)
  %v79 = bitcast float %r78 to i32
  %v80 = add i32 %tid, 3072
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
  %v92 = add i32 %tid, 0
  %v93 = and i32 %v92, 1023
  %v94 = add i32 %v93, 1024
  %v95 = zext i32 %v94 to i64
  %p96 = getelementptr i32, ptr addrspace(1) %c, i64 %v95
  %v97 = load i32, ptr addrspace(1) %p96, align 4
  %v98 = bitcast i32 %v97 to float
  %r99 = call float @air.precise_copysign.f32(float %v91, float %v98)
  %v100 = bitcast float %r99 to i32
  %v101 = add i32 %tid, 4096
  %v102 = shl i32 %v101, 2
  %v103 = add i32 %v102, 0
  %v104 = zext i32 %v103 to i64
  %p105 = getelementptr i32, ptr addrspace(1) %o, i64 %v104
  store i32 %v100, ptr addrspace(1) %p105, align 4
  %v106 = add i32 %tid, 0
  %v107 = and i32 %v106, 1023
  %v108 = add i32 %v107, 0
  %v109 = zext i32 %v108 to i64
  %p110 = getelementptr i32, ptr addrspace(1) %c, i64 %v109
  %v111 = load i32, ptr addrspace(1) %p110, align 4
  %v112 = bitcast i32 %v111 to float
  %v113 = add i32 %tid, 0
  %v114 = and i32 %v113, 1023
  %v115 = add i32 %v114, 1024
  %v116 = zext i32 %v115 to i64
  %p117 = getelementptr i32, ptr addrspace(1) %c, i64 %v116
  %v118 = load i32, ptr addrspace(1) %p117, align 4
  %v119 = bitcast i32 %v118 to float
  %r120 = call float @air.precise_fdim.f32(float %v112, float %v119)
  %v121 = bitcast float %r120 to i32
  %v122 = add i32 %tid, 5120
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
!20 = !{ptr @oracle_15, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
