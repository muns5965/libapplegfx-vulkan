#!/usr/bin/env python3
"""Triage model for tier R t1blend (run 49082906960): recompute, for every blend case, how many elements would differ from the Apple data if lagfx's output were
Apple's blend of (source row y-1, destination column x) with row 0 left at the clear colour, i.e. the Apple picture moved ONE ROW DOWN (colour of quad q drawn at row q/n + 1).
Compare with the "L~A: <diff>/<total>" counts the test logged. Usage: tests/air-ref-shift-model.py <airpath log>
Tolerances are those of the manifest (u8 within 1 LSB; f16 within 1 ulp). The model uses float32 tables like tests/metal-ref-airref.h. SPDX-License-Identifier: MIT"""
import re, sys
import numpy as np
S8=[(0,0,0,0),(255,255,255,255),(255,0,0,128),(0,255,0,221),(0,0,255,1),(128,128,128,128),(200,100,50,254),(10,20,30,40),(255,128,0,255),(1,2,3,0),(64,191,32,96),(250,250,250,250),(17,34,51,68),(221,221,221,221),(127,129,255,127),(255,255,0,200)]
D8=[(0,0,0,0),(255,255,255,255),(0,0,255,255),(21,21,21,255),(255,128,0,128),(100,150,200,50),(0,0,0,255),(255,0,0,1),(64,64,64,64),(200,200,200,200),(3,6,9,12),(250,5,128,254),(128,128,128,255),(90,60,30,255),(1,1,1,1),(240,200,160,120)]
SH=[(0,0,0,0),(1,1,1,1),(.5,.25,.125,.5),(2,-.5,1.5,.75),(.875,)*4,(-1,.5,3,.25),(.25,.5,1,1),(4,4,4,.5)]
DH=[(0,0,0,0),(1,1,1,1),(.5,)*4,(-.5,2,1.5,1),(.125,.25,.375,.5),(8,.5,-2,.75),(1,0,0,1),(.0625,.9375,.5,.25)]
BC=[.25,.5,.75,.125]
def cfg(i):
    dsw=[0,1,2,3,4,5,6,7,8,9,11,12,13,14]
    if i<15: return i,0,0
    if i<29: return 0,dsw[i-15],0
    if i<34: return 1,1,i-29
    if i==34: return 1,5,0
    return 4,5,0
def fac(f,c,s,d): return [0,1,s[c],1-s[c],s[3],1-s[3],d[c],1-d[c],d[3],1-d[3],1 if c==3 else min(s[3],1-d[3]),BC[c],1-BC[c],BC[3],1-BC[3]][f]
def op(o,a,b,sf,df): return [a*sf+b*df,a*sf-b*df,b*df-a*sf,min(a,b),max(a,b)][o]
def model(i,half,shift):
    n=8 if half else 16; sf,df,o=cfg(i)
    S=[tuple(np.float32(v) for v in (SH[k] if half else tuple(x/255 for x in S8[k]))) for k in range(n)]
    D=[tuple(np.float32(v) for v in (DH[k] if half else tuple(x/255 for x in D8[k]))) for k in range(n)]
    out=np.zeros((n,n,4))
    for y in range(n):
        for x in range(n):
            if shift and y==0: continue
            s=S[y-1] if shift else S[y]; d=D[x]
            out[y,x]=[op(o,s[c],d[c],fac(sf,c,s,d),fac(df,c,s,d)) for c in range(4)]
    return out.astype(np.float16) if half else np.floor(np.clip(out,0,1)*255+.5).astype(np.int32)
def ndiff(a,b,half):
    if half:
        om=lambda v: np.where(v<0,-32768-v,v)
        return int((np.abs(om(a.view(np.int16).astype(np.int32))-om(b.view(np.int16).astype(np.int32)))>1).sum())
    return int((np.abs(a-b)>1).sum())
log=open(sys.argv[1]).read()
rows=re.findall(r'^blend-(rgba8|bgra8|rgba16f)-c(\d+)-s\d+-d\d+-o\d+\s+\S+\s+tol=\S+\s+A=\S+ M=\S+\(M==manifest\) L=\S+\s+L~A: (\d+)/(\d+) max',log,re.M)
seen=set(); ok=0; bad=0
for fmt,c,d,t in rows:
    if (fmt,c) in seen: continue
    seen.add((fmt,c)); half=fmt=='rgba16f'; i=int(c)
    got=ndiff(model(i,half,False),model(i,half,True),half)
    if got==int(d): ok+=1
    else: bad+=1; print('differs from log: %s c%s logged %s model %s'%(fmt,c,d,got))
print('shift model reproduces the logged difference count in %d of %d cases'%(ok,ok+bad))
