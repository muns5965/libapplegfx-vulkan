#!/usr/bin/env python3
"""Extract ONE captured draw (SimpleColorFragment + air.vertexFetchFunction shape) from a Henge GPU dump into a case directory for m2v_render_vs_lagfx, and run the metal2vulkan CLI on the SAME libraries.
Own code.  Reads only the dump's index.txt, its cap_*.bin / lib_*.bin files and the CLI's public --help interface; no metal2vulkan source is read.

usage: m2v_render_case.py <dump_dir> <draw_n> <out_dir> [--m2v-cli PATH --profile PATH]
writes: case.txt (key=value), vb.bin (whole vertex-buffer blob), mvp.bin (whole constant-buffer blob bound at vertex buffer slot 1), lagfx.vert.spv / lagfx.frag.spv (the SPIR-V lagfx
generated at capture time, cap blobs vs_spv / fs_spv), vert.lib / frag.lib (the captured single-function libraries), merged.metallib, and with --m2v-cli m2v.vert.spv, m2v.frag.spv, m2v.json.
Refuses (exit 3) when the draw is not the vertexFetch + SimpleColorFragment shape or a needed blob is missing/truncated: nothing is guessed."""
import os, re, struct, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
def kv(s): return {m.group(1): m.group(2) for m in re.finditer(r'(\w+)=(\[[^\]]*\]|\S*)', s)}
def die(msg): print('m2v_render_case: ' + msg, file=sys.stderr); sys.exit(3)
MTL = {44: 'BGRA8Unorm', 97: 'RGBA16Float', 37: 'RGBA8Unorm'}
def main():
    a = sys.argv[1:]; opts = {}
    while '--m2v-cli' in a or '--profile' in a:
        for o in ('--m2v-cli', '--profile'):
            if o in a: i = a.index(o); opts[o] = a[i+1]; del a[i:i+2]
    dump, n, out = a; D = dump.rstrip('/') + '/'; os.makedirs(out, exist_ok=True)
    L = open(D + 'index.txt').read().splitlines()
    fn = {}; pso = {}; blobs = {}; bufs = {}; binds = {}; draw = None
    for l in L:
        w = l.split(' ', 1)[0]
        if w == 'fn': d = kv(l); fn[(d['task'], d['ref'])] = d
        elif w == 'pso': d = kv(l); pso[(d['task'], d['ref'])] = d
        elif w == 'cap_blob': d = kv(l); blobs[d['id']] = d
        elif w == 'cap_buf': d = kv(l); bufs[d['id']] = d
        elif w == 'cap_bind': d = kv(l); binds.setdefault(d['draw'], []).append(d)
        elif w == 'cap_draw': d = kv(l); draw = d if d['n'] == n else draw
    if draw is None: die('draw %s not in index' % n)
    key = (draw['task'], draw['pipe_ref']); refs = re.findall(r'\d+', pso[key]['function_refs'])
    libs = [fn[(draw['task'], r)] for r in refs[:2]]
    nm = [re.sub(r'\(.*', '', x['functions'].lstrip('[')) for x in libs]
    if nm != ['air.vertexFetchFunction', 'SimpleColorFragment']: die('draw %s functions are %s, not the SimpleColor shape' % (n, nm))
    for x in libs:
        if x['truncated'] != '0': die('library %s truncated' % x['file'])
    def blob(bid):
        b = blobs[bid]
        if b['trunc'] != '0' or b['bytes'] != b['full']: die('blob %s truncated' % b['file'])
        return open(D + b['file'], 'rb').read()
    vb = bufs.get(draw['vtx_buf']); mv = [b for b in binds.get(n, []) if b['stage'] == 'vs' and b['kind'] == 'buffer' and b['idx'] == '1']
    if not vb or len(mv) != 1: die('vertex buffer or slot-1 constant buffer of draw %s not captured' % n)
    if mv[0]['buf'] not in bufs: die('slot-1 constant buffer of draw %s has no cap_buf record (not captured: dropped_blobs/budget)' % n)
    mvb = bufs[mv[0]['buf']]
    if vb['blob'] not in blobs or mvb['blob'] not in blobs: die('draw %s buffer blob record missing' % n)
    open(out + '/vb.bin', 'wb').write(blob(vb['blob'])); open(out + '/mvp.bin', 'wb').write(blob(mvb['blob']))
    for nmf, bid in (('lagfx.vert.spv', draw['vs_spv']), ('lagfx.frag.spv', draw['fs_spv'])): open(out + '/' + nmf, 'wb').write(blob(bid))
    for nmf, x in (('vert.lib', libs[0]), ('frag.lib', libs[1])):
        data = open(D + x['file'], 'rb').read(); assert len(data) == int(x['full_size']); open(out + '/' + nmf, 'wb').write(data)
    subprocess.check_call([sys.executable, '-I', HERE + '/mtlb_merge.py', out + '/merged.metallib', out + '/vert.lib', out + '/frag.lib'])
    cols = draw['color_fmts'].split(',')
    pw = None
    for l in L:
        if l.startswith('cap_pass ') and kv(l)['id'] == draw['pass']: pw = kv(l)
    with open(out + '/case.txt', 'w') as f:
        for k, v in [('draw', n), ('pass', draw['pass']), ('w', pw['w']), ('h', pw['h']), ('fmt', cols[0]), ('fmt1', cols[1]), ('count', draw['count']), ('first_vertex', draw['first_vertex']),
                     ('vtx_off', draw['vtx_off']), ('vtx_stride', draw['vtx_stride']), ('vb_len', vb['len']), ('vb_buf_off', vb['off']), ('mvp_off', mv[0]['off']), ('mvp_len', mvb['len']),
                     ('vp', draw['vp']), ('sc', draw['sc']), ('blend', draw['blend']), ('write_mask', draw['write_mask']), ('vert_lib', libs[0]['file']), ('frag_lib', libs[1]['file']),
                     ('vs_spv_blob', draw['vs_spv']), ('fs_spv_blob', draw['fs_spv']), ('lagfx_vs_file', blobs[draw['vs_spv']]['file']), ('lagfx_fs_file', blobs[draw['fs_spv']]['file'])]: f.write('%s=%s\n' % (k, v))
    if '--m2v-cli' in opts:
        vd = out + '/vd.json'; open(vd, 'w').write('{"layouts":{},"attributes":{}}')     # the fetch function pulls its own vertices: no stage-in
        r = subprocess.run([opts['--m2v-cli'], out + '/merged.metallib', out + '/m2v.spv', '--profile', opts['--profile'], '--function', 'air.vertexFetchFunction', '--fragment', 'SimpleColorFragment',
                            '--color-format', '0:' + MTL[int(cols[0])], '--vertex-descriptor', vd, '--emit-meta', out + '/m2v.json'], capture_output=True, text=True)
        sys.stdout.write(r.stdout + r.stderr)
        if r.returncode: sys.exit(r.returncode)
    print('case %s written to %s' % (n, out))
main()
