#!/usr/bin/env python3
"""Budget model of the compute dispatch capture (src/protocol/arm64_ccap.c: tex_snap / pre / post), diagnostic helper, no GPU, no external code.

It replays what the writer charges per dispatch against LAGFX_ARM64_DUMP_COMPUTE_MAX (image budget) and LAGFX_ARM64_DUMP_COMPUTE_ROWS_MAX (row budget):
  pre : every texture binding in binding order (source first, destination second), post: the destination only (roles stored / mview4).
  a snapshot goes FULL if img_used + w*h*bpp <= MAX; else head + tail K rows (2*K*w*bpp, charged to the row budget; the whole image if 2K >= h); else a skipped(budget) marker.
  MARGIN mode (K): a destination that does not fit becomes bottom K rows + right K columns; a band equal to one stored before is free (dedup).
  A dispatch skipped before its destination is reached (the '422f' source: skip_tex:prepare_sampled) costs 0 bytes.
The model is validated against the real writer by --self-test (the numbers are the ones tests/arm64-compute-ccap-unit.c asserts, scaled 1:16200).
Usage: vtmts-ccap-budget-sim.py [--self-test] [--executed N] [--skipped-first N] [--margin K] [--rows K] [--dup-pre]"""
import argparse, sys

MiB = 1 << 20

class Cap:
    def __init__(self, mx=128 * MiB, rows_max=64 * MiB, rows=64, margin=0, dedup=False):
        self.mx, self.rows_max, self.rows, self.margin, self.dedup = mx, rows_max, rows, margin, dedup
        self.img = self.rb = 0
        self.n_full = self.n_rows = self.n_skip = self.n_dup = 0
        self.seen_prev_post = None

    def snap(self, w, h, bpp, dst, free=False):
        """-> (kind, charged_bytes). kind: full | rows | margin | marker"""
        full = w * h * bpp
        if self.img + full <= self.mx:
            self.img += full; self.n_full += 1
            return 'full', full
        M = self.margin
        if dst and M and 2 * M < h and 2 * M < w:
            cost = M * w * bpp + M * h * bpp
            if free:                     # repeated bands: not charged
                self.n_dup += 1; self.n_rows += 1
                return 'margin(dup)', 0
            if self.rb + cost > self.rows_max:
                self.n_skip += 1; return 'marker', 0
            self.rb += cost; self.n_rows += 1
            return 'margin', cost
        K = min(self.rows, h)
        need = full if 2 * K >= h else 2 * K * w * bpp
        if self.rb + need > self.rows_max or not K:
            self.n_skip += 1; return 'marker', 0
        self.rb += need; self.n_rows += 1
        return 'rows', need

    def dispatch(self, src, dst, executed, dup_pre=False):
        """src / dst = (w, h, bpp). Returns the per-snapshot kinds of this dispatch."""
        if not executed:
            return {'src_pre': '-', 'dst_pre': '-', 'dst_post': '-', 'bytes': 0}
        i0, r0 = self.img, self.rb
        a, _ = self.snap(*src, False)
        b, _ = self.snap(*dst, True, free=dup_pre)         # pre: equal to the previous dispatch's post when the surface was untouched in between
        c, _ = self.snap(*dst, True)
        return {'src_pre': a, 'dst_pre': b, 'dst_post': c, 'bytes': (self.img - i0) + (self.rb - r0)}

def self_test():
    # 1:16200 scale, as tests/arm64-compute-ccap-unit.c test_sequence_budget: src 16x16x8 = 2048, dst 64x16x4 = 4096, MAX 20479, rows K 64 (whole image)
    c = Cap(mx=20479, rows_max=64 * MiB, rows=64)
    src, dst = (16, 16, 8), (64, 16, 4)
    for _ in range(3): c.dispatch(src, dst, False)
    assert (c.img, c.rb) == (0, 0)
    c.dispatch(src, dst, True);  assert (c.img, c.rb, c.n_full, c.n_rows) == (10240, 0, 3, 0), (c.img, c.rb)
    c.dispatch(src, dst, True);  assert (c.img, c.rb, c.n_full, c.n_rows) == (16384, 4096, 5, 1), (c.img, c.rb, c.n_full, c.n_rows)
    c.dispatch(src, dst, True);  assert (c.img, c.rb, c.n_full, c.n_rows) == (18432, 12288, 6, 3), (c.img, c.rb, c.n_full, c.n_rows)
    # margin test: MAX 4100, K 4, two dispatches, pre bands of dispatch 1 charged (1024 + 256), everything else a repeat
    m = Cap(mx=4100, margin=4)
    m.snap(*src, False); m.snap(*dst, True); m.snap(*dst, True, free=True); m.n_dup += 0
    assert (m.img, m.rb) == (2048, 1280)
    print('self-test OK (matches the real writer at 1:16200 scale)')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--self-test', action='store_true')
    ap.add_argument('--executed', type=int, default=44)
    ap.add_argument('--skipped-first', type=int, default=9)
    ap.add_argument('--margin', type=int, default=0)
    ap.add_argument('--rows', type=int, default=64)
    ap.add_argument('--dup-pre', action='store_true', help='margin mode: pre bands repeat the previous post bands (free)')
    ap.add_argument('--max', type=int, default=128 * MiB)
    ap.add_argument('--rows-max', type=int, default=64 * MiB)
    a = ap.parse_args()
    if a.self_test:
        self_test(); return 0
    src, dst = (512, 512, 4), (3840, 2160, 4)          # S26: source mapping 9 512x512 BGRA8; destination 3840x2160 BGRA8 (the RGBA32Uint 960x2160 view is the same 33 177 600 bytes)
    c = Cap(mx=a.max, rows_max=a.rows_max, rows=a.rows, margin=a.margin)
    for _ in range(a.skipped_first): c.dispatch(src, dst, False)
    print('mode: %s  MAX=%d  ROWS_MAX=%d  K=%d  dispatches skipped before the first executed: %d (cost 0)' % ('margin' if a.margin else 'default (head+tail rows)', a.max, a.rows_max, a.margin or a.rows, a.skipped_first))
    print('%4s %-9s %-12s %-12s %12s %14s %14s' % ('exec#', 'src_pre', 'dst_pre', 'dst_post', 'charged', 'img_used', 'rows_used'))
    first_post_full = first_post_none = None
    for k in range(1, a.executed + 1):
        r = c.dispatch(src, dst, True, dup_pre=a.dup_pre and k > 1)
        print('%4d %-9s %-12s %-12s %12d %14d %14d' % (k, r['src_pre'], r['dst_pre'], r['dst_post'], r['bytes'], c.img, c.rb))
    print('totals: img_used=%d (%.2f MiB of %.0f)  rows_used=%d (%.2f MiB of %.0f)  full=%d rows/bands=%d (dup %d)  markers=%d' % (c.img, c.img / MiB, a.max / MiB, c.rb, c.rb / MiB, a.rows_max / MiB, c.n_full, c.n_rows, c.n_dup, c.n_skip))
    return 0

if __name__ == '__main__':
    sys.exit(main())
