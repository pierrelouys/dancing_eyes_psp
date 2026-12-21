#!/usr/bin/env python3
"""vfpu_split_check.py - proves the hi/lo float split used by gte_matrix_vfpu.c is bit-exact (float32 emulation, random + extreme inputs)."""
import numpy as np, random
f=np.float32
def kernel(m,v):
    hi=[int(np.floor((f(x)+f(128))*f(1/256))) for x in m]; lo=[f(x)-f(256*h) for x,h in zip(m,hi)]
    out=[]
    for r in range(3):
        H=f(0);L=f(0)
        for c in range(3):
            H=f(H+f(f(hi[r*3+c])*f(v[c]))); L=f(L+f(lo[r*3+c]*f(v[c])))
        q=f(np.floor(f(H*f(1/16)))); rr=f(H-f(q*f(16))); num=f(f(rr*f(256))+L)
        k=f(q+f(np.floor(f(num*f(1/4096)))))
        out.append((int(H),int(L),int(k)))
    return out
random.seed(1); ext=[-32768,-32767,-1,0,1,127,128,255,256,32767]
bad=0
for n in range(200000):
    pick=lambda: random.choice(ext) if random.random()<.3 else random.randint(-32768,32767)
    m=[pick() for _ in range(9)]; v=[pick() for _ in range(3)]
    for r,(H,L,k) in enumerate(kernel(m,v)):
        P=sum(m[r*3+c]*v[c] for c in range(3))
        if 256*H+L!=P or k!=P>>12: bad+=1
print("mismatches:",bad)
