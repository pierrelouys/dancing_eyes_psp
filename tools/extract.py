#!/usr/bin/env python3
"""extract.py - decode the original ROM set into out/ (not shipped in zips; takes ~1 min).
usage: extract.py [projdir]     reads rom/danceyes.zip; writes rom/raw/ and out/ (verb.bin, vera.bin, data.bin, data/, prog_rsf/, arcNN.bin)
Also the shared ROM helpers: interleave() (used by mkreloc.py) and unpack() (the game's LZ, game code ROM 0x319cc)."""
import os, struct, sys, zipfile

# ---- chip interleave ----
def interleave(lo,hi):
    out=bytearray(len(lo)*2); out[0::2]=lo; out[1::2]=hi; return bytes(out)
def load_pair(dir_,lo,hi):
    return interleave(open(f'{dir_}/{lo}','rb').read(),open(f'{dir_}/{hi}','rb').read())
def verb(dir_): return load_pair(dir_,'dc1vera.2l','dc1vera.2j')   # 2l = even bytes, 2j = odd
def vera(dir_): return load_pair(dir_,'dc1vera.2k','dc1vera.2f')
def data_rom(dir_):
    """Concatenate the 4 data ROM pairs (u=odd bytes, l=even bytes) into the 16MB 0x1F000000 image."""
    names=[('dc1rom0l.ic5','dc1rom0u.ic6'),('dc1rom1l.ic3','dc1rom1u.ic8'),('dc1rom2l.ic4','dc1rom2u.ic7'),('dc1rom3l.ic1','dc1rom3u.ic9')]
    return b''.join(load_pair(dir_,l,u) for l,u in names)

# ---- LZ: ctrl byte (0 = end), bits LSB first while ctrl>=2; 1 = literal, 0 = 16-bit BE match, off=tok&0x7ff (0->2048), len=tok>>11 (0->32) ----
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

# ---- 0x1F000000 data-ROM directory ----
def read_dir(d):
    ents=[];prev=None;i=0
    while True:
        s,e=struct.unpack_from('<II',d,i*8)
        if prev is not None and e!=prev+s: break
        ents.append((s,e)); prev=e; i+=1
    return ents          # file k starts at ents[k][1], size ents[k+1][0]

def dump_data(d, out):
    os.makedirs(out, exist_ok=True); ents = read_dir(d)
    for k in range(len(ents) - 1):
        st = ents[k][1]; raw = d[st:st + ents[k + 1][0]]; dec, _ = unpack(raw)
        open(f'{out}/{k:02d}.lz', 'wb').write(raw); open(f'{out}/{k:02d}.bin', 'wb').write(dec)

# ---- program-ROM archives: 16 LZ files at verb+0x100000; sub-files start with a 16-byte name ----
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

def dump_subfiles(verb, out):
    os.makedirs(out, exist_ok=True)
    for n in (0, 14):
        subs = subfiles(load_archive(verb, n))
        for i, (nm, b) in enumerate(subs): open(f'{out}/a{n:02d}_{i:03d}_{nm}', 'wb').write(b)
        print('archive', n, len(subs), 'subfiles')

def main():
    os.chdir(sys.argv[1] if len(sys.argv) > 1 else '.')
    os.makedirs('rom/raw', exist_ok=True); os.makedirs('out', exist_ok=True)
    zipfile.ZipFile('rom/danceyes.zip').extractall('rom/raw')
    v = verb('rom/raw'); d = data_rom('rom/raw')
    open('out/verb.bin', 'wb').write(v); open('out/vera.bin', 'wb').write(vera('rom/raw')); open('out/data.bin', 'wb').write(d)
    dump_data(d, 'out/data'); dump_subfiles(v, 'out/prog_rsf')
    for n in range(16): open(f'out/arc{n:02d}.bin', 'wb').write(load_archive(v, n))
    print('done')

if __name__ == '__main__': main()
