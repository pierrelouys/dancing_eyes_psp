#!/usr/bin/env python3
"""textui.py - host re-implementation of the game's text engine (RE'd from 0x80065830 printf, 0x80065c98 control-code interpreter,
sprite quad builder 0x80065f14..) + the RANKING attract screen (task 0x800640d8, default table init 0x80060d7c).
Screen = 640x240 (field). Glyph quad = (x,y,W,H) cursor cell; font sheet = dc1vera image 0 (256x256, 4bpp).
Control codes (~Xnn, nn = 2 decimal digits): C colour, W cell width, H cell height, U x=n*W, V y=n*H, X/x x+=/-=n*W, Y/y y+=/-=n*H,
  S save pos, L restore pos, P ordering-table priority. '\\n': x=0,y+=8.  Colour 1..8 -> small font: 8x8 glyphs, 32/row, glyph idx = ascii (lowercase folded
  to upper), sheet v=(colour-1)*16+(ascii>>5)*8-8, u=(ascii&31)*8.  Colour >=9 -> big font: 16x16 glyphs, 16/row, v=96+(colour-9)*64+(ascii>>4)*16 (ascii 0x20.. => rows start y=128), u=(ascii&15)*16. Lowercase folded to upper in both.
Defaults at task start: W=16 H=8 colour=7.   usage: textui.py [out.png]"""
import sys,os,struct,re,numpy as np
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import tim
from PIL import Image
def load_font(root='out'):
    v=open('%s/vera.bin'%root,'rb').read(); o=struct.unpack_from('<I',v,4)[0]
    t=tim.parse(v,o); b=np.frombuffer(t['raw'],np.uint8); px=np.empty(len(b)*2,np.uint8); px[0::2]=b&15; px[1::2]=b>>4
    idx=px[:t['w']*t['h']].reshape(t['h'],t['w']); cl=t['clut']['data'].reshape(-1)[:16]
    pal=np.zeros((16,4),np.uint8)
    for i,c in enumerate(cl): pal[i]=((c&31)*255//31,((c>>5)&31)*255//31,((c>>10)&31)*255//31,0 if c==0 else 255)
    return Image.fromarray(pal[idx],'RGBA')
class Text:
    def __init__(s,font,w=640,h=240): s.font=font; s.im=Image.new('RGBA',(w,h),(0,0,0,255)); s.W=16; s.H=8; s.col=7; s.x=s.y=0; s.sv=(0,0,16,8)
    def glyph(s,c):
        a=ord(c)
        if a>=97: a-=32
        if s.col<9:
            u=(a&31)*8; v=(s.col-1)*16+(a>>5)*8-8; gw=gh=8
        else:
            u=(a&15)*16; v=96+(s.col-9)*64+(a>>4)*16; gw=gh=16
        g=s.font.crop((u,v,u+gw,v+gh)).resize((s.W,s.H),Image.NEAREST); s.im.alpha_composite(g,(s.x,s.y))
        s.x+=s.W
    def puts(s,t):
        i=0
        while i<len(t):
            c=t[i]
            if c=='~' and i+3<len(t) and t[i+2:i+4].isdigit():
                k=t[i+1]; n=int(t[i+2:i+4]); i+=4
                if k=='C': s.col=n
                elif k=='W': s.W=n
                elif k=='H': s.H=n
                elif k=='U': s.x=n*s.W
                elif k=='V': s.y=n*s.H
                elif k=='X': s.x+=n*s.W
                elif k=='x': s.x-=n*s.W
                elif k=='Y': s.y+=n*s.H
                elif k=='y': s.y-=n*s.H
                elif k=='S': s.sv=(s.x,s.y,s.W,s.H)
                elif k=='L': s.x,s.y=s.sv[0],s.sv[1]
                continue
            i+=1
            if c=='\n': s.x=0; s.y+=8
            else: s.glyph(c)
RND=['  %d'%i for i in range(1,11)]
DEF_NAMES=['UME','KYT','KOM','K.M','K.Y','KOH']
def default_ranking():
    sc=100000; rows=[]
    for i in range(6):
        rows.append((sc,5-i,DEF_NAMES[i])); sc-=20000
        if sc==0: sc=10000
    return rows
def ranking_screen(font,rows=None):
    t=Text(font); rows=rows or default_ranking()
    t.puts('~U01~V04~C02RANK         SCORE    ROUND    NAME'); t.puts('~W32~H16~V02')
    for i,(sc,rd,nm) in enumerate(rows):
        t.puts('~U01~Y01~C10%d~C09~W28 %8d~W32 %s ~U15%s'%(i+1,sc,RND[rd],nm)); t.puts('~H09~Y01~H16')
    t.puts('~C07~W16~H08'); return t.im
def vera_img(i,root='out'):
    import verasheet_lib as vl
    return vl.vera_image(i,root)
def title_screen(font,blink=True):
    t=Text(font); import verasheet_lib as vl
    lg=vl.vera_image(36); t.im.alpha_composite(lg.crop((0,0,255,144)),(145,18)); t.im.alpha_composite(lg.crop((256,0,352,144)),(400,20))
    if blink: ps=vl.vera_image(13); t.im.alpha_composite(ps,((640-ps.width)//2,176))
    t.im.alpha_composite(vl.vera_image(35),(191,210))
    t.puts('~U02~V25~C08?~C071996 NAMCO LTD.,ALL RIGHTS RESERVED'); return t.im
if __name__=='__main__':
    f=load_font(); im=ranking_screen(f); out=sys.argv[1] if len(sys.argv)>1 else 'out/png/ranking.png'
    os.makedirs(os.path.dirname(out),exist_ok=True); title_screen(f).convert('RGB').save(out.replace('ranking','title')); im.convert('RGB').save(out); im.convert('RGB').resize((1280,480),Image.NEAREST).save(out.replace('.png','_2x.png')); print(out)
