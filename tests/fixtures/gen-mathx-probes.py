#!/usr/bin/env python3
"""Generator of the MATHX probe kernels behind tests/air2spv-mathx-lavapipe.c (hand-written AIR-shaped LLVM IR, NOT Apple output).

Probes for air.atan2 / asinh / acosh / atanh / mix / dot in the plain, air.fast_<op> and air.precise_<op> spellings, f32 and f16, scalar and vector. It reuses the kernel shape and the
module writer of gen-oracle-probes.py (operands are read from an input buffer the TEST fills, results are stored word by word) but registers its own probe family "mathx", which the oracle
generator ignores, so the oracle fixtures are unchanged.

  kernel K(ptr addrspace(1) o, ptr addrspace(1) c, i32 tid)      o = results, c = operands (written by the test)
  operand j (0..2) of lane tid, word w of a vector:   c[j * 1024 + ((tid + w) & 1023)]
  result of probe p, lane tid, word k:                o[((p * 1024) + tid) * 4 + k]

Usage:  gen-mathx-probes.py OUTDIR   writes OUTDIR/mathx_<n>.ll + .air.bc and OUTDIR/mathx_manifest.txt
        manifest line:  <module> <mode> <index> <call name> <ret type> | <arg types...>      (spaces inside a type replaced by '_')
mode: g = f32 operand GRID (operand j of lane t = boundary list entry), h = f16 grid, u / w = dense unary f32 / f16 operand, m / n = mix grid with a in [0, 1] (f32 / f16),
r = f32 pseudo-random vectors, q = f16 pseudo-random vectors.
"""
import importlib.util, os, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
def load(name, fn):
    spec = importlib.util.spec_from_file_location(name, os.path.join(here, fn)); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m); return m
go = load("go", "gen-oracle-probes.py")
gm = go.gm

SPELL = ("", "fast_", "precise_")
PER_MODULE = 24
MODES = {}

def add(name, ret, args, mode):
    before = len(gm.PROBES)
    gm.call("mathx", name, ret, args)
    MODES[id(gm.PROBES[-1])] = mode

H, F, V2, V3, V4, H2, H3, H4 = "half", "float", "<2 x float>", "<3 x float>", "<4 x float>", "<2 x half>", "<3 x half>", "<4 x half>"
for sp in SPELL:
    # atan2(y, x), asinh / acosh / atanh, mix(x, y, a): scalar f32 / f16 on the grid, vector forms on the random operands
    add("air.%satan2.f32" % sp, F, [F, F], "g"); add("air.%satan2.f16" % sp, H, [H, H], "h"); add("air.%satan2.v4f32" % sp, V4, [V4, V4], "r")
    for op in ("asinh", "acosh", "atanh"):
        add("air.%s%s.f32" % (sp, op), F, [F], "u"); add("air.%s%s.f16" % (sp, op), H, [H], "w"); add("air.%s%s.v4f32" % (sp, op), V4, [V4], "r")
    add("air.%smix.f32" % sp, F, [F, F, F], "m"); add("air.%smix.f16" % sp, H, [H, H, H], "n"); add("air.%smix.v4f32" % sp, V4, [V4, V4, V4], "r")
    add("air.%smix.v3f16" % sp, H3, [H3, H3, H3], "q")
    for n, vt, ht in ((2, V2, H2), (3, V3, H3), (4, V4, H4)):
        add("air.%sdot.v%df32" % (sp, n), F, [vt, vt], "r"); add("air.%sdot.v%df16" % (sp, n), H, [ht, ht], "q")
    add("air.%sdot.f32" % sp, F, [F, F], "g"); add("air.%sdot.f16" % sp, H, [H, H], "h")

def main():
    out = sys.argv[1]; os.makedirs(out, exist_ok=True)
    probes = [p for p in gm.PROBES if p.family == "mathx"]
    groups = {}
    for p in probes: groups.setdefault(MODES[id(p)], []).append(p)
    man = []; n = 0
    for mode in sorted(groups):
        gp = groups[mode]
        for m in range(0, len(gp), PER_MODULE):
            grp = gp[m:m + PER_MODULE]; name = "mathx_%02d" % n; n += 1
            with open(os.path.join(out, name + ".ll"), "w") as f: f.write(go.module(grp, name, 0))
            if subprocess.call(["llvm-as", os.path.join(out, name + ".ll"), "-o", os.path.join(out, name + ".air.bc")]) != 0:
                print("llvm-as FAILED", name, file=sys.stderr); sys.exit(1)
            for k, p in enumerate(grp):
                man.append("%s %s %d %s %s | %s" % (name, mode, k, p.x, p.ret.replace(" ", "_"), " ".join(a.replace(" ", "_") for a in p.args)))
    with open(os.path.join(out, "mathx_manifest.txt"), "w") as f: f.write("\n".join(man) + "\n")
    print(len(probes), "probes in", n, "modules")

if __name__ == "__main__": main()
