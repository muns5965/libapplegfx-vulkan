#!/bin/sh
# Regenerates switch_phi_select_const_kernel.air.bc from the HAND-WRITTEN .ll (llvm-as; NOT Apple output). Needs llvm-as.
set -eu
cd "$(dirname "$0")"
llvm-as switch_phi_select_const_kernel.ll -o switch_phi_select_const_kernel.air.bc
