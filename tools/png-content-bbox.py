#!/usr/bin/env python3
# Read-only helper: for every g7_frame_pvg_surface_*.png (host readback frames of a Henge GPU dump) print the bounding box of the non-black content.
# Used to tell a quarter-size picture (bbox (0,0)-(959,539) on a 1920x1080 surface) from a full-size one. Reads PNGs only; changes nothing.
# Usage: python3 -I tools/png-content-bbox.py DUMP_DIR [DUMP_DIR...]
import glob, os, sys
import numpy as np
from PIL import Image
for d in sys.argv[1:]:
    print("##", d)
    for f in sorted(glob.glob(os.path.join(d, "g7_frame_pvg_surface_*.png"))):
        a = np.asarray(Image.open(f).convert("RGB")).astype(int)
        nb = a.sum(2) > 0
        if nb.any():
            ys, xs = np.where(nb)
            bb = "(%d,%d)-(%d,%d)" % (xs.min(), ys.min(), xs.max(), ys.max())
        else:
            bb = "none"
        print("%-72s %dx%d nonblack=%.2f%% bbox=%s" % (os.path.basename(f)[len("g7_frame_pvg_surface_"):], a.shape[1], a.shape[0], 100.0 * nb.mean(), bb))
