; HAND-WRITTEN AIR (not Apple output): GEP-of-GEP chains, see gen-gep-chain-fixtures.py
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %b8 = mul i64 %t, 8
  %pb = getelementptr float, ptr addrspace(2) %in, i64 %b8
  %i = and i32 %tid, 3
  %r = call fastcc float @h(ptr addrspace(2) %pb, i32 %i)
  %po = getelementptr float, ptr addrspace(1) %out, i64 %t
  store float %r, ptr addrspace(1) %po
  ret void
}
define internal fastcc float @h(ptr addrspace(2) %p, i32 %i) {
entry:
  %i64 = zext i32 %i to i64
  %q = getelementptr float, ptr addrspace(2) %p, i64 %i64
  %q1 = getelementptr float, ptr addrspace(2) %q, i64 1
  %q2 = getelementptr float, ptr addrspace(2) %q1, i64 1
  %q5 = getelementptr float, ptr addrspace(2) %q2, i64 3
  %a = load float, ptr addrspace(2) %q
  %b = load float, ptr addrspace(2) %q1
  %c = load float, ptr addrspace(2) %q2
  %d = load float, ptr addrspace(2) %q5
  %b10 = fmul float %b, 10.0
  %c100 = fmul float %c, 100.0
  %d1k = fmul float %d, 1000.0
  %s0 = fadd float %a, %b10
  %s1 = fadd float %s0, %c100
  %s2 = fadd float %s1, %d1k
  ret float %s2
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
