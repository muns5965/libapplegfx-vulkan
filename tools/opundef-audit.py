#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unlowered-call (typed OpUndef) audit: which air.* calls does the translator degrade, and what does the result reach?

usage: tools/opundef-audit.py <build dir> <bc dir or file>... [--libs <dir with lib_*.bin>]

  * every *.bc under the given paths is translated with examples/air-translate, twice: default and LAGFX_STRICT_INTRINSICS=1;
  * with --libs, every lib_*.bin (metallib container) is translated with examples/dump-translate, twice;
  * LAGFX_LOG_UNLOWERED=1 is set, so each non-void air.* / llvm.* call that fell to a typed OpUndef is reported with the sinks its result undefs may reach
    ("g7-xlate-unlowered-sum: mod=.. entry=.. call=.. sites=N reach=[position,varying,colour,address,control,bufstore | none]", src/air2spv/translate_function.c).
Prints, per call name: modules, call sites, reach (union), and which inputs translate under default but FAIL under strict. Read-only; writes only into a temp dir.
"""
import collections, glob, os, re, subprocess, sys, tempfile

def run(cmd, env_extra):
    env = dict(os.environ, LAGFX_LOG_UNLOWERED='1'); env.pop('LAGFX_STRICT_INTRINSICS', None); env.update(env_extra)
    r = subprocess.run(cmd, capture_output=True, text=True, env=env, errors='replace')
    return r.returncode, r.stderr

def scan(text, label, rows):
    for m in re.finditer(r'unlowered-sum: mod=(\w+) entry=(\S*) call=(\S+) sites=(\d+) reach=\[(.*?)\]', text):
        rows.append((m[3], label + ':' + m[2], int(m[4]), m[5]))

def main():
    a = [x for x in sys.argv[1:]]
    if len(a) < 2: print(__doc__); return 2
    build = a.pop(0); libs = None
    if '--libs' in a: i = a.index('--libs'); libs = a[i + 1]; del a[i:i + 2]
    bcs = []
    for p in a: bcs += [p] if os.path.isfile(p) else sorted(glob.glob(os.path.join(p, '**', '*.bc'), recursive=True))
    tmp = tempfile.mkdtemp(prefix='opundef-audit-')
    rows = {'default': [], 'strict': []}; newfail = []; n = collections.Counter()
    for f in bcs:
        res = {}
        for mode, env in (('default', {}), ('strict', {'LAGFX_STRICT_INTRINSICS': '1'})):
            rc, err = run([os.path.join(build, 'examples/air-translate'), f, os.path.join(tmp, 'o.spv')], env); res[mode] = rc
            if mode == 'default': scan(err, os.path.basename(f), rows['default'])
        n['bc'] += 1; n['default_ok'] += res['default'] == 0; n['strict_ok'] += res['strict'] == 0
        if res['default'] == 0 and res['strict'] != 0: newfail.append(os.path.basename(f))
    if libs:
        for mode, env in (('default', {}), ('strict', {'LAGFX_STRICT_INTRINSICS': '1'})):
            od = os.path.join(tmp, 'lib-' + mode); os.makedirs(od, exist_ok=True)
            rc, err = run([os.path.join(build, 'examples/dump-translate'), libs, od], env)
            if mode == 'default': scan(err, 'libs', rows['default'])
            for l in err.splitlines():
                if mode == 'strict' and 'translate failed' in l: newfail.append('libs:' + l.split(':')[0])
            n['lib_' + mode + '_failed'] = sum('translate failed' in l for l in err.splitlines())
    agg = collections.OrderedDict()
    for call, where, sites, reach in rows['default']:
        e = agg.setdefault(call, {'modules': set(), 'sites': 0, 'reach': set()}); e['modules'].add(where); e['sites'] += sites
        e['reach'] |= set(x for x in reach.split(',') if x and x != 'none')
    print('inputs: %d .bc (default ok %d, strict ok %d); %s' % (n['bc'], n['default_ok'], n['strict_ok'], dict((k, v) for k, v in n.items() if k.startswith('lib_'))))
    print('%-48s %7s %6s  %s' % ('call', 'modules', 'sites', 'reach (union; empty = none)'))
    for c, e in sorted(agg.items()): print('%-48s %7d %6d  %s' % (c, len(e['modules']), e['sites'], ','.join(sorted(e['reach'])) or 'none'))
    print('newly failing under LAGFX_STRICT_INTRINSICS=1:', ', '.join(sorted(set(newfail))) or 'none')
    return 0

if __name__ == '__main__': sys.exit(main())
