; HAND-WRITTEN transcription (NOT Apple output, NOT a captured binary) of the text AIR of kernel s3s_kernel (tests/fixtures/metal-ref s3_sample.metal) printed by tier-R run 49084560897. macOS-SDK layout (tex, sampler, coord, offset, lod, flags), from s3_sample.macos lines of /tmp/air-ref-run-49084560897.log (air64_v29-apple-macosx27.0.0).
; Pointers are opaque (llvm-as 18); the original text AIR used typed pointers (%struct._texture_2d_t addrspace(1)*), alias-scope/tbaa metadata and attributes are dropped.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.0.0"
define void @s3s_kernel(ptr addrspace(1) %0, ptr addrspace(2) %1, ptr addrspace(2) %2, ptr addrspace(1) %3, ptr addrspace(2) %4, i32 %5) {
  %7 = load <2 x i32>, ptr addrspace(2) %4, align 8
  %8 = extractelement <2 x i32> %7, i64 1
  %9 = icmp ugt i32 %8, %5
  br i1 %9, label %10, label %26
10:
  %11 = extractelement <2 x i32> %7, i64 0
  %12 = icmp eq i32 %11, 0
  %13 = zext i32 %5 to i64
  %14 = getelementptr inbounds <2 x float>, ptr addrspace(2) %2, i64 %13
  %15 = load <2 x float>, ptr addrspace(2) %14, align 8
  br i1 %12, label %16, label %20
16:
  %17 = call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %0, ptr addrspace(2) %1, <2 x float> %15, i1 true, <2 x i32> zeroinitializer, i1 true, float 0.000000e+00, float 0.000000e+00, i32 0)
  %18 = extractvalue { <4 x float>, i8 } %17, 0
  %19 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %13
  store <4 x float> %18, ptr addrspace(1) %19, align 16
  br label %26
20:
  %21 = call <2 x i32> @air.convert.u.v2i32.f.v2f32(<2 x float> %15)
  %22 = call ptr addrspace(2) @air.get_read_sampler()
  %23 = call { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) %0, ptr addrspace(2) %22, <2 x i32> %21, <2 x i32> zeroinitializer, i32 0, i32 0)
  %24 = extractvalue { <4 x float>, i8 } %23, 0
  %25 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %13
  store <4 x float> %24, ptr addrspace(1) %25, align 16
  br label %26
26:
  ret void
}
declare <2 x i32> @air.convert.u.v2i32.f.v2f32(<2 x float>)
declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)
declare ptr addrspace(2) @air.get_read_sampler()
declare { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x i32>, <2 x i32>, i32, i32)
!llvm.module.flags = !{!0}
!air.version = !{!22}
!air.language_version = !{!23}
!air.kernel = !{!9}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{ptr @s3s_kernel, !10, !11}
!10 = !{}
!11 = !{!12, !13, !14, !15, !16, !17}
!12 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!13 = !{i32 1, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!14 = !{i32 2, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"float2", !"air.arg_name", !"pts"}
!15 = !{i32 3, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!16 = !{i32 4, !"air.buffer", !"air.buffer_size", i32 8, !"air.location_index", i32 2, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"uint2", !"air.arg_name", !"cfg"}
!17 = !{i32 5, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!22 = !{i32 2, i32 9, i32 0}
!23 = !{!"Metal", i32 3, i32 0, i32 0}
