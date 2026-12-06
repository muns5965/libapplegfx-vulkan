target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
define void @matrix_llvm_atomic_float(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr float, ptr addrspace(1) %c, i64 %o_t
  %v2 = add i32 %tid, 1
  %v3 = call float @air.convert.f.f32.u.i32(i32 %v2)
  %v4 = fmul float %v3, 0x3FB0000000000000
  %v5 = fadd float %v4, 0x3FD0000000000000
  %res6 = atomicrmw fadd ptr addrspace(1) %ct, float %v5 monotonic
  %v7 = bitcast float %res6 to i32
  %v9 = add i32 %tid, 1
  %v10 = call float @air.convert.f.f32.u.i32(i32 %v9)
  %v11 = fmul float %v10, 0x3FB0000000000000
  %v12 = fadd float %v11, 0x3FD0000000000000
  %res13 = atomicrmw fsub ptr addrspace(1) %ct, float %v12 monotonic
  %v14 = bitcast float %res13 to i32
  %v15 = xor i32 %v7, %v14
  %v17 = add i32 %tid, 1
  %v18 = call float @air.convert.f.f32.u.i32(i32 %v17)
  %v19 = fmul float %v18, 0x3FB0000000000000
  %v20 = fadd float %v19, 0x3FD0000000000000
  %res21 = atomicrmw fmax ptr addrspace(1) %ct, float %v20 monotonic
  %v22 = bitcast float %res21 to i32
  %v23 = xor i32 %v15, %v22
  %v25 = add i32 %tid, 1
  %v26 = call float @air.convert.f.f32.u.i32(i32 %v25)
  %v27 = fmul float %v26, 0x3FB0000000000000
  %v28 = fadd float %v27, 0x3FD0000000000000
  %res29 = atomicrmw fmin ptr addrspace(1) %ct, float %v28 monotonic
  %v30 = bitcast float %res29 to i32
  %v31 = xor i32 %v23, %v30
  %res32 = load atomic float, ptr addrspace(1) %ct monotonic, align 4
  %v33 = bitcast float %res32 to i32
  %v34 = xor i32 %v31, %v33
  %v36 = add i32 %tid, 1
  %v37 = call float @air.convert.f.f32.u.i32(i32 %v36)
  %v38 = fmul float %v37, 0x3FB0000000000000
  %v39 = fadd float %v38, 0x3FD0000000000000
  store atomic float %v39, ptr addrspace(1) %ct monotonic, align 4
  %res40 = add i32 0, 1
  %v41 = xor i32 %v34, %res40
  store i32 %v41, ptr addrspace(1) %o_p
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
!20 = !{ptr @matrix_llvm_atomic_float, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
