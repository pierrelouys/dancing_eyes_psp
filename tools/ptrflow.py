#!/usr/bin/env python3
"""ptrflow.py - finds every load/store that reaches a trapped board device (GPU/DMA) through a pointer kept in a DATA slot.
Replaces ptrslots.py's straight-line scan with a forward dataflow over the control-flow graph (branches, delay slots, calls keep s-regs).
Register state: ('c', value) = lui/ori constant, ('p', slot, dev) = pointer loaded from a data slot whose image word is a device address.
Merge = intersection (a register keeps its fact only when every path agrees).   usage: ptrflow.py > catalog/hw_ptr_sites.tsv"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkreloc
img = mkreloc.load_image(); BASE = 0x80008000; CODE_END = 0x8007dc00
DEVICES = set(range(0x1f8010a0, 0x1f801100)) | {0x1f801810, 0x1f801814, 0x1f801070, 0x1f801074}   # GPU, DMA, I_STAT / I_MASK
def word(a): return struct.unpack_from('<I', img, a - BASE)[0]
def s16(x): return x - 0x10000 if x & 0x8000 else x
LOADS = {0x20: 'lb', 0x21: 'lh', 0x23: 'lw', 0x24: 'lbu', 0x25: 'lhu', 0x22: 'lwl', 0x26: 'lwr'}
STORES = {0x28: 'sb', 0x29: 'sh', 0x2b: 'sw', 0x2a: 'swl', 0x2e: 'swr'}
CALLER_SAVED = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 31}
sites = {}
def writes(w):
    op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; rd = (w >> 11) & 31
    if op == 0:
        f = w & 0x3f
        if f in (8, 0x18, 0x19, 0x1a, 0x1b, 0x11, 0x13): return None
        if f == 9: return rd
        return rd
    if op in (1, 2, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17): return 31 if (op == 1 and rt >= 16) else None
    if op == 3: return 31
    if op in (0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f) or op in LOADS: return rt
    if op == 0x10 or op == 0x12: return rt if rs in (0, 2) else None
    return None
def step(st, a, w, record=True):
    op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; imm = w & 0xffff
    if record and (op in LOADS or op in STORES) and st.get(rs, (0,))[0] == 'p':
        sites[a] = ('lw' if op in LOADS else 'sw', st[rs][1], st[rs][2], s16(imm), LOADS.get(op) or STORES[op])
    wr = writes(w); new = None
    if op == 0x0f: new = ('c', imm << 16)
    elif op in (0x09, 0x0d, 0x08) and st.get(rs, (0,))[0] == 'c': new = ('c', (st[rs][1] + (s16(imm) if op != 0x0d else imm)) & 0xffffffff if op != 0x0d else st[rs][1] | imm)
    elif op == 0x09 and rs == 0: new = ('c', s16(imm) & 0xffffffff)
    elif op == 0x23 and st.get(rs, (0,))[0] == 'c':
        slot = (st[rs][1] + s16(imm)) & 0xffffffff
        if BASE <= slot < BASE + len(img) - 3 and word(slot) in DEVICES: new = ('p', slot, word(slot))
    elif op == 0 and (w & 0x3f) in (0x21, 0x25) and ((w >> 16) & 31) == 0 and st.get(rs): new = st[rs]
    elif op == 0 and (w & 0x3f) in (0x21, 0x25) and rs == 0 and st.get(rt): new = st[rt]
    if wr is not None and wr != 0:
        st = dict(st)
        rd = wr
        if new: st[rd] = new
        else: st.pop(rd, None)
    return st
def merge(a, b):
    return {r: v for r, v in a.items() if b.get(r) == v}
def run():
    start = set()
    for l in open(os.path.join(os.path.dirname(__file__), '..', 'disasm', 'jp', 'functions_jal_targets.txt')):
        t = l.split()
        if t:
            try: start.add(int(t[0], 16))
            except ValueError: pass
    start |= {BASE + 0x38}
    weak = set()
    for a in range(BASE, CODE_END, 4):                      # functions reached only through pointer tables: frame prologues (weak seeds: used only where nothing reaches them)
        w = word(a)
        if w >> 26 == 9 and (w >> 21) & 31 == 29 and (w >> 16) & 31 == 29 and w & 0x8000: weak.add(a)
        if a > BASE and word(a - 8) == 0x03e00008 and word(a) != 0: weak.add(a)   # first word after a 'jr ra' + delay slot
    state = {}; work = []
    def push(a, st):
        if not (BASE <= a < CODE_END): return
        if a in state:
            m = merge(state[a], st)
            if m == state[a]: return
            state[a] = m
        else: state[a] = dict(st)
        work.append(a)
    for s in sorted(start): push(s, {})
    drain = lambda: None
    def go():
      while work:
        a = work.pop(); st = state[a]
        while BASE <= a < CODE_END:
            w = word(a); op = w >> 26; f = w & 0x3f
            isbr = op in (1, 2, 3, 4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17) or (op == 0 and f in (8, 9))
            if not isbr:
                st = step(st, a, w)
                a += 4
                if a in state:
                    m = merge(state[a], st)
                    if m == state[a]: break
                    state[a] = m; st = m
                else: state[a] = dict(st)
                continue
            ds = word(a + 4)
            st2 = step(st, a + 4, ds)
            if op in (2, 3) or (op == 1 and ((w >> 16) & 31) >= 16) or (op == 0 and f == 9):
                tgt = ((a + 4) & 0xf0000000) | ((w & 0x3ffffff) << 2) if op in (2, 3) else None
                call = op == 3 or f == 9 or op == 1
                if tgt is not None and op == 2: push(tgt, st2)
                if call:
                    after = {r: v for r, v in st2.items() if r not in CALLER_SAVED}
                    push(a + 8, after)
                    if op == 1: push(a + 4 + (s16(w & 0xffff) << 2), st2)
                break
            if op == 0 and f == 8: break
            tgt = a + 4 + (s16(w & 0xffff) << 2)
            push(tgt, st2)
            if op in (4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17) or op == 1:
                if op == 4 and rsrt0(w): break
                push(a + 8, st2)
            break
    go()
    for sd in sorted(weak):                                  # pointer-table functions: nothing in the call graph reaches them
        if sd not in state: push(sd, {}); go()
def rsrt0(w): return ((w >> 21) & 31) == 0 and ((w >> 16) & 31) == 0
run()
print('# site\top\tslot\tdevice+offset   - hardware accesses through device pointers held in data slots (tools/ptrflow.py: forward dataflow over the CFG); GP0 1f801810, GP1 1f801814, DMA2 1f8010a0/a4/a8, DMA6 1f8010e0/e4/e8, DPCR 1f8010f0')
for a in sorted(sites):
    o, slot, dev, off, m = sites[a]
    print('%08x\t%s\t%08x\t%08x+%d' % (a, o, slot, dev, off))
