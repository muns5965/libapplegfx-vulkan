; HAND-WRITTEN IR (not Apple output). Same struct S, DYNAMIC first index (thread id) for reads AND writes through a struct [[buffer(1)]] arg, with a dynamic array element index (tid % 3)
; and a first index computed from another expression ((tid+1)&7). Thread t writes out[t].a = in[(t+1)&7].a ; out[t].n.x = in[t].arr[t%3] ; out[t].arr[t%3] = in[t].n.y + t ;
; out[t].f = in[t].f * 2.0 ; every other field is left untouched.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
%N = type { i32, i32 }
%S = type { i32, float, %N, [3 x i32] }
define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %m = urem i32 %tid, 3
  %m64 = zext i32 %m to i64
  %t1 = add i32 %tid, 1
  %t1m = and i32 %t1, 7
  %t1m64 = zext i32 %t1m to i64
  %pa = getelementptr %S, ptr addrspace(2) %in, i64 %t1m64, i32 0
  %va = load i32, ptr addrspace(2) %pa
  %po = getelementptr %S, ptr addrspace(1) %out, i64 %t, i32 0
  store i32 %va, ptr addrspace(1) %po
  %pe = getelementptr %S, ptr addrspace(2) %in, i64 %t, i32 3, i64 %m64
  %ve = load i32, ptr addrspace(2) %pe
  %pnx = getelementptr %S, ptr addrspace(1) %out, i64 %t, i32 2, i32 0
  store i32 %ve, ptr addrspace(1) %pnx
  %py = getelementptr %S, ptr addrspace(2) %in, i64 %t, i32 2, i32 1
  %vy = load i32, ptr addrspace(2) %py
  %vy2 = add i32 %vy, %tid
  %pae = getelementptr %S, ptr addrspace(1) %out, i64 %t, i32 3, i64 %m64
  store i32 %vy2, ptr addrspace(1) %pae
  %pf = getelementptr %S, ptr addrspace(2) %in, i64 %t, i32 1
  %vf = load float, ptr addrspace(2) %pf
  %vf2 = fmul float %vf, 2.0
  %pfo = getelementptr %S, ptr addrspace(1) %out, i64 %t, i32 1
  store float %vf2, ptr addrspace(1) %pfo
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
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 28, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"S", !"air.arg_name", !"out"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
; unused globals: only to set the padding at the end of the type block so air_gep_int_typedptr.py can rewrite it in place
@pad5 = external global i5
