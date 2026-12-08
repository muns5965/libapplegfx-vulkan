; HAND-WRITTEN AIR (not Apple output): GEP-of-GEP chains, see gen-gep-chain-fixtures.py
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %b8 = mul i64 %t, 8
  %base = getelementptr half, ptr addrspace(2) %in, i64 %b8
  %ob = getelementptr float, ptr addrspace(1) %out, i64 %b8
  %q0 = getelementptr half, ptr addrspace(2) %base, i64 0
  %v0 = load half, ptr addrspace(2) %q0
  %x0 = fpext half %v0 to float
  store float %x0, ptr addrspace(1) %ob
  %q1 = getelementptr half, ptr addrspace(2) %base, i64 1
  %v1 = load half, ptr addrspace(2) %q1
  %x1 = fpext half %v1 to float
  %o1 = getelementptr float, ptr addrspace(1) %ob, i64 1
  store float %x1, ptr addrspace(1) %o1
  %q2 = getelementptr half, ptr addrspace(2) %base, i64 2
  %v2 = load half, ptr addrspace(2) %q2
  %x2 = fpext half %v2 to float
  %o2 = getelementptr float, ptr addrspace(1) %o1, i64 1
  store float %x2, ptr addrspace(1) %o2
  %q3 = getelementptr half, ptr addrspace(2) %base, i64 3
  %v3 = load half, ptr addrspace(2) %q3
  %x3 = fpext half %v3 to float
  %o3 = getelementptr float, ptr addrspace(1) %o2, i64 1
  store float %x3, ptr addrspace(1) %o3
  %q4 = getelementptr half, ptr addrspace(2) %base, i64 4
  %v4 = load half, ptr addrspace(2) %q4
  %x4 = fpext half %v4 to float
  %o4 = getelementptr float, ptr addrspace(1) %o3, i64 1
  store float %x4, ptr addrspace(1) %o4
  %q5 = getelementptr half, ptr addrspace(2) %base, i64 5
  %v5 = load half, ptr addrspace(2) %q5
  %x5 = fpext half %v5 to float
  %o5 = getelementptr float, ptr addrspace(1) %o4, i64 1
  store float %x5, ptr addrspace(1) %o5
  %q6 = getelementptr half, ptr addrspace(2) %base, i64 6
  %v6 = load half, ptr addrspace(2) %q6
  %x6 = fpext half %v6 to float
  %o6 = getelementptr float, ptr addrspace(1) %o5, i64 1
  store float %x6, ptr addrspace(1) %o6
  %da = and i32 %tid, 1
  %d = zext i32 %da to i64
  %k7a = add i64 %d, 6
  %k7 = sub i64 %k7a, %d
  %pq = getelementptr half, ptr addrspace(2) %base, i64 %k7
  %q7 = getelementptr half, ptr addrspace(2) %pq, i64 1
  %v7 = load half, ptr addrspace(2) %q7
  %x7 = fpext half %v7 to float
  %o7 = getelementptr float, ptr addrspace(1) %o6, i64 1
  store float %x7, ptr addrspace(1) %o7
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
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 2, !"air.arg_type_align_size", i32 2, !"air.arg_type_name", !"half", !"air.arg_name", !"in"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"out"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
