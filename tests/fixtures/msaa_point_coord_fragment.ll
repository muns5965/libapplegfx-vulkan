; HAND-WRITTEN AIR (NOT Apple output; llvm-as 18): fragment with ONE built-in input argument (see the air.* tag in the argument metadata); the spelling of the tag is documented by air2ir3 (MIT, translator_args.cpp:263-267), not captured from a real guest shader (docs/opundef-audit.md section 4). Used by tests/air2spv-msaa-builtins-unit.c.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v28-apple-macosx26.0.0"
define <4 x float> @P(<4 x float> %0, <2 x float> %1) {
entry:
  %f = extractelement <2 x float> %1, i64 0
  %a = insertelement <4 x float> zeroinitializer, float %f, i64 0
  ret <4 x float> %a
}
!llvm.module.flags = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}
!air.fragment = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!10 = !{i32 2, i32 8, i32 0}
!11 = !{!"Metal", i32 4, i32 0, i32 0}
!15 = !{ptr @P, !16, !18}
!16 = !{!17}
!17 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!18 = !{!19, !20}
!19 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!20 = !{i32 1, !"air.point_coord", !"air.arg_type_name", !"float2", !"air.arg_name", !"pc"}
