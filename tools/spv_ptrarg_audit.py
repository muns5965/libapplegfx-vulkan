#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
spv_ptrarg_audit.py - host-side audit of pointer parameters and dispatch-loop functions in a translated SPIR-V module (stdlib only, no spirv-tools needed).

Questions it answers (per function):
  * which OpFunctionParameter are pointers, their storage class and pointee type;
  * what the callee does with each pointer parameter: load / store / access chain (OpAccessChain, OpPtrAccessChain) / passed on to another call / other;
  * what every call site passes for it: a global variable (root), an access chain or ptr-access chain off a root, a Function-local, or a pass-through of the caller's own parameter;
  * whether two pointer arguments of ONE call may refer to the same root (alias risk for a copy-in/copy-out rewrite);
  * why spirv-opt's inliner would refuse a function: a loop, an OpReturn inside it, OpKill/OpTerminateInvocation, a function-control DontInline.
It prints a table and, with --json, the same data. It does NOT change the module and makes no claim about a driver: it only reports structure.

usage: spv_ptrarg_audit.py module.spv [--json]
"""
import json
import struct
import sys
from collections import Counter, defaultdict

OP = dict(Capability=17, TypePointer=32, TypeFunction=33, Variable=59, Load=61, Store=62, AccessChain=65, InBoundsAccessChain=66, PtrAccessChain=67, InBoundsPtrAccessChain=68,
          Function=54, FunctionParameter=55, FunctionEnd=56, FunctionCall=57, Label=248, LoopMerge=246, SelectionMerge=247, Branch=249, BranchConditional=250, Switch=251,
          Kill=252, Return=253, ReturnValue=254, Unreachable=255, TerminateInvocation=4416, CopyMemory=63, ImageTexelPointer=60)
NAME = {v: k for k, v in OP.items()}
SC = {0: "UniformConstant", 1: "Input", 2: "Uniform", 3: "Output", 4: "Workgroup", 5: "CrossWorkgroup", 6: "Private", 7: "Function", 8: "Generic", 9: "PushConstant",
      10: "AtomicCounter", 11: "Image", 12: "StorageBuffer"}
CHAINS = (OP["AccessChain"], OP["InBoundsAccessChain"], OP["PtrAccessChain"], OP["InBoundsPtrAccessChain"])


def parse(path):
    b = open(path, "rb").read()
    if len(b) % 4 or len(b) < 20:
        raise SystemExit("not a SPIR-V module")
    w = struct.unpack("<%dI" % (len(b) // 4), b)
    if w[0] != 0x07230203:
        raise SystemExit("bad magic")
    ins = []
    i = 5
    while i < len(w):
        n = w[i] >> 16
        if n == 0 or i + n > len(w):
            raise SystemExit("malformed instruction at word %d" % i)
        ins.append((w[i] & 0xFFFF, w[i + 1:i + n]))
        i += n
    return ins


def audit(path):
    ins = parse(path)
    ptr_type = {}          # type id -> (storage class, pointee id)
    var_sc = {}            # variable id -> storage class
    fn_ctl = {}
    functions = []         # dicts
    cur = None
    root_of = {}           # pointer id -> (root id, kind) where kind in global / local / chain / ptrchain / param
    for op, a in ins:
        if op == OP["TypePointer"]:
            ptr_type[a[0]] = (a[1], a[2])
        elif op == OP["Variable"]:
            var_sc[a[1]] = a[2]
        elif op == OP["Function"]:
            cur = {"id": a[1], "control": a[2], "params": [], "loops": 0, "returns": 0, "kills": 0, "switches": 0, "cases": 0, "blocks": 0, "insts": 0, "uses": defaultdict(Counter), "calls": []}
            functions.append(cur)
            fn_ctl[a[1]] = a[2]
        elif cur is not None:
            if op == OP["FunctionEnd"]:
                cur = None
                continue
            cur["insts"] += 1
            if op == OP["FunctionParameter"]:
                cur["params"].append(a[1])
            elif op == OP["Label"]:
                cur["blocks"] += 1
            elif op == OP["LoopMerge"]:
                cur["loops"] += 1
            elif op in (OP["Return"], OP["ReturnValue"]):
                cur["returns"] += 1
            elif op in (OP["Kill"], OP["TerminateInvocation"]):
                cur["kills"] += 1
            elif op == OP["Switch"]:
                cur["switches"] += 1
                cur["cases"] += (len(a) - 2) // 2
    by_id = {f["id"]: f for f in functions}
    # pass 2: per-parameter use classification and call-site argument origin
    for f in functions:
        pset = {p: k for k, p in enumerate(f["params"])}
        f["_pset"] = pset
    cur = None
    chain_base = {}
    for op, a in ins:
        if op == OP["Function"]:
            cur = by_id[a[1]]
            continue
        if op == OP["FunctionEnd"]:
            cur = None
            continue
        if cur is None:
            continue
        pset = cur["_pset"]
        if op in CHAINS:
            base = a[2]
            chain_base[a[1]] = (base, "ptrchain" if op in (OP["PtrAccessChain"], OP["InBoundsPtrAccessChain"]) else "chain")
            if base in pset:
                cur["uses"][pset[base]]["chain"] += 1
        elif op == OP["Load"]:
            p = a[2]
            while p in chain_base and p not in pset:
                p = chain_base[p][0]
            if p in pset:
                cur["uses"][pset[p]]["load"] += 1
        elif op == OP["Store"]:
            p = a[0]
            while p in chain_base and p not in pset:
                p = chain_base[p][0]
            if p in pset:
                cur["uses"][pset[p]]["store"] += 1
        elif op == OP["FunctionCall"]:
            callee = a[2]
            args = list(a[3:])
            for k, x in enumerate(args):
                if x in pset:
                    cur["uses"][pset[x]]["passed-on"] += 1
            cur["calls"].append((callee, args, dict(chain_base)))
    # parameter types: need OpFunctionParameter result type; re-scan
    ptype = {}
    cur = None
    for op, a in ins:
        if op == OP["Function"]:
            cur = a[1]
        elif op == OP["FunctionEnd"]:
            cur = None
        elif op == OP["FunctionParameter"] and cur is not None:
            ptype[a[1]] = a[0]
    out = []
    origin = defaultdict(lambda: defaultdict(Counter))   # callee -> param index -> Counter(origin)
    alias_calls = Counter()                               # callee -> calls whose two pointer args share a root
    def root(x, cb, fpset):
        kind = "global" if x in var_sc and var_sc[x] != 7 else "local" if x in var_sc else "param" if x in fpset else "?"
        seen = 0
        while x in cb and seen < 64:
            base, k = cb[x]
            kind = k
            x = base
            seen += 1
        if x in var_sc:
            return x, kind, ("local" if var_sc[x] == 7 else "global")
        if x in fpset:
            return x, kind, "param"
        return x, kind, "?"
    for f in functions:
        for callee, args, cb in f["calls"]:
            cf = by_id.get(callee)
            if not cf:
                continue
            roots = []
            for k, x in enumerate(args):
                t = ptype.get(cf["params"][k]) if k < len(cf["params"]) else None
                if t in ptr_type:
                    r, kind, where = root(x, cb, f["_pset"])
                    origin[callee][k][("%s/%s" % (where, kind)) if kind in ("chain", "ptrchain") else where] += 1
                    roots.append(r)
            if len(roots) != len(set(roots)):
                alias_calls[callee] += 1
    for f in functions:
        pp = []
        for k, p in enumerate(f["params"]):
            t = ptype.get(p)
            if t in ptr_type:
                sc, pointee = ptr_type[t]
                u = f["uses"].get(k, Counter())
                pp.append({"index": k, "storage_class": SC.get(sc, str(sc)), "loads": u["load"], "stores": u["store"], "chains": u["chain"], "passed_on": u["passed-on"],
                           "mode": ("read-write" if u["store"] else "read-only" if (u["load"] or u["chain"]) else "unused/pass-through"), "call_site_origin": dict(origin[f["id"]][k])})
        inline_block = []
        if f["loops"]:
            inline_block.append("loop")
        if f["loops"] and f["returns"] > 1:
            inline_block.append("return-in-loop-suspect(%d returns)" % f["returns"])
        if f["kills"]:
            inline_block.append("kill/terminate")
        if f["control"] & 0x2:
            inline_block.append("DontInline")
        out.append({"id": f["id"], "insts": f["insts"], "blocks": f["blocks"], "loops": f["loops"], "returns": f["returns"], "switches": f["switches"], "cases": f["cases"],
                    "calls": len(f["calls"]), "ptr_params": pp, "inline_blockers": inline_block, "calls_with_aliased_ptr_args": alias_calls.get(f["id"], 0)})
    return out


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    res = audit(sys.argv[1])
    if "--json" in sys.argv:
        print(json.dumps(res, indent=1))
        return
    nptr = sum(len(f["ptr_params"]) for f in res)
    fns_ptr = [f for f in res if f["ptr_params"]]
    print("functions=%d  with pointer params=%d  pointer params=%d" % (len(res), len(fns_ptr), nptr))
    c = Counter((p["storage_class"], p["mode"]) for f in fns_ptr for p in f["ptr_params"])
    print("pointer params by (storage class, use):", dict(c))
    org = Counter()
    for f in fns_ptr:
        for p in f["ptr_params"]:
            for k, n in p["call_site_origin"].items():
                org[(p["storage_class"], k)] += n
    print("call-site arguments by (callee param class, origin):", dict(org))
    print("calls whose pointer args share one root (alias risk):", sum(f["calls_with_aliased_ptr_args"] for f in res))
    print("functions with a loop+switch (dispatch loop): %d  (switch cases total %d); with a loop: %d; with >1 return: %d" %
          (sum(1 for f in res if f["loops"] and f["switches"]), sum(f["cases"] for f in res), sum(1 for f in res if f["loops"]), sum(1 for f in res if f["returns"] > 1)))
    print("\nfunction pointer-param detail:")
    for f in fns_ptr:
        print(" fn %-5d insts=%-5d blocks=%-4d loops=%d returns=%d switch=%d(cases %d) blockers=%s" % (f["id"], f["insts"], f["blocks"], f["loops"], f["returns"], f["switches"], f["cases"], ",".join(f["inline_blockers"]) or "-"))
        for p in f["ptr_params"]:
            print("     p%-2d %-14s %-20s load=%-3d store=%-3d chain=%-3d pass=%-2d origin=%s" % (p["index"], p["storage_class"], p["mode"], p["loads"], p["stores"], p["chains"], p["passed_on"], p["call_site_origin"]))


if __name__ == "__main__":
    main()
