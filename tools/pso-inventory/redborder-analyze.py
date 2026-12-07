#!/usr/bin/env python3
"""Red-border locator: for a render pass of an export dump, report colour statistics of each captured colour attachment image (pre / post)
inside the three margin bands vs the content rectangle, so one run tells whether the red is ALREADY in the attachment before the pass (pre)
or is created by the pass (post). Usage: redborder-analyze.py DUMP_DIR PASS [top bottom left right]   (default margins 34 33 0 62 = S26 installer window backing 800x600)
Reads index.txt cap_img/cap_blob lines; BGRA8 (vk 44) and RGBA16F (vk 97) only; a blob=0 image is reported NOT CAPTURED (never guessed).
SPDX-License-Identifier: MIT"""
import re, sys, os
import numpy as np
d, pas = sys.argv[1], sys.argv[2]
top, bot, left, right = ([int(x) for x in sys.argv[3:7]] + [34, 33, 0, 62])[:4] if len(sys.argv) > 3 else (34, 33, 0, 62)
idx = open(os.path.join(d, 'index.txt'), errors='replace').read().splitlines()
blobs = {}
for l in idx:
    m = re.match(r'cap_blob id=(\d+) file=(\S+)', l)
    if m: blobs[m.group(1)] = m.group(2)
def kv(l): return dict(re.findall(r'(\w+)=(\S+)', l))
for l in idx:
    if not l.startswith('cap_img '): continue
    k = kv(l)
    if k.get('pass') != pas: continue
    w, h, fmt = int(k['w']), int(k['h']), int(k['vkfmt']); tag = 'ref=%s gen=%s %dx%d vk=%d %s' % (k['ref'], k['gen'], w, h, fmt, k['use'])
    if k['blob'] == '0' or k['blob'] not in blobs: print(tag, ': NOT CAPTURED (blob=0)'); continue
    raw = open(os.path.join(d, blobs[k['blob']]), 'rb').read()
    if fmt == 44: a = np.frombuffer(raw[:w*h*4], np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0, 3]] / 255.0   # BGRA -> RGBA
    elif fmt == 97: a = np.frombuffer(raw[:w*h*8], np.float16).reshape(h, w, 4).astype(np.float32)
    else: print(tag, ': format not handled'); continue
    regs = {'top': a[:top], 'bottom': a[h-bot:], 'right': a[top:h-bot, w-right:], 'content': a[top:h-bot, left:w-right]}
    for n, r in regs.items():
        if r.size == 0: continue
        r = r.reshape(-1, 4); red = np.mean((r[:, 0] >= 0.98) & (r[:, 1] < 0.02) & (r[:, 2] < 0.02))
        print('%s %-7s mean RGBA=%s  frac(R>=.98,G<.02,B<.02)=%.4f  frac(alpha==0)=%.4f  maxR=%.3f' % (tag, n, np.round(r.mean(0), 4).tolist(), red, np.mean(r[:, 3] == 0), r[:, 0].max()))
