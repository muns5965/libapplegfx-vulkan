#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
spv_ptrarg_audit.py - host-side audit of pointer parameters and loop/return structure in a translated SPIR-V module (stdlib only, no spirv-tools needed).

Per function it reports:
  * the pointer parameters (storage class) and what the callee does with each one, following the pointer through OpAccessChain / OpInBoundsAccessChain / OpPtrAccessChain /
    OpInBoundsPtrAccessChain / OpCopyObject / OpBitcast / OpPhi / OpSelect and through calls to other functions of the module. Use kinds: load, store, copy-target (OpCopyMemory[Sized]
    destination), copy-source, atomic-write, atomic-load, array-length, passed-on, stored-as-value (the pointer itself is written to memory), other (an opcode this tool does not classify).
    The mode is "write" when any write exists (also through a callee), "unproven" when an unclassified use or an unknown callee exists, "read-only" otherwise, "unused" when nothing uses it.
  * what every call site passes for each pointer parameter (global variable / chain off a global / Function local / the caller's own parameter) and, for the pointer arguments of ONE call,
    whether they have the SAME root variable, DIFFERENT variables that share one (DescriptorSet, Binding), or different roots. Different roots are NOT proven non-aliasing.
  * a control-flow analysis for the inliner question: loop regions (OpLoopMerge header up to its merge block), the number of OpReturn / OpReturnValue / OpKill / OpTerminateInvocation
    that sit INSIDE a loop region, and whether the loop is a "dispatch loop" (an OpSwitch with >= 3 distinct targets in the header block or in a direct successor of the header).
It does not change the module and makes no claim about a driver: it only reports structure. Opcode numbers follow SPIRV-Headers (spirv.h): OpArrayLength = 68, OpInBoundsPtrAccessChain = 70.

usage: spv_ptrarg_audit.py module.spv [--json]
"""
import json
import struct
import sys
from collections import Counter, defaultdict

# SPIRV-Headers unified1 numbers
TYPE_POINTER, VARIABLE, LOAD, STORE, COPY_MEMORY, COPY_MEMORY_SIZED = 32, 59, 61, 62, 63, 64
ACCESS_CHAIN, IN_BOUNDS_ACCESS_CHAIN, PTR_ACCESS_CHAIN, ARRAY_LENGTH, IN_BOUNDS_PTR_ACCESS_CHAIN = 65, 66, 67, 68, 70
FUNCTION, FUNCTION_PARAMETER, FUNCTION_END, FUNCTION_CALL = 54, 55, 56, 57
COPY_OBJECT, BITCAST, SELECT, PHI = 83, 124, 169, 245
LABEL, LOOP_MERGE, SELECTION_MERGE, BRANCH, BRANCH_CONDITIONAL, SWITCH = 248, 246, 247, 249, 250, 251
KILL, RETURN, RETURN_VALUE, UNREACHABLE, TERMINATE_INVOCATION = 252, 253, 254, 255, 4416
DECORATE = 71
DEC_BINDING, DEC_SET = 33, 34
ATOMIC_LOAD, ATOMIC_STORE = 227, 228
ATOMIC_RMW_OPS = set(range(229, 243))   # AtomicExchange .. AtomicXor (result-bearing read-modify-write; the pointer is operand 2)
CHAINS = (ACCESS_CHAIN, IN_BOUNDS_ACCESS_CHAIN, PTR_ACCESS_CHAIN, IN_BOUNDS_PTR_ACCESS_CHAIN)
SC = {0: "UniformConstant", 1: "Input", 2: "Uniform", 3: "Output", 4: "Workgroup", 5: "CrossWorkgroup", 6: "Private", 7: "Function", 8: "Generic", 9: "PushConstant",
      10: "AtomicCounter", 11: "Image", 12: "StorageBuffer"}
RETS = (RETURN, RETURN_VALUE, KILL, TERMINATE_INVOCATION)
SKIP_OTHER = set(CHAINS) | {COPY_OBJECT, BITCAST, SELECT, PHI, LABEL, DECORATE, FUNCTION_CALL, LOAD, STORE, COPY_MEMORY, COPY_MEMORY_SIZED, ARRAY_LENGTH, ATOMIC_LOAD, ATOMIC_STORE} | ATOMIC_RMW_OPS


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
        ins.append((w[i] & 0xFFFF, list(w[i + 1:i + n])))
        i += n
    return ins


def successors(op, a):
    if op == BRANCH:
        return [a[0]]
    if op == BRANCH_CONDITIONAL:
        return [a[1], a[2]]
    if op == SWITCH:
        return [a[1]] + [a[k] for k in range(3, len(a), 2)]
    return []


def loop_info(blocks):
    """Loop regions of one function. blocks: ordered dicts {id, term_op, term_args, loop}."""
    byid = {b["id"]: b for b in blocks}
    succ = {b["id"]: successors(b["term_op"], b["term_args"]) if b["term_op"] else [] for b in blocks}
    loops = []
    for b in blocks:
        if b["loop"] is None:
            continue
        merge = b["loop"][0]
        region, stack = set(), [b["id"]]
        while stack:
            x = stack.pop()
            if x in region or x == merge or x not in byid:
                continue
            region.add(x)
            stack.extend(succ[x])
        rets = sum(1 for x in region if byid[x]["term_op"] in RETS)
        cand = [b["id"]] + list(succ[b["id"]])   # the header is a conditional branch (exit test); the Switch sits in its successor
        dispatch = 0
        for x in cand:
            bb = byid.get(x)
            if bb and bb["term_op"] == SWITCH and x in region and len(set(successors(SWITCH, bb["term_args"]))) >= 3:
                dispatch = 1
        loops.append({"header": b["id"], "blocks": len(region), "returns_inside": rets, "dispatch": dispatch,
                      "switches_inside": sum(1 for x in region if byid[x]["term_op"] == SWITCH)})
    return loops


def audit(path):
    ins = parse(path)
    ptr_type, var_sc, ptype = {}, {}, {}
    dec_set, dec_bind = {}, {}
    functions, by_id = [], {}
    cur = curblk = None
    for op, a in ins:
        if op == TYPE_POINTER:
            ptr_type[a[0]] = (a[1], a[2])
        elif op == DECORATE and len(a) >= 3:
            if a[1] == DEC_SET:
                dec_set[a[0]] = a[2]
            elif a[1] == DEC_BINDING:
                dec_bind[a[0]] = a[2]
        elif op == VARIABLE and cur is None:
            var_sc[a[1]] = a[2]
        elif op == FUNCTION:
            cur = {"id": a[1], "control": a[2], "params": [], "insts": 0, "blocks": [], "body": []}
            functions.append(cur)
            by_id[a[1]] = cur
            curblk = None
        elif cur is not None:
            if op == FUNCTION_END:
                cur = None
                continue
            cur["insts"] += 1
            if op == FUNCTION_PARAMETER:
                cur["params"].append(a[1])
                ptype[a[1]] = a[0]
                continue
            cur["body"].append((op, a))
            if op == VARIABLE:
                var_sc[a[1]] = a[2]
            if op == LABEL:
                curblk = {"id": a[0], "term_op": None, "term_args": [], "loop": None}
                cur["blocks"].append(curblk)
            elif curblk is not None:
                if op == LOOP_MERGE:
                    curblk["loop"] = (a[0], a[1])
                elif op in (BRANCH, BRANCH_CONDITIONAL, SWITCH, RETURN, RETURN_VALUE, KILL, UNREACHABLE, TERMINATE_INVOCATION):
                    curblk["term_op"], curblk["term_args"] = op, a

    for f in functions:
        derived = {p: {k} for k, p in enumerate(f["params"]) if ptype.get(p) in ptr_type}
        merged = set()
        changed = True
        while changed:
            changed = False
            for op, a in f["body"]:
                if op in CHAINS or op in (COPY_OBJECT, BITCAST):
                    srcs = [a[2]]
                elif op == SELECT:
                    srcs = [a[3], a[4]]
                elif op == PHI:
                    srcs = [a[k] for k in range(2, len(a), 2)]
                else:
                    continue
                s = set()
                for x in srcs:
                    s |= derived.get(x, set())
                if op in (SELECT, PHI) and len(s) > 1:
                    merged |= s
                if s and not s <= derived.get(a[1], set()):
                    derived.setdefault(a[1], set()).update(s)
                    changed = True
        f["derived"], f["merged"] = derived, merged
        use = defaultdict(Counter)
        calls = []

        def note(x, kind):
            for k in derived.get(x, ()):
                use[k][kind] += 1
        for op, a in f["body"]:
            if op == LOAD:
                note(a[2], "load")
            elif op == STORE:
                note(a[0], "store")
                note(a[1], "stored-as-value")
            elif op in (COPY_MEMORY, COPY_MEMORY_SIZED):
                note(a[0], "copy-target")
                note(a[1], "copy-source")
            elif op == ATOMIC_LOAD:
                note(a[2], "atomic-load")
            elif op in ATOMIC_RMW_OPS:
                note(a[2], "atomic-write")
            elif op == ATOMIC_STORE:
                note(a[0], "atomic-write")
            elif op == ARRAY_LENGTH:
                note(a[2], "array-length")
            elif op == FUNCTION_CALL:
                calls.append((a[2], a[3:]))
                for x in a[3:]:
                    note(x, "passed-on")
            elif op not in SKIP_OTHER:
                for x in a:
                    if x in derived:
                        note(x, "other")
                        break
        f["use"], f["calls"] = use, calls

    # writes and unclassified uses through the call graph (fixpoint)
    writer, unknown = defaultdict(bool), defaultdict(bool)
    for f in functions:
        for k in range(len(f["params"])):
            u = f["use"].get(k, Counter())
            if u["store"] or u["copy-target"] or u["atomic-write"] or u["stored-as-value"]:
                writer[(f["id"], k)] = True
            if u["other"]:
                unknown[(f["id"], k)] = True
    changed = True
    while changed:
        changed = False
        for f in functions:
            for callee_id, args in f["calls"]:
                callee = by_id.get(callee_id)
                for j, x in enumerate(args):
                    for k in f["derived"].get(x, ()):
                        if callee is None or j >= len(callee["params"]):
                            if not unknown[(f["id"], k)]:
                                unknown[(f["id"], k)] = changed = True
                            continue
                        if writer[(callee["id"], j)] and not writer[(f["id"], k)]:
                            writer[(f["id"], k)] = changed = True
                        if unknown[(callee["id"], j)] and not unknown[(f["id"], k)]:
                            unknown[(f["id"], k)] = changed = True

    origin = defaultdict(lambda: defaultdict(Counter))
    pairs = defaultdict(Counter)
    for f in functions:
        base = {}
        for op, a in f["body"]:
            if op in CHAINS or op in (COPY_OBJECT, BITCAST):
                base[a[1]] = a[2]
        pset = set(f["params"])

        def root(x):
            n = 0
            while x in base and n < 64:
                x = base[x]
                n += 1
            return x
        for callee_id, args in f["calls"]:
            callee = by_id.get(callee_id)
            if callee is None:
                continue
            roots = []
            for j, x in enumerate(args):
                if j < len(callee["params"]) and ptype.get(callee["params"][j]) in ptr_type:
                    r = root(x)
                    kind = ("local" if var_sc.get(r) == 7 else "global") if r in var_sc else ("param" if r in pset else "?")
                    origin[callee_id][j][kind + ("/chain" if x != r else "")] += 1
                    roots.append(r)
            for p in range(len(roots)):
                for q in range(p + 1, len(roots)):
                    if roots[p] == roots[q]:
                        pairs[callee_id]["same-root"] += 1
                    elif roots[p] in dec_bind and roots[q] in dec_bind and (dec_set.get(roots[p], 0), dec_bind[roots[p]]) == (dec_set.get(roots[q], 0), dec_bind[roots[q]]):
                        pairs[callee_id]["shared-binding"] += 1
                    else:
                        pairs[callee_id]["different-root(not proven non-aliasing)"] += 1

    out = []
    for f in functions:
        pp = []
        for k, p in enumerate(f["params"]):
            t = ptype.get(p)
            if t not in ptr_type:
                continue
            u = f["use"].get(k, Counter())
            mode = "write" if writer[(f["id"], k)] else "unproven" if unknown[(f["id"], k)] else "read-only" if sum(u.values()) else "unused"
            pp.append({"index": k, "storage_class": SC.get(ptr_type[t][0], str(ptr_type[t][0])), "mode": mode, "uses": dict(u),
                       "merged_with_other_param": k in f["merged"], "call_site_origin": dict(origin[f["id"]][k])})
        lp = loop_info(f["blocks"])
        in_loop = sum(l["returns_inside"] for l in lp)
        blockers = []
        if in_loop:
            blockers.append("return-in-loop(%d)" % in_loop)
        if any(b["term_op"] in (KILL, TERMINATE_INVOCATION) for b in f["blocks"]):
            blockers.append("kill/terminate")
        if f["control"] & 0x2:
            blockers.append("DontInline")
        sw = [b for b in f["blocks"] if b["term_op"] == SWITCH]
        out.append({"id": f["id"], "insts": f["insts"], "blocks": len(f["blocks"]), "loops": len(lp), "returns": sum(1 for b in f["blocks"] if b["term_op"] in RETS),
                    "returns_in_loop": in_loop, "dispatch_loops": sum(l["dispatch"] for l in lp), "switches": len(sw),
                    "cases": sum(len(successors(SWITCH, b["term_args"])) - 1 for b in sw), "calls": len(f["calls"]), "ptr_params": pp,
                    "inline_blockers": blockers, "call_pointer_arg_pairs": dict(pairs[f["id"]])})
    return out


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    res = audit(sys.argv[1])
    if "--json" in sys.argv:
        print(json.dumps(res, indent=1))
        return
    fns_ptr = [f for f in res if f["ptr_params"]]
    print("functions=%d  with pointer params=%d  pointer params=%d" % (len(res), len(fns_ptr), sum(len(f["ptr_params"]) for f in res)))
    print("pointer params by (storage class, mode):", dict(Counter((p["storage_class"], p["mode"]) for f in fns_ptr for p in f["ptr_params"])))
    print("pointer params merged with another param through Phi/Select:", sum(1 for f in fns_ptr for p in f["ptr_params"] if p["merged_with_other_param"]))
    al = Counter()
    for f in res:
        al.update(f["call_pointer_arg_pairs"])
    print("pointer-argument pairs inside one call (root relation):", dict(al))
    print("functions with a loop: %d; with a dispatch loop (Switch with >=3 targets at the loop head): %d; Switch cases in them: %d" %
          (sum(1 for f in res if f["loops"]), sum(1 for f in res if f["dispatch_loops"]), sum(f["cases"] for f in res if f["dispatch_loops"])))
    print("functions with a Return/Kill INSIDE a loop region (the inliner blocker): %d; functions with >1 return anywhere: %d" %
          (sum(1 for f in res if f["returns_in_loop"]), sum(1 for f in res if f["returns"] > 1)))
    print("\nfunction detail (functions with pointer params or loops):")
    for f in res:
        if not f["ptr_params"] and not f["loops"]:
            continue
        print(" fn %-5d insts=%-5d blocks=%-4d loops=%d dispatch=%d returns=%d in-loop=%d switch=%d(cases %d) blockers=%s" %
              (f["id"], f["insts"], f["blocks"], f["loops"], f["dispatch_loops"], f["returns"], f["returns_in_loop"], f["switches"], f["cases"], ",".join(f["inline_blockers"]) or "-"))
        for p in f["ptr_params"]:
            print("     p%-2d %-14s %-10s uses=%s origin=%s" % (p["index"], p["storage_class"], p["mode"], p["uses"], p["call_site_origin"]))


if __name__ == "__main__":
    main()
