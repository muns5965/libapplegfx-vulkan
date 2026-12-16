#!/usr/bin/env python3
"""Read a lagfx VTMTS compute capture (LAGFX_ARM64_DUMP=1 + LAGFX_ARM64_DUMP_COMPUTE=vtmts; index.txt + ccap_<hash>.bin, docs/vtmts-capture-extension.md)
and report, WITHOUT filling anything in from a hypothesis:
  1. capture completeness (cap_ccap_sum, skipped dispatches, truncated/missing buffers)
  2. per kernel (lib_hash, function, spv_hash): dispatches, workgroups, histogram of workgroups per dispatch, per-exec counts
  3. for the integer consumer (lib_hash prefix --int-lib, default c77834ba): B0/B1 values (dst offset, affine m0..m5, extents) per dispatch and, per
     (exec, destination mapping) group, the write-count map over the destination (0 / 1 / >= 2 writes), via int-kernel-write-map.py.
grid: threads=0 -> grid = workgroup counts; threads=1 -> grid = thread counts, workgroups = ceil(grid / tg) (nonuniform flagged), as lagfx_cx_threads_to_groups.
Bindings: Metal buffer index = cap_cbuf idx (idx 0 = B0, idx 1 = B1); the integer kernel reads B0 u32 offset.x @8, offset.y @12, floats m0..m5 @32, B1 floats ext @16.
A dispatch whose B0/B1 bytes are missing or truncated is listed as UNKNOWN and NOT included in any map. Four repeats of a bundle are separate execs and are never summed.
Usage: ccap-int-writemap.py <capture dir> [--int-lib HASHPREFIX] [--pgm-prefix P]"""
import sys, os, re, struct, collections, importlib.util

def load_map_tool():
    here = os.path.dirname(os.path.abspath(__file__))
    spec = importlib.util.spec_from_file_location("iwm", os.path.join(here, "int-kernel-write-map.py"))
    m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m); return m

def parse(path):
    recs = collections.defaultdict(list)
    for line in open(path, errors="replace"):
        line = line.rstrip("\n")
        if not line.startswith("cap_c"): continue
        kind, _, rest = line.partition(" ")
        d = dict(kv.split("=", 1) for kv in rest.split(" ") if "=" in kv)
        recs[kind].append(d)
    return recs

def main(a):
    if not a: print(__doc__); return 2
    cdir = a[0]; int_lib = "c77834ba"; pgm = None
    i = 1
    while i < len(a):
        if a[i] == "--int-lib": int_lib = a[i + 1]; i += 2
        elif a[i] == "--pgm-prefix": pgm = a[i + 1]; i += 2
        else: i += 1
    recs = parse(os.path.join(cdir, "index.txt"))
    disp = recs["cap_cdisp"]
    print("== completeness")
    if recs["cap_ccap_sum"]:
        s = recs["cap_ccap_sum"][-1]
        print("  cap_ccap_sum (last): " + " ".join("%s=%s" % (k, s[k]) for k in ("seen", "recorded", "ran", "skipped", "snap_full", "snap_rows", "snap_skipped", "bytes", "lost_execs") if k in s))
    else: print("  NO cap_ccap_sum line: capture incomplete or not a compute capture")
    print("  cap_cdisp records: %d, not run: %d" % (len(disp), sum(1 for d in disp if d.get("status") != "ran")))
    for d in disp:
        if d.get("status") != "ran": print("    disp %s status=%s reason=%s" % (d["id"], d.get("status"), d.get("reason")))
    bufs = collections.defaultdict(dict)
    for b in recs["cap_cbuf"]:
        if b.get("when") == "pre": bufs[b["disp"]][int(b["idx"])] = b
    texs = collections.defaultdict(dict)
    for t in recs["cap_ctex"]: texs[t["disp"]][int(t["binding"])] = t
    def groups_of(d):
        g = [int(v) for v in d["grid"].split(",")]; tg = [int(v) for v in d["tg"].split(",")]
        if d.get("threads") == "1":
            gr = [-(-g[k] // tg[k]) for k in range(3)]; nu = any(g[k] % tg[k] for k in range(3))
        else: gr, nu = g, False
        return gr, nu, tg
    print("== per kernel")
    per = collections.OrderedDict()
    for d in disp:
        key = (d.get("lib_hash"), d.get("fn"), d.get("spv_hash"))
        gr, nu, tg = groups_of(d); n = gr[0] * gr[1] * gr[2]
        e = per.setdefault(key, {"n": 0, "groups": 0, "hist": collections.Counter(), "exec": collections.Counter(), "nu": 0, "ran": 0})
        e["n"] += 1; e["groups"] += n; e["hist"][n] += 1; e["exec"][d.get("exec")] += 1; e["nu"] += nu; e["ran"] += d.get("status") == "ran"
    for (lib, fn, spv), e in per.items():
        print("  lib %s fn %s spv %s: dispatches %d (ran %d), workgroups %d, nonuniform %d" % (lib, fn, spv, e["n"], e["ran"], e["groups"], e["nu"]))
        print("      workgroups per dispatch: " + ", ".join("%d x %d" % (c, n) for n, c in sorted(e["hist"].items())))
        print("      dispatches per exec: " + ", ".join("exec %s: %d" % (k, v) for k, v in e["exec"].items()))
    print("  total dispatches %d, workgroups %d" % (len(disp), sum(e["groups"] for e in per.values())))
    iwm = load_map_tool()
    print("== integer consumer (lib_hash prefix %s)" % int_lib)
    groups = collections.OrderedDict(); unknown = 0
    for d in disp:
        if not (d.get("lib_hash") or "").startswith(int_lib): continue
        b = bufs.get(d["id"], {})
        def raw(idx, need):
            r = b.get(idx)
            if not r or r.get("note") != "ok" or int(r.get("len", 0)) < need or r.get("file", "-") == "-": return None
            data = open(os.path.join(cdir, r["file"]), "rb").read(); off = int(r.get("off", 0))
            return data if len(data) >= need else None
        b0 = raw(0, 56); b1 = raw(1, 32)
        gr, nu, tg = groups_of(d)
        if b0 is None or b1 is None:
            unknown += 1; print("  disp %s exec %s: UNKNOWN (B0/B1 missing, truncated or not captured: B0 %s B1 %s)" % (d["id"], d.get("exec"), (b.get(0) or {}).get("note"), (b.get(1) or {}).get("note"))); continue
        ox, oy = struct.unpack_from("<II", b0, 8); m = struct.unpack_from("<6f", b0, 32); ext = struct.unpack_from("<4f", b1, 16)
        dt = texs.get(d["id"], {}).get(1, {})
        key = (d.get("exec"), d.get("task"), dt.get("mapping"), dt.get("ref"), dt.get("gen"))
        groups.setdefault(key, {"dst": (int(dt.get("desc_w", 0) or 0), int(dt.get("desc_h", 0) or 0), dt), "d": []})["d"].append(
            {"name": "disp %s" % d["id"], "off": [ox, oy], "ext": list(ext), "groups": [gr[0], gr[1]], "tg": [tg[0], tg[1]], "m": m})
        print("  disp %s exec %s: grid %s tg %s threads=%s off=(%d,%d) m=%s ext=%s dst mapping %s %sx%s (desc %sx%s role %s)" % (d["id"], d.get("exec"), d["grid"], d["tg"], d.get("threads"), ox, oy, tuple(round(v, 3) for v in m), tuple(ext), dt.get("mapping"), dt.get("w"), dt.get("h"), dt.get("desc_w"), dt.get("desc_h"), dt.get("role")))
        nonid = [v for v, w in zip(m, (1, 0, 0, 1)) if abs(v - w) > 1e-6]
        if nonid or any(v < 0 for v in m[4:]): print("      note: not an identity/positive-translation transform; the write map below uses the destination parameters only (offset, extents, grid), not the source coordinates")
    for key, g in groups.items():
        w, h, dt = g["dst"]
        print("-- write map: exec %s task %s dst mapping %s (ref %s gen %s), destination %dx%d texels, %d integer dispatches" % (key + (w, h, len(g["d"]))))
        if w and h:
            iwm.run(g["d"], w, h, (pgm + "_exec%s_map%s.pgm" % (key[0], key[2])) if pgm else None)
        else: print("  destination size unknown (no cap_ctex for binding 1): no map")
    print("== summary: integer dispatches with usable B0/B1: %d, UNKNOWN: %d" % (sum(len(g["d"]) for g in groups.values()), unknown))
    return 0

if __name__ == "__main__": sys.exit(main(sys.argv[1:]))
