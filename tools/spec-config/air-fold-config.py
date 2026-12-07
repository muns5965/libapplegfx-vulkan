import re,sys
src,dst,hexs=sys.argv[1:4]; maskpath=sys.argv[4] if len(sys.argv)>4 else None   # optional: file that receives the 52-byte mask (hex) of the Buffer0 bytes the folding consumed
cfg=bytes.fromhex(hexs); assert len(cfg)==52
t=open(src).read().split('\n')
IMG_OFF=[0,1,2,3,4,8,10,11,12,13,14,15]
g4=re.compile(r'^\s*(%\d+) = getelementptr inbounds %"struct.CA::OGL::Metal::FragmentShaderConfig", ptr addrspace\(2\) %8, i64 0, i32 0, i64 (\d), i32 (\d+)$')
g2=re.compile(r'^\s*(%\d+) = getelementptr inbounds %"struct.CA::OGL::Metal::FragmentShaderConfig", ptr addrspace\(2\) %8, i64 0, i32 (\d+)$')
ld=re.compile(r'^\s*(%\d+) = load (i8|<4 x i8>|<2 x i8>), ptr addrspace\(2\) (%\d+),.*$')
off={}
for l in t:
    m=g4.match(l)
    if m: off[m.group(1)]=int(m.group(2))*16+IMG_OFF[int(m.group(3))]; continue
    m=g2.match(l)
    if m and 1<=int(m.group(2))<=17: off[m.group(1)]=32+int(m.group(2))-1
sub={}; out=[]; n=0; mask=bytearray(52)
for l in t:
    m=ld.match(l)
    if m and m.group(3) in off:
        o=off[m.group(3)]; ty=m.group(2)
        if ty=='i8': c=str(cfg[o])
        else:
            k=4 if ty=='<4 x i8>' else 2
            c='<'+', '.join('i8 %d'%cfg[o+i] for i in range(k))+'>'
        mask[o:o+(1 if ty=='i8' else k)]=b'\xff'*(1 if ty=='i8' else k)   # exactly the bytes that were replaced by constants: a config that agrees on these bytes yields the same module
        sub[m.group(1)]=c; n+=1; continue
    out.append(l)
body='\n'.join(out)
body=re.sub(r'%\d+\b(?!:)',lambda m: sub.get(m.group(0),m.group(0)),body) if False else body
# substitute only inside the A2Xghfc function numbering context: SSA ids are function-local; restrict to first function body
first=body.index('define <{ <4 x half>, <4 x half> }> @A2Xghfc')
end=body.index('\n}\n',first)+3
fn=body[first:end]
fn=re.sub(r'%\d+\b',lambda m: sub.get(m.group(0),m.group(0)),fn)
open(dst,'w').write(body[:first]+fn+body[end:]); print('folded loads',n)
if maskpath: open(maskpath,'w').write(mask.hex()+'\n')
