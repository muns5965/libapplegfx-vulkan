target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
declare float @air.mix.f32(float, float, float)
declare float @air.fast_mix.f32(float, float, float)
declare float @air.precise_mix.f32(float, float, float)
define void @mathx_02(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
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
  %v15 = add i32 %tid, 0
  %v16 = and i32 %v15, 1023
  %v17 = add i32 %v16, 2048
  %v18 = zext i32 %v17 to i64
  %p19 = getelementptr i32, ptr addrspace(1) %c, i64 %v18
  %v20 = load i32, ptr addrspace(1) %p19, align 4
  %v21 = bitcast i32 %v20 to float
  %r22 = call float @air.mix.f32(float %v7, float %v14, float %v21)
  %v23 = bitcast float %r22 to i32
  %v24 = add i32 %tid, 0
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
  %v36 = add i32 %tid, 0
  %v37 = and i32 %v36, 1023
  %v38 = add i32 %v37, 1024
  %v39 = zext i32 %v38 to i64
  %p40 = getelementptr i32, ptr addrspace(1) %c, i64 %v39
  %v41 = load i32, ptr addrspace(1) %p40, align 4
  %v42 = bitcast i32 %v41 to float
  %v43 = add i32 %tid, 0
  %v44 = and i32 %v43, 1023
  %v45 = add i32 %v44, 2048
  %v46 = zext i32 %v45 to i64
  %p47 = getelementptr i32, ptr addrspace(1) %c, i64 %v46
  %v48 = load i32, ptr addrspace(1) %p47, align 4
  %v49 = bitcast i32 %v48 to float
  %r50 = call float @air.fast_mix.f32(float %v35, float %v42, float %v49)
  %v51 = bitcast float %r50 to i32
  %v52 = add i32 %tid, 1024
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
  %v64 = add i32 %tid, 0
  %v65 = and i32 %v64, 1023
  %v66 = add i32 %v65, 1024
  %v67 = zext i32 %v66 to i64
  %p68 = getelementptr i32, ptr addrspace(1) %c, i64 %v67
  %v69 = load i32, ptr addrspace(1) %p68, align 4
  %v70 = bitcast i32 %v69 to float
  %v71 = add i32 %tid, 0
  %v72 = and i32 %v71, 1023
  %v73 = add i32 %v72, 2048
  %v74 = zext i32 %v73 to i64
  %p75 = getelementptr i32, ptr addrspace(1) %c, i64 %v74
  %v76 = load i32, ptr addrspace(1) %p75, align 4
  %v77 = bitcast i32 %v76 to float
  %r78 = call float @air.precise_mix.f32(float %v63, float %v70, float %v77)
  %v79 = bitcast float %r78 to i32
  %v80 = add i32 %tid, 2048
  %v81 = shl i32 %v80, 2
  %v82 = add i32 %v81, 0
  %v83 = zext i32 %v82 to i64
  %p84 = getelementptr i32, ptr addrspace(1) %o, i64 %v83
  store i32 %v79, ptr addrspace(1) %p84, align 4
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
!20 = !{ptr @mathx_02, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
