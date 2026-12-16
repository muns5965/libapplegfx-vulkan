; HAND-WRITTEN (NOT Apple output): integer texture read, macOS-SDK layout (tex, sampler, coord, offset, lod, flags), `texture2d<uint, read>`, result { <4 x i32>, i8 } of air.read_texture_2d.u.v4i32 (the
; call shape of the real VTMTS kernel c77834ba... of the S26 capture). The SPIR-V image must be a uint-sampled image and the fetch result a 4 x uint vector (tests/air2spv-readtex-layout-unit.c).
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v29-apple-macosx27.0.0"
define void @rdint_kernel(ptr addrspace(1) %0, ptr addrspace(2) %1, ptr addrspace(1) %2, i32 %3) {
  %5 = zext i32 %3 to i64
  %6 = getelementptr inbounds <2 x i32>, ptr addrspace(2) %1, i64 %5
  %7 = load <2 x i32>, ptr addrspace(2) %6, align 8
  %8 = call ptr addrspace(2) @air.get_read_sampler()
  %9 = call { <4 x i32>, i8 } @air.read_texture_2d.u.v4i32(ptr addrspace(1) %0, ptr addrspace(2) %8, <2 x i32> %7, <2 x i32> zeroinitializer, i32 0, i32 0)
  %10 = extractvalue { <4 x i32>, i8 } %9, 0
  %11 = getelementptr inbounds <4 x i32>, ptr addrspace(1) %2, i64 %5
  store <4 x i32> %10, ptr addrspace(1) %11, align 16
  ret void
}
declare ptr addrspace(2) @air.get_read_sampler()
declare { <4 x i32>, i8 } @air.read_texture_2d.u.v4i32(ptr addrspace(1), ptr addrspace(2), <2 x i32>, <2 x i32>, i32, i32)
!llvm.module.flags = !{!0}
!air.version = !{!22}
!air.language_version = !{!23}
!air.kernel = !{!9}
!0 = !{i32 1, !"wchar_size", i32 4}
!9 = !{ptr @rdint_kernel, !10, !11}
!10 = !{}
!11 = !{!12, !14, !15, !17}
!12 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.read", !"air.arg_type_name", !"texture2d<uint, read>", !"air.arg_name", !"t"}
!14 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"uint2", !"air.arg_name", !"pts"}
!15 = !{i32 2, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"", !"air.arg_name", !"out"}
!17 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!22 = !{i32 2, i32 9, i32 0}
!23 = !{!"Metal", i32 3, i32 0, i32 0}
