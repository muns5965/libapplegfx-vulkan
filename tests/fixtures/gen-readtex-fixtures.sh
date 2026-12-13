#!/bin/sh
# Regenerates tests/fixtures/metalref-air-repro/readtex_*.air.bc (HAND-WRITTEN AIR, llvm-as-18, NOT Apple output) used by tests/air2spv-readtex-layout-unit.c and
# tests/air2spv-texture-sample-lavapipe.c. Both operand layouts of air.read_texture_2d: iOS style (tex, coord, lod, flags) and macOS style (tex, sampler, coord, offset, lod, flags).
set -eu
cd "$(dirname "$0")/metalref-air-repro"
for f in readtex_*.ll; do llvm-as-18 "$f" -o "${f%.ll}.air.bc"; done
