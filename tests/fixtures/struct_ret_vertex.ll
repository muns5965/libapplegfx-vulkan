; HAND-WRITTEN AIR (not Apple output): vertex function shaped like the captured path_cubic_vert_1_lph: ushort [[vertex_id]] / [[instance_id]] passed to a helper that returns a named struct with a [8 x i8] tail; the entry copies members 0..4 to the position and 4 varyings.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
%struct.VO = type { <4 x float>, <2 x float>, <2 x float>, float, float, [8 x i8] }
define <{ <4 x float>, <2 x float>, <2 x float>, float, float }> @K(i16 %0, i16 %1) {
entry:
  %r = call fastcc %struct.VO @mk(i16 zeroext %0, i16 zeroext %1)
  %m0 = extractvalue %struct.VO %r, 0
  %m1 = extractvalue %struct.VO %r, 1
  %m2 = extractvalue %struct.VO %r, 2
  %m3 = extractvalue %struct.VO %r, 3
  %m4 = extractvalue %struct.VO %r, 4
  %e0 = insertvalue <{ <4 x float>, <2 x float>, <2 x float>, float, float }> undef, <4 x float> %m0, 0
  %e1 = insertvalue <{ <4 x float>, <2 x float>, <2 x float>, float, float }> %e0, <2 x float> %m1, 1
  %e2 = insertvalue <{ <4 x float>, <2 x float>, <2 x float>, float, float }> %e1, <2 x float> %m2, 2
  %e3 = insertvalue <{ <4 x float>, <2 x float>, <2 x float>, float, float }> %e2, float %m3, 3
  %e4 = insertvalue <{ <4 x float>, <2 x float>, <2 x float>, float, float }> %e3, float %m4, 4
  ret <{ <4 x float>, <2 x float>, <2 x float>, float, float }> %e4
}
define internal fastcc %struct.VO @mk(i16 zeroext %a, i16 zeroext %b) {
entry:
  %ai = zext i16 %a to i32
  %bi = zext i16 %b to i32
  %f = uitofp i32 %ai to float
  %g = uitofp i32 %bi to float
  %fg = fadd float %f, %g
    %f1 = fadd float %fg, 1.0
  %f2 = fmul float %fg, 2.0
  %a0 = insertelement <4 x float> undef, float %fg, i64 0
  %a1 = insertelement <4 x float> %a0, float %f1, i64 1
  %a2 = insertelement <4 x float> %a1, float %f2, i64 2
  %a3 = insertelement <4 x float> %a2, float 7.0, i64 3
  %h0 = fmul float %fg, 0.5
  %h1 = fadd float %fg, 3.0
  %b0 = insertelement <2 x float> undef, float %h0, i64 0
  %b1 = insertelement <2 x float> %b0, float %h1, i64 1
  %m0 = fsub float %fg, 1.0
  %c0 = insertelement <2 x float> undef, float %m0, i64 0
  %c1 = insertelement <2 x float> %c0, float 4.0, i64 1
  %sq = fmul float %fg, %f
  %fq = fadd float %fg, 0.25
  %r0 = insertvalue %struct.VO undef, <4 x float> %a3, 0
  %r1 = insertvalue %struct.VO %r0, <2 x float> %b1, 1
  %r2 = insertvalue %struct.VO %r1, <2 x float> %c1, 2
  %r3 = insertvalue %struct.VO %r2, float %sq, 3
  %r4 = insertvalue %struct.VO %r3, float %fq, 4
  %r5 = insertvalue %struct.VO %r4, [8 x i8] zeroinitializer, 5
  ret %struct.VO %r5
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.vertex = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 7, i32 0}
!11 = !{!"Metal", i32 3, i32 2, i32 0}
!15 = !{ptr @K, !16, !22}
!16 = !{!17, !18, !19, !20, !21}
!17 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!18 = !{!"air.vertex_output", !"generated(2p0Dv2_f)", !"air.arg_type_name", !"float2", !"air.arg_name", !"p0"}
!19 = !{!"air.vertex_output", !"generated(4divsDv2_f)", !"air.arg_type_name", !"float2", !"air.arg_name", !"divs"}
!20 = !{!"air.vertex_output", !"generated(3p1yf)", !"air.arg_type_name", !"float", !"air.arg_name", !"p1y"}
!21 = !{!"air.vertex_output", !"generated(11orientationf)", !"air.arg_type_name", !"float", !"air.arg_name", !"orientation"}
!22 = !{!23, !24}
!23 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"ushort", !"air.arg_name", !"index"}
!24 = !{i32 1, !"air.instance_id", !"air.arg_type_name", !"ushort", !"air.arg_name", !"instance"}
