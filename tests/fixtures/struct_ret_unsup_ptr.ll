; HAND-WRITTEN AIR (not Apple output): helper returns a struct with a POINTER member: NOT supported, the callee stays unregistered, the call site degrades to a translator-generated typed undef (logged, counted, reaches the buffer store).
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @K(ptr addrspace(1) %o, i32 %tid) {
entry:
  %r = call { ptr addrspace(1), float } @mk(ptr addrspace(1) %o, i32 %tid)
  %v = extractvalue { ptr addrspace(1), float } %r, 1
  %p = getelementptr float, ptr addrspace(1) %o, i32 %tid
  store float %v, ptr addrspace(1) %p
  ret void
}
define internal { ptr addrspace(1), float } @mk(ptr addrspace(1) %o, i32 %t) {
entry:
  %f = uitofp i32 %t to float
  %r0 = insertvalue { ptr addrspace(1), float } undef, ptr addrspace(1) %o, 0
  %r1 = insertvalue { ptr addrspace(1), float } %r0, float %f, 1
  ret { ptr addrspace(1), float } %r1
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
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"o"}
!12 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !12}
