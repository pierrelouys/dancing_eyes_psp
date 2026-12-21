#!/usr/bin/env python3
"""chrtex.py - export the 'chr' archive (arc00) texture page: 4bpp, low nibble first, 512 px wide.
usage: chrtex.py ARC00.bin OUT_PREFIX [palette_index]
texel block = 12-byte hdr (u32 count=82, 1, 0x3000) + 82 u32 (CBA-like words, e.g. 0xe02c) = 340 bytes, then 4bpp pixels.
CLUT block = 82 slots of 256 u16, only entries 0..15 used (one 16-colour palette per slot)."""
import sys,numpy as np
sys.path.insert(0,__file__.rsplit('/',1)[0])
import rsfpack
from PIL import Image
def load(path):
    p=rsfpack.parse(open(path,'rb').read())
    t=np.frombuffer(p['texels'],np.uint8)[340:]
    px=np.empty(len(t)*2,np.uint8); px[0::2]=t&15; px[1::2]=t>>4
    img=px[:(len(px)//512)*512].reshape(-1,512)
    cl=np.frombuffer(p['clut'],'<u2').reshape(-1,256)[:,:16]
    return img,cl
if __name__=='__main__':
    img,cl=load(sys.argv[1]); pre=sys.argv[2]
    pi=int(sys.argv[3]) if len(sys.argv)>3 else 0
    Image.fromarray(img*17,'L').save(pre+'_gray.png')
    pal=rsfpack.rgb555_arr(cl[pi]); Image.fromarray(pal[img]).save(pre+'_pal%d.png'%pi)
