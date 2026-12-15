; HAND-WRITTEN AIR (not Apple output): a compute kernel with TWO texture2d<uint, write> arguments, writes uint4(1, 2, 3, 4) to both at gid (used to bind two descriptions of one surface in ONE dispatch):
;   kernel void cmp_view_u4x2(texture2d<uint, access::write> a [[texture(0)]], texture2d<uint, access::write> b [[texture(1)]], uint2 gid [[thread_position_in_grid]])
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v28-apple-macosx26.0.0"

define void @cmp_view_u4x2(ptr addrspace(1) %a, ptr addrspace(1) %b, <2 x i32> %gid) {
entry:
  call void @air.write_texture_2d.u.v4i32(ptr addrspace(1) %a, <2 x i32> %gid, <4 x i32> <i32 1, i32 2, i32 3, i32 4>, i32 0)
  call void @air.write_texture_2d.u.v4i32(ptr addrspace(1) %b, <2 x i32> %gid, <4 x i32> <i32 1, i32 2, i32 3, i32 4>, i32 0)
  ret void
}

declare void @air.write_texture_2d.u.v4i32(ptr addrspace(1), <2 x i32>, <4 x i32>, i32)

!llvm.module.flags = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}
!air.kernel = !{!15}

!0 = !{i32 1, !"wchar_size", i32 4}
!10 = !{i32 2, i32 8, i32 0}
!11 = !{!"Metal", i32 4, i32 0, i32 0}
!15 = !{ptr @cmp_view_u4x2, !16, !18}
!16 = !{}
!18 = !{!19, !20, !23}
!19 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<uint, write>", !"air.arg_name", !"a"}
!20 = !{i32 1, !"air.texture", !"air.location_index", i32 1, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<uint, write>", !"air.arg_name", !"b"}
!23 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
