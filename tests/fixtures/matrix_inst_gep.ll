target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
define void @matrix_inst_gep(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr i32, ptr addrspace(1) %c, i64 %o_t
  %v1 = add i32 %tid, 1
  %u1_1 = alloca { i32, [4 x i32] }, align 4
  %u2_2 = getelementptr { i32, [4 x i32] }, ptr %u1_1, i32 0, i32 1, i32 2
  store i32 %v1, ptr %u2_2, align 4
  %res4 = load i32, ptr %u2_2, align 4
  %v5 = add i32 %tid, 1
  %u5_1 = alloca [8 x i32], align 4
  %u6_2 = and i32 %v5, 7
  %u7_3 = getelementptr [8 x i32], ptr %u5_1, i32 0, i32 %u6_2
  store i32 %v5, ptr %u7_3, align 4
  %res9 = load i32, ptr %u7_3, align 4
  %v10 = xor i32 %res4, %res9
  %v12 = add i32 %tid, 1
  %v13 = call float @air.convert.f.f32.u.i32(i32 %v12)
  %v14 = fmul float %v13, 0x3FB0000000000000
  %v15 = fadd float %v14, 0x3FD0000000000000
  %u15_1 = alloca <4 x float>, align 16
  store <4 x float> zeroinitializer, ptr %u15_1, align 16
  %u16_2 = getelementptr <4 x float>, ptr %u15_1, i32 0, i32 2
  store float %v15, ptr %u16_2, align 4
  %res18 = load float, ptr %u16_2, align 4
  %v19 = bitcast float %res18 to i32
  %v20 = xor i32 %v10, %v19
  %v21 = add i32 %tid, 1
  %u21_1 = getelementptr i32, ptr addrspace(1) %ct, i64 0
  store i32 %v21, ptr addrspace(1) %u21_1, align 4
  %res23 = load i32, ptr addrspace(1) %u21_1, align 4
  %v24 = xor i32 %v20, %res23
  store i32 %v24, ptr addrspace(1) %o_p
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
!20 = !{ptr @matrix_inst_gep, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
