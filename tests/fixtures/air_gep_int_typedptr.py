#!/usr/bin/env python3
"""Turn opaque-pointer LLVM bitcode (llvm-as-18) into TYPED-pointer bitcode for the types we name, the way Apple's AIR spells struct buffer arguments
(`%S addrspace(2)*`): every `ptr addrspace(N)` type record (TYPE_CODE_OPAQUE_POINTER = 25) whose address space is listed on the command line becomes
TYPE_CODE_POINTER = 8 [pointee type id, address space].  The translator (translate_function.c buffer_arg_struct_ty) takes a struct buffer argument's layout
from the declared pointee; an opaque pointer has none.

  usage: air_gep_int_typedptr.py in.bc out.bc [--list] AS=TYPEID ...        (--list prints the type table; TYPEIDs are the type-table indices)

Only the TYPE block is rewritten.  The result must have the SAME length in 32-bit words (so no length / VST-offset / wrapper field moves): the script refuses otherwise
(add or remove an unused `@pad<N> = external global iN` in the .ll to change the padding at the end of the type block and retry).
HAND tooling for tests/air-gep-int-lavapipe-unit.c fixtures; not part of the build.
"""
import struct, sys

class R:
    def __init__(s, data, pos=0): s.d, s.p = data, pos
    def bits(s, n):
        v = 0
        for i in range(n):
            v |= ((s.d[s.p >> 3] >> (s.p & 7)) & 1) << i; s.p += 1
        return v
    def vbr(s, n):
        hi = 1 << (n - 1); v = 0; sh = 0
        while True:
            c = s.bits(n); v |= (c & (hi - 1)) << sh; sh += n - 1
            if not c & hi: return v
    def align(s): s.p = (s.p + 31) & ~31

class W:
    def __init__(s): s.v, s.n = 0, 0
    def bits(s, val, n): s.v |= (val & ((1 << n) - 1)) << s.n; s.n += n
    def vbr(s, val, n):
        hi = 1 << (n - 1)
        while val >= hi: s.bits((val & (hi - 1)) | hi, n); val >>= n - 1
        s.bits(val, n)
    def copy(s, data, start, end):
        r = R(data, start)
        while r.p < end:
            k = min(32, end - r.p); s.bits(r.bits(k), k)
    def align(s): s.bits(0, (-s.n) & 31)
    def tobytes(s): return s.v.to_bytes((s.n + 7) // 8, 'little')

def read_abbrev(r):
    ops = []
    for _ in range(r.vbr(5)):
        if r.bits(1): ops.append(('lit', r.vbr(8)))
        else:
            e = r.bits(3); ops.append(({1: 'fixed', 2: 'vbr', 3: 'array', 4: 'char6', 5: 'blob'}[e], r.vbr(5) if e in (1, 2) else 0))
    return ops

def read_scalar(r, op):
    k, w = op
    if k == 'lit': return w
    if k == 'fixed': return r.bits(w)
    if k == 'vbr': return r.vbr(w)
    if k == 'char6': return r.bits(6)
    raise SystemExit('unsupported abbrev op ' + k)

def read_abbrev_record(r, ab):
    vals = []
    i = 0
    while i < len(ab):
        k, w = ab[i]
        if k == 'array':
            n = r.vbr(6); el = ab[i + 1]
            vals += [read_scalar(r, el) for _ in range(n)]; i += 2
        elif k == 'blob': raise SystemExit('blob in type block')
        else: vals.append(read_scalar(r, ab[i])); i += 1
    return vals

def main():
    a = sys.argv[1:]
    lst = '--list' in a
    a = [x for x in a if x != '--list']
    inp, outp, maps = a[0], a[1], {int(x.split('=')[0]): int(x.split('=')[1]) for x in a[2:]}
    data = open(inp, 'rb').read()
    base = 0
    if struct.unpack('<I', data[:4])[0] == 0x0B17C0DE: base = struct.unpack('<I', data[8:12])[0]
    r = R(data, base * 8 + 32)               # after 'BC' 0xC0DE
    tb = None
    # walk top level -> MODULE block -> TYPE block (id 17)
    def enter(r):
        bid = r.vbr(8); w = r.vbr(4); r.align(); ln = r.bits(32); return bid, w, ln
    while tb is None:
        aid = r.bits(2)
        if aid != 1: raise SystemExit('unexpected top-level abbrev id %d' % aid)
        bid, w, ln = enter(r)
        if bid != 8: r.p += ln * 32; continue
        mod_w = w
        while True:   # inside module: only sub-blocks matter before the type block, other records are scanned generically
            start = r.p
            aid = r.bits(mod_w)
            if aid == 1:
                bid2, w2, ln2 = enter(r)
                if bid2 == 17: tb = (start, w2, ln2, r.p); break
                r.p += ln2 * 32
            elif aid == 3:   # unabbreviated record
                r.vbr(6); n = r.vbr(6)
                for _ in range(n): r.vbr(6)
            else:
                raise SystemExit('module-level abbreviated/other record before the type block (id %d)' % aid)
    start, w, ln, body = tb
    end_body = body + ln * 32
    r = R(data, body)
    abbrevs = []
    segs = []            # (start, end, replacement bit-writer or None)
    typeid = 0; table = []
    while True:
        rs = r.p
        aid = r.bits(w)
        if aid == 0: break   # END_BLOCK
        if aid == 2: abbrevs.append(read_abbrev(r)); continue
        if aid == 3:
            code = r.vbr(6); n = r.vbr(6); ops = [r.vbr(6) for _ in range(n)]
        else:
            vals = read_abbrev_record(r, abbrevs[aid - 4]); code, ops = vals[0], vals[1:]
        if code not in (1, 19):   # NUMENTRY, STRUCT_NAME do not define a type
            table.append((typeid, code, ops))
            if code == 25 and ops[0] in maps:
                nw = W(); nw.bits(3, w); nw.vbr(8, 6); nw.vbr(2, 6); nw.vbr(maps[ops[0]], 6); nw.vbr(ops[0], 6)
                segs.append((rs, r.p, nw))
            typeid += 1
    if lst:
        for t in table: print(t)
        return
    # new body = old bits with replaced records, then END_BLOCK + align
    nb = W()
    cur = body
    for s, e, rep in segs:
        nb.copy(data, cur, s)
        # append replacement bits
        for i in range(0, rep.n, 32):
            k = min(32, rep.n - i); nb.bits((rep.v >> i) & ((1 << k) - 1), k)
        cur = e
    # tail up to (and including) the END_BLOCK id
    tail_end = r.p      # after END_BLOCK abbrev id
    nb.copy(data, cur, tail_end); nb.align()
    new_words = nb.n // 32
    if new_words != ln:
        raise SystemExit('type block would change size (%d -> %d words): adjust @pad globals in the .ll and retry' % (ln, new_words))
    out = bytearray(data)
    nbytes = nb.tobytes()
    out[body // 8: body // 8 + len(nbytes)] = nbytes
    open(outp, 'wb').write(bytes(out))
    print('patched %d pointer type(s), type block unchanged at %d words' % (len(segs), ln))

main()
