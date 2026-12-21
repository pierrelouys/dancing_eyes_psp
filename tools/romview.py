#!/usr/bin/env python3
"""romview.py - dump a raw ROM region as a grayscale PNG for visual triage.
usage: romview.py ROM OUT.png [offset] [width] [height] [bpp(4|8)] """
import sys
from PIL import Image
import numpy as np
rom,out=sys.argv[1],sys.argv[2]
off=int(sys.argv[3],0) if len(sys.argv)>3 else 0
w=int(sys.argv[4]) if len(sys.argv)>4 else 512
h=int(sys.argv[5]) if len(sys.argv)>5 else 512
bpp=int(sys.argv[6]) if len(sys.argv)>6 else 8
d=np.frombuffer(open(rom,'rb').read(),dtype=np.uint8)
if bpp==4:
    n=w*h//2; b=d[off:off+n]
    px=np.empty(len(b)*2,np.uint8); px[0::2]=(b>>4)*17; px[1::2]=(b&15)*17
else:
    px=d[off:off+w*h]
px=np.pad(px,(0,w*h-len(px)))
Image.fromarray(px[:w*h].reshape(h,w),'L').save(out)
