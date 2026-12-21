#!/usr/bin/env python3
"""stagetex.py - export a stage/archive texture set as coloured PNGs.
usage: stagetex.py FILE.bin OUTDIR
texel block: u32 N (textures/CLUTs), u32 M (pages), N x {u16 tpage, u8 u0, u8 v0}, then M pages of 0x10000 bytes.
tpage word: bit15 set -> 8bpp page (256x256 px), low bits = page index in file; clear -> 4bpp (512x256 px per page).
CLUT i (256 u16 slot) belongs to texture entry i. Output: one PNG per entry = its page drawn with its palette."""
import sys,os,struct,numpy as np
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import rsfpack
from PIL import Image
def entries(p):
    t=p['texels']; n,m=struct.unpack_from('<2I',t,0)
    return n,m,[struct.unpack_from('<HBB',t,8+4*i) for i in range(n)]
def page_pixels(p,pg,bpp8):
    t=np.frombuffer(p['texels'],np.uint8); n,m=struct.unpack_from('<2I',p['texels'],0)
    d=t[8+4*n+pg*65536:8+4*n+(pg+1)*65536]
    if bpp8: return d.reshape(256,256)
    px=np.empty(131072,np.uint8); px[0::2]=d&15; px[1::2]=d>>4
    return px.reshape(256,512)
if __name__=='__main__':
    p=rsfpack.parse(open(sys.argv[1],'rb').read()); out=sys.argv[2]; os.makedirs(out,exist_ok=True)
    n,m,ent=entries(p); cl=np.frombuffer(p['clut'],'<u2').reshape(-1,256)
    for i,(tp,u0,v0) in enumerate(ent):
        b8=bool(tp&0x8000); pg=tp&0x7fff
        if pg>=m: continue
        img=page_pixels(p,pg,b8); pal=rsfpack.rgb555_arr(cl[i][:256 if b8 else 16])
        Image.fromarray(pal[img]).save('%s/tex%02d_pg%d_%s_u%d_v%d.png'%(out,i,pg,'8' if b8 else '4',u0,v0))
