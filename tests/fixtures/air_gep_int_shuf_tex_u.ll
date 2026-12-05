; HAND-WRITTEN IR (not Apple output). Compute kernel: texel = <4 x i32> assembled lane by lane from in[(y*8+x)*4 + 0..3] then shufflevector <2,0,3,1> (channel reorder) and a
; two-source select with a constant vector, written with air.write_texture_2d.u.v4i32 to a texture2d<uint, write> (8x8). gid = uint2 thread_position_in_grid.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
define void @k(ptr addrspace(1) %in, ptr addrspace(1) %img, <2 x i32> %gid) {
entry:
  %x = extractelement <2 x i32> %gid, i32 0
  %y = extractelement <2 x i32> %gid, i32 1
  %yy = mul i32 %y, 8
  %lin = add i32 %yy, %x
  %lb = mul i32 %lin, 4
  %lb64 = zext i32 %lb to i64
  %i0 = add i64 %lb64, 0
  %p0 = getelementptr i32, ptr addrspace(1) %in, i64 %i0
  %c0 = load i32, ptr addrspace(1) %p0
  %i1 = add i64 %lb64, 1
  %p1 = getelementptr i32, ptr addrspace(1) %in, i64 %i1
  %c1 = load i32, ptr addrspace(1) %p1
  %i2 = add i64 %lb64, 2
  %p2 = getelementptr i32, ptr addrspace(1) %in, i64 %i2
  %c2 = load i32, ptr addrspace(1) %p2
  %i3 = add i64 %lb64, 3
  %p3 = getelementptr i32, ptr addrspace(1) %in, i64 %i3
  %c3 = load i32, ptr addrspace(1) %p3
  %v0 = insertelement <4 x i32> undef, i32 %c0, i32 0
  %v1 = insertelement <4 x i32> %v0, i32 %c1, i32 1
  %v2 = insertelement <4 x i32> %v1, i32 %c2, i32 2
  %v = insertelement <4 x i32> %v2, i32 %c3, i32 3
  %r = shufflevector <4 x i32> %v, <4 x i32> undef, <4 x i32> <i32 2, i32 0, i32 3, i32 1>
  %odd = and i32 %lin, 1
  %isodd = icmp ne i32 %odd, 0
  br i1 %isodd, label %A, label %B
A:
  call void @air.write_texture_2d.u.v4i32(ptr addrspace(1) %img, <2 x i32> %gid, <4 x i32> %r, i32 0)
  br label %E
B:
  %s = shufflevector <4 x i32> %v, <4 x i32> <i32 -2, i32 -3, i32 -4, i32 -5>, <4 x i32> <i32 0, i32 5, i32 2, i32 7>
  call void @air.write_texture_2d.u.v4i32(ptr addrspace(1) %img, <2 x i32> %gid, <4 x i32> %s, i32 0)
  br label %E
E:
  ret void
}
declare void @air.write_texture_2d.u.v4i32(ptr addrspace(1), <2 x i32>, <4 x i32>, i32)
!llvm.module.flags = !{!0}
!air.version = !{!1}
!air.language_version = !{!2}
!0 = !{i32 1, !"wchar_size", i32 4}
!1 = !{i32 2, i32 7, i32 0}
!2 = !{!"Metal", i32 3, i32 2, i32 0}
!3 = !{}
!air.kernel = !{!20}
!20 = !{ptr @k, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"in"}
!11 = !{i32 1, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<uint, access::write>", !"air.arg_name", !"img"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
!19 = !{!10, !11, !12}
