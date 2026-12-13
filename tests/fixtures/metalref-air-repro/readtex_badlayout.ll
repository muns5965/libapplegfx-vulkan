; HAND-WRITTEN (NOT Apple output): NEGATIVE control. air.read_texture_2d with an UNRECOGNISED operand layout (arg 1 is a float vector: neither a sampler pointer nor an integer coordinate). The translator must refuse the module, never emit OpImageFetch with an undef coordinate.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v28-apple-macosx26.3.0"
define void @blit_bad(ptr addrspace(1) %0, ptr addrspace(1) %1, ptr addrspace(1) %2, <2 x i32> %3) {
  %rd = call { <4 x half>, i8 } @air.read_texture_2d.v4f16(ptr addrspace(1) %0, <2 x float> zeroinitializer, <2 x i32> %3, i32 0, i32 1)
  %c = extractvalue { <4 x half>, i8 } %rd, 0
  %c3 = insertelement <4 x half> %c, half 0xH0000, i64 3
  call void @air.write_texture_2d.v4f16(ptr addrspace(1) %1, <2 x i32> %3, <4 x half> %c3, i32 0, i32 2)
  %sh = shufflevector <4 x half> %c, <4 x half> undef, <4 x i32> <i32 3, i32 3, i32 3, i32 3>
  call void @air.write_texture_2d.v4f16(ptr addrspace(1) %2, <2 x i32> %3, <4 x half> %sh, i32 0, i32 2)
  ret void
}
declare void @air.write_texture_2d.v4f16(ptr addrspace(1), <2 x i32>, <4 x half>, i32, i32)
declare { <4 x half>, i8 } @air.read_texture_2d.v4f16(ptr addrspace(1), <2 x float>, <2 x i32>, i32, i32)
!llvm.module.flags = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}
!air.kernel = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!10 = !{i32 2, i32 8, i32 0}
!11 = !{!"Metal", i32 4, i32 0, i32 0}
!16 = !{}
!15 = !{ptr @blit_bad, !16, !17}
!17 = !{!18, !19, !20, !21}
!18 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.read", !"air.arg_type_name", !"texture2d<half, read>", !"air.arg_name", !"src"}
!19 = !{i32 1, !"air.texture", !"air.location_index", i32 1, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<half, write>", !"air.arg_name", !"dstA"}
!20 = !{i32 2, !"air.texture", !"air.location_index", i32 2, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<half, write>", !"air.arg_name", !"dstB"}
!21 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"index"}
