; HAND-WRITTEN IR (not Apple output). struct S { uint a; float f; struct N { uint x, y; } n; uint arr[3]; } (size 28) as an ARRAY-of-struct [[buffer(0)]] arg indexed with
; CONSTANT first GEP indices 0/1/2: getelementptr %S, ptr %in, i64 N, i32 field [, i32 sub [, i64 elem]]. Output (uint buffer 1): per N: a, n.y, arr[2], bitcast(f) -> 12 words.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
%N = type { i32, i32 }
%S = type { i32, float, %N, [3 x i32] }
define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out) {
entry:
  %a0.p = getelementptr %S, ptr addrspace(2) %in, i64 0, i32 0
  %a0 = load i32, ptr addrspace(2) %a0.p
  %y0.p = getelementptr %S, ptr addrspace(2) %in, i64 0, i32 2, i32 1
  %y0 = load i32, ptr addrspace(2) %y0.p
  %r0.p = getelementptr %S, ptr addrspace(2) %in, i64 0, i32 3, i64 2
  %r0 = load i32, ptr addrspace(2) %r0.p
  %f0.p = getelementptr %S, ptr addrspace(2) %in, i64 0, i32 1
  %f0 = load float, ptr addrspace(2) %f0.p
  %fb0 = bitcast float %f0 to i32
  %o0.0 = getelementptr i32, ptr addrspace(1) %out, i64 0
  store i32 %a0, ptr addrspace(1) %o0.0
  %o0.1 = getelementptr i32, ptr addrspace(1) %out, i64 1
  store i32 %y0, ptr addrspace(1) %o0.1
  %o0.2 = getelementptr i32, ptr addrspace(1) %out, i64 2
  store i32 %r0, ptr addrspace(1) %o0.2
  %o0.3 = getelementptr i32, ptr addrspace(1) %out, i64 3
  store i32 %fb0, ptr addrspace(1) %o0.3
  %a1.p = getelementptr %S, ptr addrspace(2) %in, i64 1, i32 0
  %a1 = load i32, ptr addrspace(2) %a1.p
  %y1.p = getelementptr %S, ptr addrspace(2) %in, i64 1, i32 2, i32 1
  %y1 = load i32, ptr addrspace(2) %y1.p
  %r1.p = getelementptr %S, ptr addrspace(2) %in, i64 1, i32 3, i64 2
  %r1 = load i32, ptr addrspace(2) %r1.p
  %f1.p = getelementptr %S, ptr addrspace(2) %in, i64 1, i32 1
  %f1 = load float, ptr addrspace(2) %f1.p
  %fb1 = bitcast float %f1 to i32
  %o1.0 = getelementptr i32, ptr addrspace(1) %out, i64 4
  store i32 %a1, ptr addrspace(1) %o1.0
  %o1.1 = getelementptr i32, ptr addrspace(1) %out, i64 5
  store i32 %y1, ptr addrspace(1) %o1.1
  %o1.2 = getelementptr i32, ptr addrspace(1) %out, i64 6
  store i32 %r1, ptr addrspace(1) %o1.2
  %o1.3 = getelementptr i32, ptr addrspace(1) %out, i64 7
  store i32 %fb1, ptr addrspace(1) %o1.3
  %a2.p = getelementptr %S, ptr addrspace(2) %in, i64 2, i32 0
  %a2 = load i32, ptr addrspace(2) %a2.p
  %y2.p = getelementptr %S, ptr addrspace(2) %in, i64 2, i32 2, i32 1
  %y2 = load i32, ptr addrspace(2) %y2.p
  %r2.p = getelementptr %S, ptr addrspace(2) %in, i64 2, i32 3, i64 2
  %r2 = load i32, ptr addrspace(2) %r2.p
  %f2.p = getelementptr %S, ptr addrspace(2) %in, i64 2, i32 1
  %f2 = load float, ptr addrspace(2) %f2.p
  %fb2 = bitcast float %f2 to i32
  %o2.0 = getelementptr i32, ptr addrspace(1) %out, i64 8
  store i32 %a2, ptr addrspace(1) %o2.0
  %o2.1 = getelementptr i32, ptr addrspace(1) %out, i64 9
  store i32 %y2, ptr addrspace(1) %o2.1
  %o2.2 = getelementptr i32, ptr addrspace(1) %out, i64 10
  store i32 %r2, ptr addrspace(1) %o2.2
  %o2.3 = getelementptr i32, ptr addrspace(1) %out, i64 11
  store i32 %fb2, ptr addrspace(1) %o2.3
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
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 28, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"S", !"air.arg_name", !"in"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!19 = !{!10, !11}
; unused globals: only to set the padding at the end of the type block so air_gep_int_typedptr.py can rewrite it in place
@padb3 = external global i63
