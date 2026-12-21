#!/usr/bin/env python3
"""tim.py - PlayStation TIM parser. parse(buf,off) -> dict(mode 0=4bpp 1=8bpp 2=16 3=24, x,y,w,h (w in 16-bit halfwords), pw (pixel width), clut{x,y,w,h,data[h,w] u16}, raw bytes, end)"""
import struct,numpy as np
def parse(b,o=0):
    assert struct.unpack_from('<I',b,o)[0]==0x10,'not TIM'
    fl=struct.unpack_from('<I',b,o+4)[0]; mode=fl&3; p=o+8; cl=None
    if fl&8:
        bn,x,y,w,h=struct.unpack_from('<IHHHH',b,p)
        d=np.frombuffer(b,'<u2',w*h,p+12).reshape(h,w).copy()
        cl=dict(x=x,y=y,w=w,h=h,data=d); p+=bn
    bn,x,y,w,h=struct.unpack_from('<IHHHH',b,p)
    raw=bytes(b[p+12:p+bn])
    pw={0:w*4,1:w*2,2:w,3:w*2//3}[mode]
    return dict(mode=mode,x=x,y=y,w=pw,h=h,hw=w,clut=cl,raw=raw,end=p+bn)
