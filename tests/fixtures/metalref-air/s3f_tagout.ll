; HAND-WRITTEN (not Apple output): fragment with the same argument / output metadata as the real Apple s3f_init (macOS CI run 49087856189) but the flat uint tag IS used: returns uint4(tag, 0, 0, 0).
; Isolates the integer fragment stage-in from the integer framebuffer fetch (tests/air2spv-intfb-unit.c step 2).
target triple = "air64-apple-macosx15.6.0"
define <4 x i32> @s3f_tagout(<4 x float> %0, i32 %1) {
  %r = insertelement <4 x i32> <i32 poison, i32 0, i32 0, i32 0>, i32 %1, i64 0
  ret <4 x i32> %r
}
!llvm.module.flags = !{!0}
!air.version = !{!42}
!air.language_version = !{!43}
!air.fragment = !{!19}
!0 = !{i32 1, !"wchar_size", i32 4}
!19 = !{ptr @s3f_tagout, !20, !22}
!20 = !{!21}
!21 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"uint4"}
!22 = !{!23, !24}
!23 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos", !"air.arg_unused"}
!24 = !{i32 1, !"air.fragment_input", !"generated(3tagj)", !"air.flat", !"air.arg_type_name", !"uint", !"air.arg_name", !"tag"}
!42 = !{i32 2, i32 9, i32 0}
!43 = !{!"Metal", i32 3, i32 0, i32 0}
