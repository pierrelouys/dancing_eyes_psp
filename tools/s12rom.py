#!/usr/bin/env python3
"""s12rom.py - Namco System 12 ROM helpers.
 interleave(lo,hi) -> bytes ; verb()/vera() -> merged 2MB program images."""
import sys
def interleave(lo,hi):
    out=bytearray(len(lo)*2); out[0::2]=lo; out[1::2]=hi; return bytes(out)
def load_pair(dir_,lo,hi):
    return interleave(open(f'{dir_}/{lo}','rb').read(),open(f'{dir_}/{hi}','rb').read())
def verb(dir_): return load_pair(dir_,'dc1vera.2l','dc1vera.2j')   # 2l = even bytes, 2j = odd
def vera(dir_): return load_pair(dir_,'dc1vera.2k','dc1vera.2f')
if __name__=='__main__':
    d=sys.argv[1]
    open(sys.argv[2]+'/verb.bin','wb').write(verb(d)); open(sys.argv[2]+'/vera.bin','wb').write(vera(d))

def data_rom(dir_):
    """Concatenate the 4 data ROM pairs (u=odd bytes, l=even bytes) into the 16MB 0x1F000000 image."""
    names=[('dc1rom0l.ic5','dc1rom0u.ic6'),('dc1rom1l.ic3','dc1rom1u.ic8'),('dc1rom2l.ic4','dc1rom2u.ic7'),('dc1rom3l.ic1','dc1rom3u.ic9')]
    return b''.join(load_pair(dir_,l,u) for l,u in names)
