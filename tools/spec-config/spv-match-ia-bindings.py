#!/usr/bin/env python3
# Test-harness helper: give the input attachments of a specialized fragment module the SAME binding numbers (by InputAttachmentIndex) as the original module.
# The binding number of an input attachment has no meaning for the host (identified by role), but spv-pixel-equiv shares one pipeline layout between both modules.
# usage: spv-match-ia-bindings.py <orig.spv> <spec.spv> <out.spv>
import struct,sys
def words(p): b=open(p,'rb').read(); return list(struct.unpack('<%dI'%(len(b)//4),b))
def decs(w):
    i=5; ia={}; bind={}; at={}
    while i<len(w):
        n=w[i]>>16; op=w[i]&0xffff
        if op==71:   # OpDecorate
            if w[i+2]==43: ia[w[i+1]]=w[i+3]
            if w[i+2]==33: bind[w[i+1]]=(i+3)
        i+=n
    return ia,bind
o=words(sys.argv[1]); s=words(sys.argv[2])
ia_o,b_o=decs(o); ia_s,b_s=decs(s)
want={ia_o[v]:o[b_o[v]] for v in ia_o if v in b_o}
for v,role in ia_s.items():
    if role in want: s[b_s[v]]=want[role]
open(sys.argv[3],'wb').write(struct.pack('<%dI'%len(s),*s))
print('input attachment bindings by role:',want)
