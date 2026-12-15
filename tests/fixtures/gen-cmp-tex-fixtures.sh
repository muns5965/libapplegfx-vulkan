#!/bin/sh
# Regenerates tests/fixtures/cmp_tex_scale.air.bc (HAND-WRITTEN AIR compute kernel with texture + sampler + write texture + buffer, not Apple output) with llvm-as.
set -eu
cd "$(dirname "$0")"
llvm-as cmp_tex_scale.ll -o cmp_tex_scale.air.bc
# uint-storage kernels for the RGBA32Uint (mtl_format 123) view of a BGRA8 mapped surface (tests/arm64-compute-mapped-view-rgba32uint-unit.c)
llvm-as cmp_view_u4.ll -o cmp_view_u4.air.bc
llvm-as cmp_view_u4x2.ll -o cmp_view_u4x2.air.bc
