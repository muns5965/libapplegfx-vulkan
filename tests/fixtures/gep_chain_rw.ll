; HAND-WRITTEN AIR (not Apple output): GEP-of-GEP chains, see gen-gep-chain-fixtures.py
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %b8 = mul i64 %t, 8
  %pi = getelementptr float, ptr addrspace(2) %in, i64 %b8
  %p1 = getelementptr float, ptr addrspace(2) %pi, i64 3
  %p2 = getelementptr float, ptr addrspace(2) %p1, i64 2
  %p3 = getelementptr float, ptr addrspace(2) %p2, i64 1
  %d1a = and i32 %tid, 1
  %d1 = zext i32 %d1a to i64
  %p4 = getelementptr float, ptr addrspace(2) %p3, i64 %d1
  %p5 = getelementptr float, ptr addrspace(2) %p4, i64 -2
  %d2s = lshr i32 %tid, 1
  %d2a = and i32 %d2s, 1
  %d2 = zext i32 %d2a to i64
  %nd2 = sub i64 0, %d2
  %p6 = getelementptr float, ptr addrspace(2) %p5, i64 %nd2
  %p7 = getelementptr float, ptr addrspace(2) %p6, i64 1
  %po = getelementptr float, ptr addrspace(1) %out, i64 %b8
  %v0 = load float, ptr addrspace(2) %pi
  %w0 = fmul float %v0, 1.0
  store float %w0, ptr addrspace(1) %po
  %v1 = load float, ptr addrspace(2) %p1
  %w1 = fmul float %v1, 2.0
  %o1 = getelementptr float, ptr addrspace(1) %po, i64 1
  store float %w1, ptr addrspace(1) %o1
  %v2 = load float, ptr addrspace(2) %p2
  %w2 = fmul float %v2, 3.0
  %o2 = getelementptr float, ptr addrspace(1) %o1, i64 1
  store float %w2, ptr addrspace(1) %o2
  %v3 = load float, ptr addrspace(2) %p3
  %w3 = fmul float %v3, 4.0
  %o3 = getelementptr float, ptr addrspace(1) %o2, i64 1
  store float %w3, ptr addrspace(1) %o3
  %v4 = load float, ptr addrspace(2) %p4
  %w4 = fmul float %v4, 5.0
  %o4 = getelementptr float, ptr addrspace(1) %o3, i64 1
  store float %w4, ptr addrspace(1) %o4
  %v5 = load float, ptr addrspace(2) %p5
  %w5 = fmul float %v5, 6.0
  %o5 = getelementptr float, ptr addrspace(1) %o4, i64 1
  store float %w5, ptr addrspace(1) %o5
  %v6 = load float, ptr addrspace(2) %p6
  %w6 = fmul float %v6, 7.0
  %o6 = getelementptr float, ptr addrspace(1) %o5, i64 1
  store float %w6, ptr addrspace(1) %o6
  %v7 = load float, ptr addrspace(2) %p7
  %w7 = fmul float %v7, 8.0
  %o7 = getelementptr float, ptr addrspace(1) %o6, i64 1
  store float %w7, ptr addrspace(1) %o7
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
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"in"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"out"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
