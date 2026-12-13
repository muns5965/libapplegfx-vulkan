; HAND-TRANSCRIBED from Apple compiler output (NOT Apple bitcode): Henge RefTest s3_fbf.metal, macOS CI run 49087856189 (text AIR of ll/s3_fbf.macos.ll); only the LLVM-18 spelling differs (no attribute groups).
; function s3f_init2 (two uint4 colour outputs).
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <{ <4 x i32>, <4 x i32> }> @s3f_init2(<4 x float> %0, i32 %1) {
  ret <{ <4 x i32>, <4 x i32> }> <{ <4 x i32> <i32 1, i32 0, i32 0, i32 0>, <4 x i32> <i32 7, i32 9, i32 0, i32 0> }>
}
!llvm.module.flags = !{!0}
!air.version = !{!42}
!air.language_version = !{!43}
!air.fragment = !{!29}
!0 = !{i32 1, !"wchar_size", i32 4}
!29 = !{ptr @s3f_init2, !30, !22}
!30 = !{!31, !32}
!31 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"uint4", !"air.arg_name", !"c0"}
!32 = !{!"air.render_target", i32 1, i32 0, !"air.arg_type_name", !"uint4", !"air.arg_name", !"c1"}
!22 = !{!23, !24}
!23 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos", !"air.arg_unused"}
!24 = !{i32 1, !"air.fragment_input", !"generated(3tagj)", !"air.flat", !"air.arg_type_name", !"uint", !"air.arg_name", !"tag", !"air.arg_unused"}
!42 = !{i32 2, i32 9, i32 0}
!43 = !{!"Metal", i32 3, i32 0, i32 0}
