; HAND-WRITTEN (not Apple output) analogue of s3fill_vertex (Henge RefTest s3_fill.metal.txt): float2 NDC position from constant float2 *v [[buffer(0)]] by vertex_id. Shapes copied from real fixtures login_vfx_vert / pipefail_vfetch_vid.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <{ <4 x float> }> @s3fill_vertex(i32 %0, ptr addrspace(2) nocapture readonly "air-buffer-no-alias" %1) {
entry:
  %i = zext i32 %0 to i64
  %p = getelementptr inbounds <2 x float>, ptr addrspace(2) %1, i64 %i
  %v = load <2 x float>, ptr addrspace(2) %p, align 8
  %x = extractelement <2 x float> %v, i64 0
  %y = extractelement <2 x float> %v, i64 1
  %p0 = insertelement <4 x float> <float poison, float poison, float 0.0, float 1.0>, float %x, i64 0
  %p1 = insertelement <4 x float> %p0, float %y, i64 1
  %r = insertvalue <{ <4 x float> }> undef, <4 x float> %p1, 0
  ret <{ <4 x float> }> %r
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.vertex = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 7, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @s3fill_vertex, !16, !19}
!16 = !{!17}
!17 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!19 = !{!20, !21}
!20 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
!21 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"float2", !"air.arg_name", !"v"}
