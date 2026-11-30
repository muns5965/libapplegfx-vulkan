#!/bin/sh
# Regenerates tests/fixtures/cmp_tex_scale.air.bc (HAND-WRITTEN AIR compute kernel with texture + sampler + write texture + buffer, not Apple output) with llvm-as.
set -eu
cd "$(dirname "$0")"
llvm-as cmp_tex_scale.ll -o cmp_tex_scale.air.bc
