#!/usr/bin/env python3
"""mipsdis.py - R3000A (MIPS-I) + COP0 + GTE disassembler.
usage: mipsdis.py image.bin base_addr [start_off] [count_words]"""
import sys,struct
R=['zero','at','v0','v1','a0','a1','a2','a3','t0','t1','t2','t3','t4','t5','t6','t7',
   's0','s1','s2','s3','s4','s5','s6','s7','t8','t9','k0','k1','gp','sp','fp','ra']
GTE={0x01:'RTPS',0x06:'NCLIP',0x0c:'OP',0x10:'DPCS',0x11:'INTPL',0x12:'MVMVA',0x13:'NCDS',0x14:'CDP',
 0x16:'NCDT',0x1b:'NCCS',0x1c:'CC',0x1e:'NCS',0x20:'NCT',0x28:'SQR',0x29:'DCPL',0x2a:'DPCT',
 0x2d:'AVSZ3',0x2e:'AVSZ4',0x30:'RTPT',0x3d:'GPF',0x3e:'GPL',0x3f:'NCCT'}
def s16(x): return x-65536 if x&0x8000 else x
def dis(w,pc):
    op=w>>26; rs=(w>>21)&31; rt=(w>>16)&31; rd=(w>>11)&31; sh=(w>>6)&31; fn=w&63
    imm=w&0xffff; tgt=((pc+4)&0xf0000000)|((w&0x3ffffff)<<2)
    if w==0: return 'nop'
    if op==0:
        t={0:'sll',2:'srl',3:'sra'}
        if fn in t: return f'{t[fn]} {R[rd]},{R[rt]},{sh}'
        t={4:'sllv',6:'srlv',7:'srav'}
        if fn in t: return f'{t[fn]} {R[rd]},{R[rt]},{R[rs]}'
        if fn==8: return f'jr {R[rs]}'
        if fn==9: return f'jalr {R[rd]},{R[rs]}'
        if fn==12: return f'syscall {(w>>6)&0xfffff:#x}'
        if fn==13: return f'break {(w>>6)&0xfffff:#x}'
        t={16:'mfhi',18:'mflo'}
        if fn in t: return f'{t[fn]} {R[rd]}'
        t={17:'mthi',19:'mtlo'}
        if fn in t: return f'{t[fn]} {R[rs]}'
        t={24:'mult',25:'multu',26:'div',27:'divu'}
        if fn in t: return f'{t[fn]} {R[rs]},{R[rt]}'
        t={32:'add',33:'addu',34:'sub',35:'subu',36:'and',37:'or',38:'xor',39:'nor',42:'slt',43:'sltu'}
        if fn in t:
            if fn==33 and rt==0: return f'move {R[rd]},{R[rs]}'
            return f'{t[fn]} {R[rd]},{R[rs]},{R[rt]}'
    elif op==1:
        n={0:'bltz',1:'bgez',16:'bltzal',17:'bgezal'}.get(rt)
        if n: return f'{n} {R[rs]},{pc+4+(s16(imm)<<2):#010x}'
    elif op==2: return f'j {tgt:#010x}'
    elif op==3: return f'jal {tgt:#010x}'
    elif op in (4,5): return f"{'beq' if op==4 else 'bne'} {R[rs]},{R[rt]},{pc+4+(s16(imm)<<2):#010x}"
    elif op in (6,7): return f"{'blez' if op==6 else 'bgtz'} {R[rs]},{pc+4+(s16(imm)<<2):#010x}"
    elif op in (8,9,10,11,12,13,14):
        n={8:'addi',9:'addiu',10:'slti',11:'sltiu',12:'andi',13:'ori',14:'xori'}[op]
        v=f'{s16(imm)}' if op in (8,9,10,11) else f'{imm:#x}'
        return f'{n} {R[rt]},{R[rs]},{v}'
    elif op==15: return f'lui {R[rt]},{imm:#x}'
    elif op==16:
        if rs==0: return f'mfc0 {R[rt]},c0r{rd}'
        if rs==4: return f'mtc0 {R[rt]},c0r{rd}'
        if rs==16 and fn==16: return 'rfe'
    elif op==18:
        if rs==0: return f'mfc2 {R[rt]},d{rd}'
        if rs==2: return f'cfc2 {R[rt]},c{rd}'
        if rs==4: return f'mtc2 {R[rt]},d{rd}'
        if rs==6: return f'ctc2 {R[rt]},c{rd}'
        if w&(1<<25): return f'cop2 {GTE.get(fn,"gte_%02x"%fn)} {w&0x1ffffff:#x}'
    elif op in (32,33,34,35,36,37,38,40,41,42,43,46):
        n={32:'lb',33:'lh',34:'lwl',35:'lw',36:'lbu',37:'lhu',38:'lwr',40:'sb',41:'sh',42:'swl',43:'sw',46:'swr'}[op]
        return f'{n} {R[rt]},{s16(imm)}({R[rs]})'
    elif op in (50,58): return f"{'lwc2' if op==50 else 'swc2'} d{rt},{s16(imm)}({R[rs]})"
    return f'.word {w:#010x}'
if __name__=='__main__':
    img=open(sys.argv[1],'rb').read(); base=int(sys.argv[2],0)
    st=int(sys.argv[3],0) if len(sys.argv)>3 else 0
    n=int(sys.argv[4],0) if len(sys.argv)>4 else (len(img)-st)//4
    for i in range(n):
        o=st+i*4
        if o+4>len(img): break
        w=struct.unpack_from('<I',img,o)[0]
        print(f'{base+o:08x}: {w:08x}  {dis(w,base+o)}')
