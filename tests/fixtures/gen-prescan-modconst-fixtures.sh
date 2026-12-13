#!/bin/sh
# Regenerates prescan_modconst_gep.air.bc from the HAND-WRITTEN .ll (llvm-as; NOT Apple output). Needs llvm-as.
set -eu
cd "$(dirname "$0")"
llvm-as prescan_modconst_gep.ll -o prescan_modconst_gep.air.bc
