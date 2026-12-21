#!/usr/bin/env python3
"""plancheck.py - host replica of the hwtrap_install() unit planner: runs it over the merged device + GTE site list and reports every
error code the PSP planner could return, plus patch-word clashes.  usage: plancheck.py (project root)"""
import sys,struct,re,os
ROOT=os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); sys.path.insert(0,ROOT+'/tools')
import mkreloc
img=mkreloc.load_image(); N=len(img); W=lambda o: struct.unpack_from('<I',img,o)[0]
def offs(f):
    t=open(ROOT+'/'+f).read().split('[]')[1]; return [int(x,16) for x in re.findall(r'0x[0-9a-f]+',t)]
sites=sorted(set(offs('src/image_hwsites.c'))|set(offs('src/image_gtesites.c'))); S=set(sites)
def cti(w):
    op=w>>26;fn=w&63
    return (1<=op<=7) or (op==0 and fn in(8,9,12,13)) or (0x10<=op<=0x13 and ((w>>21)&31)==8)
tg=set()
for off in range(0,N-3,4):
    w=W(off);op=w>>26
    if op in(2,3):
        o=(((w&0x3ffffff)<<2)|0x80000000)-mkreloc.IMG_BASE
        if 0<=o<N: tg.add(o)
    elif op in(4,5,6,7,1) or (0x10<=op<=0x13 and ((w>>21)&31)==8): tg.add(off+4+(((w&0xffff)^0x8000)-0x8000)*4)
site=lambda o:o in S
dsl=lambda o: site(o) and o>=4 and cti(W(o-4)) and not site(o-4)
mod=set(); errs=[]
def patch(o,why):
    if o in mod: errs.append(('clash',hex(o+mkreloc.IMG_BASE),why)); return
    mod.add(o)
def redo_ok(c):
    op=c>>26;pf=c&63
    if op==2 or (op==0 and pf==8) or op==3: return True
    if op==0 and pf==9: return ((c>>11)&31)!=((c>>21)&31)
    if 4<=op<=7 or (op==1 and ((c>>16)&31)<2): return True
    return False
done=set(); counts={'delay':0,'plain':0,'cti':0,'front':0}
for o in sites:
    if o in done: continue
    if dsl(o):
        c=W(o-4); done.add(o)
        if not redo_ok(c): errs.append(('cannot redo branch',hex(o+mkreloc.IMG_BASE),hex(c)))
        patch(o-4,'delay'); patch(o,'delay'); counts['delay']+=1; continue
    pos=o; absorbed=0; members=[]
    while True:
        k=1
        while site(pos+4*k) and not dsl(pos+4*k):
            if (pos+4*k) in tg: errs.append(('target mid-run',hex(pos+4*k+mkreloc.IMG_BASE)))
            k+=1
        tail=pos+4*k; tw=W(tail); members+=[pos+4*m for m in range(k)]
        if not cti(tw) and tail not in tg and site(tail+4) and not dsl(tail+4) and (tail+4) not in tg:
            absorbed+=1; pos=tail+4; continue
        break
    tcti=cti(tw); ttg=tail in tg
    if not absorbed and k==1 and ttg:
        pw=W(o-4)
        if cti(pw) or site(o-4) or cti(W(o-8)) or o in tg: errs.append(('tail is target, word before unmovable',hex(o+mkreloc.IMG_BASE))); continue
        patch(o-4,'front'); patch(o,'front'); counts['front']+=1
    elif not tcti:
        patch(o,'plain'); patch(o+4,'plain'); counts['plain']+=1
    else:
        s2=tail+4
        if cti(W(s2)) and not site(s2): errs.append(('branch with branch in delay slot',hex(o+mkreloc.IMG_BASE)))
        if not redo_ok(tw): errs.append(('cannot redo branch',hex(o+mkreloc.IMG_BASE),hex(tw)))
        patch(o,'cti'); patch(o+4,'cti'); counts['cti']+=1
        if site(s2): members.append(s2)
    done.update(members)
    for m in members: done.add(m)
print(len(sites),'sites',counts,'errors:',len(errs))
for e in errs[:40]: print(' ',e)
sys.exit(1 if errs else 0)
