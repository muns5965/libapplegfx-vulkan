#!/bin/sh
# Host-LLVM oracle for the matrix fixtures: compiles matrix_<family>.ll (the SAME LLVM IR the translator reads) with clang for the host CPU, runs the kernel for tid 0..63 and prints
# one line "<stem> <64 hex words>" in the format of matrix_golden.txt (scratch buffer c initialised as in tests/air2spv-matrix-lavapipe.c).
# Usage: gen-matrix-golden.sh matrix_llvm_atomic [more stems...]   (run from tests/fixtures; needs clang)
set -e
d=$(dirname "$0"); tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
for stem in "$@"; do
  clang -O1 -c -x ir -Wno-override-module -target x86_64-linux-gnu "$d/$stem.ll" -o "$tmp/k.o"
  clang -O0 -DKERN="$stem" "$d/matrix_golden_host.c" "$tmp/k.o" -o "$tmp/run"
  printf '%s ' "$stem"; "$tmp/run"
done
