#!/usr/bin/env python3
"""export_ita.py - export ITA_* (stage-select portrait) textures from program-ROM archives 1..13 as 144x192 PNG. usage: export_ita.py verb.bin outdir"""
import sys,os; sys.path.insert(0,os.path.dirname(__file__))
import rsfdump,rsfpack,numpy as np
from PIL import Image
verb=open(sys.argv[1],'rb').read(); os.makedirs(sys.argv[2],exist_ok=True)
for n in range(1,14):
    p=rsfpack.parse(rsfdump.load_archive(verb,n)); pal=rsfpack.rgb555_arr(np.frombuffer(p['clut'],'<u2'))
    px=np.frombuffer(p['texels'][12:12+65536],np.uint8).reshape(256,256)[:192,:144]
    Image.fromarray(pal[px],'RGB').save(f"{sys.argv[2]}/{p['name']}.png")
