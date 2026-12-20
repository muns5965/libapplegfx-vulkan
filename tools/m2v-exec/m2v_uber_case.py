#!/usr/bin/env python3
"""Extract ONE captured UberCompositeFragment draw (air.vertexFetchFunction + UberCompositeFragment, one 2D float texture, one sampler, blend set) from a Henge GPU dump into a case
directory for m2v_uber_compare, and run the metal2vulkan CLI on the SAME two libraries.  Own code (same approach as m2v_render_case.py, which handles the SimpleColor shape).
Reads only the dump's index.txt, cap_*.bin / lib_*.bin and the CLI's --help interface.

usage: m2v_uber_case.py <dump_dir> <draw_n> <out_dir> [--m2v-cli PATH --profile PATH]
writes: case.txt (key=value), vb.bin (vertex-buffer blob), const.bin (constant-buffer blob; VS matrix at mvp_off, FS args at fsarg_off), tex.bin (texel rows, tightly cut to h*row),
lagfx.vert.spv / lagfx.frag.spv (the SPIR-V lagfx produced when the dump was captured), vert.lib / frag.lib, merged.metallib, and with --m2v-cli m2v.vert.spv, m2v.frag.spv, m2v.json.
Refuses (exit 3) when the draw is not that shape or a blob is missing/truncated: nothing is guessed."""
import os, re, subprocess, sys
HERE = os.path.dirname(os.path.abspath(__file__))
def kv(s): return {m.group(1): m.group(2) for m in re.finditer(r'(\w+)=(\[[^\]]*\]|\S*)', s)}
def die(msg): print('m2v_uber_case: ' + msg, file=sys.stderr); sys.exit(3)
MTL = {44: 'BGRA8Unorm', 97: 'RGBA16Float', 37: 'RGBA8Unorm'}
def main():
    a = sys.argv[1:]; opts = {}
    while '--m2v-cli' in a or '--profile' in a:
        for o in ('--m2v-cli', '--profile'):
            if o in a: i = a.index(o); opts[o] = a[i+1]; del a[i:i+2]
    dump, n, out = a; D = dump.rstrip('/') + '/'; os.makedirs(out, exist_ok=True)
    L = open(D + 'index.txt').read().splitlines()
    fn = {}; pso = {}; blobs = {}; bufs = {}; binds = {}; imgs = {}; samps = {}; passes = {}; draw = None
    for l in L:
        w = l.split(' ', 1)[0]
        if w == 'fn': d = kv(l); fn[(d['task'], d['ref'])] = d
        elif w == 'pso': d = kv(l); pso[(d['task'], d['ref'])] = d
        elif w == 'cap_blob': d = kv(l); blobs[d['id']] = d
        elif w == 'cap_buf': d = kv(l); bufs[d['id']] = d
        elif w == 'cap_img': d = kv(l); imgs[d['id']] = d
        elif w == 'cap_samp': d = kv(l); samps[d['id']] = d
        elif w == 'cap_pass': d = kv(l); passes[d['id']] = d
        elif w == 'cap_bind': d = kv(l); binds.setdefault(d['draw'], []).append(d)
        elif w == 'cap_draw': d = kv(l); draw = d if d['n'] == n else draw
    if draw is None: die('draw %s not in index' % n)
    key = (draw['task'], draw['pipe_ref']); refs = re.findall(r'\d+', pso[key]['function_refs'])
    libs = [fn[(draw['task'], r)] for r in refs[:2]]
    # a library record with saved_size=0 repeats an earlier record of the same hash: use the file of that hash
    nm = [re.sub(r'\(.*', '', x['functions'].lstrip('[')) for x in libs]
    if nm != ['air.vertexFetchFunction', 'UberCompositeFragment']: die('draw %s functions are %s, not vertexFetch + UberCompositeFragment' % (n, nm))
    for x in libs:
        if x['truncated'] != '0' or not os.path.exists(D + x['file']) or os.path.getsize(D + x['file']) != int(x['full_size']): die('library %s missing/truncated' % x['file'])
    def blob(bid):
        b = blobs.get(bid)
        if not b or b['trunc'] != '0' or b['bytes'] != b['full']: die('blob %s missing/truncated' % bid)
        return open(D + b['file'], 'rb').read()
    vb = bufs.get(draw['vtx_buf']); bl = binds.get(n, [])
    vs1 = [b for b in bl if b['stage'] == 'vs' and b['kind'] == 'buffer' and b['idx'] == '1']
    fsi = [b for b in bl if b['stage'] == 'fs' and b['kind'] == 'image']
    fss = [b for b in bl if b['stage'] == 'fs' and b['kind'] == 'sampler' and b['samp'] != '0']
    fsb = [b for b in bl if b['stage'] == 'fs' and b['kind'] == 'buffer']
    if not vb or len(vs1) != 1 or len(fsi) != 1 or len(fss) != 1: die('bindings of draw %s are not 1 vs const buffer + 1 fs image + 1 fs sampler' % n)
    cb = bufs[vs1[0]['buf']]; im = imgs[fsi[0]['img']]; sp = samps[fss[0]['samp']]
    if fsb and fsb[0]['buf'] != vs1[0]['buf']: die('fs args buffer differs from the vs constant buffer: not handled')
    open(out + '/vb.bin', 'wb').write(blob(vb['blob'])); open(out + '/const.bin', 'wb').write(blob(cb['blob']))
    row = int(im['row']); h = int(im['h']); tb = blob(im['blob']); open(out + '/tex.bin', 'wb').write(tb[:row * h])
    if len(tb) < row * h or im['vkfmt'] != '44' or im['layers'] != '1' or im['mips'] != '1': die('texture is not a single-level BGRA8 image with complete rows')
    for nmf, bid in (('lagfx.vert.spv', draw['vs_spv']), ('lagfx.frag.spv', draw['fs_spv'])): open(out + '/' + nmf, 'wb').write(blob(bid))
    for nmf, x in (('vert.lib', libs[0]), ('frag.lib', libs[1])): open(out + '/' + nmf, 'wb').write(open(D + x['file'], 'rb').read())
    subprocess.check_call([sys.executable, '-I', HERE + '/mtlb_merge.py', out + '/merged.metallib', out + '/vert.lib', out + '/frag.lib'])
    cols = draw['color_fmts'].split(','); pw = passes[draw['pass']]; br = draw['blend_rgb'].split(','); ba = draw['blend_a'].split(',')
    with open(out + '/case.txt', 'w') as f:
        for k, v in [('draw', n), ('w', pw['w']), ('h', pw['h']), ('fmt', cols[0]), ('count', draw['count']), ('first_vertex', draw['first_vertex']), ('vtx_off', draw['vtx_off']),
                     ('vtx_stride', draw['vtx_stride']), ('vb_len', vb['len']), ('mvp_off', vs1[0]['off']), ('const_len', cb['len']), ('fsarg_off', fsb[0]['off'] if fsb else 0),
                     ('tex_w', im['w']), ('tex_h', im['h']), ('tex_row', row), ('tex_mtlfmt', im['mtlfmt']), ('samp_min', sp['min']), ('samp_mag', sp['mag']), ('samp_addr', sp['addr_u']),
                     ('blend', draw['blend']), ('blend_src_rgb', br[0]), ('blend_dst_rgb', br[1]), ('blend_op_rgb', br[2]), ('blend_src_a', ba[0]), ('blend_dst_a', ba[1]), ('blend_op_a', ba[2]),
                     ('write_mask', draw['write_mask']), ('vtx_attrs', draw['vtx_attrs']), ('pso_hash', draw['pipe_hash']), ('vs_spv_blob', draw['vs_spv']), ('fs_spv_blob', draw['fs_spv']),
                     ('vert_lib', libs[0]['file']), ('frag_lib', libs[1]['file'])]: f.write('%s=%s\n' % (k, v))
    if '--m2v-cli' in opts:
        vd = out + '/vd.json'; open(vd, 'w').write('{"layouts":{},"attributes":{}}')     # the fetch function pulls its own vertices: no stage-in
        r = subprocess.run([opts['--m2v-cli'], out + '/merged.metallib', out + '/m2v.spv', '--profile', opts['--profile'], '--function', 'air.vertexFetchFunction', '--fragment', 'UberCompositeFragment',
                            '--color-format', '0:' + MTL[int(cols[0])], '--vertex-descriptor', vd, '--emit-meta', out + '/m2v.json'], capture_output=True, text=True)
        sys.stdout.write(r.stdout + r.stderr)
        if r.returncode: sys.exit(r.returncode)
    print('case %s written to %s' % (n, out))
main()
