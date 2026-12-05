#!/bin/sh
# Regenerates tests/fixtures/air_gep_int_*.air.bc from the .ll files (HAND-WRITTEN IR, llvm-as-18). The three struct-buffer fixtures (const / dyn / nest) are then rewritten to
# TYPED pointers (`%S addrspace(2)*` as Apple's AIR has them; llvm 18 only writes opaque pointers) with air_gep_int_typedptr.py: argument 0 (addrspace 2) -> the struct,
# addrspace 1 -> the pointee named below. Type ids are the type-table indices (python3 air_gep_int_typedptr.py x.bc /dev/null --list).
set -e
cd "$(dirname "$0")"
T=$(mktemp -d)
for f in air_gep_int_shuf_buf air_gep_int_shuf_tex_u air_gep_int_shuf_tex_s; do llvm-as-18 $f.ll -o $f.air.bc; done
llvm-as-18 air_gep_int_const.ll -o $T/c.bc && python3 -I air_gep_int_typedptr.py $T/c.bc air_gep_int_const.air.bc 2=12 1=7    # addrspace 2 -> %S, addrspace 1 -> i32
llvm-as-18 air_gep_int_dyn.ll   -o $T/d.bc && python3 -I air_gep_int_typedptr.py $T/d.bc air_gep_int_dyn.air.bc   2=12 1=12   # both -> %S
llvm-as-18 air_gep_int_nest.ll  -o $T/n.bc && python3 -I air_gep_int_typedptr.py $T/n.bc air_gep_int_nest.air.bc  2=14 1=6    # addrspace 2 -> %T, addrspace 1 -> i32
rm -rf $T
