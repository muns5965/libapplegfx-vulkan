#!/usr/bin/env python3
"""Write-count map of the integer VTMTS consumer (lib c77834ba) over a W x H RGBA32Uint destination (default 960 x 2160 texels = 3840 x 2160 BGRA8).

Input: JSON list of dispatches, each {"name": str, "off": [x, y], "ext": [e0, e1, e2, e3], "groups": [gx, gy], "tg": [32, 32]} (B0 dst offset in WORDS, B1 element 1 floats, grid).
Per dispatch, thread gid = (x, y) writes dst texel (off.x/4 + x, off.y + 2y + r), r = 0, 1, when ext0 <= dst.x <= ext2 and ext1 <= dst.y <= ext3 (inclusive, (uint)floats), exactly as read from the translated SPIR-V
(docs/s26-green-l-tile-geometry.md section 13). Writes outside the destination are counted separately (they are dropped by the hardware/driver).
Output: per-dispatch rectangle and counts, and the union statistics: 0 writes / 1 write / >= 2 writes, plus an optional PGM of the count map (0 = black, 1 = grey, >= 2 = white).
The map is of what the PARAMETERS would write; it is a CPU model of our kernel, not an Apple reference. Real B0/B1 values come from a VTMTS compute capture.
Usage: int-kernel-write-map.py dispatches.json [--dst WxH] [--pgm out.pgm] | --selftest"""
import json, sys
import numpy as np

def run(disp, W, H, pgm=None, logical=False, quiet=False):
    cnt = np.zeros((H, W), np.uint16); outside = 0
    for d in disp:
        ox, oy = d["off"]; e0, e1, e2, e3 = [int(v) for v in d["ext"]]
        gx, gy = d["groups"]; tx, ty = d.get("tg", [32, 32])
        nx, ny = gx * tx, gy * ty
        if logical and d.get("threads_req"):   # the GUEST's logical thread range (threads=1 dispatches): only the requested threads, not the rounded-up groups lagfx runs
            nx = min(nx, int(d["threads_req"][0])); ny = min(ny, int(d["threads_req"][1]))
        xs = ox // 4 + np.arange(nx)
        okx = (xs >= e0) & (xs <= e2)
        n_w = 0; rect = None
        for r in (0, 1):
            ys = oy + 2 * np.arange(ny) + r
            oky = (ys >= e1) & (ys <= e3)
            X = xs[okx]; Y = ys[oky]
            if X.size == 0 or Y.size == 0: continue
            inx = X < W; iny = Y < H
            outside += int(X.size * Y.size - inx.sum() * iny.sum())
            Xi = X[inx]; Yi = Y[iny]
            if Xi.size and Yi.size:
                cnt[np.ix_(Yi, Xi)] += 1; n_w += Xi.size * Yi.size
                rect = (int(Xi.min()), int(Yi.min()) if rect is None else min(rect[1], int(Yi.min())), int(Xi.max()), int(Yi.max()) if rect is None else max(rect[3], int(Yi.max())))
        if not quiet: print("  %-28s texels written %8d  rect(x0,y0,x1,y1)=%s" % (d.get("name", "?"), n_w, rect))
    z = int((cnt == 0).sum()); o = int((cnt == 1).sum()); m = int((cnt >= 2).sum())
    if not quiet: print("union over %dx%d texels: never written %d, written once %d, written >= 2 times %d, writes outside the destination %d" % (W, H, z, o, m, outside))
    if pgm:
        img = np.where(cnt == 0, 0, np.where(cnt == 1, 128, 255)).astype(np.uint8)
        with open(pgm, "wb") as f: f.write(b"P5\n%d %d\n255\n" % (W, H)); f.write(img.tobytes())
    return cnt

def tiles(W_px=3840, H_px=2160, T=512, exclusive_bug=False, only=None):
    """Hypothetical 512-pixel tile split of a W_px x H_px BGRA8 surface: one dispatch per tile, identity transform, 32x32 groups covering the tile."""
    disp = []
    for y0 in range(0, H_px, T):
        for x0 in range(0, W_px, T):
            tw = min(T, W_px - x0); th = min(T, H_px - y0)
            kind = "full" if (tw == T and th == T) else "right" if th == T else "bottom" if tw == T else "corner"
            if only and kind not in only: continue
            tx0, ttw = x0 // 4, tw // 4
            e = [tx0, y0, tx0 + ttw - 1, y0 + th - 1]
            if exclusive_bug: e[2] -= 1; e[3] -= 1   # bounds one texel/row short of the tile (an off-by-one in the guest or in our reading of B1)
            disp.append({"name": "tile(%d,%d) %dx%d" % (x0, y0, tw, th), "off": [x0, y0], "ext": e,
                         "groups": [(ttw + 31) // 32, (th + 63) // 64]})   # threads: ttw texels in x, ceil(th/2) row pairs in y (th odd needs the extra thread)
    return disp

if __name__ == "__main__":
    a = sys.argv[1:]
    if a and a[0] == "--selftest":
        W, H = 960, 2160
        print("hypothesis tiles (inclusive extents): 40 dispatches = 28 full + 4 right + 7 bottom + 1 corner")
        c = run(tiles(), W, H); assert (c == 1).all(), "ideal tiling must cover every texel exactly once"
        print("variant: every extent one texel/row short (an off-by-one bug would look like this)")
        c = run(tiles(exclusive_bug=True), W, H); assert (c == 0).any()
        print("integer consumer only (hypothesis H-28-12-11: right 4 + bottom 7 tiles, no corner, no full tiles)")
        c = run(tiles(only=("right", "bottom")), W, H)
        z = int((c == 0).sum()); o = int((c == 1).sum()); m = int((c >= 2).sum())
        assert (o, z, m) == (231424, 1842176, 0), (o, z, m)
        g = sorted(((t["groups"][0] * t["groups"][1]) for t in tiles(only=("right", "bottom"))))
        assert g.count(16) == 4 and g.count(8) == 7 and sum(g) == 4 * 16 + 7 * 8, g
        print("group counts per dispatch: 4 x 16, 7 x 8 (total 120 per bundle, 480 for 4 bundles)")
        for th in (1, 63, 64, 65, 127, 128, 129):   # grid rounding for odd / boundary heights: groups_y == ceil(ceil(th/2)/32)
            gy = (th + 63) // 64; need = -(-((th + 1) // 2) // 32); assert gy == need, (th, gy, need)
        print("grid rounding checked for heights 1 63 64 65 127 128 129")
        print("OK")
        sys.exit(0)
    W, H = 960, 2160; pgm = None; f = None
    i = 0
    while i < len(a):
        if a[i] == "--dst": W, H = [int(v) for v in a[i + 1].lower().split("x")]; i += 2
        elif a[i] == "--pgm": pgm = a[i + 1]; i += 2
        else: f = a[i]; i += 1
    if not f: print(__doc__); sys.exit(2)
    run(json.load(open(f)), W, H, pgm)
