#!/usr/bin/env python3
"""vramview.py - view a stage file's texture block (stage .bin: CLUT block + texel block) as PNGs.
Stage file header (LE u32 @0x10..): [0x10]=nodes size,[0x14]=model archive size,[0x18]=CLUT bytes,[0x1c]=texel bytes,
 [0x24]=model table off,[0x28]=CLUT block off (= end of model archive),[0x2c]=texel block off.
usage: vramview.py stage.bin outprefix [rowbytes=1024]"""
import sys,struct
import numpy as np
from PIL import Image
d=open(sys.argv[1],'rb').read(); out=sys.argv[2]; rb=int(sys.argv[3]) if len(sys.argv)>3 else 1024
clb,txb=struct.unpack_from('<II',d,0x18); clo,txo=struct.unpack_from('<II',d,0x28)
def rgb555(a):
    a=a.astype(np.uint32); r=(a&31)<<3; g=((a>>5)&31)<<3; b=((a>>10)&31)<<3
    return np.stack([r,g,b],-1).astype(np.uint8)
tx=np.frombuffer(d[txo:txo+txb],np.uint8); rows=len(tx)//rb
raw=tx[:rows*rb].reshape(rows,rb)
# 16bpp view
Image.fromarray(rgb555(raw.view('<u2')),'RGB').save(out+'_tex16.png')
# 8bpp view with CLUT0
cl=np.frombuffer(d[clo:clo+clb],'<u2')
pal=rgb555(cl[:256])
Image.fromarray(pal[raw],'RGB').save(out+'_tex8_clut0.png')
# CLUT strip
cs=rgb555(cl[:len(cl)//256*256].reshape(-1,256)); Image.fromarray(cs,'RGB').resize((256,cs.shape[0]*4),Image.NEAREST).save(out+'_cluts.png')
print('texel rows',rows,'cluts256',len(cl)//256)
