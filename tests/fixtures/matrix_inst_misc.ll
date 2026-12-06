target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
define void @matrix_inst_misc(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr i32, ptr addrspace(1) %c, i64 %o_t
  %v1 = add i32 %tid, 1
  %res2 = freeze i32 %v1
  %v4 = add i32 %tid, 1
  %v5 = call float @air.convert.f.f32.u.i32(i32 %v4)
  %v6 = fmul float %v5, 0x3FB0000000000000
  %v7 = fadd float %v6, 0x3FD0000000000000
  %v8 = insertelement <4 x float> poison, float %v7, i32 0
  %v10 = add i32 %tid, 2
  %v11 = call float @air.convert.f.f32.u.i32(i32 %v10)
  %v12 = fmul float %v11, 0x3FB0000000000000
  %v13 = fadd float %v12, 0x3FD0000000000000
  %v14 = insertelement <4 x float> %v8, float %v13, i32 1
  %v16 = add i32 %tid, 3
  %v17 = call float @air.convert.f.f32.u.i32(i32 %v16)
  %v18 = fmul float %v17, 0x3FB0000000000000
  %v19 = fadd float %v18, 0x3FD0000000000000
  %v20 = insertelement <4 x float> %v14, float %v19, i32 2
  %v22 = add i32 %tid, 4
  %v23 = call float @air.convert.f.f32.u.i32(i32 %v22)
  %v24 = fmul float %v23, 0x3FB0000000000000
  %v25 = fadd float %v24, 0x3FD0000000000000
  %v26 = insertelement <4 x float> %v20, float %v25, i32 3
  %res27 = freeze <4 x float> %v26
  %v28 = extractelement <4 x float> %res27, i32 0
  %v29 = bitcast float %v28 to i32
  %v30 = extractelement <4 x float> %res27, i32 1
  %v31 = bitcast float %v30 to i32
  %v32 = xor i32 %v29, %v31
  %v33 = extractelement <4 x float> %res27, i32 2
  %v34 = bitcast float %v33 to i32
  %v35 = xor i32 %v32, %v34
  %v36 = extractelement <4 x float> %res27, i32 3
  %v37 = bitcast float %v36 to i32
  %v38 = xor i32 %v35, %v37
  %v39 = xor i32 %res2, %v38
  store i32 %v39, ptr addrspace(1) %o_p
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
!20 = !{ptr @matrix_inst_misc, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
