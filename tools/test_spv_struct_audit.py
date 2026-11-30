#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Tests for spv_struct_audit.py. The fixture is assembled in-process (no spirv-as), so it runs offline.
Run with:  python3 tools/test_spv_struct_audit.py
LAGFX_TEST_UBER_FS=<fs.spv> additionally checks the real Uber module facts (255,588 B module of the -13 pair)."""
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import spv_struct_audit as A   # noqa: E402


def ins(op, *ops):
    ws = []
    for x in ops:
        ws.extend(x if isinstance(x, list) else [x])
    return [(len(ws) + 1) << 16 | op] + ws


def lit(s):
    b = s.encode() + b'\0'
    b += b'\0' * (-len(b) % 4)
    return list(struct.unpack('<%dI' % (len(b) // 4), b))


def module():
    # ids: 1 void 2 fnty 3 float 4 v4 5 ptrIn 6 ptrOut 7 in(loc2) 8 out 9 main 10 label A 11 label B 12 load 13 callee
    # 14 input-attachment image type 15 ptr UC 16 var IA(set0 bind5 idx0) 17 var2 (set0 bind5, same kind: sampler type) 18 sampler type 19 ptr 20 21 vars
    w = [0x07230203, 0x00010600, 0, 30, 0]
    for x in (ins(17, 1), ins(17, 40), ins(14, 0, 1),
              ins(15, 4, 9, lit('main'), 7, 8, 16),
              ins(16, 9, 7),
              ins(71, 7, 30, 2), ins(71, 8, 30, 0), ins(71, 16, 33, 5), ins(71, 16, 34, 0), ins(71, 16, 43, 0),
              ins(71, 20, 33, 6), ins(71, 20, 34, 0), ins(71, 21, 33, 6), ins(71, 21, 34, 0),
              ins(19, 1), ins(33, 2, 1), ins(22, 3, 32), ins(23, 4, 3, 4),
              ins(32, 5, 1, 4), ins(32, 6, 3, 4),
              ins(25, 14, 3, 6, 0, 0, 0, 2, 0),    # TypeImage float SubpassData(6) sampled=2
              ins(32, 15, 0, 14), ins(26, 18), ins(32, 19, 0, 18),
              ins(59, 5, 7, 1), ins(59, 6, 8, 3), ins(59, 15, 16, 0), ins(59, 19, 20, 0), ins(59, 19, 21, 0),
              ins(54, 1, 13, 0, 2), ins(248, 22), ins(253), ins(56),
              ins(54, 1, 9, 0, 2), ins(248, 10), ins(61, 4, 12, 7), ins(57, 1, 23, 13), ins(249, 11),
              ins(248, 11), ins(62, 8, 12), ins(253), ins(56)):
        w.extend(x)
    return struct.pack('<%dI' % len(w), *w)


class T(unittest.TestCase):
    def test_fixture(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'm.spv')
            with open(p, 'wb') as fh:
                fh.write(module())
            r = A.audit(p)
        self.assertEqual(r['functions'], 2)
        self.assertEqual(r['call_depth'], 1)
        self.assertFalse(r['recursive'])
        self.assertEqual(len(r['input_attachments']), 1)
        self.assertEqual(r['input_attachments'][0]['binding'], 5)
        self.assertEqual(r['descriptors'].get('sampler'), 2)
        self.assertEqual(len(r['binding_collisions']), 1)
        self.assertEqual(r['binding_collisions'][0]['kinds'], ['sampler', 'sampler'])
        self.assertEqual(r['entry_fn']['blocks'], 2)
        self.assertEqual(len(r['entry_input_loads']), 1)
        self.assertEqual(r['entry_input_loads'][0]['input'], 'Location 2')
        self.assertEqual(r['entry_input_loads'][0]['uses'], 1)
        self.assertTrue(any(o.startswith('fact: binding ALIASING') for o in r['observations']))

    def test_bad_input(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'x.spv')
            with open(p, 'wb') as fh:
                fh.write(b'not spirv at all....')
            with self.assertRaises(ValueError):
                A.audit(p)

    @unittest.skipUnless(os.environ.get('LAGFX_TEST_UBER_FS'), 'no real module given')
    def test_uber(self):
        r = A.audit(os.environ['LAGFX_TEST_UBER_FS'])
        self.assertEqual(r['functions'], 56)
        self.assertEqual(len(r['input_attachments']), 2)
        self.assertEqual(r['facts']['OpImageRead'], 2)
        self.assertEqual(r['facts']['dyn_vector_index_64bit'], 761)


if __name__ == '__main__':
    unittest.main()
