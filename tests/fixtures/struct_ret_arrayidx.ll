; HAND-WRITTEN AIR (not Apple output): a `device E*` struct-ARRAY buffer is only forwarded by the kernel to helper @go, which indexes it with a LIVE first GEP index (arr[tid >> 1] read, arr[tid] written); @get returns a
; struct by value. Covers the array-of-struct helper parameter (helper_param_live_indexed + entry arg_arrayed). The pointer type is made TYPED by struct_ret_typedptr.sh (llvm-as writes opaque pointers).
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
%struct.E = type { float, <2 x float>, float, float }
%struct.R = type { float, <2 x float>, [4 x i8] }
define void @K(ptr addrspace(1) %arr, i32 %tid) {
entry:
  call fastcc void @go(ptr addrspace(1) %arr, i32 %tid)
  ret void
}
define internal fastcc void @go(ptr addrspace(1) %p, i32 %i) {
entry:
  %h = lshr i32 %i, 1
  %r = call fastcc %struct.R @get(ptr addrspace(1) %p, i32 %h)
  %a = extractvalue %struct.R %r, 0
  %v = extractvalue %struct.R %r, 1
  %vx = extractelement <2 x float> %v, i64 0
  %vy = extractelement <2 x float> %v, i64 1
  %s0 = fadd float %a, %vx
  %s1 = fadd float %s0, %vy
  %i64 = zext i32 %i to i64
  %q = getelementptr inbounds %struct.E, ptr addrspace(1) %p, i64 %i64, i32 3
  store float %s1, ptr addrspace(1) %q
  ret void
}
define internal fastcc %struct.R @get(ptr addrspace(1) %p, i32 %h) {
entry:
  %h64 = zext i32 %h to i64
  %pa = getelementptr inbounds %struct.E, ptr addrspace(1) %p, i64 %h64, i32 0
  %pv = getelementptr inbounds %struct.E, ptr addrspace(1) %p, i64 %h64, i32 1
  %a = load float, ptr addrspace(1) %pa
  %v = load <2 x float>, ptr addrspace(1) %pv
  %r0 = insertvalue %struct.R undef, float %a, 0
  %r1 = insertvalue %struct.R %r0, <2 x float> %v, 1
  %r2 = insertvalue %struct.R %r1, [4 x i8] zeroinitializer, 2
  ret %struct.R %r2
}
!llvm.module.flags = !{!0}
!air.version = !{!1}
!air.language_version = !{!2}
!0 = !{i32 1, !"wchar_size", i32 4}
!1 = !{i32 2, i32 7, i32 0}
!2 = !{!"Metal", i32 3, i32 2, i32 0}
!3 = !{}
!air.kernel = !{!20}
!20 = !{ptr @K, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.struct_type_info", !28, !"air.arg_type_size", i32 24, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"E", !"air.arg_name", !"arr"}
!12 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !12}
!28 = !{i32 0, i32 4, i32 0, !"float", !"a", i32 8, i32 8, i32 4, !"float2", !"v", i32 16, i32 4, i32 0, !"float", !"c", i32 20, i32 4, i32 0, !"float", !"out"}
