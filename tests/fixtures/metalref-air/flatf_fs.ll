; HAND-WRITTEN (not Apple output): fragment with a `flat float v` stage-in (Metal [[flat]]: node carries "air.flat") returning float4(v, v, v, 1).
target triple = "air64-apple-macosx15.6.0"
define <4 x float> @flatf_fs(<4 x float> %0, float %1) {
  %r0 = insertelement <4 x float> <float poison, float poison, float poison, float 1.0>, float %1, i64 0
  %r1 = insertelement <4 x float> %r0, float %1, i64 1
  %r2 = insertelement <4 x float> %r1, float %1, i64 2
  ret <4 x float> %r2
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.fragment = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 9, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @flatf_fs, !16, !18}
!16 = !{!17}
!17 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!18 = !{!19, !20}
!19 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos", !"air.arg_unused"}
!20 = !{i32 1, !"air.fragment_input", !"generated(3vf)", !"air.flat", !"air.arg_type_name", !"float", !"air.arg_name", !"v"}
