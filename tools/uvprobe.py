#!/usr/bin/env python3
"""uvprobe.py - score which texture entry a model's UVs land on (fraction of non-zero texels), for a given UV scale."""
import sys,os,struct,numpy as np
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import rsfpack,rsfmodel,stagetex
from PIL import Image,ImageDraw
def uvmask(m,scale,W=256,H=256):
    im=Image.new('L',(W,H),0); d=ImageDraw.Draw(im)
    for t,pos,nr,uv,col,o in m['prims']:
        if t not in (2,6): continue
        n=3 if t==2 else 4
        pts=[(uv[i]*scale,uv[4+i]*scale) for i in range(n)]
        if n==4: pts=[pts[0],pts[1],pts[3],pts[2]]
        d.polygon(pts,fill=255)
    return np.array(im)>0
if __name__=='__main__':
    p=rsfpack.parse(open(sys.argv[1],'rb').read()); n,m_,ent=stagetex.entries(p)
    for name,b in p['models']:
        if sys.argv[2] not in name: continue
        mm=rsfmodel.parse(b)
        for scale in (1,2,4,8):
            mk=uvmask(mm,scale)
            if mk.sum()==0: break
            res=[]
            for i,(tp,u0,v0) in enumerate(ent):
                b8=bool(tp&0x8000)
                pg=stagetex.page_pixels(p,tp&0x7fff,b8) if (tp&0x7fff)<m_ else None
                if pg is None: continue
                H,W=pg.shape; sub=np.zeros((256,256),np.uint8)
                y0=v0; x0=u0
                reg=pg[y0:y0+256,x0:x0+256]; sub[:reg.shape[0],:reg.shape[1]]=reg
                res.append((float((sub[mk]!=0).mean()),i))
            res.sort(reverse=True); print(name[:18],'scale',scale,res[:4])
