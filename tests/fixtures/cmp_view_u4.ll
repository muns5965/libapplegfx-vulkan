; HAND-WRITTEN AIR (not Apple output; assembled with llvm-as, see gen-cmp-tex-fixtures.sh): a Metal compute kernel that stores a uint4 into a texture2d<uint, write> at every texel whose parity (x + y) & 1 equals a buffer word:
;   kernel void cmp_view_u4(texture2d<uint, access::write> dst [[texture(0)]], device const uint *mode [[buffer(0)]], uint2 gid [[thread_position_in_grid]])
;   { uint m = mode[0]; if (((gid.x + gid.y) & 1u) != m) return;
;     uint c0 = gid.x + gid.y * 1000u + 1u; uint c1 = c0 * 16777619u; uint c2 = ~c1; uint c3 = ((gid.y << 24) | (gid.x << 8) | 0xABu) ^ (m * 0x0F0F0F0Fu);
;     dst.write(uint4(c0, c1, c2, c3), gid); }
; executed by tests/arm64-compute-mapped-view-rgba32uint-unit.c over an RGBA32Uint (mtl_format 123) view of a BGRA8 surface
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v28-apple-macosx26.0.0"

define void @cmp_view_u4(ptr addrspace(1) %dst, ptr addrspace(1) %mode, <2 x i32> %gid) {
entry:
  %x = extractelement <2 x i32> %gid, i64 0
  %y = extractelement <2 x i32> %gid, i64 1
  %mp = getelementptr i32, ptr addrspace(1) %mode, i64 0
  %m = load i32, ptr addrspace(1) %mp, align 4
  %s = add i32 %x, %y
  %b = and i32 %s, 1
  %ok = icmp eq i32 %b, %m
  br i1 %ok, label %w, label %e
w:
  %y1k = mul i32 %y, 1000
  %c0a = add i32 %x, %y1k
  %c0 = add i32 %c0a, 1
  %c1 = mul i32 %c0, 16777619
  %c2 = xor i32 %c1, -1
  %ys = shl i32 %y, 24
  %xs = shl i32 %x, 8
  %c3a = or i32 %ys, %xs
  %c3b = or i32 %c3a, 171
  %mm = mul i32 %m, 252645135
  %c3 = xor i32 %c3b, %mm
  %v0 = insertelement <4 x i32> zeroinitializer, i32 %c0, i64 0
  %v1 = insertelement <4 x i32> %v0, i32 %c1, i64 1
  %v2 = insertelement <4 x i32> %v1, i32 %c2, i64 2
  %v3 = insertelement <4 x i32> %v2, i32 %c3, i64 3
  call void @air.write_texture_2d.u.v4i32(ptr addrspace(1) %dst, <2 x i32> %gid, <4 x i32> %v3, i32 0)
  br label %e
e:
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
!15 = !{ptr @cmp_view_u4, !16, !18}
!16 = !{}
!18 = !{!19, !22, !23}
!19 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<uint, write>", !"air.arg_name", !"dst"}
!22 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_only", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"mode"}
!23 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
