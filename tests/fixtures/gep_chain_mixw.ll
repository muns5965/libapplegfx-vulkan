; HAND-WRITTEN AIR (not Apple output): GEP-of-GEP chains, see gen-gep-chain-fixtures.py
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @k(ptr addrspace(1) %out, i32 %tid) {
entry:
  %b = mul i32 %tid, 4
  %base = getelementptr inbounds float, ptr addrspace(1) %out, i32 %b
  %k0 = trunc i32 %tid to i16
  %k1 = add i16 %k0, 1
  %k2 = add i16 %k0, 2
  %k3 = add i16 %k0, 3
  %e0 = sext i16 %k0 to i64
  %e1 = sext i16 %k1 to i64
  %e2 = sext i16 %k2 to i64
  %e3 = sext i16 %k3 to i64
  %q0 = getelementptr inbounds float, ptr addrspace(1) %base, i64 %e0
  store float 1.0, ptr addrspace(1) %q0
  %q1 = getelementptr inbounds float, ptr addrspace(1) %base, i64 %e1
  store float 2.0, ptr addrspace(1) %q1
  %q2 = getelementptr inbounds float, ptr addrspace(1) %base, i64 %e2
  store float 3.0, ptr addrspace(1) %q2
  %q3 = getelementptr inbounds float, ptr addrspace(1) %base, i64 %e3
  store float 4.0, ptr addrspace(1) %q3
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
!20 = !{ptr @k, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"out"}
!11 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11}
