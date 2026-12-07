import re,sys
# fold 8-bit integer compare / logic over known constants (spirv-opt does not fold these), emitting bool/u32 constants
src,dst=sys.argv[1:3]
L=open(src).read().split('\n')
val={}     # id -> int (u8/u32 consts) or bool
ty={}
for l in L:
    m=re.match(r'^\s*(%\d+) = OpConstant (%\d+) (\d+)$',l)
    if m: val[m.group(1)]=int(m.group(3)); ty[m.group(1)]=m.group(2)
    m=re.match(r'^\s*(%\d+) = OpConstantTrue (%\d+)$',l)
    if m: val[m.group(1)]=True; ty[m.group(1)]=m.group(2)
    m=re.match(r'^\s*(%\d+) = OpConstantFalse (%\d+)$',l)
    if m: val[m.group(1)]=False; ty[m.group(1)]=m.group(2)
BOOL=U8=U32=None
for l in L:
    m=re.match(r'^\s*(%\d+) = OpTypeBool$',l)
    if m: BOOL=m.group(1)
    m=re.match(r'^\s*(%\d+) = OpTypeInt (\d+) 0$',l)
    if m and m.group(2)=='8': U8=m.group(1)
    if m and m.group(2)=='32': U32=m.group(1)
for l in L:
    m=re.match(r'^\s*(%\d+) = OpConstantNull (%\d+)$',l)
    if m and m.group(2) in (BOOL,U8,U32): val[m.group(1)]=False if m.group(2)==BOOL else 0; ty[m.group(1)]=m.group(2)
newc=[]; nid=[950000]
def mkc(t,v):
    key=(t,v)
    for i,(k,cid) in enumerate([(k,c) for k,c in cache.items()]): pass
    if key in cache: return cache[key]
    nid[0]+=1; cid='%%%d'%nid[0]
    if t==BOOL: newc.append('%s = %s %s'%(cid,'OpConstantTrue' if v else 'OpConstantFalse',BOOL))
    else: newc.append('%s = OpConstant %s %d'%(cid,t,v))
    cache[key]=cid; val[cid]=v; ty[cid]=t; return cid
cache={}
for k,v in list(val.items()): cache.setdefault((ty[k],v),k)
subst={}
def S(x):
    seen=set()
    while x in subst:
        if x in seen: raise SystemExit('substitution cycle at '+x)
        seen.add(x); x=subst[x]
    return x
total=0
for it in range(40):
    ch=0; out=[]
    for l in L:
        m=re.match(r'^(\s*)(%\d+) = (OpIEqual|OpINotEqual|OpULessThan|OpUGreaterThan|OpULessThanEqual|OpUGreaterThanEqual|OpBitwiseAnd|OpBitwiseOr|OpUConvert|OpLogicalAnd|OpLogicalOr|OpLogicalEqual|OpLogicalNotEqual|OpLogicalNot) (%\d+) (%\d+)(?: (%\d+))?$',l)
        if m:
            ind,r,op,t,a,b=m.groups()
            a=S(a); b=S(b) if b else None
            if a in val and (b is None or b in val) and r not in subst:
                x=val[a]; y=val[b] if b else None; v=None
                if op=='OpIEqual': v=(x==y)
                elif op=='OpINotEqual': v=(x!=y)
                elif op=='OpULessThan': v=x<y
                elif op=='OpUGreaterThan': v=x>y
                elif op=='OpULessThanEqual': v=x<=y
                elif op=='OpUGreaterThanEqual': v=x>=y
                elif op=='OpBitwiseAnd' and ty[a]==ty[b]: v=x&y
                elif op=='OpBitwiseOr' and ty[a]==ty[b]: v=x|y
                elif op=='OpLogicalAnd': v=bool(x) and bool(y)
                elif op=='OpLogicalOr': v=bool(x) or bool(y)
                elif op=='OpLogicalEqual': v=bool(x)==bool(y)
                elif op=='OpLogicalNotEqual': v=bool(x)!=bool(y)
                elif op=='OpLogicalNot' and b is None: v=not bool(x)
                elif op=='OpUConvert' and b is None and not isinstance(x,bool): v=x & ({U8:0xff,U32:0xffffffff}.get(t,-1) if t in (U8,U32) else -1)
                if v is not None and (op!='OpUConvert' or t in (U32,U8)):
                    tt=BOOL if op.startswith('OpLogical') or op in('OpIEqual','OpINotEqual','OpULessThan','OpUGreaterThan','OpULessThanEqual','OpUGreaterThanEqual') else t
                    if tt in (BOOL,U8,U32):
                        subst[r]=mkc(tt,v); ch+=1; total+=1; continue
        m=re.match(r'^(\s*)(%\d+) = OpSelect (%\d+) (%\d+) (%\d+) (%\d+)$',l)
        if m:
            ind,r,t,c,a2,b2=m.groups(); c=S(c)
            if c in val and isinstance(val[c],bool) and r not in subst:
                subst[r]=S(a2) if val[c] else S(b2); ch+=1; total+=1; continue
        out.append(l)
    L=out
    if not ch: break
res=[];ins=False
for l in L:
    if not ins and re.search(r'= OpFunction ',l): res+=['        '+c for c in newc]; ins=True
    res.append(l)
body='\n'.join(res)
body=re.sub(r'%\d+\b',lambda m: S(m.group(0)),body)
open(dst,'w').write(body); print('folded ops',total)
