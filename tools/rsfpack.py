#!/usr/bin/env python3
"""rsfpack.py - generic parser for the Dancing Eyes resource container (stage files + program-ROM archives).
Header (LE u32 @0x10): nodes_size, models_size, clut_bytes, texel_bytes, 0x30, table_off, clut_off, texel_off.
parse(d) -> dict(nodes=bytes, models=[(name,bytes)], clut=bytes, texels=bytes)"""
import struct
def parse(d):
    ns,ms,cb,tb,_,to,co,xo=struct.unpack_from('<8I',d,0x10)
    cnt=struct.unpack_from('<I',d,to+4)[0]; offs=struct.unpack_from('<%dI'%cnt,d,to+8)
    models=[]
    for i,a in enumerate(offs):
        s=to+a; e=to+offs[i+1] if i+1<cnt else co
        models.append((d[s:s+16].split(b'\0')[0].decode('latin1'),d[s:e]))
    return dict(nodes=d[0x30:to],models=models,clut=d[co:co+cb],texels=d[xo:xo+tb],name=d[0x30:0x40].split(b'\0')[0].decode('latin1'))
def rgb555_arr(a):
    import numpy as np
    a=a.astype(np.uint32); return np.stack([(a&31)<<3,((a>>5)&31)<<3,((a>>10)&31)<<3],-1).astype(np.uint8)
