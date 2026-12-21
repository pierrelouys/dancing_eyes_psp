#!/usr/bin/env python3
"""mkpak.py - build PSP asset packs from extracted ROM data.  usage: mkpak.py OUTDIR   (needs out/arcNN.bin, out/vera.bin from tools/build_out.py)
Packs ('DPK2'):  ITA.DPK = stage-select portraits (arc01..13);  UI.DPK = dc1vera TIM images (fonts, logo, HUD text, namco logo...)
  hdr: char[4] 'DPK2', u32 count
  per entry (40 bytes): char name[16], u16 w, u16 h (picture rect), u32 tex_off, u32 clut_off, u16 tw, u16 th (pow2 texture size), u16 vx, u16 vy (original PSX VRAM x,y in halfwords), u32 pad
  tex  : tw*th 8bpp indices, row-major (4bpp sources are expanded to 8bpp; picture at top-left, rest = index 0)
  clut : 256 x u16, PSP GU_PSM_5551 order (PSX RGB555 maps 1:1: R=bits0-4); bit15 set for non-zero colours (PSX 0x0000 = transparent)"""
import sys,os,struct,numpy as np
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import rsfpack,tim
def p2(n):
    k=1
    while k<n: k*=2
    return k
def write(path,ents):
    hdr=(8+40*len(ents)+15)&~15; body=b''; tab=b''; off=hdr
    for n,w,h,tw,th,vx,vy,t,c in ents:
        t=t+b'\0'*((-len(t))&15)   # 16-byte aligned texture start for the GU
        tab+=struct.pack('<16sHHIIHHHHI',n.encode()[:15],w,h,off,off+len(t),tw,th,vx,vy,0); body+=t+c; off+=len(t)+len(c)
    head=b"DPK2"+struct.pack("<I",len(ents))+tab; head+=b"\0"*(hdr-len(head)); open(path,"wb").write(head+body)
def ita(outdir,root='out'):
    ents=[]
    for i in range(1,14):
        p=rsfpack.parse(open('%s/arc%02d.bin'%(root,i),'rb').read())
        t=np.frombuffer(p['texels'],np.uint8)[12:12+65536]
        c=np.frombuffer(p['clut'],'<u2')[:256].copy(); c[c!=0]|=0x8000
        ents.append((p['name'] or 'ITA%02d'%i,144,192,256,256,0,0,t.tobytes(),c.tobytes()))
    write(os.path.join(outdir,'ITA.DPK'),ents); return [e[0] for e in ents]
def ui(outdir,root='out'):
    v=open('%s/vera.bin'%root,'rb').read()
    n=struct.unpack_from('<I',v,0)[0]; offs=struct.unpack_from('<%dI'%n,v,4)
    ents=[]
    for i,o in enumerate(offs):
        t=tim.parse(v,o); m=t['mode']; w,h=t['w'],t['h']
        b=np.frombuffer(t['raw'],np.uint8)
        if m==0:
            px=np.empty(len(b)*2,np.uint8); px[0::2]=b&15; px[1::2]=b>>4
        else: px=b.copy()
        idx=px[:w*h].reshape(h,w); tw,th=p2(w),p2(h)
        pad=np.zeros((th,tw),np.uint8); pad[:h,:w]=idx
        c=np.zeros(256,np.uint16); cl=t['clut']['data'].reshape(-1)[:256]; c[:len(cl)]=cl; c[c!=0]|=0x8000
        ents.append(('vera%02d'%i,w,h,tw,th,t['x'],t['y'],pad.tobytes(),c.tobytes()))
    write(os.path.join(outdir,'UI.DPK'),ents); return len(ents)
if __name__=='__main__':
    os.makedirs(sys.argv[1],exist_ok=True); print(ita(sys.argv[1])); print(ui(sys.argv[1]),'ui images')
