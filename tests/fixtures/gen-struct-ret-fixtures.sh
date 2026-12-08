#!/bin/sh
# Regenerates the HAND-WRITTEN AIR struct-return helper fixtures (struct_ret_*.ll -> .air.bc, NOT Apple output) used by tests/air2spv-struct-ret-lavapipe.c and air2spv-struct-ret-unit.c.
set -eu
cd "$(dirname "$0")"
for f in struct_ret_named struct_ret_anon struct_ret_chain struct_ret_unsup_ptr struct_ret_unsup_nested struct_ret_vertex; do llvm-as $f.ll -o $f.air.bc; done
# struct-array buffer parameter: llvm-as writes opaque pointers, the translator needs the TYPED pointee (addrspace(1) -> %struct.E, type id 13 in the type table; see air_gep_int_typedptr.py --list)
llvm-as struct_ret_arrayidx.ll -o /tmp/struct_ret_arrayidx.$$.bc
python3 -I air_gep_int_typedptr.py /tmp/struct_ret_arrayidx.$$.bc struct_ret_arrayidx.air.bc 1=13
rm -f /tmp/struct_ret_arrayidx.$$.bc
