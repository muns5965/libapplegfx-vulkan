; HAND-WRITTEN (not Apple output) analogue of s3f_vtx_prims (Henge RefTest s3_fbf.metal.txt): vertex_id + constant uint& base -> position + flat uint tag. Node shapes are INFERRED [I].
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <{ <4 x float>, i32 }> @s3f_vtx_prims(i32 %0, ptr addrspace(2) nocapture readonly %1) {
entry:
  %k = urem i32 %0, 3
  %c1 = icmp eq i32 %k, 1
  %c2 = icmp eq i32 %k, 2
  %x = select i1 %c1, float 3.0, float -1.0
  %y = select i1 %c2, float 3.0, float -1.0
  %base = load i32, ptr addrspace(2) %1, align 4
  %q = udiv i32 %0, 3
  %t0 = add i32 %base, %q
  %tag = add i32 %t0, 1
  %p0 = insertelement <4 x float> <float poison, float poison, float 0.0, float 1.0>, float %x, i64 0
  %p1 = insertelement <4 x float> %p0, float %y, i64 1
  %r0 = insertvalue <{ <4 x float>, i32 }> undef, <4 x float> %p1, 0
  %r1 = insertvalue <{ <4 x float>, i32 }> %r0, i32 %tag, 1
  ret <{ <4 x float>, i32 }> %r1
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.vertex = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 7, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @s3f_vtx_prims, !16, !19}
!16 = !{!17, !18}
!17 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!18 = !{!"air.vertex_output", !"generated(3tagj)", !"air.flat", !"air.arg_type_name", !"uint", !"air.arg_name", !"tag"}
!19 = !{!20, !21}
!20 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
!21 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 4, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"base"}
