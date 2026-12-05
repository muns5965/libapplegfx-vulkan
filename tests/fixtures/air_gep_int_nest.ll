; HAND-WRITTEN IR (not Apple output). struct T { S s0; S s1; } (size 56) array arg: in[tid].s1.arr[k] and in[tid].s1.n.x with a dynamic first index; out is a uint buffer:
; out[tid*4+0] = in[tid].s1.arr[1], +1 = in[tid].s1.n.x, +2 = in[tid].s0.arr[tid%3], +3 = in[tid].s1.a.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
%N = type { i32, i32 }
%S = type { i32, float, %N, [3 x i32] }
%T = type { %S, %S }
define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %m = urem i32 %tid, 3
  %m64 = zext i32 %m to i64
  %b = mul i64 %t, 4
  %p0 = getelementptr %T, ptr addrspace(2) %in, i64 %t, i32 1, i32 3, i64 1
  %v0 = load i32, ptr addrspace(2) %p0
  %q0 = getelementptr i32, ptr addrspace(1) %out, i64 %b
  store i32 %v0, ptr addrspace(1) %q0
  %p1 = getelementptr %T, ptr addrspace(2) %in, i64 %t, i32 1, i32 2, i32 0
  %v1 = load i32, ptr addrspace(2) %p1
  %b1 = add i64 %b, 1
  %q1 = getelementptr i32, ptr addrspace(1) %out, i64 %b1
  store i32 %v1, ptr addrspace(1) %q1
  %p2 = getelementptr %T, ptr addrspace(2) %in, i64 %t, i32 0, i32 3, i64 %m64
  %v2 = load i32, ptr addrspace(2) %p2
  %b2 = add i64 %b, 2
  %q2 = getelementptr i32, ptr addrspace(1) %out, i64 %b2
  store i32 %v2, ptr addrspace(1) %q2
  %p3 = getelementptr %T, ptr addrspace(2) %in, i64 %t, i32 1, i32 0
  %v3 = load i32, ptr addrspace(2) %p3
  %b3 = add i64 %b, 3
  %q3 = getelementptr i32, ptr addrspace(1) %out, i64 %b3
  store i32 %v3, ptr addrspace(1) %q3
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
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 56, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"T", !"air.arg_name", !"in"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
; unused globals: only to set the padding at the end of the type block so air_gep_int_typedptr.py can rewrite it in place
@pad5 = external global i5
@padb3 = external global i63
