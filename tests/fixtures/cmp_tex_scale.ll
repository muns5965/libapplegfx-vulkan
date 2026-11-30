; HAND-WRITTEN AIR (not Apple output; assembled with llvm-as, see gen-cmp-tex-fixtures.sh): a Metal compute kernel with a sampled texture, a runtime sampler, a write-only texture and a buffer:
;   kernel void cmp_tex_scale(texture2d<float, access::sample> src [[texture(0)]], texture2d<float, access::write> dst [[texture(1)]], sampler s [[sampler(0)]],
;                             device const float *scale [[buffer(0)]], uint2 gid [[thread_position_in_grid]])
;   { float2 uv = (float2(gid) + 0.5) * (1.0 / 8.0); float4 c = src.sample(s, uv, level(0)); dst.write(c * scale[0] + float4(0, 0, 0, 0), gid); }
; executed by tests/arm64-compute-tex-unit.c through the compute segment executor (8x8 images)
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64_v28-apple-macosx26.0.0"

define void @cmp_tex_scale(ptr addrspace(1) %src, ptr addrspace(1) %dst, ptr addrspace(2) %smp, ptr addrspace(1) %scale, <2 x i32> %gid) {
entry:
  %gx = extractelement <2 x i32> %gid, i64 0
  %gy = extractelement <2 x i32> %gid, i64 1
  %fx = uitofp i32 %gx to float
  %fy = uitofp i32 %gy to float
  %cx = fadd float %fx, 5.000000e-01
  %cy = fadd float %fy, 5.000000e-01
  %u = fmul float %cx, 1.250000e-01
  %v = fmul float %cy, 1.250000e-01
  %uv0 = insertelement <2 x float> zeroinitializer, float %u, i64 0
  %uv = insertelement <2 x float> %uv0, float %v, i64 1
  %r = call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %src, ptr addrspace(2) %smp, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 true, float 0.000000e+00, float 0.000000e+00, i32 0)
  %c = extractvalue { <4 x float>, i8 } %r, 0
  %sp = getelementptr float, ptr addrspace(1) %scale, i64 0
  %s = load float, ptr addrspace(1) %sp, align 4
  %s0 = insertelement <4 x float> zeroinitializer, float %s, i64 0
  %s1 = insertelement <4 x float> %s0, float %s, i64 1
  %s2 = insertelement <4 x float> %s1, float %s, i64 2
  %s3 = insertelement <4 x float> %s2, float %s, i64 3
  %o = fmul <4 x float> %c, %s3
  call void @air.write_texture_2d.v4f32(ptr addrspace(1) %dst, <2 x i32> %gid, <4 x float> %o, i32 0)
  ret void
}

declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) nocapture readonly, ptr addrspace(2) nocapture readonly, <2 x float>, i1, <2 x i32>, i1, float, float, i32)
declare void @air.write_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, <4 x float>, i32)

!llvm.module.flags = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}
!air.kernel = !{!15}

!0 = !{i32 1, !"wchar_size", i32 4}
!10 = !{i32 2, i32 8, i32 0}
!11 = !{!"Metal", i32 4, i32 0, i32 0}
!15 = !{ptr @cmp_tex_scale, !16, !18}
!16 = !{}
!18 = !{!19, !20, !21, !22, !23}
!19 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"src"}
!20 = !{i32 1, !"air.texture", !"air.location_index", i32 1, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<float, write>", !"air.arg_name", !"dst"}
!21 = !{i32 2, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!22 = !{i32 3, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_only", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"scale"}
!23 = !{i32 4, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
