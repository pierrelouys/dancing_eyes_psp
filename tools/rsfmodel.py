#!/usr/bin/env python3
"""rsfmodel.py - parse Dancing Eyes .rsf model sub-files (WIP, format decoded from samples).
Layout (LE): 0x00 name[16]; 0x10 u16 ?, u16 nprim; 0x14 u16 nvtx, u16 n1, 0x18 u16 n2, u16 n3;
 0x1c,0x20,0x24,0x28: four SELF-RELATIVE u32 offsets (addr = fieldpos + value) -> A,B,C,D.
 0x2c.. misc, box of 8 verts (s16 x,y,z,pad) at 0x3c; prim records start at 0x7c.
 A = nvtx * (s16 x,y,z,pad)   B = n1 * (s16 nx,ny,nz,pad, u8 r,g,b,pad) (normals, 4096=1.0)
 prim record (type 3, 0x28 bytes): u32 type; u8 pos_idx[4] (a,b,c,a); u8 nrm_idx[4]; rgb; rgb; 4*rgb; u32.
"""
import struct
def parse(m):
    nprim,nv,n1,n2,n3=struct.unpack_from('<2xH4H',m,0x10)[0:5] if False else (None,)*5
    _,nprim,nv,n1,n2,n3=struct.unpack_from('<HHHHHH',m,0x10)
    offs=[0x1c+4*i+struct.unpack_from('<I',m,0x1c+4*i)[0] for i in range(4)]
    A=[struct.unpack_from('<hhh',m,offs[0]+8*i) for i in range(nv)]
    B=[struct.unpack_from('<hhh',m,offs[1]+12*i) for i in range(n1)]
    prims=[]
    for i in range(nprim):
        o=0x7c+0x28*i
        t=struct.unpack_from('<I',m,o)[0]
        prims.append((t,tuple(m[o+4:o+8]),tuple(m[o+8:o+12]),m[o+12:o+20],m[o+20:o+23],o))
    return dict(nprim=nprim,nv=nv,n1=n1,n2=n2,n3=n3,offs=offs,A=A,B=B,prims=prims)
