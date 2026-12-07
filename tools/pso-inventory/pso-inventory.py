#!/usr/bin/env python3
"""Extract the real pipeline conditions from device pipefail dumps ('dump/pipefail_*/state') into CSV, so tests can be checked against the
conditions that actually occurred on a device BEFORE they are written. One row per dump; duplicate (device,pso,fs,formats,blend,samples) rows are kept
once with a count. Usage: pso-inventory.py OUT.csv EXPORT_DIR_WITH_dump [EXPORT_DIR ...]   (each arg contains 'dump/' and export-info.txt)
SPDX-License-Identifier: MIT"""
import csv, glob, hashlib, os, re, sys

def dev_of(root):
    try: t = open(os.path.join(root, 'export-info.txt'), errors='replace').read()
    except OSError: return 'unknown'
    m = re.search(r'(?im)^\s*(?:device|model|ro\.product\.model|gpu)[^\n:=]*[:=]\s*(.+)$', t)
    g = re.search(r'(?im)(adreno\s*\d+)', t)
    return ((m.group(1).strip() if m else '') + ' ' + (g.group(1) if g else '')).strip() or 'unknown'

rows = {}
for root in sys.argv[2:]:
    dev = dev_of(root)
    for st in sorted(glob.glob(os.path.join(root, 'dump', 'pipefail_*', 'state'))):
        d = os.path.dirname(st); txt = open(st, errors='replace').read()
        g = lambda p, default='': (re.search(p, txt, re.M) or [None, default])[1]
        origin = g(r'^origin (.*)$'); fsfn = g(r'^fs_fn (.*)$'); vsfn = g(r'^vs_fn (.*)$'); result = g(r'^result (.*)$')
        fmts = ','.join(re.findall(r'^# color_format\[\d+\] (\d+)', txt, re.M))
        blend = ';'.join('%s:en%s,%s,%s,m%s' % (m[0], m[1], m[2], m[3], m[4]) for m in re.findall(r'^# blend_att\[(\d+)\] enable=(\d) color=(\S+) alpha=(\S+) writeMask=(\S+)', txt, re.M))
        flags = g(r'^# blend flags=(\S+)'); samples = g(r'^# multisample samples=(\d+)'); n = len(re.findall(r'^# color_format', txt, re.M))
        try: fsb = open(os.path.join(d, 'fs.bc'), 'rb').read(); fsh = hashlib.sha1(fsb).hexdigest()[:10]; fss = len(fsb)
        except OSError: fsh, fss = '', 0
        pso = re.search(r'pso task=(\d+) ref=(\d+)', origin)
        key = (dev, pso.group(2) if pso else origin, fsfn, fsh, fmts, blend, flags, samples)
        r = rows.setdefault(key, dict(device=dev, task=pso.group(1) if pso else '', pso_ref=pso.group(2) if pso else origin, air_fs_fn=fsfn, air_vs_fn=vsfn,
            fs_sha1=fsh, fs_bytes=fss, n_color=n, color_formats=fmts, blend_per_att=blend, blend_flags=flags, samples=samples, build_result=result, dumps=0, export=os.path.basename(os.path.normpath(root))))
        r['dumps'] += 1
cols = ['device', 'export', 'task', 'pso_ref', 'air_fs_fn', 'air_vs_fn', 'fs_sha1', 'fs_bytes', 'n_color', 'color_formats', 'blend_per_att', 'blend_flags', 'samples', 'build_result', 'dumps']
with open(sys.argv[1], 'w', newline='') as f:
    w = csv.DictWriter(f, cols); w.writeheader()
    for r in sorted(rows.values(), key=lambda r: (r['device'], r['export'], int(r['pso_ref']) if str(r['pso_ref']).isdigit() else 0)): w.writerow(r)
print('%d distinct rows' % len(rows))
