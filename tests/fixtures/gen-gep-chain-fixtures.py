#!/usr/bin/env python3
"""Regenerates tests/fixtures/gep_chain_*.ll and .air.bc (HAND-WRITTEN AIR, NOT Apple output; llvm-as-18 / llvm-as on PATH).
Pattern under test: a GEP whose BASE is another GEP result (`%b = gep float, %buf, i64 n ; %q = gep float, %b, i64 k`): LLVM's first index of the second GEP is pointer arithmetic
that the translator must keep (it used to drop it: every %q addressed %b).  usage: python3 -I gen-gep-chain-fixtures.py [outdir]   (default: this directory)
Every fixture's expectation is written INDEPENDENTLY in tests/air2spv-gep-chain-lavapipe.c / -unit.c (offset tables there, not derived from the translator)."""
import os, subprocess, sys

HDR = '''; HAND-WRITTEN AIR (not Apple output): GEP-of-GEP chains, see gen-gep-chain-fixtures.py
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-macosx15.6.0"
'''
def meta(kernel, args):
    """args: list of (kind, text) where kind 'buf' = (loc, access, addrspace, size, align, typename, name); 'tg' ; 'tid' ; 'lid'; 'gid'."""
    out = ['!llvm.module.flags = !{!0}', '!air.version = !{!1}', '!air.language_version = !{!2}', '!0 = !{i32 1, !"wchar_size", i32 4}', '!1 = !{i32 2, i32 7, i32 0}',
           '!2 = !{!"Metal", i32 3, i32 2, i32 0}', '!3 = !{}', '!air.kernel = !{!20}', '!20 = !{ptr @%s, !3, !19}' % kernel]
    ids = []
    for i, a in enumerate(args):
        n = 10 + i; ids.append('!%d' % n)
        if a[0] == 'buf':
            _, loc, acc, asp, sz, al, tn, nm = a
            out.append('!%d = !{i32 %d, !"air.buffer", !"air.location_index", i32 %d, i32 1, !"%s", !"air.address_space", i32 %d, !"air.arg_type_size", i32 %d, !"air.arg_type_align_size", i32 %d, !"air.arg_type_name", !"%s", !"air.arg_name", !"%s"}' % (n, i, loc, acc, asp, sz, al, tn, nm))
        elif a[0] == 'tg':
            out.append('!%d = !{i32 %d, !"air.threadgroup_buffer", !"air.location_index", i32 0, i32 1, !"air.address_space", i32 3, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"scratch"}' % (n, i))
        else:
            builtin = {'tid': 'air.thread_position_in_grid', 'lid': 'air.thread_index_in_threadgroup', 'gid': 'air.threadgroup_position_in_grid'}[a[0]]
            out.append('!%d = !{i32 %d, !"%s", !"air.arg_type_name", !"uint", !"air.arg_name", !"%s"}' % (n, i, builtin, a[0]))
    out.append('!19 = !{%s}' % ', '.join(ids))
    return '\n'.join(out) + '\n'

fx = {}

# gg: the A2 reproducer. out[4t+k] = k+1 through four GEPs off ONE base GEP.
fx['gep_chain_gg'] = HDR + '''define void @k(ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %b = mul i64 %t, 4
  %base = getelementptr inbounds float, ptr addrspace(1) %out, i64 %b
  %q0 = getelementptr inbounds float, ptr addrspace(1) %base, i64 0
  store float 1.0, ptr addrspace(1) %q0
  %q1 = getelementptr inbounds float, ptr addrspace(1) %base, i64 1
  store float 2.0, ptr addrspace(1) %q1
  %q2 = getelementptr inbounds float, ptr addrspace(1) %base, i64 2
  store float 3.0, ptr addrspace(1) %q2
  %q3 = getelementptr inbounds float, ptr addrspace(1) %base, i64 3
  store float 4.0, ptr addrspace(1) %q3
  ret void
}
''' + meta('k', [('buf', 0, 'air.read_write', 1, 4, 4, 'float', 'out'), ('tid',)])

# rw: constant-address-space input read through chains of depth 1..4 (constant, dynamic, negative constant, non-constant negative offsets), the 8 outputs written through ONE
# 8-deep GEP chain on the device buffer (load AND store).  out[8t+j] = in[8t+off_j] * (j+1).
body = ['  %t = zext i32 %tid to i64', '  %b8 = mul i64 %t, 8',
        '  %pi = getelementptr float, ptr addrspace(2) %in, i64 %b8',
        '  %p1 = getelementptr float, ptr addrspace(2) %pi, i64 3',
        '  %p2 = getelementptr float, ptr addrspace(2) %p1, i64 2',
        '  %p3 = getelementptr float, ptr addrspace(2) %p2, i64 1',
        '  %d1a = and i32 %tid, 1', '  %d1 = zext i32 %d1a to i64',
        '  %p4 = getelementptr float, ptr addrspace(2) %p3, i64 %d1',
        '  %p5 = getelementptr float, ptr addrspace(2) %p4, i64 -2',
        '  %d2s = lshr i32 %tid, 1', '  %d2a = and i32 %d2s, 1', '  %d2 = zext i32 %d2a to i64', '  %nd2 = sub i64 0, %d2',
        '  %p6 = getelementptr float, ptr addrspace(2) %p5, i64 %nd2',
        '  %p7 = getelementptr float, ptr addrspace(2) %p6, i64 1',
        '  %po = getelementptr float, ptr addrspace(1) %out, i64 %b8']
src = ['pi', 'p1', 'p2', 'p3', 'p4', 'p5', 'p6', 'p7']
prev = 'po'
for j in range(8):
    body.append('  %%v%d = load float, ptr addrspace(2) %%%s' % (j, src[j]))
    body.append('  %%w%d = fmul float %%v%d, %d.0' % (j, j, j + 1))
    if j == 0: cur = 'po'
    else:
        cur = 'o%d' % j
        body.append('  %%%s = getelementptr float, ptr addrspace(1) %%%s, i64 1' % (cur, prev))
    body.append('  store float %%w%d, ptr addrspace(1) %%%s' % (j, cur))
    prev = cur
fx['gep_chain_rw'] = HDR + 'define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, i32 %tid) {\nentry:\n' + '\n'.join(body) + '\n  ret void\n}\n' + \
    meta('k', [('buf', 0, 'air.read', 2, 4, 4, 'float', 'in'), ('buf', 1, 'air.read_write', 1, 4, 4, 'float', 'out'), ('tid',)])

# half / uchar element types (16 / 8-bit storage): out[8t+k] = in[8t+k] via a chain off one base (k = 0..6 constant, 7 dynamic = 7 + (tid&1) - (tid&1))
def narrow(name, ety, tn, sz, conv):
    oty = 'i32' if conv == 'u8' else 'float'
    b = ['  %t = zext i32 %tid to i64', '  %b8 = mul i64 %t, 8', '  %base = getelementptr ETY, ptr addrspace(2) %in, i64 %b8',
         '  %ob = getelementptr OTY, ptr addrspace(1) %out, i64 %b8']
    prev = 'ob'
    for k in range(8):
        if k == 7:
            b += ['  %da = and i32 %tid, 1', '  %d = zext i32 %da to i64', '  %k7a = add i64 %d, 6', '  %k7 = sub i64 %k7a, %d',   # = 6 but dynamic; +1 below
                  '  %pq = getelementptr ETY, ptr addrspace(2) %base, i64 %k7', '  %q7 = getelementptr ETY, ptr addrspace(2) %pq, i64 1']
        else:
            b.append('  %%q%d = getelementptr ETY, ptr addrspace(2) %%base, i64 %d' % (k, k))
        b.append('  %%v%d = load ETY, ptr addrspace(2) %%q%d' % (k, k))
        if conv == 'u8': b.append('  %%x%d = zext i8 %%v%d to i32' % (k, k))
        else: b.append('  %%x%d = fpext half %%v%d to float' % (k, k))
        if k == 0: cur = 'ob'
        else:
            cur = 'o%d' % k
            b.append('  %%%s = getelementptr OTY, ptr addrspace(1) %%%s, i64 1' % (cur, prev))
        b.append('  store OTY %%x%d, ptr addrspace(1) %%%s' % (k, cur)); prev = cur
    txt = HDR + 'define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, i32 %tid) {\nentry:\n' + '\n'.join(b) + '\n  ret void\n}\n'
    txt = txt.replace('ETY', ety).replace('OTY', oty)
    return txt + meta('k', [('buf', 0, 'air.read', 2, sz, sz, tn, 'in'), ('buf', 1, 'air.read_write', 1, 4, 4, 'uint' if conv == 'u8' else 'float', 'out'), ('tid',)])
fx['gep_chain_half'] = narrow('half', 'half', 'half', 2, 'h')
fx['gep_chain_u8'] = narrow('u8', 'i8', 'uchar', 1, 'u8')

# vector pointee: in/out are float4 buffers.  out4[4t+k] = in4[4t+k] + (k,k,k,k) via a chain; the LANE form `gep float, %v4ptr, 2` (a scalar GEP on a vector pointer) feeds
# lanes[t] = in4[4t+1].z.
b = ['  %t = zext i32 %tid to i64', '  %b4 = mul i64 %t, 4',
     '  %base = getelementptr <4 x float>, ptr addrspace(2) %in, i64 %b4', '  %ob = getelementptr <4 x float>, ptr addrspace(1) %out, i64 %b4']
prev = 'ob'
for k in range(4):
    b += ['  %%q%d = getelementptr <4 x float>, ptr addrspace(2) %%base, i64 %d' % (k, k), '  %%v%d = load <4 x float>, ptr addrspace(2) %%q%d' % (k, k),
          '  %%x%d = fadd <4 x float> %%v%d, <float %d.0, float %d.0, float %d.0, float %d.0>' % (k, k, k, k, k, k)]
    if k == 0: cur = 'ob'
    else:
        cur = 'o%d' % k
        b.append('  %%%s = getelementptr <4 x float>, ptr addrspace(1) %%%s, i64 1' % (cur, prev))
    b.append('  store <4 x float> %%x%d, ptr addrspace(1) %%%s' % (k, cur)); prev = cur
b += ['  %lq = getelementptr float, ptr addrspace(2) %q1, i64 2', '  %lv = load float, ptr addrspace(2) %lq', '  %lo = getelementptr float, ptr addrspace(1) %lanes, i64 %t', '  store float %lv, ptr addrspace(1) %lo']
fx['gep_chain_vec'] = HDR + 'define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, ptr addrspace(1) %lanes, i32 %tid) {\nentry:\n' + '\n'.join(b) + '\n  ret void\n}\n' + \
    meta('k', [('buf', 0, 'air.read', 2, 16, 16, 'float4', 'in'), ('buf', 1, 'air.read_write', 1, 16, 16, 'float4', 'out'), ('buf', 2, 'air.read_write', 1, 4, 4, 'float', 'lanes'), ('tid',)])

# threadgroup memory: scratch[lid] = lid*3 + 0.5 ; barrier ; o[gid*64+lid] = scratch[(lid & 31) + 1 + 4]  (base gep + gep +1 + gep +4)
fx['gep_chain_tg'] = HDR + '''declare void @air.wg.barrier(i32, i32)
define void @k(ptr addrspace(1) %o, ptr addrspace(3) %scratch, i32 %lid, i32 %gid) {
entry:
  %l64 = zext i32 %lid to i64
  %g64 = zext i32 %gid to i64
  %v = mul i32 %lid, 3
  %vf0 = sitofp i32 %v to float
  %vf = fadd float %vf0, 5.000000e-01
  %sp = getelementptr float, ptr addrspace(3) %scratch, i64 %l64
  store float %vf, ptr addrspace(3) %sp
  call void @air.wg.barrier(i32 2, i32 1)
  %n = and i32 %lid, 31
  %n64 = zext i32 %n to i64
  %rb = getelementptr float, ptr addrspace(3) %scratch, i64 %n64
  %r1 = getelementptr float, ptr addrspace(3) %rb, i64 1
  %r2 = getelementptr float, ptr addrspace(3) %r1, i64 4
  %r = load float, ptr addrspace(3) %r2
  %gb = mul i64 %g64, 64
  %oi = add i64 %gb, %l64
  %op = getelementptr float, ptr addrspace(1) %o, i64 %oi
  store float %r, ptr addrspace(1) %op
  ret void
}
''' + meta('k', [('buf', 0, 'air.read_write', 1, 4, 4, 'float', 'o'), ('tg',), ('lid',), ('gid',)])

# helper: the GEP result is passed to an internal helper whose parameter is `constant float *` (OpPtrAccessChain on the param) and which then walks it with GEP-of-GEP (the
# A2Xghfc asg77_sample shape).  out[t] = p[i] + 10*p[i+1] + 100*p[i+2] + 1000*p[i+5], i = t & 3, p = in + 8t.
fx['gep_chain_helper'] = HDR + '''define void @k(ptr addrspace(2) %in, ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %b8 = mul i64 %t, 8
  %pb = getelementptr float, ptr addrspace(2) %in, i64 %b8
  %i = and i32 %tid, 3
  %r = call fastcc float @h(ptr addrspace(2) %pb, i32 %i)
  %po = getelementptr float, ptr addrspace(1) %out, i64 %t
  store float %r, ptr addrspace(1) %po
  ret void
}
define internal fastcc float @h(ptr addrspace(2) %p, i32 %i) {
entry:
  %i64 = zext i32 %i to i64
  %q = getelementptr float, ptr addrspace(2) %p, i64 %i64
  %q1 = getelementptr float, ptr addrspace(2) %q, i64 1
  %q2 = getelementptr float, ptr addrspace(2) %q1, i64 1
  %q5 = getelementptr float, ptr addrspace(2) %q2, i64 3
  %a = load float, ptr addrspace(2) %q
  %b = load float, ptr addrspace(2) %q1
  %c = load float, ptr addrspace(2) %q2
  %d = load float, ptr addrspace(2) %q5
  %b10 = fmul float %b, 10.0
  %c100 = fmul float %c, 100.0
  %d1k = fmul float %d, 1000.0
  %s0 = fadd float %a, %b10
  %s1 = fadd float %s0, %c100
  %s2 = fadd float %s1, %d1k
  ret float %s2
}
''' + meta('k', [('buf', 0, 'air.read', 2, 4, 4, 'float', 'in'), ('buf', 1, 'air.read_write', 1, 4, 4, 'float', 'out'), ('tid',)])

# lost: the base of the second GEP is a select of two pointers (no address-chain record) and the first index is not 0: the index cannot be expressed. The module must be REFUSED.
fx['gep_chain_lost'] = HDR + '''define void @k(ptr addrspace(1) %out, i32 %tid) {
entry:
  %t = zext i32 %tid to i64
  %b1 = getelementptr inbounds float, ptr addrspace(1) %out, i64 %t
  %b2 = getelementptr inbounds float, ptr addrspace(1) %out, i64 0
  %c = icmp eq i32 %tid, 0
  %sel = select i1 %c, ptr addrspace(1) %b1, ptr addrspace(1) %b2
  %q = getelementptr inbounds float, ptr addrspace(1) %sel, i64 3
  store float 1.0, ptr addrspace(1) %q
  ret void
}
''' + meta('k', [('buf', 0, 'air.read_write', 1, 4, 4, 'float', 'out'), ('tid',)])

# mixw: GEP-of-GEP where the first offset is an i32 and the folded offset an i64 (sext of an i16) (dynamic + dynamic, different widths): out[(t*4) + k], k = 0..3 from a SEXT i16.
fx['gep_chain_mixw'] = HDR + '''define void @k(ptr addrspace(1) %out, i32 %tid) {
entry:
  %b = mul i32 %tid, 4
  %base = getelementptr inbounds float, ptr addrspace(1) %out, i32 %b
  %k0 = trunc i32 %tid to i16
  %k1 = add i16 %k0, 1
  %k2 = add i16 %k0, 2
  %k3 = add i16 %k0, 3
  %e0 = sext i16 %k0 to i64
  %e1 = sext i16 %k1 to i64
  %e2 = sext i16 %k2 to i64
  %e3 = sext i16 %k3 to i64
  %q0 = getelementptr inbounds float, ptr addrspace(1) %base, i64 %e0
  store float 1.0, ptr addrspace(1) %q0
  %q1 = getelementptr inbounds float, ptr addrspace(1) %base, i64 %e1
  store float 2.0, ptr addrspace(1) %q1
  %q2 = getelementptr inbounds float, ptr addrspace(1) %base, i64 %e2
  store float 3.0, ptr addrspace(1) %q2
  %q3 = getelementptr inbounds float, ptr addrspace(1) %base, i64 %e3
  store float 4.0, ptr addrspace(1) %q3
  ret void
}
''' + meta('k', [('buf', 0, 'air.read_write', 1, 4, 4, 'float', 'out'), ('tid',)])

outdir = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
llas = 'llvm-as-18' if subprocess.call('command -v llvm-as-18 >/dev/null', shell=True) == 0 else 'llvm-as'
TYPED = { 'gep_chain_helper': ['2=6'] }   # the helper's `constant float *` parameter must be a TYPED pointer (addrspace 2 -> type id 6 = float; python3 -I air_gep_int_typedptr.py x.bc /dev/null --list) for the translator to register it
here = os.path.dirname(os.path.abspath(__file__))
for name, text in fx.items():
    open(os.path.join(outdir, name + '.ll'), 'w').write(text)
    dst = os.path.join(outdir, name + '.air.bc')
    if name in TYPED:
        tmp = dst + '.tmp'
        subprocess.check_call([llas, os.path.join(outdir, name + '.ll'), '-o', tmp])
        subprocess.check_call([sys.executable, '-I', os.path.join(here, 'air_gep_int_typedptr.py'), tmp, dst] + TYPED[name])
        os.remove(tmp)
    else:
        subprocess.check_call([llas, os.path.join(outdir, name + '.ll'), '-o', dst])
    print('wrote', name)
