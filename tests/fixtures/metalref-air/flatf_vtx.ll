; HAND-WRITTEN (not Apple output): vertex returning { float4 position, float v } (user varying key generated(3vf)). Used with flatf_fs / smoothf_fs by tests/air2spv-intfb-unit.c step 3.
target triple = "air64-apple-macosx15.6.0"
define <{ <4 x float>, float }> @flatf_vtx(i32 %0) {
  %f = uitofp i32 %0 to float
  %r0 = insertvalue <{ <4 x float>, float }> undef, <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, 0
  %r1 = insertvalue <{ <4 x float>, float }> %r0, float %f, 1
  ret <{ <4 x float>, float }> %r1
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.vertex = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 9, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @flatf_vtx, !16, !19}
!16 = !{!17, !18}
!17 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!18 = !{!"air.vertex_output", !"generated(3vf)", !"air.arg_type_name", !"float", !"air.arg_name", !"v"}
!19 = !{!20}
!20 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
