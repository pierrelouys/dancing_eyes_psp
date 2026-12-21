#!/usr/bin/env python3
"""tasks.py - list every task creation (jal 0x8001299c: a1=name string, a2=entry fn) in the game code -> docs/TASKS.md style table.
usage: tasks.py [creator_addr_hex]"""
import sys,re
creator=int(sys.argv[1],16) if len(sys.argv)>1 else 0x8001299c
base=__file__.rsplit('/tools/',1)[0]
ins=[]
for l in open(base+'/disasm/jp/game_80008000.asm'):
    m=re.match(r'([0-9a-f]{8}): ([0-9a-f]{8})',l)
    if m: ins.append((int(m[1],16),int(m[2],16)))
S={}
for l in open(base+'/disasm/strings_game.txt'):
    m=re.match(r"([0-9a-f]{8}) '(.*)'",l)
    if m: S[int(m[1],16)]=m[2]
def s16(x): return x-65536 if x&0x8000 else x
out=[]
for i,(a,w) in enumerate(ins):
    if w>>26==3 and ((w&0x3ffffff)<<2|0x80000000)==creator:
        regs={}
        for j in range(max(0,i-14),i+1):
            _,x=ins[j]; o=x>>26; rs=(x>>21)&31; rt=(x>>16)&31; imm=x&0xffff
            if o==0x0f: regs[rt]=imm<<16
            elif o==9 and rs in regs: regs[rt]=(regs[rs]+s16(imm))&0xffffffff
            elif o==9 and rs==0: regs[rt]=s16(imm)&0xffffffff
            elif o==0x0d and rs in regs: regs[rt]=regs[rs]|imm
            elif o==0x0d and rs==0: regs[rt]=imm
        out.append((a,regs.get(5),regs.get(6),regs.get(4)))
for a,nm,fn,a0 in out:
    print('%08x  name=%-14s fn=%s a0=%s'%(a,S.get(nm,'?') if nm else '?', '%08x'%fn if fn else '?', '%x'%a0 if a0 is not None else '?'))
