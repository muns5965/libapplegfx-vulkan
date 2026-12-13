#!/usr/bin/env python3
"""Packs the hand-transcribed *_apple.air.bc fixtures into minimal MTLB containers so the tier-R harness (tests/metal-ref-airref.h, LAGFX_AIRREF_DIR) can run them LOCALLY:
   s3_fbf.macos.metallib and s3_fbf_primid.macos.metallib (the s3f_* functions of Henge RefTest s3_fbf.metal). NOT Apple output: the instruction sequences are transcribed from the CI
   text AIR (s3f_step_pid: inferred). Layout = make_metallib of tests/metal-ref-airpath-lavapipe.c (absolute OFFT).  Usage: mk-airref-dir.py <outdir>"""
import struct, sys, os
here = os.path.dirname(os.path.abspath(__file__))
FNS = [("s3f_vtx_prims", 0), ("s3f_vtx_inst", 0), ("s3f_init", 1), ("s3f_step", 1), ("s3f_init2", 1), ("s3f_step_mrt", 1)]
def pack(fns):
    hdr = 0x60; fet = hdr; ents = []; blobs = []
    for name, ty in fns:
        bc = open(os.path.join(here, name + "_apple.air.bc"), "rb").read(); blobs.append(bc)
        nm = name.encode() + b"\0"
        body = b"NAME" + struct.pack("<H", len(nm)) + nm + b"TYPE" + struct.pack("<H", 1) + bytes([ty]) + b"OFFT" + struct.pack("<H", 8) + b"\0" * 8 + b"MDSZ" + struct.pack("<H", 8) + struct.pack("<Q", len(bc)) + b"ENDT"
        ents.append(bytearray(struct.pack("<I", 4 + len(body)) + body))
    pos = (fet + 4 + sum(len(e) for e in ents) + 15) & ~15; offs = []
    for bc in blobs: offs.append(pos); pos = (pos + len(bc) + 15) & ~15
    total = offs[-1] + len(blobs[-1]); out = bytearray(total)
    out[0:4] = b"MTLB"; out[0x18:0x20] = struct.pack("<Q", fet); out[0x48:0x50] = struct.pack("<Q", 0); out[fet:fet + 4] = struct.pack("<I", len(fns))
    p = fet + 4
    for e, off in zip(ents, offs):
        i = e.index(b"OFFT"); e[i + 6:i + 14] = struct.pack("<Q", off); out[p:p + len(e)] = e; p += len(e)
    for bc, off in zip(blobs, offs): out[off:off + len(bc)] = bc
    return bytes(out)
if __name__ == "__main__":
    d = sys.argv[1]; os.makedirs(d, exist_ok=True)
    open(os.path.join(d, "s3_fbf.macos.metallib"), "wb").write(pack(FNS))
    open(os.path.join(d, "s3_fbf_primid.macos.metallib"), "wb").write(pack(FNS + [("s3f_step_pid", 1)]))
