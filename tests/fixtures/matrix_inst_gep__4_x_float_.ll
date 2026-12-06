target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
define void @matrix_inst_gep__4_x_float_(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr <4 x float>, ptr addrspace(1) %c, i64 %o_t
  %v2 = add i32 %tid, 1
  %v3 = call float @air.convert.f.f32.u.i32(i32 %v2)
  %v4 = fmul float %v3, 0x3FB0000000000000
  %v5 = fadd float %v4, 0x3FD0000000000000
  %v6 = insertelement <4 x float> poison, float %v5, i32 0
  %v8 = add i32 %tid, 2
  %v9 = call float @air.convert.f.f32.u.i32(i32 %v8)
  %v10 = fmul float %v9, 0x3FB0000000000000
  %v11 = fadd float %v10, 0x3FD0000000000000
  %v12 = insertelement <4 x float> %v6, float %v11, i32 1
  %v14 = add i32 %tid, 3
  %v15 = call float @air.convert.f.f32.u.i32(i32 %v14)
  %v16 = fmul float %v15, 0x3FB0000000000000
  %v17 = fadd float %v16, 0x3FD0000000000000
  %v18 = insertelement <4 x float> %v12, float %v17, i32 2
  %v20 = add i32 %tid, 4
  %v21 = call float @air.convert.f.f32.u.i32(i32 %v20)
  %v22 = fmul float %v21, 0x3FB0000000000000
  %v23 = fadd float %v22, 0x3FD0000000000000
  %v24 = insertelement <4 x float> %v18, float %v23, i32 3
  store <4 x float> %v24, ptr addrspace(1) %ct, align 16
  %res25 = load <4 x float>, ptr addrspace(1) %ct, align 16
  %v26 = extractelement <4 x float> %res25, i32 0
  %v27 = bitcast float %v26 to i32
  %v28 = extractelement <4 x float> %res25, i32 1
  %v29 = bitcast float %v28 to i32
  %v30 = xor i32 %v27, %v29
  %v31 = extractelement <4 x float> %res25, i32 2
  %v32 = bitcast float %v31 to i32
  %v33 = xor i32 %v30, %v32
  %v34 = extractelement <4 x float> %res25, i32 3
  %v35 = bitcast float %v34 to i32
  %v36 = xor i32 %v33, %v35
  store i32 %v36, ptr addrspace(1) %o_p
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
!20 = !{ptr @matrix_inst_gep__4_x_float_, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
