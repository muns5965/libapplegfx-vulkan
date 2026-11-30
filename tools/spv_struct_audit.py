#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Offline STRUCTURE audit of one SPIR-V module (diagnostic tool, stdlib only, no spirv-dis).

Answers, for a module that a driver rejects (e.g. Adreno vkCreateGraphicsPipelines -13) the questions a
driver compiler cares about and that spv_iface_audit.py does not cover: module size, function count and sizes,
call-graph depth, blocks / loops / switches per function, Function-storage locals, Phi / Undef counts,
64-bit arithmetic and 64-bit dynamic vector indices, descriptor bindings by kind, input attachments,
capability / extension requirements, and the live range of the Input-variable loads in the entry function.

Usage:  spv_struct_audit.py <module.spv> [--json] [--compare <other.spv>]
Exit:   0 ok, 2 usage / parse error.

It states what the module DECLARES. It does not predict what any driver accepts; the `observations` list
separates plain facts (counts) from `hypothesis` hints, which are never a statement about a cause.
"""
import json
import struct
import sys
from collections import Counter, defaultdict

OPS = {  # public SPIR-V opcode numbers used here
    'Undef': 1, 'Name': 5, 'EntryPoint': 15, 'ExecutionMode': 16, 'Capability': 17, 'Extension': 10,
    'TypeVoid': 19, 'TypeBool': 20, 'TypeInt': 21, 'TypeFloat': 22, 'TypeVector': 23, 'TypeMatrix': 24,
    'TypeImage': 25, 'TypeSampler': 26, 'TypeSampledImage': 27, 'TypeArray': 28, 'TypeRuntimeArray': 29,
    'TypeStruct': 30, 'TypePointer': 32, 'TypeFunction': 33, 'Function': 54, 'FunctionParameter': 55,
    'FunctionEnd': 56, 'FunctionCall': 57, 'Variable': 59, 'Load': 61, 'Store': 62, 'AccessChain': 65,
    'PtrAccessChain': 67, 'Decorate': 71, 'VectorExtractDynamic': 77, 'VectorInsertDynamic': 78,
    'ImageRead': 98, 'Phi': 245, 'LoopMerge': 246, 'SelectionMerge': 247, 'Label': 248, 'Switch': 251,
    'BranchConditional': 250, 'ExtInst': 12, 'ImageSampleImplicitLod': 87, 'ImageSampleExplicitLod': 88,
    'FConvert': 115, 'SpecConstantOp': 52, 'ForwardPointer': 39, 'Kill': 252, 'DemoteToHelper': 5380,
    'ControlBarrier': 224, 'MemoryBarrier': 225,
}
NAME = {v: k for k, v in OPS.items()}
SC = {0: 'UniformConstant', 1: 'Input', 2: 'Uniform', 3: 'Output', 4: 'Workgroup', 6: 'Private', 7: 'Function',
      9: 'PushConstant', 12: 'StorageBuffer'}
CAPS = {1: 'Matrix', 2: 'Shader', 9: 'Float16', 10: 'Float64', 11: 'Int64', 12: 'Int64Atomics', 22: 'Int16',
        39: 'Int8', 40: 'InputAttachment', 50: 'ImageQuery', 4433: 'StorageBuffer16BitAccess',
        4448: 'StorageBuffer8BitAccess', 4441: 'VariablePointersStorageBuffer', 4442: 'VariablePointers',
        4437: 'DeviceGroup', 4478: 'ShaderViewportIndexLayerEXT', 5301: 'DemoteToHelperInvocation'}
INT64_ALU = {'IAdd', 'ISub', 'IMul', 'UDiv', 'SDiv', 'UMod', 'SRem', 'SMod', 'ShiftLeftLogical',
             'ShiftRightLogical', 'ShiftRightArithmetic', 'BitwiseOr', 'BitwiseXor', 'BitwiseAnd'}
ALU_NUM = {128: 'IAdd', 130: 'ISub', 132: 'IMul', 134: 'UDiv', 135: 'SDiv', 137: 'UMod', 138: 'SRem', 139: 'SMod',
           194: 'ShiftRightLogical', 195: 'ShiftRightArithmetic', 196: 'ShiftLeftLogical', 197: 'BitwiseOr',
           198: 'BitwiseXor', 199: 'BitwiseAnd'}
CONV_NUM = {113: 'ConvertFToU', 114: 'ConvertFToS', 111: 'ConvertSToF', 112: 'ConvertUToF', 116: 'SConvert',
            115: 'FConvert', 113 + 0: 'ConvertFToU'}
UCONVERT, SCONVERT = 113, 114  # placeholders replaced below (real numbers: UConvert=113, SConvert=114)


def parse(path):
    with open(path, 'rb') as fh:
        data = fh.read()
    if len(data) < 20 or len(data) % 4:
        raise ValueError('not a SPIR-V binary (size %d)' % len(data))
    magic = struct.unpack_from('<I', data, 0)[0]
    if magic != 0x07230203:
        raise ValueError('bad magic 0x%08x' % magic)
    w = struct.unpack('<%dI' % (len(data) // 4), data)
    ins = []
    i = 5
    while i < len(w):
        n = w[i] >> 16
        if n == 0 or i + n > len(w):
            raise ValueError('malformed instruction at word %d' % i)
        ins.append((w[i] & 0xffff, w[i + 1:i + n]))
        i += n
    return w, ins


def audit(path):
    w, ins = parse(path)
    r = {'path': path, 'bytes': len(w) * 4, 'version': '%d.%d' % ((w[1] >> 16) & 0xff, (w[1] >> 8) & 0xff),
         'bound': w[3], 'instructions': len(ins)}
    types = {}      # id -> (kind, ...)
    ptrs = {}       # id -> (storage class, pointee)
    gvars = {}      # id -> (storage class, ptr type id)
    dec = defaultdict(dict)
    names = {}
    caps, exts = [], []
    entry = None
    fns = []        # dict per function
    cur = None
    result_type = {}
    defs = {}       # id -> opcode (for loads)
    hist = Counter()
    i64alu = 0
    dyn64 = 0
    int64_conv = 0
    in_fn_idx = -1
    for opc, o in ins:
        if opc == OPS['Capability']:
            caps.append(CAPS.get(o[0], str(o[0])))
        elif opc == OPS['Extension']:
            b = b''.join(struct.pack('<I', x) for x in o)
            exts.append(b.split(b'\0')[0].decode('latin1'))
        elif opc == OPS['EntryPoint'] and entry is None:
            entry = {'model': o[0], 'id': o[1], 'interface': 0}
            # name is a nul-terminated string; interface ids follow
            k = 2
            while k < len(o):
                if any(((o[k] >> s) & 0xff) == 0 for s in (0, 8, 16, 24)):
                    k += 1
                    break
                k += 1
            entry['interface'] = len(o) - k
        elif opc == OPS['Name']:
            b = b''.join(struct.pack('<I', x) for x in o[1:])
            names[o[0]] = b.split(b'\0')[0].decode('latin1')
        elif opc == OPS['Decorate']:
            if o[1] in (30, 33, 34, 11, 43):   # Location Binding DescriptorSet BuiltIn InputAttachmentIndex(43)
                dec[o[0]].setdefault(o[1], o[2] if len(o) > 2 else 0)
        elif opc == OPS['TypeInt']:
            types[o[0]] = ('int', o[1], o[2])
        elif opc == OPS['TypeFloat']:
            types[o[0]] = ('float', o[1])
        elif opc == OPS['TypeBool']:
            types[o[0]] = ('bool',)
        elif opc == OPS['TypeVoid']:
            types[o[0]] = ('void',)
        elif opc == OPS['TypeVector']:
            types[o[0]] = ('vec', o[1], o[2])
        elif opc == OPS['TypeMatrix']:
            types[o[0]] = ('mat', o[1], o[2])
        elif opc == OPS['TypeImage']:
            types[o[0]] = ('image', o[1], o[2], o[6], o[7])   # sampled type, dim, sampled(0/1/2), format
        elif opc == OPS['TypeSampler']:
            types[o[0]] = ('sampler',)
        elif opc == OPS['TypeSampledImage']:
            types[o[0]] = ('sampledimage', o[1])
        elif opc == OPS['TypeArray']:
            types[o[0]] = ('array', o[1], o[2])
        elif opc == OPS['TypeRuntimeArray']:
            types[o[0]] = ('rtarray', o[1])
        elif opc == OPS['TypeStruct']:
            types[o[0]] = ('struct', tuple(o[1:]))
        elif opc == OPS['TypePointer']:
            types[o[0]] = ('ptr', o[1], o[2])
            ptrs[o[0]] = (o[1], o[2])
        elif opc == OPS['TypeFunction']:
            types[o[0]] = ('fn', o[1], tuple(o[2:]))
        elif opc == OPS['Function']:
            cur = {'id': o[1], 'ninst': 0, 'blocks': 0, 'locals': 0, 'loops': 0, 'switches': 0, 'calls': [],
                   'params': 0, 'ptr_params': 0, 'phi': 0, 'cond': 0, 'type': o[3]}
            fns.append(cur)
            in_fn_idx = 0
        elif opc == OPS['FunctionEnd']:
            cur = None
        elif opc == OPS['Variable'] and cur is None:
            gvars[o[1]] = (o[2], o[0])
        if cur is not None and opc != OPS['Function']:
            cur['ninst'] += 1
            if opc == OPS['Label']:
                cur['blocks'] += 1
            elif opc == OPS['Variable']:
                cur['locals'] += 1
            elif opc == OPS['LoopMerge']:
                cur['loops'] += 1
            elif opc == OPS['Switch']:
                cur['switches'] += 1
            elif opc == OPS['BranchConditional']:
                cur['cond'] += 1
            elif opc == OPS['Phi']:
                cur['phi'] += 1
            elif opc == OPS['FunctionCall']:
                cur['calls'].append(o[2])
            elif opc == OPS['FunctionParameter']:
                cur['params'] += 1
                if types.get(o[0], ('',))[0] == 'ptr':
                    cur['ptr_params'] += 1
        hist[opc] += 1
        # result types for 64-bit analysis (only for ops with type+result)
        if opc in ALU_NUM:
            t = types.get(o[0])
            if t and t[0] == 'int' and t[1] == 64:
                i64alu += 1
        if opc in (OPS['VectorExtractDynamic'], OPS['VectorInsertDynamic']):
            idx = o[3] if opc == OPS['VectorExtractDynamic'] else o[4]
            it = result_type.get(idx)
            if it and types.get(it, ('',))[0] == 'int' and types[it][1] == 64:
                dyn64 += 1
        if opc in (113, 114) and len(o) >= 3:   # UConvert/SConvert
            t = types.get(o[0])
            if t and t[0] == 'int' and t[1] == 64:
                int64_conv += 1
        # remember result types (ids with a type operand first); cheap heuristic: opcodes that have type,result
        if opc not in (OPS['Name'], OPS['Decorate'], OPS['Store'], OPS['Label'], OPS['Capability'], OPS['Extension'],
                       OPS['EntryPoint'], OPS['ExecutionMode'], OPS['FunctionEnd'], OPS['LoopMerge'],
                       OPS['SelectionMerge'], OPS['Switch'], OPS['BranchConditional'], 249, 253, 254, 252, 56,
                       OPS['TypeInt'], OPS['TypeFloat'], OPS['TypeBool'], OPS['TypeVoid'], OPS['TypeVector'],
                       OPS['TypeMatrix'], OPS['TypeImage'], OPS['TypeSampler'], OPS['TypeSampledImage'],
                       OPS['TypeArray'], OPS['TypeRuntimeArray'], OPS['TypeStruct'], OPS['TypePointer'],
                       OPS['TypeFunction'], 14, 11, 3, 2, 1000) and len(o) >= 2 and o[0] in types.keys() | {o[0]}:
            if o[0] in types and types[o[0]][0] != 'fn':
                result_type[o[1]] = o[0]
    # fix result_type for functions (the Function opcode result id is o[1] with type o[0]); not needed here.
    r['capabilities'] = caps
    r['extensions'] = exts
    r['entry_model'] = {4: 'Fragment', 0: 'Vertex', 5: 'GLCompute'}.get(entry['model'], str(entry['model'])) if entry else None
    r['entry_interface_ids'] = entry['interface'] if entry else None
    # descriptors
    desc = []
    sc_count = Counter()
    for vid, (sc, pty) in gvars.items():
        sc_count[SC.get(sc, str(sc))] += 1
        d = dec.get(vid, {})
        pointee = types.get(ptrs.get(pty, (0, 0))[1])
        kind = None
        if sc == 0:
            t = pointee
            while t and t[0] in ('array', 'rtarray'):
                t = types.get(t[1])
            if t:
                if t[0] == 'sampler':
                    kind = 'sampler'
                elif t[0] == 'sampledimage':
                    kind = 'combined_image_sampler'
                elif t[0] == 'image':
                    kind = 'input_attachment' if t[2] == 6 else ('storage_image' if t[3] == 2 else 'sampled_image')
        elif sc in (2, 12):
            kind = 'storage_buffer' if sc == 12 or True else 'uniform_buffer'
        if kind and 33 in d:
            desc.append({'set': d.get(34, 0), 'binding': d[33], 'kind': kind, 'ia_index': d.get(43),
                         'name': names.get(vid, '')})
    r['storage_classes'] = dict(sc_count)
    bykind = Counter(x['kind'] for x in desc)
    r['descriptors'] = dict(bykind)
    r['descriptor_total'] = len(desc)
    r['input_attachments'] = [x for x in desc if x['kind'] == 'input_attachment']
    seen = defaultdict(list)
    for x in desc:
        seen[(x['set'], x['binding'])].append(x['kind'])
    r['binding_collisions'] = [{'set': k[0], 'binding': k[1], 'kinds': v} for k, v in seen.items() if len(v) > 1]
    r['max_binding'] = max([x['binding'] for x in desc], default=None)
    # functions
    byid = {f['id']: f for f in fns}
    r['functions'] = len(fns)
    ent_fn = byid.get(entry['id']) if entry else None
    r['entry_fn'] = {k: ent_fn[k] for k in ('ninst', 'blocks', 'locals', 'loops', 'switches', 'cond', 'phi')} if ent_fn else None
    sizes = sorted(((f['ninst'], f['id']) for f in fns), reverse=True)
    r['largest_functions'] = [{'id': i, 'ninst': n, 'blocks': byid[i]['blocks'], 'locals': byid[i]['locals'],
                               'loops': byid[i]['loops'], 'switches': byid[i]['switches']} for n, i in sizes[:5]]
    r['total_function_locals'] = sum(f['locals'] for f in fns)
    r['total_blocks'] = sum(f['blocks'] for f in fns)
    r['total_loops'] = sum(f['loops'] for f in fns)
    r['total_switches'] = sum(f['switches'] for f in fns)
    r['total_phi'] = sum(f['phi'] for f in fns)
    r['ptr_param_functions'] = sum(1 for f in fns if f['ptr_params'])
    r['ptr_params'] = sum(f['ptr_params'] for f in fns)
    # call graph depth (longest chain), recursion
    depth = {}
    onstack = set()
    recursive = [False]

    def dep(fid):
        if fid in depth:
            return depth[fid]
        if fid in onstack:
            recursive[0] = True
            return 0
        onstack.add(fid)
        f = byid.get(fid)
        d = 0
        if f:
            for c in set(f['calls']):
                d = max(d, 1 + dep(c))
        onstack.discard(fid)
        depth[fid] = d
        return d
    r['call_depth'] = dep(entry['id']) if entry else None
    r['recursive'] = recursive[0]
    r['call_sites'] = sum(len(f['calls']) for f in fns)
    # callee fan-in
    fin = Counter(c for f in fns for c in f['calls'])
    r['most_called'] = [{'id': k, 'sites': v, 'ninst': byid[k]['ninst'] if k in byid else None} for k, v in fin.most_common(3)]
    # opcode facts
    def H(n):
        return hist.get(OPS[n], 0)
    r['facts'] = {'OpPhi': H('Phi'), 'OpUndef': H('Undef'), 'OpPtrAccessChain': H('PtrAccessChain'),
                  'OpAccessChain': H('AccessChain'), 'OpSwitch': H('Switch'), 'OpLoopMerge': H('LoopMerge'),
                  'OpImageRead': H('ImageRead'), 'OpFConvert': H('FConvert'), 'OpExtInst': H('ExtInst'),
                  'OpSpecConstantOp': H('SpecConstantOp'), 'OpForwardPointer': H('ForwardPointer'),
                  'OpKill': H('Kill'), 'barriers': H('ControlBarrier') + H('MemoryBarrier'),
                  'sampling': H('ImageSampleImplicitLod') + H('ImageSampleExplicitLod'),
                  'int64_alu': i64alu, 'dyn_vector_index_64bit': dyn64, 'int64_convert': int64_conv,
                  'dyn_vector_ops': H('VectorExtractDynamic') + H('VectorInsertDynamic')}
    r['has_int64_type'] = any(t[0] == 'int' and t[1] == 64 for t in types.values())
    r['has_half'] = any(t[0] == 'float' and t[1] == 16 for t in types.values())
    # ---- input load live ranges in the entry function (second pass, instruction index inside the function)
    inputs = {vid for vid, (sc, _) in gvars.items() if sc == 1}
    if entry and ent_fn:
        pos = -1
        infn = False
        loads = {}      # result id -> (var id, pos)
        uses = defaultdict(list)
        lbl = -1
        for opc, o in ins:
            if opc == OPS['Function']:
                infn = o[1] == entry['id']
                pos = -1
                continue
            if not infn:
                continue
            if opc == OPS['FunctionEnd']:
                break
            pos += 1
            if opc == OPS['Label']:
                lbl += 1
            if opc == OPS['Load'] and o[2] in inputs:
                loads[o[1]] = (o[2], pos, lbl)
            else:
                for x in o:
                    if x in loads:
                        uses[x].append((pos, lbl))
        out = []
        for rid, (vid, p, lb) in loads.items():
            u = uses.get(rid, [])
            d = dec.get(vid, {})
            nm = 'Location %d' % d[30] if 30 in d else ('BuiltIn %d' % d[11] if 11 in d else names.get(vid, str(vid)))
            out.append({'input': nm, 'load_pos': p, 'load_block': lb, 'uses': len(u),
                        'first_use': min((x[0] for x in u), default=None), 'last_use': max((x[0] for x in u), default=None),
                        'use_blocks': sorted({x[1] for x in u}), 'span': (max(x[0] for x in u) - p) if u else 0})
        r['entry_input_loads'] = sorted(out, key=lambda x: x['load_pos'])
    else:
        r['entry_input_loads'] = []
    r['observations'] = observations(r)
    return r


def observations(r):
    o = []
    f = r['facts']
    e = r['entry_fn']
    o.append('fact: %d bytes, %d instructions, %d functions, call depth %s%s' % (
        r['bytes'], r['instructions'], r['functions'], r['call_depth'], ' (RECURSIVE)' if r['recursive'] else ''))
    if e:
        o.append('fact: entry function %d instructions, %d blocks, %d Function locals, %d loops, %d switches (module total: '
                 '%d locals, %d blocks, %d phi)' % (e['ninst'], e['blocks'], e['locals'], e['loops'], e['switches'],
                                                   r['total_function_locals'], r['total_blocks'], r['total_phi']))
    o.append('fact: descriptors %s (total %d, max binding %s)' % (r['descriptors'], r['descriptor_total'], r['max_binding']))
    ia = r['input_attachments']
    if ia:
        o.append('fact: %d input attachment(s): %s' % (len(ia), ', '.join('set%d/bind%d idx%s' % (x['set'], x['binding'], x['ia_index']) for x in ia)))
    for c in r['binding_collisions']:
        same = len(set(c['kinds'])) == 1
        o.append('fact: %s set %d binding %d: %d variables (%s)%s' % (
            'binding ALIASING' if same else 'BINDING COLLISION of different kinds', c['set'], c['binding'], len(c['kinds']), '+'.join(sorted(set(c['kinds']))),
            ' - legal in Vulkan only if the types are compatible with one buffer; spirv-val does not flag it' if same else ' - the layout can hold only one kind; spirv-val does not flag it'))
    o.append('fact: capabilities %s; extensions %s' % (','.join(r['capabilities']), ','.join(r['extensions']) or '-'))
    o.append('fact: Int64 ALU ops %d, 64-bit dynamic vector indices %d, 64-bit convert %d; OpImageRead %d; OpUndef %d; pointer parameters %d in %d functions' % (
        f['int64_alu'], f['dyn_vector_index_64bit'], f['int64_convert'], f['OpImageRead'], f['OpUndef'], r['ptr_params'], r['ptr_param_functions']))
    il = r['entry_input_loads']
    if il:
        far = [x for x in il if x['uses'] and x['span'] > 500]
        if far:
            o.append('hypothesis-hint (NOT a cause): %d Input load(s) in the entry are used >500 instructions after the load (%s); '
                     'a driver that keeps varyings live from the load to the use pays for the whole span' % (
                         len(far), ', '.join('%s span %d' % (x['input'], x['span']) for x in far)))
    if e and e['locals'] > 1000:
        o.append('hypothesis-hint (NOT a cause): %d Function-storage variables in one function' % e['locals'])
    if f['OpPhi'] == 0 and e and e['blocks'] > 100:
        o.append('hypothesis-hint (NOT a cause): no OpPhi although %d blocks (all values go through memory)' % e['blocks'])
    return o


def show(r):
    print('SPIR-V structure audit: %s' % r['path'])
    for line in r['observations']:
        print('  ' + line)
    print('  largest functions: ' + '; '.join('id%d %d inst/%d blk/%d loc' % (x['id'], x['ninst'], x['blocks'], x['locals']) for x in r['largest_functions']))
    print('  most called: ' + '; '.join('id%d x%d (%s inst)' % (x['id'], x['sites'], x['ninst']) for x in r['most_called']))
    if r['entry_input_loads']:
        print('  entry Input loads (position = instruction index in the entry function):')
        for x in r['entry_input_loads']:
            print('    %-14s load@%-6d blk %-4d uses %d first %s last %s span %d use-blocks %s' % (
                x['input'], x['load_pos'], x['load_block'], x['uses'], x['first_use'], x['last_use'], x['span'], x['use_blocks'][:6]))


def compare(a, b):
    print('COMPARE  A=%s\n         B=%s' % (a['path'], b['path']))
    rows = [('bytes', a['bytes'], b['bytes']), ('instructions', a['instructions'], b['instructions']),
            ('functions', a['functions'], b['functions']), ('call_depth', a['call_depth'], b['call_depth']),
            ('entry inst', (a['entry_fn'] or {}).get('ninst'), (b['entry_fn'] or {}).get('ninst')),
            ('entry locals', (a['entry_fn'] or {}).get('locals'), (b['entry_fn'] or {}).get('locals')),
            ('total locals', a['total_function_locals'], b['total_function_locals']),
            ('total blocks', a['total_blocks'], b['total_blocks']), ('phi', a['total_phi'], b['total_phi']),
            ('descriptors', a['descriptor_total'], b['descriptor_total']), ('max binding', a['max_binding'], b['max_binding']),
            ('input attachments', len(a['input_attachments']), len(b['input_attachments'])),
            ('binding collisions', len(a['binding_collisions']), len(b['binding_collisions']))]
    for k in a['facts']:
        rows.append((k, a['facts'][k], b['facts'][k]))
    for n, x, y in rows:
        print('  %-26s %10s %10s %s' % (n, x, y, '' if x == y else '<-- differs'))


def main(argv):
    args = [a for a in argv[1:] if not a.startswith('--')]
    if len(args) < 1 or (('--compare' in argv) and len(args) != 2):
        sys.stderr.write(__doc__.split('\n\n')[2] + '\n')
        return 2
    try:
        a = audit(args[0])
        b = audit(args[1]) if '--compare' in argv else None
    except (OSError, ValueError, struct.error) as e:
        sys.stderr.write('spv_struct_audit: %s\n' % e)
        return 2
    if '--json' in argv:
        print(json.dumps(a if b is None else {'a': a, 'b': b}, indent=1, default=str))
    elif b is not None:
        compare(a, b)
    else:
        show(a)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
