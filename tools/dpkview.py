#!/usr/bin/env python3
"""dpkview.py - host-side preview of DPK2 packs. usage: dpkview.py PACK.DPK INDEX OUT.png | dpkview.py title UI.DPK OUT.png | dpkview.py sheet PACK.DPK OUT.png"""
import sys,struct,numpy as np
from PIL import Image,ImageDraw
def entries(d):
    n=struct.unpack_from('<I',d,4)[0]
    return [struct.unpack_from('<16sHHIIHHHHI',d,8+40*i) for i in range(n)]
def rgba(d,e):
    nm,w,h,to,co,tw,th,vx,vy,_=e
    t=np.frombuffer(d,np.uint8,tw*th,to).reshape(th,tw); c=np.frombuffer(d,'<u2',256,co)
    r=((c&31)<<3);g=(((c>>5)&31)<<3);b=(((c>>10)&31)<<3);a=np.where(c&0x8000,255,0)
    return Image.fromarray(np.stack([r,g,b,a],-1).astype(np.uint8)[t][:h,:w],'RGBA')
if __name__=='__main__':
    if sys.argv[1]=='title':
        d=open(sys.argv[2],'rb').read(); es=entries(d)
        scr=Image.new('RGBA',(480,272),(0x3c,0x1e,0x5a,255))
        lg=rgba(d,es[36]); scr.alpha_composite(lg,((480-lg.width)//2,30))
        ps=rgba(d,es[13]); scr.alpha_composite(ps,((480-ps.width)//2,200))
        nm=rgba(d,es[35]); nm=nm.resize((nm.width//2,nm.height//2),Image.NEAREST); scr.alpha_composite(nm,((480-nm.width)//2,238))
        scr.convert('RGB').save(sys.argv[3])
    elif sys.argv[1]=='sheet':
        d=open(sys.argv[2],'rb').read(); es=entries(d); y=0; ims=[]
        for i,e in enumerate(es): ims.append((i,rgba(d,e)))
        H=sum(im.height+10 for _,im in ims); W=max(im.width for _,im in ims)+40
        s=Image.new('RGBA',(W,H),(60,30,90,255)); dr=ImageDraw.Draw(s)
        for i,im in ims: dr.text((2,y),str(i),fill=(255,255,0,255)); s.alpha_composite(im,(36,y)); y+=im.height+10
        s.convert('RGB').save(sys.argv[3])
    else:
        d=open(sys.argv[1],'rb').read(); rgba(d,entries(d)[int(sys.argv[2])]).save(sys.argv[3])
