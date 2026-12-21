#!/usr/bin/env python3
"""rsfrender.py - quick software preview of .rsf models (painter's algo, flat shaded). usage: rsfrender.py out.png model.rsf [model2 ...]"""
import sys,math
import numpy as np
from PIL import Image,ImageDraw
sys.path.insert(0,__import__('os').path.dirname(__file__)); import rsfmodel
def render(m,size=256,yaw=0.6,pitch=-0.25):
    p=rsfmodel.parse(m); V=np.array(p['A'],float)
    if len(V)==0: return Image.new('RGB',(size,size))
    c=(V.min(0)+V.max(0))/2; V=V-c; s=(size*0.42)/max(1,np.abs(V).max())
    cy,sy,cp,sp=math.cos(yaw),math.sin(yaw),math.cos(pitch),math.sin(pitch)
    x=V[:,0]*cy+V[:,2]*sy; z=-V[:,0]*sy+V[:,2]*cy; y=V[:,1]*cp-z*sp; z=V[:,1]*sp+z*cp
    P=np.stack([x*s+size/2,-y*s+size/2,z],1)
    polys=[]
    for t,pos,nr,_,col,_o in p['prims']:
        n=4 if t in (0,1,5,6,7) else 3
        idx=list(pos[:n]) if n==3 else [pos[0],pos[1],pos[3],pos[2]]
        pts=[tuple(P[i,:2]) for i in idx]; zz=sum(P[i,2] for i in idx)/n
        B=p['B']; nn=np.array(B[nr[0]],float) if nr[0]<len(B) else np.array([0,0,4096.])
        nn/=max(1,np.linalg.norm(nn)); l=0.55+0.45*abs(nn[2]*0.6+nn[1]*0.5+nn[0]*0.3)
        rgb=tuple(int(min(255,v*l*1.3)) for v in col) if sum(col)>0 else (int(180*l),)*3
        polys.append((zz,pts,rgb))
    im=Image.new('RGB',(size,size),(20,24,40)); d=ImageDraw.Draw(im)
    for zz,pts,rgb in sorted(polys,key=lambda a:-a[0]): d.polygon(pts,fill=rgb,outline=(0,0,0))
    return im
if __name__=='__main__':
    ims=[render(open(f,'rb').read()) for f in sys.argv[2:]]
    W=Image.new('RGB',(256*len(ims),256)); [W.paste(i,(256*k,0)) for k,i in enumerate(ims)]; W.save(sys.argv[1])
