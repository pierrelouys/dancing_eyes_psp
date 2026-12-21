#!/usr/bin/env python3
"""m7700dis.py - Mitsubishi 7700 (M37702 'C76' sound CPU) flow-following disassembler.
Opcode tables come from MAME's m7700ds.cpp (tools/m7700_tables.py). Tracks m/x width flags (CLP/SEP/CLM/SEM).
Memory map (MAME namcos11 c76_map): sprog file offset f  <->  CPU address 0x080000+f  (mirrors at 0x200000, 0x280000).
usage: m7700dis.py dc1sprog.6d out.asm [entry_hex ...]   (default entry 0x080104 + seeds from vector setup immediates)"""
import sys,struct,collections
sys.path.insert(0,__import__('os').path.dirname(__file__))
from m7700_tables import MAIN,P42,P89
BASE=0x080000
def decode(img,addr,m,x):
    off=addr-BASE; pg=addr&0xff0000; pc=addr&0xffff
    if off<0 or off>=len(img): return None
    b=img[off]; tab=MAIN; n=1
    if b in (0xff,0x00): return None   # padding / BRK: never valid code start in this ROM
    if b==0x42: tab=P42; n=2
    elif b==0x89: tab=P89; n=2
    if off+n>len(img): return None
    mn,fl,ea=tab[img[off+n-1]]
    g=lambda i:img[off+i] if off+i<len(img) else 0
    r16=lambda i:g(i)|g(i+1)<<8
    wide=(fl=='M' and not m) or (fl=='X' and not x)
    L=n; txt=''; tgt=None; s8=lambda v:v-256 if v&128 else v
    if ea in('IMP',): pass
    elif ea=='ACC': txt='A'
    elif ea=='ACCB': txt='B'
    elif ea=='RELB': v=s8(g(n)); L=n+1; tgt=pg|((pc+L+v)&0xffff); txt=f'{tgt:06x}'
    elif ea in('RELW','PER'): v=r16(n); v=v-65536 if v&0x8000 else v; L=n+2; tgt=pg|((pc+L+v)&0xffff); txt=f'{tgt:06x}'
    elif ea=='IMM':
        if wide: txt=f'#${r16(n):04x}'; L=n+2
        else: txt=f'#${g(n):02x}'; L=n+1
    elif ea=='BBCD':
        if wide: L=n+4; v=s8(g(n+3)); tgt=pg|((pc+L+v)&0xffff); txt=f'#${r16(n+1):04x},${g(n):02x},{tgt:06x}'
        else: L=n+3; v=s8(g(n+2)); tgt=pg|((pc+L+v)&0xffff); txt=f'#${g(n+1):02x},${g(n):02x},{tgt:06x}'
    elif ea=='BBCA':
        if wide: L=n+5; v=s8(g(n+4)); tgt=pg|((pc+L+v)&0xffff); txt=f'#${r16(n+2):04x},${r16(n):04x},{tgt:06x}'
        else: L=n+4; v=s8(g(n+3)); tgt=pg|((pc+L+v)&0xffff); txt=f'#${g(n+2):02x},${r16(n):04x},{tgt:06x}'
    elif ea in('LDM4','LDM4X'):
        s=',X' if ea.endswith('X') else ''
        if wide: L=n+3; txt=f'#${r16(n+1):04x},${g(n):02x}{s}'
        else: L=n+2; txt=f'#${g(n+1):02x},${g(n):02x}{s}'
    elif ea in('LDM5','LDM5X'):
        s=',X' if ea.endswith('X') else ''
        if wide: L=n+4; txt=f'#${r16(n+2):04x},${r16(n):04x}{s}'
        else: L=n+3; txt=f'#${g(n+2):02x},${r16(n):04x}{s}'
    elif ea in('A','PEA'): L=n+2; txt=f'${r16(n):04x}'; tgt=pg|r16(n)
    elif ea=='AI': L=n+2; txt=f'(${r16(n):04x})'
    elif ea=='AL': L=n+3; v=r16(n)|g(n+2)<<16; txt=f'${v:06x}'; tgt=v
    elif ea=='ALX': L=n+3; txt=f'${r16(n)|g(n+2)<<16:06x},X'
    elif ea=='AX': L=n+2; txt=f'${r16(n):04x},X'
    elif ea=='AXI': L=n+2; txt=f'(${r16(n):04x},X)'
    elif ea=='AY': L=n+2; txt=f'${r16(n):04x},Y'
    elif ea=='D': L=n+1; txt=f'${g(n):02x}'
    elif ea in('DI','PEI'): L=n+1; txt=f'(${g(n):02x})'
    elif ea=='DIY': L=n+1; txt=f'(${g(n):02x}),Y'
    elif ea=='DLI': L=n+1; txt=f'[${g(n):02x}]'
    elif ea=='DLIY': L=n+1; txt=f'[${g(n):02x}],Y'
    elif ea=='DX': L=n+1; txt=f'${g(n):02x},X'
    elif ea=='DXI': L=n+1; txt=f'(${g(n):02x},X)'
    elif ea=='DY': L=n+1; txt=f'${g(n):02x},Y'
    elif ea=='S': L=n+1; txt=f'{s8(g(n))},S'
    elif ea=='SIY': L=n+1; txt=f'({s8(g(n))},S),Y'
    elif ea=='SIG': L=n+1; txt=f'#${g(n):02x}'
    elif ea in('MVN','MVP'): L=n+2; txt=f'${g(n+1):02x},${g(n):02x}'
    else: txt='?'+ea
    nm,nx=m,x
    if mn=='CLP' and ea=='IMM':
        v=g(n); nm=0 if v&0x20 else m; nx=0 if v&0x10 else x
    elif mn=='SEP' and ea=='IMM':
        v=g(n); nm=1 if v&0x20 else m; nx=1 if v&0x10 else x
    elif mn=='CLM': nm=0
    elif mn=='SEM': nm=1
    return dict(L=L,mn=mn,txt=txt,tgt=tgt,ea=ea,m=nm,x=nx,imm=(r16(n+2) if ea=='LDM5' and wide else None),b=img[off:off+L])
RET={'RTS','RTL','RTI','STP'}; UNCOND={'BRA','BRL','JMP','JML'}
def run(img,entries):
    seen={}; todo=list(entries); labels=collections.OrderedDict((e[0],'entry') for e in entries); calls=collections.Counter()
    while todo:
        a,m,x=todo.pop()
        while True:
            if a in seen: break
            d=decode(img,a,m,x)
            if d is None or d['mn']=='UNK': break
            seen[a]=d; mn=d['mn']
            if d['tgt'] is not None and (d['ea'] in('RELB','RELW','BBCD','BBCA') or mn in('JSR','JSL','JMP','JML')) and mn!='PER' and d['ea']!='PEA':
                t=d['tgt']; 
                if mn in('JSR','JSL'): labels.setdefault(t,'sub'); calls[t]+=1
                else: labels.setdefault(t,'loc')
                todo.append((t,d['m'],d['x']))
            if mn in RET or mn in UNCOND: break
            m,x=d['m'],d['x']; a+=d['L']
    return seen,labels,calls
def main():
    img=open(sys.argv[1],'rb').read()
    ents=[(int(e,16),0,0) for e in sys.argv[3:]] or [(0x080104,0,0)]
    seen,labels,calls=run(img,ents)
    out=open(sys.argv[2],'w'); out.write(f'; M7700 disassembly of {sys.argv[1]}  addr = 0x080000 + file offset. flow-followed from {[hex(e[0]) for e in ents]}\n; {len(seen)} instructions, {len(labels)} labels\n')
    a=BASE; end=BASE+len(img)
    while a<end:
        if a in seen:
            d=seen[a]
            if a in labels: out.write(f'\n{labels[a]}_{a:06x}:   ; calls={calls.get(a,0)}\n')
            out.write(f'  {a:06x}: {d["b"].hex():<14} {d["mn"].lower():<5} {d["txt"]}\n'); a+=d['L']
        else:
            b=a
            while b<end and b not in seen and b-a<16: b+=1
            raw=img[a-BASE:b-BASE]
            if all(c==0xff for c in raw) and a+16<end and all(c==0xff for c in img[a-BASE:a-BASE+0x100]):
                z=a
                while z<end and img[z-BASE]==0xff: z+=1
                out.write(f'  {a:06x}: .fill 0xff x {z-a:#x}\n'); a=z; continue
            out.write(f'  {a:06x}: .db {raw.hex(" ")}\n'); a=b
    with open(sys.argv[2]+'.funcs.txt','w') as f:
        for t,c in sorted(calls.items()): f.write(f'{t:06x} calls={c}\n')
    print(len(seen),'instrs',len(labels),'labels',len(calls),'subs')
if __name__=='__main__': main()
