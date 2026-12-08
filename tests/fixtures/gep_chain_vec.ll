; HAND-WRITTEN AIR (not Apple output): GEP-of-GEP chains, see gen-gep-chain-fixtures.py
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, ptr addrspace(1) %lanes, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %b4 = mul i64 %t, 4
  %base = getelementptr <4 x float>, ptr addrspace(2) %in, i64 %b4
  %ob = getelementptr <4 x float>, ptr addrspace(1) %out, i64 %b4
  %q0 = getelementptr <4 x float>, ptr addrspace(2) %base, i64 0
  %v0 = load <4 x float>, ptr addrspace(2) %q0
  %x0 = fadd <4 x float> %v0, <float 0.0, float 0.0, float 0.0, float 0.0>
  store <4 x float> %x0, ptr addrspace(1) %ob
  %q1 = getelementptr <4 x float>, ptr addrspace(2) %base, i64 1
  %v1 = load <4 x float>, ptr addrspace(2) %q1
  %x1 = fadd <4 x float> %v1, <float 1.0, float 1.0, float 1.0, float 1.0>
  %o1 = getelementptr <4 x float>, ptr addrspace(1) %ob, i64 1
  store <4 x float> %x1, ptr addrspace(1) %o1
  %q2 = getelementptr <4 x float>, ptr addrspace(2) %base, i64 2
  %v2 = load <4 x float>, ptr addrspace(2) %q2
  %x2 = fadd <4 x float> %v2, <float 2.0, float 2.0, float 2.0, float 2.0>
  %o2 = getelementptr <4 x float>, ptr addrspace(1) %o1, i64 1
  store <4 x float> %x2, ptr addrspace(1) %o2
  %q3 = getelementptr <4 x float>, ptr addrspace(2) %base, i64 3
  %v3 = load <4 x float>, ptr addrspace(2) %q3
  %x3 = fadd <4 x float> %v3, <float 3.0, float 3.0, float 3.0, float 3.0>
  %o3 = getelementptr <4 x float>, ptr addrspace(1) %o2, i64 1
  store <4 x float> %x3, ptr addrspace(1) %o3
  %lq = getelementptr float, ptr addrspace(2) %q1, i64 2
  %lv = load float, ptr addrspace(2) %lq
  %lo = getelementptr float, ptr addrspace(1) %lanes, i64 %t
  store float %lv, ptr addrspace(1) %lo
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
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"in"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!12 = !{i32 2, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"lanes"}
!13 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12, !13}
