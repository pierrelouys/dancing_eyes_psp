#!/usr/bin/env python3
"""mipscompat.py - how native is the R3000 game code on Allegrex (PSP)?
Counts: COP2/GTE ops, COP0 ops, syscall/break, R3000 load-delay hazards (load result used by next insn),
j/jal absolute targets, lui-based absolute addresses by region, BIOS call stubs (jr to 0xa0/0xb0/0xc0).
usage: mipscompat.py verb.bin [start_off end_off]  (ROM offsets; RAM = 0x80008000 + off-0x20000)"""
import sys,struct,collections
img=open(sys.argv[1],'rb').read()
st=int(sys.argv[2],0) if len(sys.argv)>2 else 0x20038
en=int(sys.argv[3],0) if len(sys.argv)>3 else 0x96000
C=collections.Counter(); gte=collections.Counter(); luireg=collections.Counter()
LOADS={32,33,34,35,36,37,38}
def uses(w):
    op=w>>26; rs=(w>>21)&31; rt=(w>>16)&31
    if op==0:
        fn=w&63
        if fn in (0,2,3): return {rt}
        if fn in (8,9,17,19): return {rs}
        if fn in (16,18): return set()
        if fn in (12,13): return set()
        return {rs,rt}
    if op in (2,3,15): return set()
    if op in (4,5): return {rs,rt}
    if op in (6,7,1): return {rs}
    if op in (32,33,34,35,36,37,38,8,9,10,11,12,13,14): return {rs} if op not in (34,38) else {rs,rt}
    if op in (40,41,42,43,46): return {rs,rt}
    if op in (50,58): return {rs}
    if op==16 and rs==4: return {rt}
    if op==18 and rs in (4,6): return {rt}
    return set()
prev=None; hz=[]
for o in range(st,en,4):
    w=struct.unpack_from('<I',img,o)[0]; op=w>>26; rs=(w>>21)&31
    if prev is not None:
        pw,po=prev
        if (pw>>26) in LOADS or ((pw>>26)==18 and ((pw>>21)&31) in (0,2)) or ((pw>>26)==16 and ((pw>>21)&31)==0):
            ld=(pw>>16)&31
            if ld and ld in uses(w): hz.append(o)
    prev=(w,o)
    if op==18:
        if w&(1<<25): C['gte_cmd']+=1; gte[w&63]+=1
        else: C['cop2_move']+=1
    elif op in (50,58): C['lwc2/swc2']+=1
    elif op==16: C['cop0']+=1
    elif op==0 and (w&63) in (12,13): C['syscall/break']+=1
    elif op==2: C['j']+=1
    elif op==3: C['jal']+=1
    elif op==15 and w!=0:
        v=w&0xffff
        r=('0x8xxx' if 0x8000<=v<0x8100 else '0xa/0xb' if 0xa000<=v<0xc000 else '0x1fxx' if 0x1f00<=v<0x2000 else 'other')
        C['lui:'+r]+=1
print('range',hex(st),'-',hex(en),'words',(en-st)//4)
for k,v in sorted(C.items()): print(f'  {k:14s}{v}')
print('R3000 load-delay hazards (value used in delay slot):',len(hz),'first',[hex(x) for x in hz[:8]])
print('GTE cmds:',{hex(k):v for k,v in gte.most_common(12)})
