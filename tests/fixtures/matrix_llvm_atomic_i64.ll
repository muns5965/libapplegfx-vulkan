target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
declare float @air.convert.f.f32.u.i32(i32)
define void @matrix_llvm_atomic_i64(ptr addrspace(1) %o, ptr addrspace(1) %c, i32 %tid) {
entry:
  %o_t = zext i32 %tid to i64
  %o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t
  %ct = getelementptr i64, ptr addrspace(1) %c, i64 %o_t
  %v2 = add i32 %tid, 1
  %v1 = zext i32 %v2 to i64
  %res3 = atomicrmw add ptr addrspace(1) %ct, i64 %v1 monotonic
  %v5 = trunc i64 %res3 to i32
  %v6 = lshr i64 %res3, 32
  %v7 = trunc i64 %v6 to i32
  %v4 = xor i32 %v5, %v7
  %v9 = add i32 %tid, 1
  %v8 = zext i32 %v9 to i64
  %v11 = add i32 %tid, 4
  %v10 = zext i32 %v11 to i64
  %u11_1 = cmpxchg ptr addrspace(1) %ct, i64 %v8, i64 %v10 monotonic monotonic
  %res13 = extractvalue { i64, i1 } %u11_1, 0
  %v15 = trunc i64 %res13 to i32
  %v16 = lshr i64 %res13, 32
  %v17 = trunc i64 %v16 to i32
  %v14 = xor i32 %v15, %v17
  %v18 = xor i32 %v4, %v14
  store i32 %v18, ptr addrspace(1) %o_p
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
!20 = !{ptr @matrix_llvm_atomic_i64, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
