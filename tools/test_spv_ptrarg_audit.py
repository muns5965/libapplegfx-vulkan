#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests for spv_ptrarg_audit.py. The fixture is assembled in-process (no spirv-as), so it runs offline.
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


def module():
    w = [0x07230203, 0x00010500, 0, 100, 0]
    VOID, FNV, FLT, PSB, FNP, BOOL, TRUE, G, CALLEE, P, L0, LD, LOOPFN, ENTRY, E0 = 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12, 13, 20, 30, 31
    w += ins(19, VOID) + ins(33, FNV, VOID) + ins(22, FLT, 32) + ins(32, PSB, 12, FLT) + ins(33, FNP, VOID, PSB) + ins(20, BOOL) + ins(41, BOOL, TRUE) + ins(59, PSB, G, 12)
    # callee(ptr StorageBuffer float p): load p; return   (read-only pointer parameter, one block)
    w += ins(54, VOID, CALLEE, 0, FNP) + ins(55, PSB, P) + ins(248, L0) + ins(61, FLT, LD, P) + ins(253) + ins(56)
    # loop function with two returns (the dispatch-loop shape the inliner refuses)
    w += ins(54, VOID, LOOPFN, 0, FNV) + ins(248, 21) + ins(246, 23, 22, 0) + ins(250, TRUE, 24, 23) + ins(248, 24) + ins(253) + ins(248, 22) + ins(249, 21) + ins(248, 23) + ins(253) + ins(56)
    # entry: call callee(g) twice (same root twice is NOT in one call, so no alias), call loopfn
    w += ins(54, VOID, ENTRY, 0, FNV) + ins(248, E0) + ins(57, VOID, 40, CALLEE, G) + ins(57, VOID, 41, CALLEE, G) + ins(57, VOID, 42, LOOPFN) + ins(253) + ins(56)
    return struct.pack("<%dI" % len(w), *w)


class T(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.NamedTemporaryFile(suffix=".spv", delete=False)
        self.tmp.write(module())
        self.tmp.close()
        self.r = {f["id"]: f for f in A.audit(self.tmp.name)}

    def tearDown(self):
        os.unlink(self.tmp.name)

    def test_pointer_param_is_read_only_storage_buffer(self):
        p = self.r[10]["ptr_params"]
        self.assertEqual(len(p), 1)
        self.assertEqual((p[0]["storage_class"], p[0]["mode"], p[0]["loads"], p[0]["stores"]), ("StorageBuffer", "read-only", 1, 0))
        self.assertEqual(p[0]["call_site_origin"], {"global": 2})

    def test_no_alias_when_one_pointer_argument_per_call(self):
        self.assertEqual(self.r[10]["calls_with_aliased_ptr_args"], 0)

    def test_loop_with_two_returns_is_flagged_as_inline_blocker(self):
        f = self.r[20]
        self.assertEqual((f["loops"], f["returns"]), (1, 2))
        self.assertIn("loop", f["inline_blockers"])
        self.assertTrue(any(b.startswith("return-in-loop-suspect") for b in f["inline_blockers"]))
        self.assertEqual(self.r[10]["inline_blockers"], [])

    def test_real_uber_module_facts(self):
        p = os.environ.get("LAGFX_TEST_UBER_FS")
        if not p:
            self.skipTest("LAGFX_TEST_UBER_FS not set")
        res = A.audit(p)
        self.assertEqual(len(res), 56)
        self.assertEqual(sum(len(f["ptr_params"]) for f in res), 32)
        self.assertEqual(sum(1 for f in res if f["loops"] and f["switches"]), 14)
        self.assertEqual(sum(f["cases"] for f in res), 597)
        sb = [x for f in res for x in f["ptr_params"] if x["storage_class"] == "StorageBuffer"]
        self.assertEqual((len(sb), sum(x["stores"] for x in sb)), (16, 0))
        self.assertEqual(sum(f["calls_with_aliased_ptr_args"] for f in res), 0)


if __name__ == "__main__":
    unittest.main()
