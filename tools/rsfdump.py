#!/usr/bin/env python3
"""rsfdump.py - split the decompressed Dancing Eyes archives (verb+0x100000 files 0 and 14) into sub-files.
Archive layout (LE): hdr words[9]=table base; at base: u32 ?, u32 count, u32 offs[count] (relative to base); sub-file starts with 16-byte NUL-padded name."""
import struct,sys,os
sys.path.insert(0,os.path.dirname(__file__))
from lz import unpack
def dir_entries(verb):
    base=0x100000
    return base,[struct.unpack_from('<II',verb,base+i*8) for i in range(16)]
def load_archive(verb,n):
    base,e=dir_entries(verb)
    end=e[n+1][1] if n+1<16 else len(verb)-base
    return unpack(verb[base+e[n][1]:base+end])[0]
def subfiles(arc):
    tb=struct.unpack_from('<I',arc,0x24)[0]
    cnt=struct.unpack_from('<I',arc,tb+4)[0]
    offs=struct.unpack_from('<%dI'%cnt,arc,tb+8)
    res=[]
    for i,a in enumerate(offs):
        s=tb+a; e=tb+offs[i+1] if i+1<cnt else tb+struct.unpack_from('<I',arc,0x28)[0]
        res.append((arc[s:s+16].split(b'\0')[0].decode('latin1'),arc[s:e]))
    return res
if __name__=='__main__':
    verb=open(sys.argv[1],'rb').read(); out=sys.argv[2]; os.makedirs(out,exist_ok=True)
    for n in (0,14):
        arc=load_archive(verb,n)
        for i,(nm,b) in enumerate(subfiles(arc)):
            open(f'{out}/a{n:02d}_{i:03d}_{nm}','wb').write(b)
        print('archive',n,len(subfiles(arc)),'subfiles')
