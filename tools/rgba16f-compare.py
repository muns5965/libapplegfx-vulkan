#!/usr/bin/env python3
"""Compare raw RGBA16F images (render-replay RR_RAW=1 output vs a capture blob) -- read-only analysis helper.
usage: rgba16f-compare.py W H REF.bin [--ref-bar X,Y] NAME=FILE.raw ...
Prints per file: pixels equal to the reference's bar value, differing pixels / bytes (bit exact), max |diff|, and the pixel values at fixed probe points.
Run as `python3 -I tools/rgba16f-compare.py ...` (no implicit imports from the current directory); used for docs/s26-pass14-draw27-green.md."""
import sys
import numpy as np
def load(p, w, h): return np.fromfile(p, dtype=np.uint8)[:w * h * 8].view(np.float16).reshape(h, w, 4)
def main(argv):
    w, h, ref = int(argv[0]), int(argv[1]), argv[2]
    rest = argv[3:]; bx, by = 1000, 20
    if rest and rest[0] == '--ref-bar': bx, by = map(int, rest[1].split(',')); rest = rest[2:]
    r = load(ref, w, h); bar = r[by, bx]
    print("reference bar value (%d,%d): %s, bar-valued px %d" % (bx, by, r[by, bx].astype(np.float32), int(np.all(r == bar, axis=2).sum())))
    for a in rest:
        name, path = a.split('=', 1); m = load(path, w, h)
        eq = np.all(m == bar, axis=2); d = (m.view(np.uint16) != r.view(np.uint16))
        mx = float(np.abs(m.astype(np.float32) - r.astype(np.float32)).max())
        print("%-8s bar-valued px %7d | differing px %8d, differing 16-bit words %9d | max|diff| %.6g | nonfinite %d" % (name, int(eq.sum()), int(d.any(axis=2).sum()), int(d.sum()), mx, int((~np.isfinite(m.astype(np.float32))).sum())))
        for (x, y) in ((1900, 540), (1000, 20)):
            if x < w and y < h: print("           (%d,%d) = %s   device %s" % (x, y, m[y, x].astype(np.float32), r[y, x].astype(np.float32)))
if __name__ == '__main__': main(sys.argv[1:])
