#!/usr/bin/env python3
"""lz.py - Dancing Eyes resource decompressor (ported from game code @ RAM 0x800199cc / ROM 0x319cc).
Stream: ctrl byte; 0 = end; processed LSB first while ctrl>=2 (bit7 is the stop sentinel => 7 flags/byte; ctrl==1 => fetch next).
 flag 1: literal byte.  flag 0: 16-bit BE token: off=tok&0x7ff (0->2048), len=(tok>>11)&0x1f (0->32); copy from dst-off."""
def unpack(src, pos=0):
    out=bytearray(); n=len(src)
    while pos<n:
        c=src[pos]; pos+=1
        if c==0: break
        while c>=2:
            if c&1:
                out.append(src[pos]); pos+=1
            else:
                t=(src[pos]<<8)|src[pos+1]; pos+=2
                off=t&0x7ff or 2048; ln=(t>>11)&0x1f or 32
                for _ in range(ln): out.append(out[-off])
            c>>=1
    return bytes(out), pos
if __name__=='__main__':
    import sys
    d=open(sys.argv[1],'rb').read(); o,p=unpack(d)
    open(sys.argv[2],'wb').write(o); print(len(d),'->',len(o),'consumed',p)
