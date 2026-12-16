#!/usr/bin/env python3
"""Regression test of tools/ccap-int-writemap.py on SYNTHETIC captures (index.txt + ccap files) covering the defects found in review:
 1 a skipped dispatch with valid B0/B1 and the same destination must NOT turn a once-written texel into a duplicate (executed map = status=ran only), and a skipped dispatch covering other texels must show as "requested but NOT executed"
 2 a missing ccap file makes only that dispatch UNKNOWN (no crash), and the summary says PARTIAL
 3 threads=1 with a non-multiple thread count: the rounded-up threads are reported separately
 4 PGM names carry exec, task, mapping, ref, gen (two refs under one exec+mapping must not overwrite each other)
 5 cap_ccap_sum disagreeing with the parsed records is reported."""
import os, sys, struct, tempfile, io, contextlib, importlib.util, hashlib
here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("cm", os.path.join(here, "ccap-int-writemap.py")); cm = importlib.util.module_from_spec(spec); spec.loader.exec_module(cm)

def b0(ox, oy): b = bytearray(512); struct.pack_into("<II", b, 8, ox, oy); struct.pack_into("<6f", b, 32, 1, 0, 0, 1, 0, 0); return bytes(b)
def b1(e): b = bytearray(64); struct.pack_into("<4f", b, 16, *e); return bytes(b)

def make(d, disps, summary=None, drop=()):
    import shutil; shutil.rmtree(d, ignore_errors=True); os.makedirs(d)   # every scenario starts from an empty capture dir (no stale ccap files)
    lines = []; n = 0
    for i, x in enumerate(disps, 1):
        lines.append("cap_cdisp id=%d exec=%d task=1 seq=1 status=%s reason=ok kernel=main fn=VTMTSComputeFunction spv_hash=aa lib_hash=c77834bac7318899 pipe_ref=1 grid=%s tg=32,32,1 threads=%d dispatch_type=0 nbuf=4 ntex=2 nsamp=1" % (i, x.get("exec", i), x.get("status", "ran"), x["grid"], x.get("threads", 0)))
        for idx, data in ((0, b0(*x["off"])), (1, b1(x["ext"]))):
            name = "ccap_%016x.bin" % (hashlib.sha1(data + bytes([i, idx])).digest()[0] << 8 | i * 16 + idx)
            if (i, idx) not in drop: open(os.path.join(d, name), "wb").write(data)
            lines.append("cap_cbuf disp=%d binding=%d idx=%d ref=%d gen=1 off=0 length=%d writable=0 when=pre len=%d hash=00 file=%s note=ok" % (i, idx + 2, idx, idx + 3, len(data), len(data), name))
        lines.append("cap_ctex disp=%d binding=1 idx=1 ref=%d gen=%d mapping=9 mtlfmt=123 vkfmt=44 w=64 h=16 bpp=4 desc_w=16 desc_h=16 role=mview4 plane=0 note=-" % (i, x.get("ref", 22), x.get("gen", 2)))
    ran = sum(1 for x in disps if x.get("status", "ran") == "ran")
    lines.append(summary or "cap_ccap_sum seen=%d recorded=%d ran=%d skipped=%d lost_execs=0" % (len(disps), len(disps), ran, len(disps) - ran))
    open(os.path.join(d, "index.txt"), "w").write("\n".join(lines) + "\n")

def run(d, *extra):
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf): cm.main([d] + list(extra))
    return buf.getvalue()

def must(cond, msg, out):
    if not cond: print("FAIL:", msg); print(out); sys.exit(1)

with tempfile.TemporaryDirectory() as t0:
    t = os.path.join(t0, "cap")
    # 1: same exec, ran + skipped with the SAME region -> executed map once = 16, no duplicates; skipped one elsewhere -> requested-not-executed
    make(t, [{"exec": 1, "off": [0, 0], "ext": [0, 0, 3, 3], "grid": "1,1,1"}, {"exec": 1, "off": [0, 0], "ext": [0, 0, 3, 3], "grid": "1,1,1", "status": "skipped"},
             {"exec": 1, "off": [32, 8], "ext": [8, 8, 11, 11], "grid": "1,1,1", "status": "skipped"}])
    o = run(t)
    must("written once 16, written >= 2 times 0" in o, "executed map must hold the ran dispatch only (16 once, 0 twice)", o)
    must("requested but NOT executed (texels the guest asked for that no executed dispatch wrote): 16" in o, "skipped dispatch elsewhere must show as requested-but-not-executed (16)", o)
    must("workgroups requested 3 / executed 1" in o, "requested and executed workgroups must be separate", o)
    # 2: missing file
    make(t, [{"exec": 1, "off": [0, 0], "ext": [0, 0, 3, 3], "grid": "1,1,1"}, {"exec": 2, "off": [0, 0], "ext": [4, 4, 7, 7], "grid": "1,1,1"}], drop={(2, 0)})
    o = run(t)
    must("UNKNOWN: B0: file" in o and "missing" in o and "PARTIAL" in o and "usable B0/B1: 1, UNKNOWN: 1" in o, "missing ccap file: only that dispatch UNKNOWN, summary PARTIAL, no crash", o)
    # 3: non-multiple thread count (threads=1, 33 x 64 threads -> 2 x 2 groups): extent wide enough to show the rounded-up threads
    make(t, [{"exec": 1, "off": [0, 0], "ext": [0, 0, 15, 15], "grid": "9,16,1", "threads": 1}])
    o = run(t)
    must("NONUNIFORM" in o and "texels written only by the extra (rounded-up) threads:" in o, "nonuniform thread range must be reported", o)
    # 4: two refs under one exec + mapping -> two PGMs
    make(t, [{"exec": 1, "off": [0, 0], "ext": [0, 0, 3, 3], "grid": "1,1,1", "ref": 22}, {"exec": 1, "off": [0, 0], "ext": [4, 4, 7, 7], "grid": "1,1,1", "ref": 23}])
    run(t, "--pgm-prefix", os.path.join(t, "m"))
    pg = sorted(f for f in os.listdir(t) if f.endswith(".pgm"))
    must(len(pg) == 2 and all("_ref" in f and "_gen" in f and "_task" in f for f in pg), "PGM names must carry exec/task/mapping/ref/gen and not overwrite (got %s)" % pg, "")
    # 5: summary mismatch
    make(t, [{"exec": 1, "off": [0, 0], "ext": [0, 0, 3, 3], "grid": "1,1,1"}], summary="cap_ccap_sum seen=5 recorded=5 ran=5 skipped=0 lost_execs=1")
    o = run(t)
    must("MISMATCH" in o and "WARNING: lost_execs=1" in o and "RESULT: INCOMPLETE" in o and "seen=5" in o, "cap_ccap_sum disagreement (seen/recorded/ran, lost_execs) must make the RESULT incomplete", o)
    # 6: a clean capture says complete; a capture whose seen > parsed (dispatch lost before the index) says incomplete even with every parsed dispatch usable
    make(t, [{"exec": 1, "off": [0, 0], "ext": [0, 0, 3, 3], "grid": "1,1,1"}])
    o = run(t); must("RESULT: complete" in o, "clean capture must report complete", o)
    make(t, [{"exec": 1, "off": [0, 0], "ext": [0, 0, 3, 3], "grid": "1,1,1"}], summary="cap_ccap_sum seen=2 recorded=1 ran=1 skipped=0 lost_execs=0")
    o = run(t); must("RESULT: INCOMPLETE" in o and "seen=2" in o, "seen > parsed dispatches must be INCOMPLETE", o)
print("PASS: ccap-int-writemap regression (requested vs executed, missing file, nonuniform, pgm names, summary check)")
