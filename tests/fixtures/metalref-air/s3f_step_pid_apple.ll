; HAND-WRITTEN (INFERRED shape, NOT Apple output): s3f_step_pid of s3_fbf_primid; the real text AIR of the primid variant is not in the CI log. uint4 [[color(0)]] fetch + [[primitive_id]] uint.
target triple = "air64-apple-macosx15.6.0"
define <4 x i32> @s3f_step_pid(<4 x float> %0, i32 %1, <4 x i32> %2) {
entry:
  %px = extractelement <4 x i32> %2, i64 0
  %m = mul i32 %px, 3
  %a = add i32 %m, %1
  %b = add i32 %a, 1
  %r = insertelement <4 x i32> zeroinitializer, i32 %b, i64 0
  ret <4 x i32> %r
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.fragment = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 7, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @s3f_step_pid, !16, !18}
!16 = !{!17}
!17 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"uint4"}
!18 = !{!19, !20, !21}
!19 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos", !"air.arg_unused"}
!20 = !{i32 1, !"air.primitive_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"pid"}
!21 = !{i32 2, !"air.render_target", i32 0, !"air.arg_type_name", !"uint4", !"air.arg_name", !"prev"}
