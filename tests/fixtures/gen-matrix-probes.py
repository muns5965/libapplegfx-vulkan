#!/usr/bin/env python3
"""Generator of the HAND-WRITTEN probe modules behind docs/air-translation-matrix.md (NOT Apple output).

One probe = one compute kernel  K(ptr addrspace(1) o, i32 tid)  that builds its operands from `tid` (no memory reads), evaluates ONE LLVM instruction or ONE
air.* / llvm.* intrinsic call and folds the result to an i32 stored to o[tid].  The table PROBES below is the single source of truth: the matrix is produced by
translating every probe and reading the unlowered-call ledger / spirv-val verdict (see docs/air-translation-matrix.md, "How the table was produced").

Usage:
  gen-matrix-probes.py --list                     print "<family> <id>" for every probe
  gen-matrix-probes.py --one DIR                  write DIR/<id>.ll + DIR/<id>.air.bc for every probe   (needs llvm-as)
  gen-matrix-probes.py --family DIR               write DIR/matrix_<family>.ll/.air.bc: ONE module per family, every probe of the family as its own block of the kernel
                                                  (these are the committed regression fixtures, tests/air2spv-matrix-unit.c)
"""
import os, re, subprocess, sys

HDR = ('target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-'
       'v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"\ntarget triple = "air64-apple-macosx15.6.0"\n')
FTR = '''!llvm.module.flags = !{!0}
!air.version = !{!1}
!air.language_version = !{!2}
!0 = !{i32 1, !"wchar_size", i32 4}
!1 = !{i32 2, i32 7, i32 0}
!2 = !{!"Metal", i32 3, i32 2, i32 0}
!3 = !{}
!air.kernel = !{!20}
!20 = !{ptr @KERNEL, !3, !19}
!10 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"o"}
!11 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"c"}
!12 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!19 = !{!10, !11, !12}
'''

class Ctx:
    def __init__(s): s.n = 0; s.lines = []
    def t(s, p="v"): s.n += 1; return "%%%s%d" % (p, s.n)
    def emit(s, l): s.lines.append("  " + l)

def vec(ty):   # "<4 x i32>" -> (4, "i32")
    if ty.startswith("<"):
        n, e = ty[1:-1].split(" x "); return int(n), e
    return 1, ty

def scalar(c, ty, k):
    """name of a scalar value of type ty derived from %tid (+k)."""
    t = c.t()
    if ty == "i1":    c.emit("%s = icmp ugt i32 %%tid, %d" % (t, 5 + k)); return t
    if ty == "i32":   c.emit("%s = add i32 %%tid, %d" % (t, k)); return t
    if ty in ("i8", "i16"):
        a = c.t(); c.emit("%s = add i32 %%tid, %d" % (a, k)); c.emit("%s = trunc i32 %s to %s" % (t, a, ty)); return t
    if ty == "i64":
        a = c.t(); c.emit("%s = add i32 %%tid, %d" % (a, k)); c.emit("%s = zext i32 %s to i64" % (t, a)); return t
    if ty in ("float", "half"):
        a = c.t(); c.emit("%s = add i32 %%tid, %d" % (a, k))
        f = c.t(); c.emit("%s = call float @air.convert.f.f32.u.i32(i32 %s)" % (f, a))
        g = c.t(); c.emit("%s = fmul float %s, 0x3FB0000000000000" % (g, f))      # * 0.0625 : tid-dependent values in [0, 16)
        h = c.t(); c.emit("%s = fadd float %s, 0x3FD0000000000000" % (h, g))     # + 0.25
        if ty == "float": return h
        c.emit("%s = fptrunc float %s to half" % (t, h)); return t
    raise ValueError(ty)

def value(c, ty, k):
    n, e = vec(ty)
    if n == 1: return scalar(c, ty, k)
    cur = "poison"
    for i in range(n):
        s = scalar(c, e, k + i); t = c.t()
        c.emit("%s = insertelement %s %s, %s %s, i32 %d" % (t, ty, cur, e, s, i)); cur = t
    return cur

def fold_scalar(c, ty, v):
    if ty == "i32": return v
    t = c.t()
    if ty == "i1":  c.emit("%s = zext i1 %s to i32" % (t, v)); return t
    if ty in ("i8", "i16"): c.emit("%s = zext %s %s to i32" % (t, ty, v)); return t
    if ty == "i64":
        a = c.t(); b = c.t(); d = c.t(); c.emit("%s = trunc i64 %s to i32" % (a, v)); c.emit("%s = lshr i64 %s, 32" % (b, v)); c.emit("%s = trunc i64 %s to i32" % (d, b))
        c.emit("%s = xor i32 %s, %s" % (t, a, d)); return t
    if ty == "float": c.emit("%s = bitcast float %s to i32" % (t, v)); return t
    if ty == "half":
        a = c.t(); c.emit("%s = bitcast half %s to i16" % (a, v)); c.emit("%s = zext i16 %s to i32" % (t, a)); return t
    raise ValueError(ty)

def fold(c, ty, v):
    if ty.startswith("{"):                                   # literal struct {a, b}
        parts = [p.strip() for p in ty[1:-1].split(",")]; acc = None
        for i, p in enumerate(parts):
            e = c.t(); c.emit("%s = extractvalue %s %s, %d" % (e, ty, v, i)); f = fold(c, p, e)
            if acc is None: acc = f
            else: x = c.t(); c.emit("%s = xor i32 %s, %s" % (x, acc, f)); acc = x
        return acc
    n, e = vec(ty)
    if n == 1: return fold_scalar(c, ty, v)
    acc = None
    for i in range(n):
        x = c.t(); c.emit("%s = extractelement %s %s, i32 %d" % (x, ty, v, i)); f = fold_scalar(c, e, x)
        if acc is None: acc = f
        else: y = c.t(); c.emit("%s = xor i32 %s, %s" % (y, acc, f)); acc = y
    return acc

class Probe:
    def __init__(s, family, pid, ret, args, kind, name_or_tmpl, note=""):
        s.family, s.id, s.ret, s.args, s.kind, s.x, s.note = family, pid, ret, args, kind, name_or_tmpl, note
        s.decl = None; s.extra = None; s.cty = "i32"
    def name(s): return s.x if s.kind == "call" else s.id

def sanitize(n): return "".join(ch if ch.isalnum() else "_" for ch in n)
PROBES = []

def call(family, name, ret, args, extra_args="", note=""):
    """a call to `name`; extra_args = literal trailing operands (e.g. ', i1 false')"""
    p = Probe(family, sanitize(name) + "__" + sanitize(ret + "_" + "_".join(args)), ret, args, "call", name, note); p.extra = extra_args
    p.decl = "declare %s @%s(%s)" % (ret, name, ", ".join(args + ([a.strip().split(" ")[0] for a in extra_args.split(",") if a.strip()] if extra_args else [])))
    PROBES.append(p)

def inst(family, pid, ret, args, tmpl, note="", cty="i32"):
    """one LLVM instruction; tmpl uses %a0.. for the operands and defines %r. %ct = this thread's private cell of the scratch buffer c, whose element type is `cty`
    (one pointee type per buffer: the translator types a device buffer from its accesses, so probes with different cty live in different modules)"""
    fam = family if cty == "i32" else family + "_" + sanitize(cty)
    p = Probe(fam, pid, ret, args, "inst", tmpl, note); p.decl = None; p.cty = cty; PROBES.append(p)

def body(c, p, pre=""):
    """emit one probe block into c; returns the i32 result name (or None)"""
    names = []
    for i, a in enumerate(p.args):
        names.append(value(c, a, 3 * i + 1))
    if p.kind == "call":
        ops = ", ".join("%s %s" % (a, n) for a, n in zip(p.args, names)) + p.extra
        if p.ret == "void":
            c.emit("call void @%s(%s)" % (p.x, ops)); return None
        r = c.t("r"); c.emit("%s = call %s @%s(%s)" % (r, p.ret, p.x, ops)); return fold(c, p.ret, r)
    for i, n in enumerate(names):
        pass
    t = p.x
    for i, n in enumerate(names): t = t.replace("%%a%d" % i, n)
    uniq = {}
    def sub(m):
        k = m.group(2)
        if k not in uniq: uniq[k] = "u%d_%d" % (c.n, int(k)); c.n += 1
        return m.group(1) + uniq[k]
    t = re.sub(r"(%?)\bu(\d)\b", sub, t)
    r = c.t("res")
    t = t.replace("%r", r)
    for l in t.split("\n"): c.emit(l.strip())
    return fold(c, p.ret, r) if p.ret != "void" else None

def module(probes, kname):
    decls = ["declare float @air.convert.f.f32.u.i32(i32)"]
    for p in probes:
        if p.decl and p.decl not in decls: decls.append(p.decl)
        if getattr(p, "decls", None):
            for d in p.decls:
                if d not in decls: decls.append(d)
    c = Ctx()
    c.emit("%o_t = zext i32 %tid to i64")
    c.emit("%o_p = getelementptr i32, ptr addrspace(1) %o, i64 %o_t")
    # per-thread private cell of the scratch buffer c (element type = the probes' cty; c is 4 KiB, o 256 B)
    cty = probes[0].cty
    c.emit("%%ct = getelementptr %s, ptr addrspace(1) %%c, i64 %%o_t" % cty)
    acc = None
    for p in probes:
        r = body(c, p)
        if r is None: continue
        if acc is None: acc = r
        else: x = c.t(); c.emit("%s = xor i32 %s, %s" % (x, acc, r)); acc = x
    c.emit("store i32 %s, ptr addrspace(1) %%o_p" % (acc if acc else "0"))
    c.emit("ret void")
    s = HDR + "\n".join(decls) + "\ndefine void @%s(ptr addrspace(1) %%o, ptr addrspace(1) %%c, i32 %%tid) {\nentry:\n" % kname
    s += "\n".join(c.lines) + "\n}\n" + FTR.replace("KERNEL", kname)
    return s

# ------------------------------------------------------------------ probe table ------------------------------------------------------------------
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "gen-matrix-probes.tbl")).read())

def main():
    a = sys.argv[1:]
    if not a or a[0] == "--list":
        for p in PROBES: print(p.family, p.id)
        return
    d = a[1]; os.makedirs(d, exist_ok=True)
    def wr(stem, text):
        with open(os.path.join(d, stem + ".ll"), "w") as f: f.write(text)
        if subprocess.call(["llvm-as", os.path.join(d, stem + ".ll"), "-o", os.path.join(d, stem + ".air.bc")]) != 0:
            print("llvm-as FAILED:", stem, file=sys.stderr); sys.exit(1) if "--family" in sys.argv else None
    if a[0] == "--one":
        for p in PROBES: wr(p.id, module([p], p.id))
    elif a[0] == "--family":
        fams = []
        for p in PROBES:
            if p.family not in fams: fams.append(p.family)
        for f in fams:
            if f == "inst_cf":   # phi nodes name their predecessor block literally, so control-flow probes cannot be chained into one kernel
                for p in PROBES:
                    if p.family == f: wr("matrix_inst_cf_" + p.id, module([p], "matrix_inst_cf_" + p.id))
                continue
            wr("matrix_" + f, module([p for p in PROBES if p.family == f], "matrix_" + f))

if __name__ == "__main__": main()
