#!/usr/bin/env python3
"""verasheet.py - render every dc1vera TIM (out/vera.bin) into labelled contact sheets. usage: verasheet.py [out_dir=out/png]"""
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
def main():
    out=sys.argv[1] if len(sys.argv)>1 else 'out/png';os.makedirs(out,exist_ok=True)
    v=open('out/vera.bin','rb').read();n=struct.unpack_from('<I',v,0)[0];offs=struct.unpack_from('<%dI'%n,v,4)
    ims=[]
    for i,o in enumerate(offs):
        t=tim.parse(v,o);im=img(t);ims.append(im)
        bg=Image.new('RGBA',im.size,(40,40,60,255));bg.alpha_composite(im);bg.convert('RGB').save('%s/vera_%02d.png'%(out,i))
        print(i,'mode',t['mode'],'vram',t['x'],t['y'],'size',t['w'],t['h'],'clut',(t['clut']['x'],t['clut']['y'],t['clut']['w'],t['clut']['h']) if t['clut'] else None)
    W=1000;y=0;x=0;rowh=0;pos=[]
    for i,im in enumerate(ims):
        if x+im.width>W: x=0;y+=rowh+14;rowh=0
        pos.append((x,y));x+=im.width+8;rowh=max(rowh,im.height)
    sheet=Image.new('RGB',(W,y+rowh+14),(40,40,60));d=ImageDraw.Draw(sheet)
    for i,(im,(px,py)) in enumerate(zip(ims,pos)):
        bg=Image.new('RGBA',im.size,(70,70,100,255));bg.alpha_composite(im);sheet.paste(bg.convert('RGB'),(px,py+12));d.text((px,py),str(i),fill=(255,255,0))
    sheet.save(out+'/vera_sheet.png');print(sheet.size)
main()
