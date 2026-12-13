; HAND-WRITTEN (not Apple output) analogue of s3f_step (Henge RefTest s3_fbf.metal.txt): fragment, uint4 [[color(0)]] framebuffer-fetch input + flat uint tag -> uint4. Node shapes are INFERRED [I].
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <4 x i32> @s3f_step(<4 x float> %0, i32 %1, <4 x i32> %2) {
entry:
  %px = extractelement <4 x i32> %2, i64 0
  %m = mul i32 %px, 3
  %a = add i32 %m, %1
  %r = insertelement <4 x i32> zeroinitializer, i32 %a, i64 0
  ret <4 x i32> %r
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.fragment = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 7, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @s3f_step, !16, !18}
!16 = !{!17}
!17 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"uint4"}
!18 = !{!19, !20, !21}
!19 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos", !"air.arg_unused"}
!20 = !{i32 1, !"air.fragment_input", !"generated(3tagj)", !"air.flat", !"air.arg_type_name", !"uint", !"air.arg_name", !"tag"}
!21 = !{i32 2, !"air.render_target", i32 0, !"air.arg_type_name", !"uint4", !"air.arg_name", !"prev"}
