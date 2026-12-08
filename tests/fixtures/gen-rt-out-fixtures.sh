#!/bin/sh
# Regenerates the HAND-WRITTEN fragment fixtures of tests/air2spv-fragment-output-rt-index-lavapipe.c, NOT Apple output. A zero-argument fragment returning float4 (1,0,0,1)
# whose output node is `!{!"air.render_target", i32 N, i32 0, ...}` (Metal `[[color(N)]]`; the captured S26 function TimgA2S1Xhfcu_IsrcM0 has N = 1, name "color1").
#   rt_out0_fragment.air.bc  N = 0 (control)      rt_out1_fragment.air.bc  N = 1
# Usage: tests/fixtures/gen-rt-out-fixtures.sh   (needs llvm-as; the .ll and .air.bc files are committed)
set -eu
cd "$(dirname "$0")"
for n in 0 1; do
  cat > rt_out${n}_fragment.ll <<EOF
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"

define <4 x float> @RtOut${n}Fragment() {
entry:
  ret <4 x float> <float 1.0, float 0.0, float 0.0, float 1.0>
}

!llvm.module.flags = !{!0, !1, !2, !3, !4, !5, !6, !7, !8}
!air.version = !{!9}
!llvm.ident = !{!10}
!air.language_version = !{!11}
!air.compile_options = !{!12, !13, !14}
!air.fragment = !{!15}

!0 = !{i32 7, !"air.max_device_buffers", i32 31}
!1 = !{i32 7, !"air.max_constant_buffers", i32 31}
!2 = !{i32 7, !"air.max_threadgroup_buffers", i32 31}
!3 = !{i32 7, !"air.max_textures", i32 128}
!4 = !{i32 7, !"air.max_read_write_textures", i32 8}
!5 = !{i32 7, !"air.max_samplers", i32 16}
!6 = !{i32 2, !"SDK Version", [2 x i32] [i32 15, i32 6]}
!7 = !{i32 1, !"wchar_size", i32 4}
!8 = !{i32 7, !"frame-pointer", i32 2}
!9 = !{i32 2, i32 7, i32 0}
!10 = !{!"Apple metal version 32023.622 (metalfe-32023.622)"}
!11 = !{!"Metal", i32 1, i32 2, i32 0}
!12 = !{!"air.compile.denorms_disable"}
!13 = !{!"air.compile.fast_math_enable"}
!14 = !{!"air.compile.framebuffer_fetch_enable"}
!15 = !{ptr @RtOut${n}Fragment, !16, !18}
!16 = !{!17}
!17 = !{!"air.render_target", i32 ${n}, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color${n}"}
!18 = !{}
EOF
  llvm-as rt_out${n}_fragment.ll -o rt_out${n}_fragment.air.bc
done
