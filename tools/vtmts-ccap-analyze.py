#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline analysis of a VTMTS compute-dispatch capture (LAGFX_ARM64_DUMP_COMPUTE=vtmts).

Reads <dump dir>/index.txt (cap_ccfg / cap_cdisp / cap_cbuf / cap_ctex / cap_csnap / cap_csamp / cap_ccap_sum, formats: docs/vtmts-capture-extension.md,
writer: src/protocol/arm64_ccap.c, loader: src/protocol/arm64_capture_load.c) and the ccap_<hash>.bin blobs, and prints per dispatch the source texture, the inSmp0
sampler state, the constant buffers (extents), the output margins and a verdict table for the four hypotheses of docs/vtmts-capture-analysis-plan.md:

  H1 sampler border / clamp-to-zero      H2 source plane unmaterialised (fmt 541 skipped)
  H3 source content genuinely zero raw   H4 double conversion with LAGFX_422F_RGB541=1

Verdict words: consistent (the data fit the hypothesis' prediction; NOT a proof) / inconsistent (the data contradict the prediction) / cannot tell (the capture lacks what
would decide). 'n/a' = the dispatch wrote no (0,135,0,255) pixel (or did not run), so there is nothing for the hypothesis to explain. The tool never prints a root cause.

Margin records (LAGFX_ARM64_DUMP_COMPUTE_MARGIN, default off): a destination over budget is stored as its bottom rows (scope=rows, y0 + rows) and its
right columns (scope=cols, y0 = 0, rows = image height, x0 = first column, cols = width). Only what the bands hold is judged: a band never proves that
the rest of the image is green-free, so a dispatch with partial destination coverage is 'cannot tell' unless a band shows new green (positive evidence).

Standard library only; run as:  python3 -I tools/vtmts-ccap-analyze.py <dump dir> [options]      self-test: python3 -I tools/vtmts-ccap-analyze.py --self-test
"""
import array
import collections
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

GREEN_BGRA = (0, 135, 0, 255)                      # (B, G, R, A) of the S26 'green L'
GREEN_U32 = 0xFF008700                             # the same as a little-endian BGRA word
HERE = os.path.dirname(os.path.abspath(__file__))
FIXTURES = os.path.join(HERE, '..', 'tests', 'fixtures', 'vtmts-ccap')

# Metal pixel format -> (name, bytes per pixel, channel layout). Only formats the capture can hold for this kernel; anything else is hashed / zero-tested byte-wise only.
FMT = {10: ('R8Unorm', 1, 'r8'), 30: ('RG8Unorm', 2, 'rg8'), 53: ('R32Uint', 4, 'u32'), 55: ('R32Float', 4, 'f32'), 70: ('RGBA8Unorm', 4, 'rgba8'), 71: ('RGBA8Unorm_sRGB', 4, 'rgba8'),
       80: ('BGRA8Unorm', 4, 'bgra8'), 81: ('BGRA8Unorm_sRGB', 4, 'bgra8'), 115: ('RGBA16Float', 8, 'rgba16f'), 123: ('RGBA32Uint', 16, 'raw'), 125: ('RGBA32Float', 16, 'rgba32f'),
       541: ('RGB8_422_2P (assumed name)', 0, 'none')}
VK_ADDR = {0: 'REPEAT', 1: 'MIRRORED_REPEAT', 2: 'CLAMP_TO_EDGE', 3: 'CLAMP_TO_BORDER', 4: 'MIRROR_CLAMP_TO_EDGE'}
VK_BORDER = {0: 'FLOAT_TRANSPARENT_BLACK', 1: 'INT_TRANSPARENT_BLACK', 2: 'FLOAT_OPAQUE_BLACK', 3: 'INT_OPAQUE_BLACK', 4: 'FLOAT_OPAQUE_WHITE', 5: 'INT_OPAQUE_WHITE'}
BORDER_RGB_ZERO = (0, 1, 2, 3)
MTL_ADDR = {0: 'clamp_to_edge', 1: 'mirror_clamp_to_edge', 2: 'repeat', 3: 'mirrored_repeat', 4: 'clamp_to_zero', 5: 'clamp_to_border_color'}
FILT = {0: 'nearest', 1: 'linear'}

CONSISTENT, INCONSISTENT, CANNOT, NA = 'consistent', 'inconsistent', 'cannot tell', 'n/a'


# ----------------------------------------------------------------------------------------------------------------- index parsing
def kv_line(line):
    """('cap_x', {k: v}) like the C loader: whitespace tokens, key=value, tokens without '=' ignored."""
    parts = line.split()
    d = {}
    for t in parts[1:]:
        k, e, v = t.partition('=')
        if e:
            d[k] = v
    return parts[0], d


def u(d, k, base=10):
    try:
        return int(d.get(k, '0'), base)
    except ValueError:
        return 0


class Capture:
    def __init__(self, path):
        self.dir = path
        self.ccfg = None
        self.sum = None
        self.disps = []
        self.cbufs = []
        self.ctexs = []
        self.csnaps = []
        self.csamps = []
        self.ended = None
        self.lines_unknown = 0
        idx = os.path.join(path, 'index.txt')
        with open(idx, 'r', errors='replace') as f:
            for line in f:
                if not line.startswith('cap_'):
                    continue
                kind, d = kv_line(line)
                if kind == 'cap_header':                 # a new run: drop everything parsed so far (same as lagfx_cap_load)
                    self.ccfg = self.sum = self.ended = None
                    self.disps, self.cbufs, self.ctexs, self.csnaps, self.csamps = [], [], [], [], []
                elif kind == 'cap_ccfg':
                    self.ccfg = d
                elif kind == 'cap_ccap_sum':
                    self.sum = d
                elif kind == 'cap_cdisp':
                    self.disps.append(d)
                elif kind == 'cap_cbuf':
                    self.cbufs.append(d)
                elif kind == 'cap_ctex':
                    self.ctexs.append(d)
                elif kind == 'cap_csnap':
                    self.csnaps.append(d)
                elif kind == 'cap_csamp':
                    self.csamps.append(d)
                elif kind == 'cap_end':
                    self.ended = d

    def blob(self, name):
        if not name or name == '-':
            return None
        p = os.path.join(self.dir, name)
        if os.path.basename(name) != name or not os.path.isfile(p):
            return None
        with open(p, 'rb') as f:
            return f.read()

    def of(self, rows, disp):
        return [r for r in rows if u(r, 'disp') == disp]


# ----------------------------------------------------------------------------------------------------------------- pixel / texture helpers
class Snap:
    """The rows a csnap record holds: full image or a head/tail band (tight rows, w*bpp bytes each)."""
    def __init__(self, rec, data):
        self.rec = rec
        self.scope = rec.get('scope', '')
        self.w, self.h, self.bpp = u(rec, 'w'), u(rec, 'h'), u(rec, 'bpp')
        self.y0, self.rows = u(rec, 'y0'), u(rec, 'rows')
        self.x0, self.cols = u(rec, 'x0'), u(rec, 'cols')      # scope=cols only (margin mode): the column band's first column and width
        self.data = data
        self.rowb = (self.cols if self.scope == 'cols' else self.w) * self.bpp

    @property
    def full(self):
        return self.scope in ('full', 'raw_y', 'raw_c') and self.data is not None and len(self.data) == self.rowb * self.h and self.rowb > 0

    def row(self, y):
        if self.data is None or self.rowb == 0:
            return None
        base = 0
        if self.scope in ('full', 'raw_y', 'raw_c'):
            base = y
        elif self.scope == 'rows' and self.y0 <= y < self.y0 + self.rows:
            base = y - self.y0
        else:
            return None
        o = base * self.rowb
        return self.data[o:o + self.rowb] if o + self.rowb <= len(self.data) else None

    def cols_row(self, y):
        """scope=cols: the cols * bpp bytes of row y that the band holds (None outside the band or for any other scope)."""
        if self.scope != 'cols' or self.data is None or self.rowb == 0 or not (self.y0 <= y < self.y0 + self.rows):
            return None
        o = (y - self.y0) * self.rowb
        return self.data[o:o + self.rowb] if o + self.rowb <= len(self.data) else None

    def y_range(self):
        if self.scope in ('full', 'raw_y', 'raw_c'):
            return [(0, self.h)]
        return [(self.y0, self.y0 + self.rows)]


def find_snap(cap, disp, binding, when, scopes):
    for r in cap.of(cap.csnaps, disp):
        if u(r, 'binding') == binding and r.get('when') == when and r.get('scope') in scopes and r.get('status') == 'ok':
            return Snap(r, cap.blob(r.get('file')))
    return None


def find_cols(cap, disp, binding, when):
    """All ok scope=cols bands (margin mode right columns) of one destination and one side (pre / post)."""
    return [Snap(r, cap.blob(r.get('file'))) for r in cap.of(cap.csnaps, disp)
            if u(r, 'binding') == binding and r.get('when') == when and r.get('scope') == 'cols' and r.get('status') == 'ok']


def snap_skip_reason(cap, disp, binding, when):
    out = []
    for r in cap.of(cap.csnaps, disp):
        if u(r, 'binding') == binding and r.get('when') == when and r.get('status') == 'skipped':
            out.append(r.get('reason', '?'))
    return out


def u32_words(b):
    a = array.array('I')
    a.frombytes(b[:len(b) // 4 * 4])
    if sys.byteorder == 'big':
        a.byteswap()
    return a


def half_list(b):
    n = len(b) // 2
    return struct.unpack('<%de' % n, b[:n * 2])


def eff_fmt(t):
    """Metal format of the bytes of a ctex snapshot: a materialised fmt 541 texture (LAGFX_422F_RGB541=1) is a BGRA8 / RGBA8 image (vkfmt 44 / 37), the stored bytes are RGB, not planes."""
    f = u(t, 'mtlfmt')
    if f == 541 and u(t, 'bpp') == 4:
        return {44: 80, 50: 81, 37: 70, 43: 71}.get(u(t, 'vkfmt'), f)
    return f


def decode_channels(fmt_id, data):
    """-> list of 4 per-channel (min, max) in float (r, g, b, a) or None when the format is not decoded here."""
    if fmt_id not in FMT or data is None:
        return None
    kind = FMT[fmt_id][2]
    try:
        if kind == 'rgba16f':
            h = half_list(data)
            ch = [h[i::4] for i in range(4)]
        elif kind in ('rgba8', 'bgra8'):
            ch = [data[i::4] for i in range(4)]
            if kind == 'bgra8':
                ch = [ch[2], ch[1], ch[0], ch[3]]
            ch = [[x / 255.0 for x in c] for c in ch]
        elif kind == 'rgba32f':
            f = struct.unpack('<%df' % (len(data) // 4), data[:len(data) // 4 * 4])
            ch = [f[i::4] for i in range(4)]
        else:
            return None
    except struct.error:
        return None
    out = []
    for c in ch:
        if not len(c):
            return None
        out.append((min(c), max(c)))
    return out


def kernel_rgb(r, g, b):
    """The VTMTS kernel colour math (AIR re-read, docs/s26-vtmts-margin-and-skip-tex.md section 3): v = (g, b - .5, r - .5), full-range BT.601 dots, unorm8 pack; returns (B, G, R, A).
    Float math (the AIR uses half): compare with a tolerance of +-3 per byte."""
    v0, v1, v2 = g, b - 0.5, r - 0.5
    c = (v0 + 1.7725 * v1, v0 - 0.3438 * v1 - 0.7139 * v2, v0 + 1.4023 * v2, 1.0)
    return tuple(int(min(1.0, max(0.0, x)) * 255.0 + 0.5) for x in c)


def close(a, b, tol=3):
    return all(abs(x - y) <= tol for x, y in zip(a, b))


def metal_plane_to_rgb(y, cb, cr):
    """The opt-in LAGFX_422F_RGB541=1 conversion (planar422.h): BT.601 full range, bytes -> RGB bytes (textbook, +-1)."""
    f = lambda x: min(255, max(0, int(round(x))))
    return f(y + 1.402 * (cr - 128)), f(y - 0.344136 * (cb - 128) - 0.714136 * (cr - 128)), f(y + 1.772 * (cb - 128))


# ----------------------------------------------------------------------------------------------------------------- per-dispatch analysis
def fmt_name(fid):
    return FMT[fid][0] if fid in FMT else 'unknown(%d)' % fid


class Disp:
    pass


def analyse_output(cap, d, dst, ext, max_rows):
    """Output texture: green / margin accounting between the pre and post snapshots. ext = (L, T, R, B) in view texels or None."""
    o = {'have_pre': False, 'have_post': False}
    if dst is None:
        return o
    b = u(dst, 'binding')
    pre = find_snap(cap, u(d, 'id'), b, 'pre', ('full', 'rows'))
    post = find_snap(cap, u(d, 'id'), b, 'post', ('full', 'rows'))
    o['pre_skip'] = snap_skip_reason(cap, u(d, 'id'), b, 'pre')
    o['post_skip'] = snap_skip_reason(cap, u(d, 'id'), b, 'post')
    o['have_pre'] = pre is not None and pre.data is not None
    o['have_post'] = post is not None and post.data is not None
    o['pre'], o['post'] = pre, post
    if not o['have_post']:
        return o
    tex_w = post.w                                           # pixels per row of the BGRA stream (mview4: 4 per texel of the RGBA32Uint view)
    o['px_w'], o['px_h'] = tex_w * post.bpp // 4, post.h
    if post.bpp != 4 and post.bpp != 16:
        o['note'] = 'destination bpp %d: only BGRA8 (4) / RGBA32Uint view (16, 4 px per texel) streams are decoded' % post.bpp
        return o
    factor = 4 if post.bpp == 16 else (u(dst, 'w') // u(dst, 'desc_w') if u(dst, 'desc_w') and u(dst, 'w') % u(dst, 'desc_w') == 0 else 4)
    o['factor'] = factor
    pw = post.rowb // 4
    ys = sorted({y for a, bnd in post.y_range() for y in range(a, bnd)})
    if o['have_pre']:
        pys = {y for a, bnd in pre.y_range() for y in range(a, bnd)}
        ys = [y for y in ys if y in pys]
    o['rows_seen'] = len(ys)
    o['complete'] = post.full and (not o['have_pre'] or pre.full)
    g_post = g_pre = g_new = g_in = g_out = changed_out = changed_in = 0
    bb = None
    out_hist = collections.Counter()
    in_hist = collections.Counter()
    stride = max(1, len(ys) // max(1, max_rows))
    for n, y in enumerate(ys):
        rp = post.row(y)
        if rp is None:
            continue
        ap = u32_words(rp)
        gp = ap.count(GREEN_U32)
        g_post += gp
        if gp:
            first = ap.index(GREEN_U32)
            rev = ap[::-1]
            last = len(ap) - 1 - rev.index(GREEN_U32)
            bb = (first, y, last, y) if bb is None else (min(bb[0], first), min(bb[1], y), max(bb[2], last), max(bb[3], y))
        L = T = R = B = None
        if ext:
            L, T, R, B = ext
        x0 = x1 = None
        if ext and T <= y <= B:
            x0, x1 = max(0, int(L) * factor), min(pw, (int(R) + 1) * factor)
        if x0 is not None and x1 > x0:
            g_in += ap[x0:x1].count(GREEN_U32)
            g_out += ap[:x0].count(GREEN_U32) + ap[x1:].count(GREEN_U32)
        elif ext:
            g_out += gp
        else:
            g_in += gp
        if o['have_pre']:
            rq = pre.row(y)
            aq = u32_words(rq) if rq is not None else None
            if aq is not None:
                g_pre += aq.count(GREEN_U32)
                if aq != ap:
                    for x in range(pw):
                        if aq[x] == ap[x]:
                            continue
                        inside = x0 is not None and x0 <= x < x1
                        if inside:
                            changed_in += 1
                        else:
                            changed_out += 1
                        if ap[x] == GREEN_U32 and aq[x] != GREEN_U32:
                            g_new += 1
        if n % stride == 0:
            for x in range(0, pw, 1 if pw <= 256 else 7):
                (in_hist if (x0 is not None and x0 <= x < x1) or (ext is None) else out_hist)[ap[x]] += 1
    # margin mode right-column bands: pixels outside the analysed rows only (the corner is already counted by the rows). Positive evidence only; never a full picture.
    cols_bands = 0
    analysed = set(ys)
    cpre = find_cols(cap, u(d, 'id'), b, 'pre') if o['have_pre'] else []
    for cw in find_cols(cap, u(d, 'id'), b, 'post'):
        cols_bands += 1
        cr = next((p for p in cpre if (p.x0, p.y0, p.rows, p.cols) == (cw.x0, cw.y0, cw.rows, cw.cols) and p.data is not None), None)
        for y in range(cw.y0, cw.y0 + cw.rows):
            if y in analysed:
                continue
            rp = cw.cols_row(y)
            if rp is None:
                continue
            wp = u32_words(rp)
            g_post += wp.count(GREEN_U32)
            if cr is not None:
                rq = cr.cols_row(y)
                if rq is not None:
                    wq = u32_words(rq)
                    g_new += sum(1 for k in range(min(len(wp), len(wq))) if wp[k] == GREEN_U32 and wq[k] != GREEN_U32)
    o.update(cols_bands=cols_bands, g_post=g_post, g_pre=g_pre if o['have_pre'] else None, g_new=g_new if o['have_pre'] else None, g_in=g_in, g_out=g_out, bbox=bb,
             changed_out=changed_out if o['have_pre'] else None, changed_in=changed_in if o['have_pre'] else None, in_hist=in_hist, out_hist=out_hist)
    return o


def bgra_of(w):
    return (w & 255, (w >> 8) & 255, (w >> 16) & 255, (w >> 24) & 255)


def parse_cbufs(cap, did):
    """-> dict idx -> bytes (pre), via the cbuf records of this dispatch."""
    out = {}
    for r in cap.of(cap.cbufs, did):
        if r.get('when') != 'pre':
            continue
        out[u(r, 'idx')] = (r, cap.blob(r.get('file')))
    return out


def coord_envelope(params, nx, ny, src_w, src_h, unnorm):
    """Launch envelope of the sample coordinates: pixel (x4 + i, y2 + row) of thread gid samples at u = X*a + Y*c + tx, v = X*b + Y*d + ty with (a, b, c, d, tx, ty) = the six floats
    at byte 32 of constant buffer 0 (assignment verified on lavapipe by tests/arm64-compute-vtmts-sampler-edge-unit.c; not a Metal oracle). The extents test is ignored (threads outside the
    extents do not store) and the dst offset is not known, so this bounds ALL launched threads, not only the ones that wrote."""
    if params is None or len(params) < 56 or nx <= 0 or ny <= 0:
        return None
    a, b, c, dd, tx, ty = struct.unpack_from('<6f', params, 32)
    lo = [1e30, 1e30]
    hi = [-1e30, -1e30]
    for X in (0, 4 * (nx - 1) + 3):
        for Y in (0, 2 * (ny - 1) + 1):
            for i, val in enumerate((X * a + Y * c + tx, X * b + Y * dd + ty)):
                lo[i] = min(lo[i], val)
                hi[i] = max(hi[i], val)
    if unnorm:                                               # texel coordinates -> normalised for the comparison
        lo = [lo[0] / max(1, src_w), lo[1] / max(1, src_h)]
        hi = [hi[0] / max(1, src_w), hi[1] / max(1, src_h)]
    safe = (lo[0] >= 0.5 / max(1, src_w) and hi[0] <= 1 - 0.5 / max(1, src_w) and lo[1] >= 0.5 / max(1, src_h) and hi[1] <= 1 - 0.5 / max(1, src_h))
    return {'floats': (a, b, c, dd, tx, ty), 'lo': lo, 'hi': hi, 'safe_inside': safe}


def analyse_dispatch(cap, d, max_rows):
    did = u(d, 'id')
    r = Disp()
    r.d, r.id = d, did
    r.ran = d.get('status') == 'ran'
    r.reason = d.get('reason', '?')
    tex = sorted(cap.of(cap.ctexs, did), key=lambda t: u(t, 'idx'))
    r.src = next((t for t in tex if u(t, 'idx') == 0), None)
    r.dst = next((t for t in tex if u(t, 'idx') == 1), None)
    r.src_is_541 = r.src is not None and u(r.src, 'mtlfmt') == 541
    # source snapshots
    r.src_snap = find_snap(cap, did, u(r.src, 'binding'), 'pre', ('full', 'rows')) if r.src else None
    r.src_zero = None            # True / False / None (unknown); False is certain once any non-zero byte is seen, True only for a complete snapshot
    r.src_note = ''
    r.src_stats = None
    if r.src_snap and r.src_snap.data is not None:
        nz = any(r.src_snap.data)
        if nz:
            r.src_zero = False
        elif r.src_snap.full:
            r.src_zero = True
        else:
            r.src_note = 'band only (all zero in the stored rows, other rows not captured)'
        r.src_stats = decode_channels(eff_fmt(r.src), r.src_snap.data)
        r.src_hash = r.src_snap.rec.get('hash')
    # raw 541 planes (only with LAGFX_422F_RGB541=1)
    r.raw = {}
    if r.src:
        for rec in cap.of(cap.csnaps, did):
            if u(rec, 'binding') == u(r.src, 'binding') and rec.get('scope') in ('raw_y', 'raw_c') and rec.get('status') == 'ok':
                r.raw[rec['scope']] = Snap(rec, cap.blob(rec.get('file')))
    r.src_marker = [x.get('reason') for x in cap.of(cap.csnaps, did) if r.src and u(x, 'binding') == u(r.src, 'binding') and x.get('scope') == 'none']
    # samplers: inSmp0 = Metal sampler index 0 (assumption: kernel argument sampler0); all records are listed
    r.samps = sorted(cap.of(cap.csamps, did), key=lambda s: (u(s, 'idx'), u(s, 'binding')))
    r.smp0 = next((s for s in r.samps if u(s, 'idx') == 0), None)
    # constant buffers
    cb = parse_cbufs(cap, did)
    r.cb = cb
    params = cb.get(0, (None, None))[1]
    exts = cb.get(1, (None, None))[1]
    r.params = params
    r.ext = None
    if exts is not None and len(exts) >= 32:
        L, T, R, B = struct.unpack_from('<4f', exts, 16)
        r.ext = (L, T, R, B)
        r.ext0 = struct.unpack_from('<4f', exts, 0)
    # envelope
    g = [u({'v': x}, 'v') for x in d.get('grid', '0,0,0').split(',')] + [0, 0, 0]
    tg = [u({'v': x}, 'v') for x in d.get('tg', '0,0,0').split(',')] + [0, 0, 0]
    nx = g[0] if u(d, 'threads') else g[0] * tg[0]
    ny = g[1] if u(d, 'threads') else g[1] * tg[1]
    r.nthreads = (nx, ny)
    sw, sh = (u(r.src, 'w'), u(r.src, 'h')) if r.src else (0, 0)
    r.env = coord_envelope(params, nx, ny, sw, sh, bool(r.smp0 and u(r.smp0, 'unnorm'))) if r.src and sw and sh else None
    # output
    r.out = analyse_output(cap, d, r.dst, r.ext, max_rows) if r.ran else {'have_pre': False, 'have_post': False}
    # prediction from the source statistics (uniform source only)
    r.pred = None
    if r.src_stats and all(abs(a - b) < 1e-3 for a, b in r.src_stats[:3]):
        r.pred = kernel_rgb(r.src_stats[0][0], r.src_stats[1][0], r.src_stats[2][0])
    r.verdict = verdicts(cap, r)
    return r


def green_producer(r):
    """True / False / None for 'this dispatch wrote (0,135,0,255) pixels'."""
    if not r.ran:
        return False
    o = r.out
    if not o.get('have_post'):
        return None
    if o.get('g_new') is not None:
        if o['g_new'] > 0:
            return True                                       # positive evidence holds even for band-only coverage
        return False if o.get('complete') else None           # bands only: no green in them proves nothing about the rest of the image
    if o.get('g_post', 0) > 0:
        return None                                           # no pre snapshot: green after, origin unknown
    return False if o.get('complete') else None


def verdicts(cap, r):
    """-> {H1..H4: (state, reason)}. Conservative: a state is only inconsistent / consistent when the record supports it."""
    gp = green_producer(r)
    V = {}
    if gp is False:
        why = 'dispatch skipped (%s): wrote nothing' % r.reason if not r.ran else 'dispatch ran but wrote no (0,135,0,255) pixel between the pre and post snapshots'
        for h in ('H1', 'H2', 'H3', 'H4'):
            V[h] = (NA, why)
        return V
    if gp is None:
        if not r.out.get('have_post'):
            why = 'no post snapshot of the destination (%s): cannot tell whether this dispatch wrote the green' % (','.join((r.out.get('post_skip') or []) + (r.out.get('pre_skip') or [])) or 'not captured')
        elif not r.out.get('complete') and not (r.out.get('g_post') or 0):
            why = 'destination snapshots are bands only (rows / right columns): no green in the stored bands, the rest of the image is not captured; cannot tell'
        elif not r.out.get('complete'):
            why = 'destination snapshots are bands only and green is present after the dispatch without a complete pre snapshot: origin unknown; cannot tell'
        else:
            why = 'green present after the dispatch but no pre snapshot: its origin is unknown'
        for h in ('H1', 'H2', 'H3', 'H4'):
            V[h] = (CANNOT, why)
        return V
    # --- H1: sampler border / clamp-to-zero
    s = r.smp0
    if s is None or not u(s, 'decoded') or s.get('source') in ('default_unreadable',):
        V['H1'] = (CANNOT, 'inSmp0 (sampler idx 0) record missing / not decoded')
    else:
        au, av = u(s, 'addr_u'), u(s, 'addr_v')
        border_mode = au == 3 or av == 3
        if not border_mode:
            V['H1'] = (INCONSISTENT, 'inSmp0 addressing is %s/%s (not CLAMP_TO_BORDER): an out-of-range sample returns image texels, not zero (a zero edge texel would be H2/H3, not H1)' % (VK_ADDR.get(au, au), VK_ADDR.get(av, av)))
        elif u(s, 'border') not in BORDER_RGB_ZERO:
            V['H1'] = (INCONSISTENT, 'CLAMP_TO_BORDER with border %s: rgb is not zero' % VK_BORDER.get(u(s, 'border'), u(s, 'border')))
        elif r.src_zero is True:
            V['H1'] = (CANNOT, 'sampler could return a zero border, but the source is already all zero: the zero is explained without H1 (H2/H3 not excluded)')
        elif r.env is None:
            V['H1'] = (CANNOT, 'CLAMP_TO_BORDER + zero border present, but constant buffer 0 / source size missing: cannot bound the coordinates')
        elif r.env['safe_inside']:
            V['H1'] = (INCONSISTENT, 'all launched threads sample at least half a texel inside [0,1] (cbuf-0 affine, launch grid): the border cannot contribute')
        else:
            V['H1'] = (CONSISTENT, 'CLAMP_TO_BORDER + zero border, coordinates of the launch grid reach outside [0,1] (launch envelope only; not shown for the threads inside the extents)')
    # --- H2 / H3: source content zero (host image) / guest plane bytes zero
    if r.src_is_541:
        rawy, rawc = r.raw.get('raw_y'), r.raw.get('raw_c')
        if not r.ran:
            pass
        if rawy and rawc and rawy.data is not None and rawc.data is not None:
            zy, zc = not any(rawy.data), not any(rawc.data)
            V['H3'] = ((CONSISTENT, 'guest Y and CbCr plane bytes are all zero (raw_y / raw_c)') if zy and zc and rawy.full and rawc.full else
                       (INCONSISTENT, 'guest planes hold non-zero bytes (Y zero=%s, CbCr zero=%s)' % (zy, zc)) if not (zy and zc) else (CANNOT, 'plane snapshots are bands, zero only in the stored rows'))
        else:
            V['H3'] = (CANNOT, 'fmt 541 source: no raw Y / CbCr plane bytes in the capture (they exist only with LAGFX_422F_RGB541=1)')
        V['H2'] = (CANNOT, 'fmt 541 dispatch that RAN: the source texture exists only with LAGFX_422F_RGB541=1 (then it is materialised, not skipped); the capture cannot show an unmaterialised plane') if r.ran else (NA, 'skipped')
    else:
        if r.src is None or r.src_snap is None or r.src_snap.data is None:
            V['H2'] = V['H3'] = (CANNOT, 'no source snapshot (%s)' % (','.join(snap_skip_reason(cap, r.id, u(r.src, 'binding'), 'pre')) if r.src else 'no source texture record'))
        elif r.src_zero is False:
            V['H2'] = (INCONSISTENT, 'source image holds non-zero bytes: it was not wholly unmaterialised / zero (a zero sub-region is not excluded)')
            V['H3'] = (INCONSISTENT, 'source image holds non-zero bytes: not wholly zero content (a zero sub-region is not excluded)')
        elif r.src_zero is True:
            note = ' NOT DISCRIMINATING: the snapshot is the host image; zero because the guest wrote zero (H3) or because the host never uploaded the guest bytes (H2) needs the guest bytes'
            V['H2'] = (CONSISTENT, 'source image is all zero.' + note)
            V['H3'] = (CONSISTENT, 'source image is all zero.' + note)
        else:
            V['H2'] = V['H3'] = (CANNOT, r.src_note or 'source snapshot incomplete')
    # --- H4: double conversion
    if not r.src_is_541:
        V['H4'] = (INCONSISTENT, 'source is not a fmt 541 texture (mtlfmt %s): the LAGFX_422F_RGB541 conversion is not involved' % (u(r.src, 'mtlfmt') if r.src else '?'))
    elif not r.ran:
        V['H4'] = (NA, 'skipped')
    elif r.src_stats and r.src_snap and r.src_snap.data is not None:
        mx = max(b for _, b in r.src_stats[:3])
        if mx <= 1.5 / 255.0 and r.src_snap.full:
            V['H4'] = (CONSISTENT, 'the materialised (converted RGB) fmt 541 source is all ~0, i.e. proper YCbCr black (0,128,128) after the host conversion; the kernel then converts again -> (0,135,0)')
        else:
            V['H4'] = (INCONSISTENT, 'the converted source is not ~0 (max channel %.3f): a double-converted black would be needed for the green' % mx)
    else:
        V['H4'] = (CANNOT, 'fmt 541 ran but the converted source snapshot is missing')
    return V


# ----------------------------------------------------------------------------------------------------------------- report
def hexs(h):
    return h if h else '-'


def report_dispatch(cap, r, out):
    d = r.d
    P = lambda s='': out.append(s)
    P('== dispatch %d  exec=%s task=%s seq=%s  status=%s reason=%s  fn=%s kernel=%s  grid=%s tg=%s threads=%s' % (r.id, d.get('exec'), d.get('task'), d.get('seq'), d.get('status'), r.reason, d.get('fn'), d.get('kernel'), d.get('grid'), d.get('tg'), d.get('threads')))
    s = r.src
    if s is None:
        P('  source   : no ctex record for texture idx 0')
    else:
        P('  source   : binding %s ref=%s mapping=%s mtlfmt=%d (%s) %sx%s bpp=%s role=%s surf_fourcc=%s note=%s' % (s.get('binding'), s.get('ref'), s.get('mapping'), u(s, 'mtlfmt'), fmt_name(u(s, 'mtlfmt')), s.get('w'), s.get('h'), s.get('bpp'), s.get('role'), s.get('surf_fourcc'), s.get('note')))
        if r.src_snap and r.src_snap.data is not None:
            st = r.src_stats
            stat = ('min/max r=[%.4f,%.4f] g=[%.4f,%.4f] b=[%.4f,%.4f] a=[%.4f,%.4f]' % tuple(v for p in st for v in p)) if st else 'format not decoded: byte-wise only (min byte %d max byte %d)' % (min(r.src_snap.data), max(r.src_snap.data))
            P('             snapshot scope=%s bytes=%d hash=%s  all_zero=%s  %s %s' % (r.src_snap.scope, len(r.src_snap.data), hexs(r.src_snap.rec.get('hash')), {True: 'YES', False: 'NO', None: 'unknown'}[r.src_zero], stat, r.src_note))
        else:
            P('             no source snapshot%s' % ((' (skipped: %s)' % ','.join(snap_skip_reason(cap, r.id, u(s, 'binding'), 'pre'))) if snap_skip_reason(cap, r.id, u(s, 'binding'), 'pre') else ''))
        if r.src_marker:
            P('             marker: %s' % ','.join(r.src_marker))
        for sc, sn in sorted(r.raw.items()):
            if sn.data is not None:
                P('             %s: %dx%d bytes=%d all_zero=%s min=%d max=%d' % (sc, sn.w, sn.h, len(sn.data), not any(sn.data), min(sn.data), max(sn.data)))
        if u(s, 'mtlfmt') == 541 and not r.raw:
            P('             (fmt 541: planes are only captured with LAGFX_422F_RGB541=1)')
    if not r.samps:
        P('  sampler  : no csamp records')
    for sm in r.samps:
        tag = 'inSmp0' if u(sm, 'idx') == 0 else 'other'
        line = '  sampler  : [%s] binding %s idx %s source=%s table_ref=%s raw_len=%s decoded=%s' % (tag, sm.get('binding'), sm.get('idx'), sm.get('source'), sm.get('table_ref'), sm.get('raw_len'), sm.get('decoded'))
        if u(sm, 'decoded'):
            line += ' | host(Vulkan): min=%s mag=%s addr=%s/%s/%s border=%s unnorm=%s lod=[%s,%s]' % (FILT.get(u(sm, 'min'), sm.get('min')), FILT.get(u(sm, 'mag'), sm.get('mag')), VK_ADDR.get(u(sm, 'addr_u')), VK_ADDR.get(u(sm, 'addr_v')), VK_ADDR.get(u(sm, 'addr_w')), VK_BORDER.get(u(sm, 'border')), sm.get('unnorm'), sm.get('lod_min'), sm.get('lod_max'))
        raw = sm.get('raw_hex', '-')
        if raw not in ('-', '') and len(raw) >= 32:
            st = struct.unpack_from('<I', bytes.fromhex(raw[:32]), 12)[0]
            line += ' | guest word@12=0x%08x INFER addr=%s/%s/%s border=%d norm=%d' % (st, MTL_ADDR.get((st >> 8) & 7), MTL_ADDR.get((st >> 12) & 7), MTL_ADDR.get((st >> 16) & 7), (st >> 20) & 3, st >> 31)
        P(line)
    # constant buffers
    for idx in sorted(r.cb):
        rec, data = r.cb[idx]
        P('  cbuf     : idx %d binding %s ref=%s len=%s hash=%s note=%s%s' % (idx, rec.get('binding'), rec.get('ref'), rec.get('len'), hexs(rec.get('hash')), rec.get('note'), '' if data is not None else ' (bytes not stored)'))
    if r.ext:
        L, T, R, B = r.ext
        P('             extents[1] left=%g top=%g right=%g bottom=%g (view texels; INFER from tests/arm64-compute-vtmts-margin-unit.c: float4 at buffer-1 byte 16)  extents[0]=%s' % (L, T, R, B, ', '.join('%g' % x for x in r.ext0)))
    if r.params is not None and len(r.params) >= 56:
        P('             params: u32@0,@4=%d,%d  floats@32..52 = a,b,c,d,tx,ty = %s' % (struct.unpack_from('<I', r.params, 0)[0], struct.unpack_from('<I', r.params, 4)[0], ', '.join('%.6g' % x for x in struct.unpack_from('<6f', r.params, 32))))
    if r.env:
        P('             launch threads %dx%d: sample-coordinate envelope u=[%.4f,%.4f] v=[%.4f,%.4f] (launch grid, extents ignored) -> %s' % (r.nthreads[0], r.nthreads[1], r.env['lo'][0], r.env['hi'][0], r.env['lo'][1], r.env['hi'][1], 'all samples >= half a texel inside [0,1]' if r.env['safe_inside'] else 'some launched samples reach the border / outside'))
    # output
    dst, o = r.dst, r.out
    if dst is not None:
        P('  output   : binding %s ref=%s mapping=%s mtlfmt=%s %sx%s bpp=%s desc=%sx%s role=%s surf row=%s first=%s alloc=%s' % (dst.get('binding'), dst.get('ref'), dst.get('mapping'), dst.get('mtlfmt'), dst.get('w'), dst.get('h'), dst.get('bpp'), dst.get('desc_w'), dst.get('desc_h'), dst.get('role'), dst.get('surf_row'), dst.get('surf_first'), dst.get('surf_alloc')))
    if not r.ran:
        P('             dispatch did not run: nothing was written')
    elif not o.get('have_post'):
        P('             no post snapshot (%s)' % (','.join(o.get('post_skip') or []) or 'not captured'))
    else:
        P('             rows analysed %d%s; BGRA green (0,135,0,255): pre=%s post=%d newly written=%s; inside extents=%d outside extents=%d bbox(px)=%s' % (o['rows_seen'], '' if o['complete'] else ' (PARTIAL: band snapshots)', o['g_pre'], o['g_post'], o['g_new'], o['g_in'], o['g_out'], o['bbox']))
        if o.get('cols_bands'):
            P('             right-column bands: %d (margin mode; only pixels outside the analysed rows are counted above)' % o['cols_bands'])
        if o.get('changed_out') is not None:
            P('             px changed pre->post: inside extents %d, outside extents (the margin) %d%s' % (o['changed_in'], o['changed_out'], '   <-- the kernel stores only inside the extents; something else wrote the margin' if o['changed_out'] and r.ext else ''))
        top = lambda h: ', '.join('(B%d G%d R%d A%d)x%d' % (bgra_of(k) + (n,)) for k, n in h.most_common(3))
        P('             sampled post colours inside extents: %s' % (top(o['in_hist']) or '-'))
        P('             sampled post colours outside extents: %s' % (top(o['out_hist']) or '-'))
        if r.pred:
            P('             model: uniform source -> kernel output (B,G,R,A) = %s' % (r.pred,))
        if o.get('note'):
            P('             note: %s' % o['note'])
    P('  verdicts :')
    for h, name in (('H1', 'sampler border / clamp-to-zero'), ('H2', 'source unmaterialised (fmt 541 skipped)'), ('H3', 'source raw content zero'), ('H4', 'double conversion (RGB541=1)')):
        st, why = r.verdict[h]
        P('    %s %-40s %-12s %s' % (h, name, st, why))
    P()


def report(cap, max_rows=64):
    out = []
    P = lambda s="": out.append(s)
    P('capture dir: %s' % cap.dir)
    if cap.ccfg:
        P('cap_ccfg: dump=%s max=%s rows=%s skip_kernel=%s' % (cap.ccfg.get('dump'), cap.ccfg.get('max'), cap.ccfg.get('rows'), cap.ccfg.get('skip_kernel')))
    else:
        P('cap_ccfg: ABSENT (no compute capture in this dump; LAGFX_ARM64_DUMP_COMPUTE was off)')
    if cap.sum:
        P('cap_ccap_sum (last): ' + ' '.join('%s=%s' % (k, cap.sum[k]) for k in ('seen', 'recorded', 'ran', 'skipped', 'snap_full', 'snap_rows', 'snap_skipped', 'bytes', 'lost_execs') if k in cap.sum))
    P('cap_end: %s' % (('complete=%s reason=%s' % (cap.ended.get('complete'), cap.ended.get('reason'))) if cap.ended else 'ABSENT (run not closed: process died / killed; the tail of the capture may be missing)'))
    P('dispatch records: %d' % len(cap.disps))
    P()
    res = [analyse_dispatch(cap, d, max_rows) for d in cap.disps]
    for r in res:
        report_dispatch(cap, r, out)
    out.extend(summary(cap, res))
    return '\n'.join(out), res


def summary(cap, res):
    out = []
    P = lambda s="": out.append(s)
    P('== run summary')
    by = collections.Counter((r.d.get('status'), r.reason) for r in res)
    P('dispatches by status/reason: ' + ('; '.join('%s/%s=%d' % (k[0], k[1], n) for k, n in sorted(by.items())) or 'none'))
    sc = collections.Counter((s.get('source'), u(s, 'idx') == 0) for s in cap.csamps)
    P('sampler records by source (inSmp0 = idx 0): ' + ('; '.join('%s%s=%d' % (k[0], '[idx0]' if k[1] else '', n) for k, n in sorted(sc.items())) or 'none'))
    n541 = sum(1 for r in res if r.src_is_541)
    n541_ran = sum(1 for r in res if r.src_is_541 and r.ran)
    P('fmt 541 sources: %d dispatches (%d ran, %d skipped) -> LAGFX_422F_RGB541 is %s in this run' % (n541, n541_ran, n541 - n541_ran, 'EFFECTIVE (a 541 dispatch ran)' if n541_ran else ('not effective (every 541 dispatch skipped)' if n541 else 'not observable (no 541 source)')))
    gp = [r for r in res if green_producer(r)]
    unk = [r for r in res if green_producer(r) is None]
    P('dispatches that wrote (B,G,R,A)=(0,135,0,255) pixels: %d; origin unknown (snapshots missing): %d; of %d ran / %d total' % (len(gp), len(unk), sum(1 for r in res if r.ran), len(res)))
    pre_green = [r for r in res if r.out.get('g_pre')]
    if pre_green:
        P('dispatches whose destination ALREADY held green before they ran: %s (the writer of that green is outside the dispatch it was found in)' % ', '.join(str(r.id) for r in pre_green))
    # chain check: post(k) of a mapping vs pre(k+1)
    last_post = {}
    gaps = []
    for r in res:
        if not (r.dst and r.out.get('have_pre') and r.out.get('have_post')):
            continue
        m = r.dst.get('mapping')
        pre, post = r.out['pre'], r.out['post']
        if pre.full and post.full:
            if m in last_post and last_post[m][1] != pre.rec.get('hash'):
                gaps.append((m, last_post[m][0], r.id))
            last_post[m] = (r.id, post.rec.get('hash'))
    if gaps:
        P('destination changed between captured dispatches (post hash of one != pre hash of the next, same mapping): ' + '; '.join('mapping %s between dispatch %d and %d' % g for g in gaps) + '  -> another writer (guest, render pass, uncaptured dispatch) touched it')
    P()
    P('== hypothesis table (applies to the %d dispatch(es) that wrote green; n/a rows are excluded)' % len(gp))
    P('   consistent = the data fit the prediction (not a proof); inconsistent = the data contradict it; cannot tell = the capture does not decide')
    P('   %-4s %-40s %-12s' % ('', 'hypothesis', 'verdict'))
    names = (('H1', 'sampler border / clamp-to-zero'), ('H2', 'source unmaterialised (fmt 541 skipped)'), ('H3', 'source raw content zero'), ('H4', 'double conversion (RGB541=1)'))
    targets = gp + unk
    for h, name in names:
        if not targets:
            P('   %-4s %-40s %-12s no dispatch in the capture wrote the green: nothing to explain' % (h, name, 'cannot tell'))
            continue
        c = collections.Counter(r.verdict[h][0] for r in targets)
        if len(c) == 1:
            agg = next(iter(c))
        else:
            agg = 'mixed'
        P('   %-4s %-40s %-12s per dispatch: %s' % (h, name, agg, ', '.join('%s=%d' % kv for kv in sorted(c.items()))))
    if not targets:
        P('   => this capture contains no dispatch that WROTE the green (0,135,0,255); it can neither support nor exclude any hypothesis about the writer. ' + ('All dispatches were skipped.' if res and not any(r.ran for r in res) else ''))
    else:
        P('   => these are per-dispatch consistency checks of the capture only; they do not name a root cause. When two hypotheses are both consistent the table says so; do not read a single "consistent" as proof.')
    P()
    P('== data gaps')
    gaps = []
    if not cap.disps:
        gaps.append('no cap_cdisp records')
    if cap.sum and u(cap.sum, 'snap_skipped'):
        gaps.append('%d snapshot(s) skipped (budget / unsupported / readback)' % u(cap.sum, 'snap_skipped'))
    if cap.sum and u(cap.sum, 'lost_execs'):
        gaps.append('%d exec(s) lost' % u(cap.sum, 'lost_execs'))
    miss = sum(1 for r in res if r.ran and not r.out.get('have_post'))
    if miss:
        gaps.append('%d ran dispatch(es) without a post snapshot of the destination' % miss)
    if any(r.src_is_541 and not r.raw for r in res):
        gaps.append('fmt 541 source bytes (raw Y / CbCr planes) absent: only the descriptor marker exists unless LAGFX_422F_RGB541=1 was set')
    part = [r.id for r in res if r.ran and r.out.get('have_post') and not r.out.get('complete')]
    if part:
        gaps.append('dispatch(es) %s: destination captured as bands only (margin / budget): a dispatch with no green in its bands is NOT shown green-free' % ', '.join(str(i) for i in part))
    if cap.ended is None:
        gaps.append('cap_end missing (incomplete run)')
    out.extend('  - ' + g for g in gaps) if gaps else P('  none detected by the tool')
    return out


# ----------------------------------------------------------------------------------------------------------------- synthetic writer (mirrors src/protocol/arm64_ccap.c line formats)
class Synth:
    """Writes index.txt + ccap_*.bin in the exact key order of write_exec() in arm64_ccap.c (checked against the real fixture by the self-test)."""
    def __init__(self, path, mode='vtmts'):
        self.p = path
        os.makedirs(path, exist_ok=True)
        self.lines = ['cap_header version=1 byte_order=le',
                      'cap_ccfg dump=%s max=134217728 rows=64 rows_max=67108864 buf_max=65536 buf_total=33554432 skip_kernel=- (synthetic)' % mode]
        self.n = 0

    def put(self, data):
        h = hashlib.sha1(data).hexdigest()[:16]
        with open(os.path.join(self.p, 'ccap_%s.bin' % h), 'wb') as f:
            f.write(data)
        return h, 'ccap_%s.bin' % h

    def snap(self, disp, binding, when, scope, data, w, h, bpp, y0=0, rows=None, status='ok', reason='-'):
        if status == 'ok':
            hh, fn = self.put(data)
            self.lines.append('cap_csnap disp=%d binding=%d when=%s scope=%s status=ok reason=- y0=%d rows=%d w=%d h=%d bpp=%d bytes=%d full=%d hash=%s file=%s' % (disp, binding, when, scope, y0, rows if rows is not None else h, w, h, bpp, len(data), w * h * bpp, hh, fn))
        else:
            self.lines.append('cap_csnap disp=%d binding=%d when=%s scope=%s status=skipped reason=%s y0=0 rows=0 w=%d h=%d bpp=%d bytes=0 full=0 hash=0000000000000000 file=-' % (disp, binding, when, scope, reason, w, h, bpp))

    def band(self, disp, binding, when, scope, data, w, h, bpp, y0, rows, x0=None, cols=None):
        """A margin-mode band exactly as arm64_ccap.c writes it (scope=rows: no x0 / cols keys; scope=cols: x0 and cols appended at the end of the line)."""
        hh, fn = self.put(data)
        xs = ' x0=%d cols=%d' % (x0, cols) if cols else ''
        self.lines.append('cap_csnap disp=%d binding=%d when=%s scope=%s status=ok reason=- y0=%d rows=%d w=%d h=%d bpp=%d bytes=%d full=%d hash=%s file=%s%s' % (disp, binding, when, scope, y0, rows, w, h, bpp, len(data), w * h * bpp, hh, fn, xs))

    def dispatch(self, status='ran', reason='ok', grid=(1, 1, 1), tg=(32, 32, 1), params=None, ext=None, src=None, dst=None, samp0=None, samp1='unset', extra_snaps=()):
        """src = dict(mtlfmt, w, h, bpp, data, role, mapping, fourcc); dst = dict(w px, h, data_pre, data_post, desc_w, desc_h, mapping); samp0 = dict(addr, border, source, decoded)."""
        self.n += 1
        i = self.n
        self.lines.append('cap_cdisp id=%d exec=1 task=1 seq=%d status=%s reason=%s kernel=main fn=VTMTSComputeFunction spv_hash=e0ed19dda1d8706f blob_hash=6bb20a6b2c1ac393 lib_hash=001f7eb4d1e963ee pipe_ref=9 grid=%d,%d,%d tg=%d,%d,%d threads=0 dispatch_type=0 nbuf=4 ntex=2 nsamp=2' % ((i, i, status, reason) + tuple(grid) + tuple(tg)))
        pbuf = params if params is not None else bytes(512)
        ebuf = bytearray(64)
        if ext:
            struct.pack_into('<4f', ebuf, 16, *ext)
        for idx, (bind, data) in enumerate(((3, pbuf), (4, bytes(ebuf)), (5, bytes(16)), (6, bytes(16)))):
            if status == 'ran':
                hh, fn = self.put(data)
                self.lines.append('cap_cbuf disp=%d binding=%d idx=%d ref=%d gen=0 off=0 length=%d writable=0 when=pre len=%d hash=%s file=%s note=ok' % (i, bind, idx, idx + 3, len(data), len(data), hh, fn))
            else:
                self.lines.append('cap_cbuf disp=%d binding=%d idx=%d ref=%d gen=0 off=0 length=0 writable=0 when=pre len=0 hash=0000000000000000 file=- note=not_reached' % (i, bind, idx, idx + 3))
        s = src
        if s['role'] == 'unresolved':
            self.lines.append('cap_ctex disp=%d binding=0 idx=0 ref=1 gen=0 mapping=%d mtlfmt=%d vkfmt=0 w=0 h=0 bpp=0 desc_w=0 desc_h=0 role=unresolved plane=0 surf_fourcc=%08x surf_w=0 surf_h=0 surf_row=0 surf_first=0 surf_alloc=0 c_first=0 c_row=0 note=prepare_sampled' % (i, s.get('mapping', 0), s['mtlfmt'], s.get('fourcc', 0)))
            self.lines.append('cap_csnap disp=%d binding=0 when=pre scope=none status=skipped reason=unsupported_fmt_541 y0=0 rows=0 w=0 h=0 bpp=0 bytes=0 full=0 hash=0000000000000000 file=-' % i)
        else:
            self.lines.append('cap_ctex disp=%d binding=0 idx=0 ref=1 gen=1 mapping=%d mtlfmt=%d vkfmt=%d w=%d h=%d bpp=%d desc_w=0 desc_h=0 role=%s plane=0 surf_fourcc=%08x surf_w=0 surf_h=0 surf_row=%d surf_first=0 surf_alloc=0 c_first=0 c_row=0 note=-' % (i, s.get('mapping', 0), s['mtlfmt'], s.get('vkfmt', 97), s['w'], s['h'], s['bpp'], s['role'], s.get('fourcc', 0), s['w'] * s['bpp']))
            if s.get('data') is not None:
                self.snap(i, 0, 'pre', 'full', s['data'], s['w'], s['h'], s['bpp'])
            for scope, (data, w, h, bpp) in (s.get('raw') or {}).items():
                self.snap(i, 0, 'pre', scope, data, w, h, bpp)
        d = dst
        self.lines.append('cap_ctex disp=%d binding=1 idx=1 ref=2 gen=2 mapping=%d mtlfmt=123 vkfmt=44 w=%d h=%d bpp=4 desc_w=%d desc_h=%d role=mview4 plane=0 surf_fourcc=42475241 surf_w=%d surf_h=%d surf_row=%d surf_first=0 surf_alloc=%d c_first=0 c_row=0 note=-' % (i, d['mapping'], d['w'], d['h'], d['w'] // 4, d['h'], d['w'], d['h'], d['w'] * 4, d['w'] * 4 * d['h']))
        if status == 'ran':
            if d.get('pre') is not None:
                self.snap(i, 1, 'pre', 'full', d['pre'], d['w'], d['h'], 4)
            if d.get('post') is not None:
                self.snap(i, 1, 'post', 'full', d['post'], d['w'], d['h'], 4)
            elif d.get('bands') is None:
                self.snap(i, 1, 'post', 'none', b'', d['w'], d['h'], 4, status='skipped', reason='budget')
            for (when, scope, data, y0, rows, x0, cols) in d.get('bands') or ():   # margin mode: (when, scope, bytes, y0, rows, x0, cols)
                self.band(i, 1, when, scope, data, d['w'], d['h'], 4, y0, rows, x0, cols)
        for scope in extra_snaps:
            pass
        sm = samp0
        if sm is None or sm.get('source') == 'default_unset':
            self.lines.append('cap_csamp disp=%d binding=2 idx=0 source=default_unset table_ref=0 raw_len=0 raw_hex=- decoded=1 min=1 mag=1 mip=0 addr_u=2 addr_v=2 addr_w=2 border=0 unnorm=0 aniso=0 lod_min=0 lod_max=1000' % i)
        else:
            st = 0x84000005 | (sm.get('mtl_addr', 0) << 8) | (sm.get('mtl_addr', 0) << 12) | (sm.get('mtl_addr', 0) << 16)
            raw = struct.pack('<IIIIIff', 3, 36, 10, st, 0, 0.0, 3.4e38)[:32].hex()
            self.lines.append('cap_csamp disp=%d binding=2 idx=0 source=table table_ref=10 raw_len=36 raw_hex=%s decoded=%d min=1 mag=1 mip=0 addr_u=%d addr_v=%d addr_w=%d border=%d unnorm=0 aniso=0 lod_min=0 lod_max=0.25' % (i, raw, sm.get('decoded', 1), sm['addr'], sm['addr'], sm['addr'], sm.get('border', 0)))
        self.lines.append('cap_csamp disp=%d binding=7 idx=4294967295 source=default_unset table_ref=0 raw_len=0 raw_hex=- decoded=1 min=1 mag=1 mip=0 addr_u=2 addr_v=2 addr_w=2 border=0 unnorm=0 aniso=0 lod_min=0 lod_max=1000' % i)
        return i

    def close(self):
        ran = sum(1 for l in self.lines if l.startswith('cap_cdisp') and 'status=ran' in l)
        self.lines.append('cap_ccap_sum seen=%d recorded=%d ran=%d skipped=%d snap_full=0 snap_rows=0 snap_skipped=0 bytes=0 bytes_img=0 bytes_rows=0 bytes_buf=0 max=134217728 rows_max=67108864 buf_total=33554432 lost_execs=0' % (self.n, self.n, ran, self.n - ran))
        self.lines.append('cap_end reason=synthetic complete=1 flush=ok execs_begun=0 execs_done=0 execs_failed=0 execs_dropped=0 jobs_discarded=0 stop_reason=still_running')
        with open(os.path.join(self.p, 'index.txt'), 'w') as f:
            f.write('\n'.join(self.lines) + '\n')


def px_bytes(bgra, n):
    return struct.pack('<4B', *bgra) * n


def half_px(r, g, b, a=1.0):
    return struct.pack('<4e', r, g, b, a)


# ----------------------------------------------------------------------------------------------------------------- self-test
def self_test(binary=None):
    import shutil
    fails = []

    def check(c, msg):
        if not c:
            fails.append(msg)
            print('FAIL: ' + msg)

    tmp = tempfile.mkdtemp(prefix='vtmts-ccap-selftest-')
    try:
        # ---- 1. fixtures written by the REAL C writer (tests/arm64-compute-ccap-unit.c): committed copies, or a fresh run of the test binary
        fx = {}
        if binary:
            before = set(os.listdir('/tmp'))
            subprocess.run([binary], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=300)
            for n in sorted(set(os.listdir('/tmp')) - before):
                dp = os.path.join('/tmp', n)
                if n.startswith('lagfx-ccap-') and os.path.isfile(os.path.join(dp, 'index.txt')):
                    txt = open(os.path.join(dp, 'index.txt')).read()
                    if 'status=ran' in txt and 'max=134217728' in txt and 'skip_kernel=-' in txt and 'ran' not in fx and 'role=mview4' in txt and 'scope=full' in txt and 'when=post' in txt:
                        fx['ran'] = dp
                    elif 'skip_tex:prepare_sampled' in txt:
                        fx['skip541'] = dp
            check('ran' in fx and 'skip541' in fx, 'could not find the fixtures of a fresh run of %s' % binary)
        else:
            fx = {k: os.path.join(FIXTURES, k) for k in ('ran', 'skip541')}
        cap = Capture(fx['ran'])
        text, res = report(cap)
        check(len(res) == 1 and res[0].ran, 'ran fixture: one dispatch that ran')
        r = res[0]
        check(r.src_stats is not None and abs(r.src_stats[0][0] - 0.75) < 1e-3 and abs(r.src_stats[1][1] - 0.625) < 1e-3 and abs(r.src_stats[2][0] - 0.375) < 1e-3, 'ran fixture: source min/max = (0.75,0.625,0.375) uniform: %r' % (r.src_stats,))
        check(r.src_zero is False, 'ran fixture: source is not all zero')
        check(r.smp0 is not None and r.smp0.get('source') == 'table' and u(r.smp0, 'addr_u') == 2, 'ran fixture: inSmp0 is the table sampler with CLAMP_TO_EDGE')
        check(r.ext == (2.0, 3.0, 11.0, 12.0), 'ran fixture: extents [1] = 2,3,11,12 (%r)' % (r.ext,))
        check(r.pred is not None and close(r.pred, (  # the margin test's model pixel
            int(min(1, max(0, 0.625 + 1.7725 * (0.375 - 0.5))) * 255 + .5), int(min(1, max(0, 0.625 - 0.3438 * (0.375 - 0.5) - 0.7139 * (0.75 - 0.5))) * 255 + .5), int(min(1, max(0, 0.625 + 1.4023 * (0.75 - 0.5))) * 255 + .5), 255)), 'ran fixture: kernel model pixel')
        o = r.out
        check(o.get('have_pre') and o.get('have_post') and o.get('changed_out') == 0 and o.get('changed_in', 0) > 0, 'ran fixture: margin (outside extents) untouched, interior changed: %r' % ({k: o.get(k) for k in ('changed_out', 'changed_in')},))
        check(o.get('g_post') == 0 and o.get('g_new') == 0, 'ran fixture: no green written')
        check(all(v[0] == NA for v in r.verdict.values()), 'ran fixture: all hypotheses n/a (nothing green to explain)')
        check('no dispatch in the capture wrote the green' in text, 'ran fixture: summary says nothing wrote the green')
        cap5 = Capture(fx['skip541'])
        text5, res5 = report(cap5)
        r5 = res5[0]
        check(not r5.ran and r5.src_is_541 and 'unsupported_fmt_541' in r5.src_marker, 'skip541 fixture: skipped 541 source with marker')
        check(all(v[0] == NA for v in r5.verdict.values()), 'skip541 fixture: all n/a (a skipped dispatch writes nothing)')
        check('not effective' in text5 and 'All dispatches were skipped' in text5, 'skip541 fixture: summary says RGB541 not effective / all skipped')

        # ---- 2. the synthetic writer produces the same key sets as the real C writer (format drift guard)
        s = Synth(os.path.join(tmp, 'keys'))
        W = 64
        s.dispatch(params=bytes(512), ext=(0, 0, 15, 15), src=dict(mtlfmt=115, w=16, h=16, bpp=8, data=half_px(.5, .5, .5) * 256, role='sampled'), dst=dict(mapping=7, w=W, h=16, pre=bytes(W * 16 * 4), post=bytes(W * 16 * 4)), samp0=dict(addr=2, border=0))
        s.close()
        sc = Capture(s.p)
        for kind, a, b in (('cdisp', sc.disps, cap.disps), ('cbuf', sc.cbufs, cap.cbufs), ('ctex', sc.ctexs, cap.ctexs), ('csnap', sc.csnaps, cap.csnaps), ('csamp', sc.csamps, cap.csamps)):
            check(a and b and set(a[0]) == set(b[0]), 'writer drift: %s keys differ: %s vs %s' % (kind, sorted(set(a[0]) ^ set(b[0])) if a and b else '?', ''))
        check(set(sc.sum) == set(cap.sum), 'writer drift: ccap_sum keys differ')

        # ---- 3. scenarios
        def scenario(name, src, samp, out_px, ext=(0, 0, 3, 7), params=None, pre_px=(0, 0, 0, 0), grid=(1, 1, 1), tg=(4, 4, 1), reason='ok', status='ran'):
            Wp, H = 16, 8                                            # BGRA stream 16 px = 4 texels, 8 rows
            pre = px_bytes(pre_px, Wp * H)
            post = px_bytes(out_px, Wp * H) if out_px else None
            sy = Synth(os.path.join(tmp, name))
            sy.dispatch(status=status, reason=reason, grid=grid, tg=tg, params=params, ext=ext, src=src, dst=dict(mapping=2, w=Wp, h=H, pre=pre, post=post), samp0=samp)
            sy.close()
            c = Capture(sy.p)
            return analyse_dispatch(c, c.disps[0], 64), report(c)[0]

        def aff(a=1 / 16, b=0.0, c=0.0, d=1 / 16, tx=0.5 / 16, ty=0.5 / 16):
            p = bytearray(512)
            struct.pack_into('<6f', p, 32, a, b, c, d, tx, ty)
            return bytes(p)

        nz = dict(mtlfmt=115, w=16, h=16, bpp=8, data=half_px(.75, .625, .375) * 256, role='sampled')
        zero = dict(mtlfmt=115, w=16, h=16, bpp=8, data=bytes(2048), role='sampled')
        # S1 border sampler, non-zero source, coordinates reaching out of range, green written: H1 consistent, H2/H3 inconsistent, H4 inconsistent
        r1, _ = scenario('s1', nz, dict(addr=3, border=0, mtl_addr=4), GREEN_BGRA, params=aff(a=1 / 4, d=1 / 4), grid=(1, 1, 1), tg=(8, 8, 1))
        check(green_producer(r1) is True, 'S1: green producer')
        check([r1.verdict[h][0] for h in ('H1', 'H2', 'H3', 'H4')] == [CONSISTENT, INCONSISTENT, INCONSISTENT, INCONSISTENT], 'S1 verdicts: %r' % {h: r1.verdict[h][0] for h in r1.verdict})
        # S1b same but the launch envelope stays inside the texture: H1 inconsistent
        r1b, _ = scenario('s1b', nz, dict(addr=3, border=0), GREEN_BGRA, params=aff(a=1 / 64, d=1 / 64, tx=0.25, ty=0.25), tg=(4, 4, 1))
        check(r1b.verdict['H1'][0] == INCONSISTENT and r1b.env and r1b.env['safe_inside'], 'S1b: border sampler but all samples inside -> H1 inconsistent: %r' % (r1b.verdict['H1'],))
        # S2 clamp-to-edge sampler, non-zero source, green anyway: H1 inconsistent, H2/H3 inconsistent: nothing explains it (the tool must not invent a cause)
        r2, t2 = scenario('s2', nz, dict(addr=2, border=0), GREEN_BGRA, params=aff())
        check([r2.verdict[h][0] for h in ('H1', 'H2', 'H3', 'H4')] == [INCONSISTENT] * 4, 'S2: no hypothesis fits: %r' % {h: r2.verdict[h][0] for h in r2.verdict})
        check('do not name a root cause' in t2 or 'do not read a single' in t2, 'S2: summary disclaims a root cause')
        # S3 all-zero source + clamp: H2 and H3 consistent but flagged non-discriminating; H1 inconsistent
        r3, t3 = scenario('s3', zero, dict(addr=2, border=0), GREEN_BGRA, params=aff())
        check(r3.verdict['H2'][0] == CONSISTENT and r3.verdict['H3'][0] == CONSISTENT and 'NOT DISCRIMINATING' in r3.verdict['H2'][1] and r3.verdict['H1'][0] == INCONSISTENT, 'S3 verdicts: %r' % {h: r3.verdict[h][0] for h in r3.verdict})
        # S3b all-zero source + border sampler: H1 cannot tell
        r3b, _ = scenario('s3b', zero, dict(addr=3, border=0), GREEN_BGRA, params=aff(a=1 / 4, d=1 / 4))
        check(r3b.verdict['H1'][0] == CANNOT, 'S3b: zero source + border sampler -> H1 cannot tell')
        # S4 default sampler (source default_unset): CLAMP_TO_EDGE -> H1 inconsistent
        r4, _ = scenario('s4', nz, None, GREEN_BGRA, params=aff())
        check(r4.verdict['H1'][0] == INCONSISTENT and 'CLAMP_TO_EDGE' in r4.verdict['H1'][1], 'S4: default sampler (CLAMP_TO_EDGE) -> H1 inconsistent (%r)' % (r4.verdict['H1'],))
        # S5 post snapshot missing (budget): everything cannot tell
        r5b, _ = scenario('s5', nz, dict(addr=3, border=0), None, params=aff())
        check(all(v[0] == CANNOT for v in r5b.verdict.values()), 'S5: missing post snapshot -> all cannot tell: %r' % {h: r5b.verdict[h][0] for h in r5b.verdict})
        # S6 green already in the destination before the dispatch, unchanged: not a writer
        r6, t6 = scenario('s6', nz, dict(addr=3, border=0), GREEN_BGRA, pre_px=GREEN_BGRA, params=aff())
        check(green_producer(r6) is False and all(v[0] == NA for v in r6.verdict.values()) and r6.out['g_pre'] > 0 and 'ALREADY held green' in t6, 'S6: pre-existing green is not attributed to the dispatch')
        # S7 skipped dispatch
        r7, _ = scenario('s7', nz, dict(addr=3, border=0), None, params=aff(), status='skipped', reason='skip_tex:prepare_sampled')
        check(all(v[0] == NA for v in r7.verdict.values()), 'S7: skipped -> n/a')
        # S8 fmt 541 with RGB541=1 effective: converted source ~0 (proper black), output green -> H4 consistent, H3 inconsistent when raw planes show (0,128,128)
        black_rgb = dict(mtlfmt=541, vkfmt=44, w=16, h=16, bpp=4, data=px_bytes((0, 0, 0, 255), 256), role='sampled', mapping=1, fourcc=0x34323266,
                         raw={'raw_y': (bytes(256), 16, 16, 1), 'raw_c': (bytes([128]) * 256, 8, 16, 2)})
        r8, _ = scenario('s8', black_rgb, dict(addr=2, border=0), GREEN_BGRA, params=aff())
        check(r8.src_is_541 and r8.verdict['H4'][0] == CONSISTENT, 'S8: converted source ~0 + green -> H4 consistent: %r' % (r8.verdict['H4'],))
        check(r8.verdict['H3'][0] == INCONSISTENT, 'S8: raw planes (0, 128) are not zero -> H3 inconsistent: %r' % (r8.verdict['H3'],))
        # S9 fmt 541 raw all-zero planes -> H3 consistent
        z541 = dict(black_rgb, raw={'raw_y': (bytes(256), 16, 16, 1), 'raw_c': (bytes(256), 8, 16, 2)})
        r9, _ = scenario('s9', z541, dict(addr=2, border=0), GREEN_BGRA, params=aff())
        check(r9.verdict['H3'][0] == CONSISTENT, 'S9: raw all-zero planes -> H3 consistent: %r' % (r9.verdict['H3'],))
        # kernel model sanity (documented table of tests/planar422-541-expected-unit.c)
        check(kernel_rgb(0, 0, 0) == (0, 135, 0, 255), 'kernel model: zero sample -> (B,G,R,A) = (0,135,0,255)')
        check(close(kernel_rgb(1, 1, 1), (255, 120, 255, 255), 1), 'kernel model: white sample -> (255,120,255)')
        yuv_black = kernel_rgb(*(c / 255.0 for c in (128, 0, 128)))  # (r,g,b)=(Cr,Y,Cb) of video-free black Y=0 Cb=Cr=128
        check(close(yuv_black, (1, 0, 1, 255), 1), 'kernel model: raw YCbCr (0,128,128) -> (1,0,1), NOT green: %r' % (yuv_black,))
        # ---- 4. margin bands (scope=rows + scope=cols): 16x8 BGRA destination, bottom 2 rows (rows) + right 2 columns (cols); partial coverage is judged conservatively
        def bands_of(img, y0, rows, x0=None, cols=None):
            if cols is None:
                return img[y0 * 64:(y0 + rows) * 64]
            return b''.join(img[y * 64 + x0 * 4:y * 64 + (x0 + cols) * 4] for y in range(y0, y0 + rows))

        def band_case(name, pre_img, post_img, cols_pre=True, cols_post=True):
            bands = [('pre', 'rows', bands_of(pre_img, 6, 2), 6, 2, None, None), ('post', 'rows', bands_of(post_img, 6, 2), 6, 2, None, None)]
            if cols_pre:
                bands.append(('pre', 'cols', bands_of(pre_img, 0, 8, 14, 2), 0, 8, 14, 2))
            if cols_post:
                bands.append(('post', 'cols', bands_of(post_img, 0, 8, 14, 2), 0, 8, 14, 2))
            sy = Synth(os.path.join(tmp, name))
            sy.dispatch(status='ran', grid=(1, 1, 1), tg=(4, 4, 1), params=aff(), ext=(0, 0, 3, 7), src=nz, dst=dict(mapping=2, w=16, h=8, pre=None, post=None, bands=bands), samp0=dict(addr=3, border=0))
            sy.close()
            c = Capture(sy.p)
            r = analyse_dispatch(c, c.disps[0], 64)
            return r, report(c)[0]

        zero_img = bytes(16 * 8 * 4)
        green_right = bytearray(zero_img)
        for y in range(8):                                          # the right two columns (x 14, 15) green in every row
            green_right[y * 64 + 56:y * 64 + 64] = px_bytes(GREEN_BGRA, 2)
        # B1 green only in the right columns (the bottom rows also carry it at x 14..15): the column bands are positive evidence even though the image is partial
        rb1, tb1 = band_case('b1', zero_img, bytes(green_right))
        check(rb1.out.get('cols_bands') == 1 and rb1.out.get('g_new') == 16 and not rb1.out.get('complete'), 'B1: cols band counted once per pixel outside the rows (g_new %r, bands %r)' % (rb1.out.get('g_new'), rb1.out.get('cols_bands')))
        check(green_producer(rb1) is True and 'right-column bands: 1' in tb1 and 'PARTIAL' in tb1, 'B1: positive green in the bands -> dispatch is the writer; report shows the bands and PARTIAL')
        # B2 bands show no green, but the image is only partly stored: cannot tell (never n/a, never a proof of absence)
        green_mid = bytearray(zero_img); green_mid[2 * 64 + 8:2 * 64 + 12] = px_bytes(GREEN_BGRA, 1)   # (x 2, y 2): outside every band
        rb2, tb2 = band_case('b2', zero_img, bytes(green_mid))
        check(green_producer(rb2) is None and all(v[0] == CANNOT for v in rb2.verdict.values()), 'B2: partial bands without green -> cannot tell, not n/a: %r' % ({h: rb2.verdict[h][0] for h in rb2.verdict},))
        check('bands only' in tb2 and 'PARTIAL' in tb2, 'B2: report says the destination is bands only')
        # B3 no pre column band, the green only in the upper rows (the bottom rows band is clean): the column green has no origin -> cannot tell
        green_upper = bytearray(zero_img)
        for y in range(6):
            green_upper[y * 64 + 56:y * 64 + 64] = px_bytes(GREEN_BGRA, 2)
        rb3, _ = band_case('b3', zero_img, bytes(green_upper), cols_pre=False)
        check(green_producer(rb3) is None and rb3.out.get('cols_bands') == 1 and rb3.out.get('g_post') == 12, 'B3: post column green without a pre column band -> origin unknown (cannot tell): %r g_post %r' % (green_producer(rb3), rb3.out.get('g_post')))

        # a 4K destination stays tractable
        import time
        big = Synth(os.path.join(tmp, 'big'))
        Wb, Hb = 3840, 2160
        pre = px_bytes((0, 0, 0, 0), Wb * Hb)
        post = bytearray(pre)
        for y in range(Hb):                                         # a green L: left 256 px + bottom 128 rows
            post[y * Wb * 4: y * Wb * 4 + 256 * 4] = px_bytes(GREEN_BGRA, 256)
            if y >= Hb - 128:
                post[y * Wb * 4: (y + 1) * Wb * 4] = px_bytes(GREEN_BGRA, Wb)
        big.dispatch(grid=(30, 135, 1), tg=(32, 8, 1), params=aff(a=1 / 3840, d=1 / 2160), ext=(0, 0, 959, 2159), src=nz, dst=dict(mapping=2, w=Wb, h=Hb, pre=pre, post=bytes(post)), samp0=dict(addr=3, border=0))
        big.close()
        t0 = time.time()
        cb = Capture(big.p)
        rb = analyse_dispatch(cb, cb.disps[0], 64)
        dt = time.time() - t0
        exp = 256 * (Hb - 128) + Wb * 128
        check(rb.out['g_new'] == exp and rb.out['g_post'] == exp, '4K: newly green %d != %d' % (rb.out['g_new'], exp))
        check(dt < 60, '4K analysis took %.1f s' % dt)
        print('self-test: 4K destination analysed in %.1f s' % dt)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if fails:
        print('SELF-TEST FAILED: %d check(s)' % len(fails))
        return 1
    print('SELF-TEST PASSED')
    return 0


def main(argv):
    import argparse
    ap = argparse.ArgumentParser(description='Offline analysis of a VTMTS compute capture (see the module docstring).')
    ap.add_argument('dir', nargs='?', help='dump directory containing index.txt')
    ap.add_argument('--self-test', action='store_true', help='run the self-test (committed fixtures + synthetic scenarios)')
    ap.add_argument('--test-binary', help='with --self-test: path of arm64-compute-ccap-unit; its fresh capture dirs replace the committed fixtures')
    ap.add_argument('--max-rows', type=int, default=64, help='rows sampled for the colour histograms (green counts are always exact)')
    a = ap.parse_args(argv[1:])
    if a.self_test:
        return self_test(a.test_binary)
    if not a.dir or not os.path.isfile(os.path.join(a.dir, 'index.txt')):
        print('need a dump directory containing index.txt')
        return 2
    cap = Capture(a.dir)
    text, _ = report(cap, a.max_rows)
    print(text)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
