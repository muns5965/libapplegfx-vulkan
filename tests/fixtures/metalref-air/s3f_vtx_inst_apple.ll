; HAND-TRANSCRIBED from Apple's compiler output (NOT assembled from Apple bitcode): s3f_vtx_inst of Henge RefTest s3_fbf.metal, macOS CI run 49087856189 (text AIR of ll/s3_fbf.macos.ll).
; Same spelling changes as s3f_vtx_prims_apple.ll. The vertex_output node of the uint member has no "air.flat" (as printed by Apple).
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <{ <4 x float>, i32 }> @s3f_vtx_inst(i32 %0, i32 %1) {
  %3 = urem i32 %0, 3
  %4 = icmp eq i32 %3, 1
  %5 = select i1 %4, float 3.000000e+00, float -1.000000e+00
  %6 = icmp eq i32 %3, 2
  %7 = select i1 %6, float 3.000000e+00, float -1.000000e+00
  %8 = insertelement <4 x float> <float poison, float poison, float 0.000000e+00, float 1.000000e+00>, float %5, i64 0
  %9 = insertelement <4 x float> %8, float %7, i64 1
  %10 = add i32 %1, 1
  %11 = insertvalue <{ <4 x float>, i32 }> undef, <4 x float> %9, 0
  %12 = insertvalue <{ <4 x float>, i32 }> %11, i32 %10, 1
  ret <{ <4 x float>, i32 }> %12
}
!llvm.module.flags = !{!0}
!air.version = !{!42}
!air.language_version = !{!43}
!air.vertex = !{!16}
!0 = !{i32 1, !"wchar_size", i32 4}
!16 = !{ptr @s3f_vtx_inst, !10, !17}
!10 = !{!11, !12}
!11 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!12 = !{!"air.vertex_output", !"generated(3tagj)", !"air.arg_type_name", !"uint", !"air.arg_name", !"tag"}
!17 = !{!14, !18}
!14 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
!18 = !{i32 1, !"air.instance_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"iid"}
!42 = !{i32 2, i32 9, i32 0}
!43 = !{!"Metal", i32 3, i32 0, i32 0}
