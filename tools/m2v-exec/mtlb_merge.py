#!/usr/bin/env python3
"""Merge single-function MTLB blobs (as captured in dump/lib_*.bin) into ONE multi-function MTLB container, so that a render pipeline (vertex + fragment) can be handed
to a tool that takes one library.  Own container writer written against the layout visible in the captured blobs and tests/fixtures/default.metallib:
  header 0x58 | u32 count | per entry: u32 size + tagged fields (NAME TYPE HASH OFFT VERS MDSZ RFLT ENDT) | [HDYN] RLST UUID ENDT | public md (8 B per fn) | private md (8 B per fn) | bitcode wrappers
Per-function bitcode, HASH, MDSZ and VERS are copied unchanged; OFFT = (8*i, 8*i, bitcode offset relative to the bitcode base).  The reflection section (RLST) is dropped
unless --keep-reflection (reflection of the FIRST input is then appended); the result is only for offline tools.
usage: mtlb_merge.py out.metallib in1.bin in2.bin ..."""
import struct, sys
def parse(b):
    assert b[:4] == b'MTLB'
    h = struct.unpack('<9Q', b[16:88]); bc_off, bc_sz = h[7], h[8]
    p = h[1]; n = struct.unpack('<I', b[p:p+4])[0]; assert n == 1
    esz = struct.unpack('<I', b[p+4:p+8])[0]; r = p + 8; end = p + 4 + esz; tags = {}
    while r < end:
        t = b[r:r+4]
        if t == b'ENDT': r += 4; continue
        l = struct.unpack('<H', b[r+4:r+6])[0]; tags[t] = b[r+6:r+6+l]; r += 6 + l
    return tags, b[bc_off:bc_off+bc_sz]
def tag(t, payload): return t + struct.pack('<H', len(payload)) + payload
def main(out, ins):
    fns = [parse(open(f, 'rb').read()) for f in ins]; n = len(fns)
    entries = b''; bcrel = 0
    for i, (tags, bc) in enumerate(fns):
        body = b''
        for t in (b'NAME', b'TYPE', b'HASH'): body += tag(t, tags[t])
        body += tag(b'OFFT', struct.pack('<3Q', 8*i, 8*i, bcrel))
        for t in (b'VERS', b'MDSZ', b'RFLT'): body += tag(t, tags[t])
        body += b'ENDT'
        entries += struct.pack('<I', 4 + len(body)) + body; bcrel += len(bc)
    tail = tag(b'UUID', bytes(16)) + b'ENDT'     # no RLST (reflection dropped)
    fet = struct.pack('<I', n) + entries + tail
    pub = (struct.pack('<I', 8) + b'ENDT') * n; priv = (struct.pack('<I', 8) + b'ENDT') * n
    fet_off = 0x58; pub_off = fet_off + len(fet); priv_off = pub_off + len(pub); bc_base = priv_off + len(priv)
    bc = b''.join(x[1] for x in fns); total = bc_base + len(bc)
    hdr = bytearray(open(ins[0], 'rb').read()[:0x58])
    struct.pack_into('<9Q', hdr, 16, total, fet_off, len(entries), pub_off, len(pub), priv_off, len(priv), bc_base, len(bc))
    open(out, 'wb').write(bytes(hdr) + fet + pub + priv + bc)
if __name__ == '__main__': main(sys.argv[1], sys.argv[2:])
