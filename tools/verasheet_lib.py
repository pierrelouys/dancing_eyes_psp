#!/usr/bin/env python3
"""verasheet_lib.py (shared)  verasheet.py - render every dc1vera TIM (out/vera.bin) into labelled contact sheets. usage: verasheet.py [out_dir=out/png]"""
import sys,os,struct,numpy as np
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import tim
from PIL import Image,ImageDraw
def img(t):
    m=t['mode'];w,h=t['w'],t['h'];b=np.frombuffer(t['raw'],np.uint8)
    if m in(0,1):
        if m==0:
            px=np.empty(len(b)*2,np.uint8);px[0::2]=b&15;px[1::2]=b>>4
        else: px=b
        idx=px[:w*h].reshape(h,w);cl=t['clut']['data'].reshape(-1)
        c=np.zeros((256,4),np.uint8)
        for i,v in enumerate(cl[:256]):
            c[i]=((v&31)*255//31,((v>>5)&31)*255//31,((v>>10)&31)*255//31,0 if v==0 else 255)
        return Image.fromarray(c[idx],'RGBA')
    a=np.frombuffer(t['raw'],'<u2')[:w*h].reshape(h,w)
    r=np.stack([(a&31)*255//31,((a>>5)&31)*255//31,((a>>10)&31)*255//31,np.full(a.shape,255)],-1).astype(np.uint8)
    return Image.fromarray(r,'RGBA')
def vera_image(i,root='out'):
    v=open('%s/vera.bin'%root,'rb').read();n=struct.unpack_from('<I',v,0)[0];offs=struct.unpack_from('<%dI'%n,v,4)
    return img(tim.parse(v,offs[i]))
