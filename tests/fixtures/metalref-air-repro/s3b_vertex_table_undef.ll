; HAND-WRITTEN (not Apple output), scratch reproduction written while triaging tier-R run 49082906960 (docs/air-real-apple-first-run-triage-2026-12.md). Node shapes INFERRED [I].
; DEFECT: corner index loaded from a constant [6 x i32] global (addrspace 2). The translator binds the load to OpUndef (valid SPIR-V, undef_used+1, reach_store>0); lavapipe then draws nothing: 34/36 rgba8 differ. NOT the exact image of the real run (which is shifted one row), same class.
; scratch repro: hand-written analogue of s3b_vertex (Henge s3_blend.metal.txt); node shapes INFERRED
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
@tbl = internal addrspace(2) constant [6 x i32] [i32 0, i32 1, i32 2, i32 1, i32 3, i32 2], align 4
declare float @llvm.fmuladd.f32(float, float, float)
define <{ <4 x float>, <4 x float> }> @s3b_vertex(i32 %0, ptr addrspace(2) nocapture readonly "air-buffer-no-alias" %1, ptr addrspace(2) nocapture readonly "air-buffer-no-alias" %2) {
entry:
  %q = udiv i32 %0, 6
  %k = urem i32 %0, 6
  %e1 = icmp eq i32 %k, 1
  %kz = zext i32 %k to i64
  %tp = getelementptr inbounds [6 x i32], ptr addrspace(2) @tbl, i64 0, i64 %kz
  %idx = load i32, ptr addrspace(2) %tp, align 4
  %cxi = and i32 %idx, 1
  %cyi = lshr i32 %idx, 1
  %cx = uitofp i32 %cxi to float
  %cy = uitofp i32 %cyi to float
  %n = load i32, ptr addrspace(2) %2, align 4
  %qm = urem i32 %q, %n
  %qd = udiv i32 %q, %n
  %qmf = uitofp i32 %qm to float
  %qdf = uitofp i32 %qd to float
  %px = fadd float %qmf, %cx
  %py = fadd float %qdf, %cy
  %nf = uitofp i32 %n to float
  %pxn = fdiv float %px, %nf
  %pyn = fdiv float %py, %nf
  %x = call float @llvm.fmuladd.f32(float %pxn, float 2.0, float -1.0)
  %pyn2 = fmul float %pyn, 2.0
  %y = fsub float 1.0, %pyn2
  %qe = zext i32 %q to i64
  %cp = getelementptr inbounds <4 x float>, ptr addrspace(2) %1, i64 %qe
  %col = load <4 x float>, ptr addrspace(2) %cp, align 16
  %p0 = insertelement <4 x float> <float poison, float poison, float 0.0, float 1.0>, float %x, i64 0
  %p1 = insertelement <4 x float> %p0, float %y, i64 1
  %r0 = insertvalue <{ <4 x float>, <4 x float> }> undef, <4 x float> %p1, 0
  %r1 = insertvalue <{ <4 x float>, <4 x float> }> %r0, <4 x float> %col, 1
  ret <{ <4 x float>, <4 x float> }> %r1
}
!llvm.module.flags = !{!0}
!air.version = !{!9}
!air.language_version = !{!11}
!air.vertex = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{i32 2, i32 7, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!15 = !{ptr @s3b_vertex, !16, !19}
!16 = !{!17, !18}
!17 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!18 = !{!"air.vertex_output", !"generated(3colDv4_f)", !"air.flat", !"air.arg_type_name", !"float4", !"air.arg_name", !"col"}
!19 = !{!20, !21, !22}
!20 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"vid"}
!21 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"colors"}
!22 = !{i32 2, !"air.buffer", !"air.buffer_size", i32 4, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"n"}
