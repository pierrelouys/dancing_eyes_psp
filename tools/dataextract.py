#!/usr/bin/env python3
"""dataextract.py - extract + decompress every file of the 0x1F000000 data-ROM directory.
usage: dataextract.py data.bin outdir"""
import sys,struct,os
sys.path.insert(0,os.path.dirname(__file__))
from lz import unpack
def read_dir(d):
    ents=[];prev=None;i=0
    while True:
        s,e=struct.unpack_from('<II',d,i*8)
        if prev is not None and e!=prev+s: break
        ents.append((s,e)); prev=e; i+=1
    return ents          # file k starts at ents[k][1], size ents[k+1][0]
if __name__=='__main__':
    d=open(sys.argv[1],'rb').read(); out=sys.argv[2]; os.makedirs(out,exist_ok=True)
    ents=read_dir(d)
    for k in range(len(ents)-1):
        st=ents[k][1]; sz=ents[k+1][0]
        raw=d[st:st+sz]; dec,used=unpack(raw)
        open(f'{out}/{k:02d}.lz','wb').write(raw); open(f'{out}/{k:02d}.bin','wb').write(dec)
        hdr=struct.unpack_from('<I',dec,0x28)[0] if len(dec)>0x2c else 0
        print(f'{k:2d} start={st:#9x} packed={sz:8d} used={used:8d} unpacked={len(dec):8d} u32@28={hdr:#x} head={dec[:8].hex()}')
