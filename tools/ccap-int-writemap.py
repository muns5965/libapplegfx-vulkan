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
REQUESTED vs EXECUTED: every cap_cdisp is a dispatch the guest requested; only status=ran dispatches were executed by lagfx. Counts, workgroups and the write map are reported for both; the
write map of the integer kernel is the EXECUTED one (status=ran only) and, when some requested dispatches did not run, a REQUESTED map is compared with it ("requested but not executed" texels).
Missing / unreadable / short ccap files make only that dispatch UNKNOWN (counted and listed); the output says the map is PARTIAL when any dispatch is UNKNOWN. cap_ccap_sum is cross-checked
against the parsed records. threads=1 dispatches with a non-multiple thread count: the map lagfx executes (whole groups) is compared with the guest-logical one (requested threads only).
PGM files (--pgm-prefix P): P_exec<E>_task<T>_map<M>_ref<R>_gen<G>_<executed|requested>.pgm.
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

def read_file(cdir, name, need):
    """-> (bytes, None) or (None, reason); never raises."""
    if not name or name == "-": return None, "no file recorded"
    try:
        data = open(os.path.join(cdir, name), "rb").read()
    except FileNotFoundError: return None, "file %s missing" % name
    except OSError as e: return None, "file %s unreadable (%s)" % (name, e.strerror)
    if len(data) < need: return None, "file %s too short (%d < %d)" % (name, len(data), need)
    return data, None

def groups_of(d):
    g = [int(v) for v in d["grid"].split(",")]; tg = [int(v) for v in d["tg"].split(",")]
    if d.get("threads") == "1":
        gr = [-(-g[k] // tg[k]) for k in range(3)]; nu = any(g[k] % tg[k] for k in range(3)); req = g
    else: gr, nu, req = g, False, None
    return gr, nu, tg, req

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
    ran = [d for d in disp if d.get("status") == "ran"]; notran = [d for d in disp if d.get("status") != "ran"]
    print("== completeness")
    problems = []
    if recs["cap_ccap_sum"]:
        s = recs["cap_ccap_sum"][-1]
        print("  cap_ccap_sum (last): " + " ".join("%s=%s" % (k, s[k]) for k in ("seen", "recorded", "ran", "skipped", "snap_full", "snap_rows", "snap_skipped", "bytes", "lost_execs") if k in s))
        for k, v in (("seen", len(disp)), ("recorded", len(disp)), ("ran", len(ran)), ("skipped", len(notran))):
            if k in s and s[k].isdigit() and int(s[k]) != v:
                problems.append("cap_ccap_sum %s=%s but %d records parsed" % (k, s[k], v)); print("  MISMATCH: cap_ccap_sum %s=%s but %d cap_cdisp records parsed (index truncated or capture incomplete)" % (k, s[k], v))
        if "lost_execs" in s and s["lost_execs"] not in ("0", ""): problems.append("lost_execs=%s" % s["lost_execs"]); print("  WARNING: lost_execs=%s (some executions were not captured)" % s["lost_execs"])
        if "snap_skipped" in s and s["snap_skipped"] not in ("0", ""): print("  note: snap_skipped=%s (image snapshots skipped; B0/B1 are separate records)" % s["snap_skipped"])
    else: problems.append("no cap_ccap_sum line"); print("  NO cap_ccap_sum line: capture incomplete or not a compute capture")
    print("  requested dispatches (cap_cdisp): %d, executed (status=ran): %d, not executed: %d" % (len(disp), len(ran), len(notran)))
    for d in notran: print("    not executed: disp %s status=%s reason=%s" % (d["id"], d.get("status"), d.get("reason")))
    bufs = collections.defaultdict(dict)
    for b in recs["cap_cbuf"]:
        if b.get("when") == "pre": bufs[b["disp"]][int(b["idx"])] = b
    texs = collections.defaultdict(dict)
    for t in recs["cap_ctex"]: texs[t["disp"]][int(t["binding"])] = t
    print("== per kernel (requested / executed)")
    per = collections.OrderedDict()
    for d in disp:
        key = (d.get("lib_hash"), d.get("fn"), d.get("spv_hash"))
        gr, nu, tg, req = groups_of(d); n = gr[0] * gr[1] * gr[2]; r = d.get("status") == "ran"
        e = per.setdefault(key, {"req": 0, "ran": 0, "greq": 0, "gran": 0, "hist_ran": collections.Counter(), "hist_req": collections.Counter(), "exec": collections.Counter(), "nu": 0})
        e["req"] += 1; e["greq"] += n; e["hist_req"][n] += 1
        if r: e["ran"] += 1; e["gran"] += n; e["hist_ran"][n] += 1; e["exec"][d.get("exec")] += 1
        e["nu"] += nu
    for (lib, fn, spv), e in per.items():
        print("  lib %s fn %s spv %s: dispatches requested %d / executed %d, workgroups requested %d / executed %d, nonuniform(requested) %d" % (lib, fn, spv, e["req"], e["ran"], e["greq"], e["gran"], e["nu"]))
        print("      workgroups per executed dispatch: " + ", ".join("%d x %d" % (c, n) for n, c in sorted(e["hist_ran"].items())))
        if e["req"] != e["ran"]: print("      workgroups per requested dispatch: " + ", ".join("%d x %d" % (c, n) for n, c in sorted(e["hist_req"].items())))
        print("      executed dispatches per exec: " + ", ".join("exec %s: %d" % (k, v) for k, v in e["exec"].items()))
    print("  total requested %d dispatches / %d workgroups; executed %d / %d" % (len(disp), sum(e["greq"] for e in per.values()), len(ran), sum(e["gran"] for e in per.values())))
    iwm = load_map_tool()
    print("== integer consumer (lib_hash prefix %s)" % int_lib)
    groups = collections.OrderedDict(); unknown = []
    for d in disp:
        if not (d.get("lib_hash") or "").startswith(int_lib): continue
        b = bufs.get(d["id"], {}); why = []
        def raw(idx, need):
            r = b.get(idx)
            if not r: why.append("B%d: no cap_cbuf record" % idx); return None
            if r.get("note") != "ok": why.append("B%d: note=%s" % (idx, r.get("note"))); return None
            if int(r.get("len", 0)) < need: why.append("B%d: stored %s bytes < %d" % (idx, r.get("len"), need)); return None
            data, err = read_file(cdir, r.get("file"), need)
            if err: why.append("B%d: %s" % (idx, err))
            return data
        b0 = raw(0, 56); b1 = raw(1, 32)
        gr, nu, tg, req = groups_of(d)
        if b0 is None or b1 is None:
            unknown.append(d["id"]); print("  disp %s exec %s (%s): UNKNOWN: %s" % (d["id"], d.get("exec"), d.get("status"), "; ".join(why))); continue
        ox, oy = struct.unpack_from("<II", b0, 8); m = struct.unpack_from("<6f", b0, 32); ext = struct.unpack_from("<4f", b1, 16)
        dt = texs.get(d["id"], {}).get(1, {})
        key = (d.get("exec"), d.get("task"), dt.get("mapping"), dt.get("ref"), dt.get("gen"))
        ent = {"name": "disp %s (%s)" % (d["id"], d.get("status")), "off": [ox, oy], "ext": list(ext), "groups": [gr[0], gr[1]], "tg": [tg[0], tg[1]], "m": m, "ran": d.get("status") == "ran"}
        if req: ent["threads_req"] = [req[0], req[1]]
        groups.setdefault(key, {"dst": (int(dt.get("desc_w", 0) or 0), int(dt.get("desc_h", 0) or 0)), "d": []})["d"].append(ent)
        print("  disp %s exec %s %s: grid %s tg %s threads=%s off=(%d,%d) m=%s ext=%s dst mapping %s %sx%s (desc %sx%s role %s)%s" % (d["id"], d.get("exec"), d.get("status"), d["grid"], d["tg"], d.get("threads"), ox, oy, tuple(round(v, 3) for v in m), tuple(ext), dt.get("mapping"), dt.get("w"), dt.get("h"), dt.get("desc_w"), dt.get("desc_h"), dt.get("role"), "  NONUNIFORM thread range" if nu else ""))
    for key, g in groups.items():
        w, h = g["dst"]; allv = g["d"]; exe = [x for x in allv if x["ran"]]
        print("-- write map: exec %s task %s dst mapping %s (ref %s gen %s), destination %sx%s texels; integer dispatches requested %d, executed %d" % (key + (w, h, len(allv), len(exe))))
        if not (w and h): print("  destination size unknown (no cap_ctex for binding 1): no map"); continue
        stem = (pgm + "_exec%s_task%s_map%s_ref%s_gen%s" % key) if pgm else None
        print("  EXECUTED (status=ran only, whole groups as lagfx runs them):")
        cx = iwm.run(exe, w, h, (stem + "_executed.pgm") if stem else None)
        if len(exe) != len(allv):
            print("  REQUESTED (all dispatches with captured B0/B1):")
            cr = iwm.run(allv, w, h, (stem + "_requested.pgm") if stem else None, quiet=True)
            miss = int(((cr >= 1) & (cx == 0)).sum())
            print("  requested but NOT executed (texels the guest asked for that no executed dispatch wrote): %d" % miss)
        if any("threads_req" in x for x in allv):
            cl = iwm.run(exe, w, h, None, logical=True, quiet=True)
            print("  guest-logical thread range vs executed whole groups: texels written only by the extra (rounded-up) threads: %d" % int(((cx >= 1) & (cl == 0)).sum()))
    if unknown: problems.append("%d integer dispatch(es) UNKNOWN" % len(unknown))
    if not any((d.get("lib_hash") or "").startswith(int_lib) for d in disp): problems.append("no dispatch of lib %s in the capture" % int_lib)
    part = " -- PARTIAL: the map covers only the dispatches with usable B0/B1" if unknown else ""
    print("== summary: integer dispatches with usable B0/B1: %d, UNKNOWN: %d (%s)%s" % (sum(len(g["d"]) for g in groups.values()), len(unknown), ",".join(unknown) or "-", part))
    if problems: print("== RESULT: INCOMPLETE capture/analysis (%s): the numbers above are not a full picture; nothing was filled in" % "; ".join(problems))
    else: print("== RESULT: complete as far as the index and the files can tell (a capture can still have omitted dispatches the writer never saw)")
    return 0

if __name__ == "__main__": sys.exit(main(sys.argv[1:]))
