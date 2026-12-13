; HAND-TRANSCRIBED from Apple's compiler output (NOT assembled from Apple bitcode): s3b_vertex of Henge ios/RefTest/App/Shaders/s3_blend.metal.txt as printed by the macOS CI job (Xcode 27.1, metal 32023.921, -std=metal3.0
; -fno-fast-math, air64_v29), run 49084560897 (text AIR of ll/s3_blend.macos.ll). The instruction sequence is copied unchanged, in particular the corner mapping s3_corner(vid % 6) as
; Apple emits it: urem, a `switch` whose cases 0,1,2 share ONE successor (three identical edges), a default block that holds `icmp eq 4` + `select i1, i32 3, i32 2` (two integer CONSTANT operands),
; a block that only branches, and the join block's `phi i32 [%4,%3],[%7,%5],[1,%8],[%4,%3],[%4,%3]` (duplicate incoming edges from the switch block). Only the spelling that the LLVM-18 assembler
; needs differs: opaque `ptr addrspace(N)` instead of typed pointers, no attribute groups / tbaa / alias-scope metadata. The argument metadata (air.vertex_id, air.buffer) is hand-written
; (the log does not print the !air.vertex node).
; Expected corner index per vertex id 0..5 = {0,1,2,1,3,2} (cx = c & 1, cy = c >> 1).
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.0.0"
declare float @air.convert.f.f32.u.i32(i32)
declare float @llvm.fmuladd.f32(float, float, float)
define <{ <4 x float>, <4 x float> }> @s3b_vertex(i32 %0, ptr addrspace(2) nocapture readonly "air-buffer-no-alias" %1, ptr addrspace(2) nocapture readonly align 4 dereferenceable(4) "air-buffer-no-alias" %2) {
  %4 = urem i32 %0, 6
  switch i32 %4, label %5 [
    i32 0, label %9
    i32 1, label %9
    i32 2, label %9
    i32 3, label %8
  ]

5:
  %6 = icmp eq i32 %4, 4
  %7 = select i1 %6, i32 3, i32 2
  br label %9

8:
  br label %9

9:
  %10 = phi i32 [ %4, %3 ], [ %7, %5 ], [ 1, %8 ], [ %4, %3 ], [ %4, %3 ]
  %11 = udiv i32 %0, 6
  %12 = and i32 %10, 1
  %13 = tail call float @air.convert.f.f32.u.i32(i32 %12)
  %14 = lshr i32 %10, 1
  %15 = tail call float @air.convert.f.f32.u.i32(i32 %14)
  %16 = load i32, ptr addrspace(2) %2, align 4
  %17 = urem i32 %11, %16
  %18 = tail call float @air.convert.f.f32.u.i32(i32 %17)
  %19 = fadd float %13, %18
  %20 = udiv i32 %11, %16
  %21 = tail call float @air.convert.f.f32.u.i32(i32 %20)
  %22 = fadd float %15, %21
  %23 = tail call float @air.convert.f.f32.u.i32(i32 %16)
  %24 = fdiv float %19, %23
  %25 = tail call float @llvm.fmuladd.f32(float %24, float 2.000000e+00, float -1.000000e+00)
  %26 = fneg float %22
  %27 = fdiv float %26, %23
  %28 = tail call float @llvm.fmuladd.f32(float %27, float 2.000000e+00, float 1.000000e+00)
  %29 = insertelement <4 x float> <float poison, float poison, float 0.000000e+00, float 1.000000e+00>, float %25, i64 0
  %30 = insertelement <4 x float> %29, float %28, i64 1
  %31 = zext i32 %11 to i64
  %32 = getelementptr inbounds <4 x float>, ptr addrspace(2) %1, i64 %31
  %33 = load <4 x float>, ptr addrspace(2) %32, align 16
  %34 = insertvalue <{ <4 x float>, <4 x float> }> undef, <4 x float> %30, 0
  %35 = insertvalue <{ <4 x float>, <4 x float> }> %34, <4 x float> %33, 1
  ret <{ <4 x float>, <4 x float> }> %35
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
