; HAND-TRANSCRIBED from Apple's compiler output (NOT assembled from Apple bitcode): s3f_vtx_prims of Henge RefTest s3_fbf.metal as printed by the macOS CI job (run 49087856189, text AIR
; of ll/s3_fbf.macos.ll). Instruction sequence copied unchanged; only the LLVM-18 spelling differs (opaque `ptr addrspace(2)`, no attribute groups / tbaa / alias-scope metadata). Unlike the
; older hand-written s3f_vtx_prims.ll the vertex_output node of the uint member carries NO "air.flat" (Apple puts air.flat on the FRAGMENT input only), exactly as in the log.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define <{ <4 x float>, i32 }> @s3f_vtx_prims(i32 %0, ptr addrspace(2) nocapture readonly align 4 dereferenceable(4) "air-buffer-no-alias" %1) {
  %3 = urem i32 %0, 3
  %4 = icmp eq i32 %3, 1
  %5 = select i1 %4, float 3.000000e+00, float -1.000000e+00
  %6 = icmp eq i32 %3, 2
  %7 = select i1 %6, float 3.000000e+00, float -1.000000e+00
  %8 = insertelement <4 x float> <float poison, float poison, float 0.000000e+00, float 1.000000e+00>, float %5, i64 0
  %9 = insertelement <4 x float> %8, float %7, i64 1
  %10 = load i32, ptr addrspace(2) %1, align 4
  %11 = udiv i32 %0, 3
  %12 = add nuw nsw i32 %11, 1
  %13 = add i32 %12, %10
  %14 = insertvalue <{ <4 x float>, i32 }> undef, <4 x float> %9, 0
  %15 = insertvalue <{ <4 x float>, i32 }> %14, i32 %13, 1
  ret <{ <4 x float>, i32 }> %15
}
!llvm.module.flags = !{!0}
!air.version = !{!42}
!air.language_version = !{!43}
!air.vertex = !{!9}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{ptr @s3f_vtx_prims, !10, !13}
!10 = !{!11, !12}
!11 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!12 = !{!"air.vertex_output", !"generated(3tagj)", !"air.arg_type_name", !"uint", !"air.arg_name", !"tag"}
!13 = !{!14, !15}
!14 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
!15 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 4, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"base"}
!42 = !{i32 2, i32 9, i32 0}
!43 = !{!"Metal", i32 3, i32 0, i32 0}
