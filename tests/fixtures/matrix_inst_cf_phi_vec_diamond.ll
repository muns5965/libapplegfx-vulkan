target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
define void @matrix_inst_cf_phi_vec_diamond(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr i32, ptr addrspace(1) %c, i64 %o_t
  %v1 = icmp ugt i32 %tid, 6
  %v3 = add i32 %tid, 4
  %v4 = call float @air.convert.f.f32.u.i32(i32 %v3)
  %v5 = fmul float %v4, 0x3FB0000000000000
  %v6 = fadd float %v5, 0x3FD0000000000000
  %v7 = insertelement <4 x float> poison, float %v6, i32 0
  %v9 = add i32 %tid, 5
  %v10 = call float @air.convert.f.f32.u.i32(i32 %v9)
  %v11 = fmul float %v10, 0x3FB0000000000000
  %v12 = fadd float %v11, 0x3FD0000000000000
  %v13 = insertelement <4 x float> %v7, float %v12, i32 1
  %v15 = add i32 %tid, 6
  %v16 = call float @air.convert.f.f32.u.i32(i32 %v15)
  %v17 = fmul float %v16, 0x3FB0000000000000
  %v18 = fadd float %v17, 0x3FD0000000000000
  %v19 = insertelement <4 x float> %v13, float %v18, i32 2
  %v21 = add i32 %tid, 7
  %v22 = call float @air.convert.f.f32.u.i32(i32 %v21)
  %v23 = fmul float %v22, 0x3FB0000000000000
  %v24 = fadd float %v23, 0x3FD0000000000000
  %v25 = insertelement <4 x float> %v19, float %v24, i32 3
  %v27 = add i32 %tid, 7
  %v28 = call float @air.convert.f.f32.u.i32(i32 %v27)
  %v29 = fmul float %v28, 0x3FB0000000000000
  %v30 = fadd float %v29, 0x3FD0000000000000
  %v31 = insertelement <4 x float> poison, float %v30, i32 0
  %v33 = add i32 %tid, 8
  %v34 = call float @air.convert.f.f32.u.i32(i32 %v33)
  %v35 = fmul float %v34, 0x3FB0000000000000
  %v36 = fadd float %v35, 0x3FD0000000000000
  %v37 = insertelement <4 x float> %v31, float %v36, i32 1
  %v39 = add i32 %tid, 9
  %v40 = call float @air.convert.f.f32.u.i32(i32 %v39)
  %v41 = fmul float %v40, 0x3FB0000000000000
  %v42 = fadd float %v41, 0x3FD0000000000000
  %v43 = insertelement <4 x float> %v37, float %v42, i32 2
  %v45 = add i32 %tid, 10
  %v46 = call float @air.convert.f.f32.u.i32(i32 %v45)
  %v47 = fmul float %v46, 0x3FB0000000000000
  %v48 = fadd float %v47, 0x3FD0000000000000
  %v49 = insertelement <4 x float> %v43, float %v48, i32 3
  br i1 %v1, label %u49_1, label %u50_2
  u49_1:
  br label %u51_3
  u50_2:
  br label %u51_3
  u51_3:
  %res53 = phi <4 x float> [ %v25, %u49_1 ], [ %v49, %u50_2 ]
  %v54 = extractelement <4 x float> %res53, i32 0
  %v55 = bitcast float %v54 to i32
  %v56 = extractelement <4 x float> %res53, i32 1
  %v57 = bitcast float %v56 to i32
  %v58 = xor i32 %v55, %v57
  %v59 = extractelement <4 x float> %res53, i32 2
  %v60 = bitcast float %v59 to i32
  %v61 = xor i32 %v58, %v60
  %v62 = extractelement <4 x float> %res53, i32 3
  %v63 = bitcast float %v62 to i32
  %v64 = xor i32 %v61, %v63
  store i32 %v64, ptr addrspace(1) %o_p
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
!20 = !{ptr @matrix_inst_cf_phi_vec_diamond, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
