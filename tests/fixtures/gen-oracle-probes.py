#!/usr/bin/env python3
"""Generator of the ORACLE kernels behind tests/air2spv-oracle-lavapipe.c (hand-written AIR-shaped LLVM IR, NOT Apple output).

The matrix probes of gen-matrix-probes.py build their operands from `tid` and fold the result to ONE word, which only proves validity + a smoke run for the air.* intrinsics that
have no host libm binding. The oracle kernels instead read their operands from an input buffer that the test fills with BOUNDARY values (0, -0, inf, NaN, denormals, INT_MIN / MAX,
shift amounts == width, count == width, ...) and store the COMPLETE result of every probe (up to 4 words) so the test can compare it with a CPU reference computed in C.

  kernel K(ptr addrspace(1) o, ptr addrspace(1) c, i32 tid)      o = results (read_write), c = operands (the test only writes it)
  operand j (0..2) of lane tid, word w of a vector / i64:  c[j * 1024 + ((tid + w) & 1023)]
  result of probe p, lane tid, word k:                     o[((p * 1024) + tid) * 4 + k]

Usage:  gen-oracle-probes.py OUTDIR      writes OUTDIR/oracle_<n>.ll + .air.bc (<= 48 probes per module) and OUTDIR/oracle_manifest.txt
        (one line per probe:  <module> <operand classes> <index> <call name> <ret type> | <arg types...>   with spaces inside a type replaced by '_')
"""
import importlib.util, os, subprocess, sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("gm", os.path.join(here, "gen-matrix-probes.py"))
gm = importlib.util.module_from_spec(spec); spec.loader.exec_module(gm)

FAMILIES = ("air_simd", "air_math", "air_math2", "air_int", "air_convert", "llvm_float", "llvm_misc", "llvm_sat", "llvm_overflow", "oracle_extra", "oracle_fp")
PER_MODULE = 48
N = 1024


def vec(ty):
    if ty.startswith("<"):
        n, e = ty[1:-1].split(" x ")
        return int(n), e
    return 1, ty


# oracle-only variants of probes whose literal trailing operand matters (not in the matrix tables): every is.fpclass mask class, smul.fix.sat scale 0 / 1 / 31 (the shift-by-width
# boundary) and a 16-bit one
for _m in (1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 0x3ff, 0x1c0):
    gm.call("oracle_extra", "llvm.is.fpclass.f32", "i1", [gm.F4], ", i32 %d" % _m)
for _m in (0x3ff, 0x3c, 0x1c0, 0x203):
    gm.call("oracle_extra", "llvm.is.fpclass.f16", "i1", [gm.H], ", i32 %d" % _m)
gm.call("oracle_extra", "llvm.is.fpclass.v4f32", "<4 x i1>", [gm.V4], ", i32 %d" % 0x3ff)
for _s in (0, 1, 31):
    gm.call("oracle_extra", "llvm.smul.fix.sat.i32", gm.I32, [gm.I32, gm.I32], ", i32 %d" % _s)
for _s in (0, 8, 15):
    gm.call("oracle_extra", "llvm.smul.fix.sat.i16", "i16", ["i16", "i16"], ", i32 %d" % _s)


# air.fast_<op> / air.precise_<op> spellings of the operations the translator lowers through its "extended float" rows (rint, log10, exp10, fmod, copysign, fdim, median3, faceforward,
# length_squared). The test (air2spv-oracle-lavapipe.c) already understands the fast_ / precise_ prefixes (op name after the prefix, fast = looser tolerance, non-finite / denormal lanes skipped).
# Family "oracle_fp": its modules are numbered AFTER all other modules, so the existing oracle_NN fixtures keep their names and bytes.
for _pre in ("fast_", "precise_"):
    for _op, _n in (("rint", 1), ("log10", 1), ("exp10", 1), ("length_squared", 1), ("fmod", 2), ("copysign", 2), ("fdim", 2), ("median3", 3), ("faceforward", 3)):
        gm.call("oracle_fp", "air.%s%s.f32" % (_pre, _op), "float", [gm.F4] * _n)
    gm.call("oracle_fp", "air.%srint.v4f32" % _pre, "<4 x float>", [gm.V4])
    gm.call("oracle_fp", "air.%srint.f16" % _pre, "half", [gm.H])


def extras(p):
    out = []
    for e in (p.extra or "").split(","):
        e = e.strip()
        if not e: continue
        v = e.split(" ")[-1]
        out.append("0" if v == "false" else "1" if v == "true" else v)
    return ",".join(out)


def supported(p):
    if p.kind != "call" or p.family not in FAMILIES:
        return False
    if p.family == "air_simd":     # only the reductions and scans have a cross-lane CPU reference in the test
        import re
        return re.match(r"air\.(simd|quad)_(sum|product|prefix_(inclusive|exclusive)_(sum|product))\.", p.x) is not None
    if p.ret == "void":
        return False
    return True


def word_to_scalar(c, e, w):
    """i32 word -> scalar of type e"""
    t = c.t()
    if e == "i32": return w
    if e == "float": c.emit("%s = bitcast i32 %s to float" % (t, w)); return t
    if e == "half":
        f = c.t(); c.emit("%s = bitcast i32 %s to float" % (f, w)); c.emit("%s = fptrunc float %s to half" % (t, f)); return t
    if e in ("i16", "i8"): c.emit("%s = trunc i32 %s to %s" % (t, w, e)); return t
    if e == "i1":
        a = c.t(); c.emit("%s = and i32 %s, 1" % (a, w)); c.emit("%s = icmp ne i32 %s, 0" % (t, a)); return t
    raise ValueError(e)


def load_word(c, j, off):
    idx = c.t(); c.emit("%s = add i32 %%tid, %d" % (idx, off))
    m = c.t(); c.emit("%s = and i32 %s, %d" % (m, idx, N - 1))
    m2 = c.t(); c.emit("%s = add i32 %s, %d" % (m2, m, j * N))
    z = c.t(); c.emit("%s = zext i32 %s to i64" % (z, m2))
    p = c.t("p"); c.emit("%s = getelementptr i32, ptr addrspace(1) %%c, i64 %s" % (p, z))
    w = c.t(); c.emit("%s = load i32, ptr addrspace(1) %s, align 4" % (w, p))
    return w


def load_arg(c, ty, j):
    n, e = vec(ty)
    if e == "i64":
        lo = load_word(c, j, 0); hi = load_word(c, j, 1)
        a = c.t(); b = c.t(); d = c.t(); r = c.t()
        c.emit("%s = zext i32 %s to i64" % (a, lo)); c.emit("%s = zext i32 %s to i64" % (b, hi)); c.emit("%s = shl i64 %s, 32" % (d, b)); c.emit("%s = or i64 %s, %s" % (r, a, d))
        return r
    if n == 1: return word_to_scalar(c, e, load_word(c, j, 0))
    cur = "poison"
    for l in range(n):
        s = word_to_scalar(c, e, load_word(c, j, l)); t = c.t()
        c.emit("%s = insertelement %s %s, %s %s, i32 %d" % (t, ty, cur, e, s, l)); cur = t
    return cur


def scalar_to_word(c, e, v):
    """scalar of type e -> i32 word(s): list of words"""
    if e == "i32": return [v]
    if e in ("i16", "i8", "i1"):
        t = c.t(); c.emit("%s = zext %s %s to i32" % (t, e, v)); return [t]
    if e == "float":
        t = c.t(); c.emit("%s = bitcast float %s to i32" % (t, v)); return [t]
    if e == "half":
        a = c.t(); b = c.t(); c.emit("%s = bitcast half %s to i16" % (a, v)); c.emit("%s = zext i16 %s to i32" % (b, a)); return [b]
    if e == "i64":
        a = c.t(); b = c.t(); d = c.t(); c.emit("%s = trunc i64 %s to i32" % (a, v)); c.emit("%s = lshr i64 %s, 32" % (b, v)); c.emit("%s = trunc i64 %s to i32" % (d, b)); return [a, d]
    raise ValueError(e)


def result_words(c, ty, v):
    if ty.startswith("{"):
        parts = [p.strip() for p in ty[1:-1].split(",")]; out = []
        for i, p in enumerate(parts):
            x = c.t(); c.emit("%s = extractvalue %s %s, %d" % (x, ty, v, i)); out += result_words(c, p, x)
        return out
    n, e = vec(ty)
    if n == 1: return scalar_to_word(c, e, v)
    out = []
    for l in range(n):
        x = c.t(); c.emit("%s = extractelement %s %s, i32 %d" % (x, ty, v, l)); out += scalar_to_word(c, e, x)
    return out


def module(probes, kname, base):
    decls = ["declare float @air.convert.f.f32.u.i32(i32)"]
    for p in probes:
        if p.decl and p.decl not in decls: decls.append(p.decl)
    c = gm.Ctx()
    c.emit("%t64 = zext i32 %tid to i64")
    for k, p in enumerate(probes):
        args = [load_arg(c, a, j) for j, a in enumerate(p.args)]
        ops = ", ".join("%s %s" % (a, v) for a, v in zip(p.args, args)) + (p.extra or "")
        r = c.t("r"); c.emit("%s = call %s @%s(%s)" % (r, p.ret, p.x, ops))
        words = result_words(c, p.ret, r)
        assert len(words) <= 4, (p.x, words)
        for kk, w in enumerate(words):
            idx = c.t(); c.emit("%s = add i32 %%tid, %d" % (idx, (base + k) * N))
            m = c.t(); c.emit("%s = shl i32 %s, 2" % (m, idx))
            m2 = c.t(); c.emit("%s = add i32 %s, %d" % (m2, m, kk))
            z = c.t(); c.emit("%s = zext i32 %s to i64" % (z, m2))
            ptr = c.t("p"); c.emit("%s = getelementptr i32, ptr addrspace(1) %%o, i64 %s" % (ptr, z))
            c.emit("store i32 %s, ptr addrspace(1) %s, align 4" % (w, ptr))
    c.emit("ret void")
    s = gm.HDR + "\n".join(decls) + "\ndefine void @%s(ptr addrspace(1) %%o, ptr addrspace(1) %%c, i32 %%tid) {\nentry:\n" % kname
    s += "\n".join(c.lines) + "\n}\n" + gm.FTR.replace("KERNEL", kname)
    return s


def klass(p):
    """operand classes of arrays 0..2: f = float / half lanes, i = integer lanes (the test fills each array with the matching boundary list)"""
    k = ""
    for a in p.args[:3]:
        k += "f" if vec(a)[1] in ("float", "half") else "i"
    return (k + "iii")[:3]


def main():
    out = sys.argv[1]; os.makedirs(out, exist_ok=True)
    probes = [p for p in gm.PROBES if supported(p)]
    groups = {}
    for p in probes: groups.setdefault((p.family == "oracle_fp", klass(p)), []).append(p)   # oracle_fp groups sort last: the numbering of every older module is unchanged
    man = []; n = 0
    for gkey in sorted(groups):
      key = gkey[1]
      gp = groups[gkey]
      for m in range(0, len(gp), PER_MODULE):
        grp = gp[m:m + PER_MODULE]; name = "oracle_%02d" % n; n += 1
        with open(os.path.join(out, name + ".ll"), "w") as f: f.write(module(grp, name, 0))
        if subprocess.call(["llvm-as", os.path.join(out, name + ".ll"), "-o", os.path.join(out, name + ".air.bc")]) != 0:
            print("llvm-as FAILED", name, file=sys.stderr); sys.exit(1)
        for k, p in enumerate(grp):
            man.append("%s %s %d %s %s | %s" % (name, key, k, p.x, p.ret.replace(" ", "_"), " ".join(a.replace(" ", "_") for a in p.args)) + (" ;" + extras(p) if p.extra else ""))
    with open(os.path.join(out, "oracle_manifest.txt"), "w") as f: f.write("\n".join(man) + "\n")
    print(len(probes), "probes in", n, "modules")


if __name__ == "__main__": main()
