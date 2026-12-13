; HAND-WRITTEN AIR (NOT Apple output; llvm-as). Fragment function that does tex.read(uint2(position.xy)) -- macos operand layout of air.read_texture_2d -- and returns the texel; executed on lavapipe by
; tests/air2spv-texture-sample-lavapipe.c (8x8 target, 8x8 texture level 0 holds texel (x,y) = (20+25x, 20+25y, 40, 255)). The sampler argument is declared (binding layout of the harness) but not used by the read.
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v28-apple-macosx26.0.0"
define <4 x float> @ReadTex(<4 x float> %0, ptr addrspace(1) %1, ptr addrspace(2) %2) {
entry:
  %px = extractelement <4 x float> %0, i64 0
  %py = extractelement <4 x float> %0, i64 1
  %ix = fptoui float %px to i32
  %iy = fptoui float %py to i32
  %xy0 = insertelement <2 x i32> zeroinitializer, i32 %ix, i64 0
  %xy = insertelement <2 x i32> %xy0, i32 %iy, i64 1
  %smp = call ptr addrspace(2) @air.get_read_sampler()
  %r = call { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) %1, ptr addrspace(2) %smp, <2 x i32> %xy, <2 x i32> zeroinitializer, i32 0, i32 0)
  %c = extractvalue { <4 x float>, i8 } %r, 0
  ret <4 x float> %c
}
declare ptr addrspace(2) @air.get_read_sampler()
declare { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x i32>, <2 x i32>, i32, i32)
!llvm.module.flags = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}
!air.fragment = !{!15}
!0 = !{i32 1, !"wchar_size", i32 4}
!10 = !{i32 2, i32 8, i32 0}
!11 = !{!"Metal", i32 4, i32 0, i32 0}
!15 = !{ptr @ReadTex, !16, !18}
!16 = !{!17}
!17 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!18 = !{!19, !21, !22}
!19 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!21 = !{i32 1, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.read", !"air.arg_type_name", !"texture2d<float, read>", !"air.arg_name", !"tex"}
!22 = !{i32 2, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
