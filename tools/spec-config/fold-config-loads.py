import re,sys
src,dst,hexs=sys.argv[1:4]
cfg=bytes.fromhex(hexs); assert len(cfg)==52
text=open(src).read(); lines=text.split('\n')
cmap={}
for l in lines:
    m=re.match(r'^\s*(%\d+) = OpConstant %41 (\d+)$',l)
    if m: cmap[m.group(1)]=int(m.group(2))
IMG_OFF=[0,1,2,3,4,8,10,11,12,13,14,15]; IMG_LEN=[1,1,1,1,4,2,1,1,1,1,1,1]
chain={}  # ptr id -> (offset,len)
cre4=re.compile(r'^\s*(%\d+) = OpAccessChain %\d+ %14 (%\d+) (%\d+) (%\d+)$')
cre2=re.compile(r'^\s*(%\d+) = OpAccessChain %7827 %14 (%\d+)$')
subst={}; newc=[]; out=[]; n=0; nid=[900000]
def cst(tp,vals):
    nid[0]+=1; cid='%%%d'%nid[0]
    if tp=='%212': newc.append('%s = OpConstant %%212 %d'%(cid,vals[0]))
    else:
        ids=[]
        for v in vals:
            nid[0]+=1; c2='%%%d'%nid[0]; newc.append('%s = OpConstant %%212 %d'%(c2,v)); ids.append(c2)
        newc.append('%s = OpConstantComposite %s %s'%(cid,tp,' '.join(ids)))
    return cid
cache={}
def mk(tp,off,ln):
    k=(tp,off,ln)
    if k not in cache: cache[k]=cst(tp,list(cfg[off:off+ln]))
    return cache[k]
for l in lines:
    m=cre4.match(l)
    if m and m.group(2) in cmap and m.group(3) in cmap and m.group(4) in cmap and cmap[m.group(2)]==0:
        I=cmap[m.group(3)]; F=cmap[m.group(4)]
        if I in (0,1) and F<12: chain[m.group(1)]=(I*16+IMG_OFF[F],IMG_LEN[F]); 
        out.append(l); continue
    m=cre2.match(l)
    if m and m.group(2) in cmap and 1<=cmap[m.group(2)]<=17:
        chain[m.group(1)]=(32+cmap[m.group(2)]-1,1); out.append(l); continue
    m=re.match(r'^(\s*)(%\d+) = OpLoad (%\d+) (%\d+)$',l)
    if m and m.group(4) in chain and m.group(3) in ('%212','%7596','%7598'):
        off,ln=chain[m.group(4)]
        if (m.group(3)=='%212' and ln==1) or (m.group(3)=='%7596' and ln==4) or (m.group(3)=='%7598' and ln==2):
            subst[m.group(2)]=mk(m.group(3),off,ln); n+=1; continue
    out.append(l)
res=[]; ins=False
for l in out:
    if not ins and re.search(r'= OpFunction ',l):
        res+=['        '+c for c in newc]; ins=True
    res.append(l)
    pass
assert ins
body='\n'.join(res)
body=re.sub(r'%\d+\b',lambda m: subst.get(m.group(0),m.group(0)),body)
open(dst,'w').write(body); print('folded loads',n)
