#!/usr/bin/env python3
# Read-only helper: for every indexed 6-index quad draw (vertex stride 48) of a LAGFX_ARM64_DUMP_DATA capture, print pass, pipe, guest viewport/scissor,
# the quad x/y extent from the captured vertex buffer and the 4 interesting entries (sx, sy, tx, ty) of the 4x4 matrix bound at vs idx 2.
# Usage: python3 -I tools/capture-quads.py PASS_LO PASS_HI DUMP_DIR   (draws whose vertex buffer was not captured print "no vtx blob")
import struct, sys
D=sys.argv[3].rstrip("/")+"/"
L=open(D+"index.txt").read().splitlines()
blob={};bufs={};draws=[];binds={}
def kv(s): return dict(x.split("=",1) for x in s.split() if "=" in x)
for l in L:
    t=l.split()[0]
    if t=="cap_blob": k=kv(l); blob[int(k["id"])]=k["file"]
    elif t=="cap_buf": k=kv(l); bufs[int(k["id"])]=int(k["blob"])
    elif t=="cap_draw": draws.append(kv(l))
    elif t=="cap_bind":
        k=kv(l); binds.setdefault(int(k["draw"]),[]).append(k)
def rd(bid):
    b=bufs.get(bid,0)
    if not b: return None
    return open(D+blob[b],"rb").read()
for d in draws:
    if d["vtx_stride"]!="48" or d["indexed"]!="1" or d["count"]!="6": continue
    p=int(d["pass"]); 
    if p<int(sys.argv[1]) or p>int(sys.argv[2]): continue
    b=rd(int(d["vtx_buf"])); 
    if b is None: print(p,d["n"],"no vtx blob"); continue
    vo=int(d["vtx_off"]); 
    try: v=[struct.unpack_from('<4f',b,vo+i*48) for i in range(4)]
    except: continue
    xs=[a[0] for a in v]; ys=[a[1] for a in v]
    m=None
    for bd in binds.get(int(d["n"]),[]):
        if bd["stage"]=="vs" and bd["idx"]=="2":
            bb=rd(int(bd["buf"]))
            if bb: m=struct.unpack_from('<16f',bb,int(bd["off"]))
    print("pass",p,"draw",d["n"],"pipe",d["pipe_ref"],"vp",d["vp"],"sc",d["sc"],"quad x[%g,%g] y[%g,%g]"%(min(xs),max(xs),min(ys),max(ys)),"proj", None if m is None else [round(m[i],5) for i in (0,5,12,13)])
