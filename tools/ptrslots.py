#!/usr/bin/env python3
"""ptrslots.py - finds hardware accesses made through device pointers kept in DATA slots (the libgpu table at 0x800b8b80 holds
0x1f801810 GP0, 0x1f801814 GP1, 0x1f8010a0.. DMA2, ... as plain words, so the lui-based scan of coverage.py cannot see them).
usage: ptrslots.py [slot_lo slot_hi]    prints  site  op  slot  device_address  routine-ish
A site = a load/store whose base register was loaded from a slot (straight-line, up to 24 instructions, until the register changes)."""
import re, struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mkreloc
img = mkreloc.load_image(); BASE = 0x80008000
def word(a): return struct.unpack_from('<I', img, a - BASE)[0]
def s16(x): return x - 0x10000 if x & 0x8000 else x
lo = int(sys.argv[1], 16) if len(sys.argv) > 2 else 0x800b8bc8
hi = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x800b8c00
LOADS = {0x20: 'lb', 0x21: 'lh', 0x23: 'lw', 0x24: 'lbu', 0x25: 'lhu'}; STORES = {0x28: 'sb', 0x29: 'sh', 0x2b: 'sw'}
def fields(w): return w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 0xffff
out = []
end = BASE + len(img)
for a in range(BASE, min(end, 0x8007f000), 4):
    op, rs, rt, imm = fields(word(a))
    if op != 0x23: continue
    # which lui set rs just before?
    base = None
    for b in range(a - 4, a - 4 * 10, -4):
        o2, rs2, rt2, i2 = fields(word(b))
        if o2 == 0x0f and rt2 == rs: base = i2 << 16; break
        if rt2 == rs and o2 not in (0x2b, 0x28, 0x29): break
    if base is None: continue
    slot = (base + s16(imm)) & 0xffffffff
    if not (lo <= slot < hi): continue
    dev = word(slot)
    reg = rt
    for b in range(a + 4, a + 4 * 25, 4):
        w = word(b); o2, rs2, rt2, i2 = fields(w)
        if o2 in LOADS and rs2 == reg: out.append((b, LOADS[o2], slot, dev, i2)); 
        elif o2 in STORES and rs2 == reg: out.append((b, STORES[o2], slot, dev, i2))
        # register overwritten?
        wr = None
        if o2 == 0 and (w & 0x3f) not in (8, 0x18, 0x19, 0x1a, 0x1b, 0x0d) : wr = (w >> 11) & 31
        elif o2 in (0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f) or o2 in LOADS: wr = rt2
        if wr == reg: break
        if o2 in (2, 3) or (o2 == 0 and (w & 0x3f) == 8): break
for b, op, slot, dev, imm in sorted(set(out)):
    print('%08x\t%s\t%08x\t%08x+%d' % (b, op, slot, dev, s16(imm)))
