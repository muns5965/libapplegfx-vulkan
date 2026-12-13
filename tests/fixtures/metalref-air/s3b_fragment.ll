; HAND-WRITTEN (not Apple output), scratch reproduction written while triaging tier-R run 49082906960 (docs/air-real-apple-first-run-triage-2026-12.md). Node shapes INFERRED [I].
; Fragment partner of the s3b_vertex_*.ll files: returns the flat float4 stage-in.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <4 x float> @s3b_fragment(<4 x float> %0, <4 x float> %1) {
entry:
  ret <4 x float> %1
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.fragment = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 7, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @s3b_fragment, !16, !18}
!16 = !{!17}
!17 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!18 = !{!19, !20}
!19 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"in", !"air.arg_unused"}
!20 = !{i32 1, !"air.fragment_input", !"generated(3colDv4_f)", !"air.center", !"air.flat", !"air.arg_type_name", !"float4", !"air.arg_name", !"in"}
