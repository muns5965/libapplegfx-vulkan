; HAND-TRANSCRIBED from Apple compiler output (NOT Apple bitcode): Henge RefTest s3_fbf.metal, macOS CI run 49087856189 (text AIR of ll/s3_fbf.macos.ll); only the LLVM-18 spelling differs (no attribute groups).
; HAND-WRITTEN variant of s3f_step_apple (NOT Apple output): the attachment argument is `int4` (air.arg_type_name "int4"), R32Sint attachment. tests/air2spv-intfb-unit.c step 4.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <4 x i32> @s3f_step_sint(<4 x float> %0, i32 %1, <4 x i32> %2) {
  %4 = extractelement <4 x i32> %2, i64 0
  %5 = mul i32 %4, 3
  %6 = add i32 %5, %1
  %7 = insertelement <4 x i32> <i32 poison, i32 0, i32 0, i32 0>, i32 %6, i64 0
  ret <4 x i32> %7
}
!llvm.module.flags = !{!0}
!air.version = !{!42}
!air.language_version = !{!43}
!air.fragment = !{!25}
!0 = !{i32 1, !"wchar_size", i32 4}
!25 = !{ptr @s3f_step_sint, !20, !26}
!20 = !{!21}
!21 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"int4"}
!23 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos", !"air.arg_unused"}
!26 = !{!23, !27, !28}
!27 = !{i32 1, !"air.fragment_input", !"generated(3tagj)", !"air.flat", !"air.arg_type_name", !"uint", !"air.arg_name", !"tag"}
!28 = !{i32 2, !"air.render_target", i32 0, !"air.arg_type_name", !"int4", !"air.arg_name", !"prev"}
!42 = !{i32 2, i32 9, i32 0}
!43 = !{!"Metal", i32 3, i32 0, i32 0}
