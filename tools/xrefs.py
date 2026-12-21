#!/usr/bin/env python3
"""xrefs.py - find code that builds a given RAM address via lui+addiu/ori (or lui+lw/sw/lb/lh offset) in disasm/jp/game_80008000.asm.
usage: xrefs.py ADDR [ADDR...]    (hex). prints each referencing instruction address."""
import sys,re
L=open(__file__.rsplit('/tools/',1)[0]+'/disasm/jp/game_80008000.asm').read().split('\n')
ins=[]
for l in L:
    m=re.match(r'([0-9a-f]{8}): ([0-9a-f]{8})  (\S+)\s*(.*)',l)
    if m: ins.append((int(m[1],16),int(m[2],16),m[3],m[4]))
want=[int(a,16) for a in sys.argv[1:]]
hi={}  # reg -> (value, addr_of_lui)
R=['zero','at','v0','v1','a0','a1','a2','a3','t0','t1','t2','t3','t4','t5','t6','t7','s0','s1','s2','s3','s4','s5','s6','s7','t8','t9','k0','k1','gp','sp','fp','ra']
def s16(x): return x-65536 if x&0x8000 else x
for i,(a,w,op,args) in enumerate(ins):
    o=w>>26; rs=(w>>21)&31; rt=(w>>16)&31; imm=w&0xffff
    if o==0x0f: hi[rt]=(imm<<16,a); continue
    val=None
    if o in (0x09,0x0d) and rs in hi: val=(hi[rs][0]+(s16(imm) if o==9 else imm))&0xffffffff
    elif o in (0x20,0x21,0x23,0x24,0x25,0x28,0x29,0x2b,0x22,0x26) and rs in hi: val=(hi[rs][0]+s16(imm))&0xffffffff
    if val is not None and any(abs(val-x)<=0 for x in want): print('%08x: %s %s  -> %08x'%(a,op,args,val))
    if o in (0x09,0x0d,0x23,0x20,0x24,0x21,0x25) and rt in hi and rt!=rs: hi.pop(rt,None)
