; HAND-TRANSCRIBED from Apple compiler output (NOT Apple bitcode): Henge RefTest s3_fbf.metal, macOS CI run 49087856189 (text AIR of ll/s3_fbf.macos.ll); only the LLVM-18 spelling differs (no attribute groups).
; function s3f_step_mrt (two uint4 [[color(n)]] fetches, one uint4 output).
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <{ <4 x i32> }> @s3f_step_mrt(<4 x float> %0, i32 %1, <4 x i32> %2, <4 x i32> %3) {
  %5 = extractelement <4 x i32> %2, i64 0
  %6 = mul i32 %5, 3
  %7 = add i32 %6, %1
  %8 = extractelement <4 x i32> %3, i64 0
  %9 = add i32 %7, %8
  %10 = insertelement <4 x i32> <i32 poison, i32 0, i32 0, i32 0>, i32 %9, i64 0
  %11 = insertvalue <{ <4 x i32> }> undef, <4 x i32> %10, 0
  ret <{ <4 x i32> }> %11
}
!llvm.module.flags = !{!0}
!air.version = !{!42}
!air.language_version = !{!43}
!air.fragment = !{!33}
!0 = !{i32 1, !"wchar_size", i32 4}
!33 = !{ptr @s3f_step_mrt, !34, !35}
!34 = !{!31}
!31 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"uint4", !"air.arg_name", !"c0"}
!23 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos", !"air.arg_unused"}
!27 = !{i32 1, !"air.fragment_input", !"generated(3tagj)", !"air.flat", !"air.arg_type_name", !"uint", !"air.arg_name", !"tag"}
!35 = !{!23, !27, !36, !37}
!36 = !{i32 2, !"air.render_target", i32 0, !"air.arg_type_name", !"uint4", !"air.arg_name", !"p0"}
!37 = !{i32 3, !"air.render_target", i32 1, !"air.arg_type_name", !"uint4", !"air.arg_name", !"p1"}
!42 = !{i32 2, i32 9, i32 0}
!43 = !{!"Metal", i32 3, i32 0, i32 0}
