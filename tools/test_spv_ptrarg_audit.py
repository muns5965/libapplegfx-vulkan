#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests for spv_ptrarg_audit.py. The fixtures are assembled in-process (no spirv-as), so it runs offline.
Run with:  python3 tools/test_spv_ptrarg_audit.py
LAGFX_TEST_UBER_FS=<fs.spv> additionally checks the real Uber module facts (255,588 B module of the -13 pair)."""
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spv_ptrarg_audit as A   # noqa: E402


def ins(op, *ops):
    return [((len(ops) + 1) << 16) | op] + list(ops)


def pack(w):
    return struct.pack("<%dI" % (len(w) + 5), 0x07230203, 0x00010500, 0, 200, 0, *w)


def fn(rid, ftype, params, body):
    w = ins(54, 1, rid, 0, ftype)
    for t, i in params:
        w += ins(55, t, i)
    w += ins(248, rid + 1000)
    for x in body:
        w += x
    return w + ins(253) + ins(56)


# ids: 1 void, 2 void(), 3 float, 4 ptr StorageBuffer float, 5 void(ptr), 6 void(ptr,ptr), 7 bool, 8 const 0 (uint), 9 uint, 12 float 0, 14 true
HEAD = (ins(19, 1) + ins(33, 2, 1) + ins(22, 3, 32) + ins(32, 4, 12, 3) + ins(33, 5, 1, 4) + ins(33, 6, 1, 4, 4) + ins(20, 7) + ins(21, 9, 32, 0) + ins(43, 9, 8, 0)
        + ins(43, 3, 12, 0) + ins(41, 7, 14) + ins(59, 4, 13, 12))   # 13 = global StorageBuffer variable


def module_basic():
    w = list(HEAD)
    w += fn(10, 5, [(4, 11)], [ins(61, 3, 15, 11)])                                       # read-only: one load
    w += fn(20, 2, [], [])
    # loop function with a return INSIDE the loop region (header 21 branches conditionally; 24 returns)
    w += ins(54, 1, 30, 0, 2) + ins(248, 21) + ins(246, 23, 22, 0) + ins(250, 14, 24, 23) + ins(248, 24) + ins(253) + ins(248, 22) + ins(249, 21) + ins(248, 23) + ins(253) + ins(56)
    w += fn(40, 2, [], [ins(57, 1, 41, 10, 13), ins(57, 1, 42, 10, 13), ins(57, 1, 43, 30)])  # entry-like: callee 10 twice with the same root
    return pack(w)


def module_uses():
    w = list(HEAD)
    w += fn(10, 5, [(4, 11)], [ins(62, 11, 12)])                                          # store -> write
    w += fn(20, 5, [(4, 21)], [ins(70, 4, 22, 21, 8), ins(68, 9, 23, 21, 0), ins(61, 3, 24, 22)])   # InBoundsPtrAccessChain(70) + ArrayLength(68) + load through the chain
    w += fn(30, 5, [(4, 31)], [ins(57, 1, 32, 10, 31)])                                   # passes its pointer to a writer: write through the callee
    w += fn(40, 6, [(4, 41), (4, 42)], [ins(63, 41, 42)])                                 # CopyMemory: 41 target, 42 source
    w += fn(50, 5, [(4, 51)], [ins(234, 9, 53, 51, 8, 8, 8)])                             # AtomicIAdd -> write
    w += fn(60, 6, [(4, 61), (4, 62)], [ins(169, 4, 63, 14, 61, 62), ins(61, 3, 64, 63)])   # Select merges two parameters, only loaded
    w += fn(70, 5, [(4, 71)], [ins(251, 71, 8)])                                          # an unclassified use (OpSwitch operand): "other" -> unproven
    return pack(w)


class T(unittest.TestCase):
    def audit(self, data):
        t = tempfile.NamedTemporaryFile(suffix=".spv", delete=False)
        t.write(data)
        t.close()
        try:
            return {f["id"]: f for f in A.audit(t.name)}
        finally:
            os.unlink(t.name)

    def test_opcode_numbers_follow_spirv_headers(self):
        self.assertEqual((A.ACCESS_CHAIN, A.IN_BOUNDS_ACCESS_CHAIN, A.PTR_ACCESS_CHAIN, A.ARRAY_LENGTH, A.IN_BOUNDS_PTR_ACCESS_CHAIN), (65, 66, 67, 68, 70))
        self.assertNotIn(68, A.CHAINS)
        self.assertIn(70, A.CHAINS)

    def test_read_only_pointer_param_and_origin(self):
        r = self.audit(module_basic())
        p = r[10]["ptr_params"][0]
        self.assertEqual((p["storage_class"], p["mode"], p["uses"]), ("StorageBuffer", "read-only", {"load": 1}))
        self.assertEqual(p["call_site_origin"], {"global": 2})

    def test_loop_with_return_inside_the_loop_region(self):
        f = self.audit(module_basic())[30]
        self.assertEqual((f["loops"], f["returns"], f["returns_in_loop"]), (1, 2, 1))
        self.assertTrue(any(b.startswith("return-in-loop") for b in f["inline_blockers"]))

    def test_chain_70_and_array_length_68_are_told_apart(self):
        p = self.audit(module_uses())[20]["ptr_params"][0]
        self.assertEqual(p["uses"].get("array-length"), 1)
        self.assertEqual(p["uses"].get("load"), 1)      # the load through the OpInBoundsPtrAccessChain (70) is seen
        self.assertEqual(p["mode"], "read-only")

    def test_writes_are_found_directly_and_through_calls_copies_and_atomics(self):
        r = self.audit(module_uses())
        self.assertEqual(r[10]["ptr_params"][0]["mode"], "write")
        self.assertEqual(r[30]["ptr_params"][0]["mode"], "write")     # only passes it on to the storing function 10
        self.assertEqual(r[40]["ptr_params"][0]["uses"], {"copy-target": 1})
        self.assertEqual(r[40]["ptr_params"][1]["uses"], {"copy-source": 1})
        self.assertEqual((r[40]["ptr_params"][0]["mode"], r[40]["ptr_params"][1]["mode"]), ("write", "read-only"))
        self.assertEqual(r[50]["ptr_params"][0]["mode"], "write")

    def test_select_merges_parameters_and_unclassified_use_is_unproven(self):
        r = self.audit(module_uses())
        self.assertTrue(all(p["merged_with_other_param"] for p in r[60]["ptr_params"]))
        self.assertTrue(all(p["mode"] == "read-only" for p in r[60]["ptr_params"]))
        self.assertEqual(r[70]["ptr_params"][0]["mode"], "unproven")

    def test_same_root_pair_is_counted(self):
        w = list(HEAD) + fn(40, 6, [(4, 41), (4, 42)], [ins(61, 3, 43, 41)]) + fn(50, 2, [], [ins(57, 1, 51, 40, 13, 13)])
        r = self.audit(pack(w))
        self.assertEqual(r[40]["call_pointer_arg_pairs"], {"same-root": 1})

    def test_real_uber_module_facts(self):
        p = os.environ.get("LAGFX_TEST_UBER_FS")
        if not p:
            self.skipTest("LAGFX_TEST_UBER_FS not set")
        res = A.audit(p)
        self.assertEqual(len(res), 56)
        self.assertEqual(sum(len(f["ptr_params"]) for f in res), 32)
        self.assertEqual(sum(1 for f in res if f["returns_in_loop"]), 14)
        self.assertEqual(sum(1 for f in res if f["dispatch_loops"]), 14)
        self.assertEqual(sum(f["cases"] for f in res if f["dispatch_loops"]), 597)
        sb = [x for f in res for x in f["ptr_params"] if x["storage_class"] == "StorageBuffer"]
        self.assertEqual((len(sb), [x["mode"] for x in sb].count("read-only")), (16, 16))
        pairs = {}
        for f in res:
            for k, v in f["call_pointer_arg_pairs"].items():
                pairs[k] = pairs.get(k, 0) + v
        self.assertNotIn("same-root", pairs)
        self.assertNotIn("shared-binding", pairs)


if __name__ == "__main__":
    unittest.main()
