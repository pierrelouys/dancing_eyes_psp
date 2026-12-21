#!/usr/bin/env python3
"""m7700_c76_dis.py - flow-following disassembly of the C76 sound CPU as the board sees it: internal BIOS (c76.bin) at bank 0
0xc000-0xffff, sprog (dc1sprog.6d) at 0x080000 (mirrors 0x200000/0x280000), using the decoder of m7700dis.py unchanged.
usage: m7700_c76_dis.py c76.bin dc1sprog.6d out.asm [extra_entry_hex ...]
Entries: every interrupt vector of the BIOS (0xffd6..0xffff) plus the extra ones."""
import sys, os, struct, collections
sys.path.insert(0, os.path.dirname(__file__))
import m7700dis as D

def build_image(bios, sprog):
    img = bytearray(b'\xff' * 0x100000)
    img[0xc000:0x10000] = bios
    img[0x80000:0x80000 + len(sprog)] = sprog
    img[0xb900:0xb900 + 0x99] = sprog[0x177:0x210]   # the sprog init copies these bytes to RAM 0xb900 (code that runs from RAM)
    return bytes(img)

def main():
    bios = open(sys.argv[1], 'rb').read(); sprog = open(sys.argv[2], 'rb').read()
    D.BASE = 0
    img = build_image(bios, sprog)
    ents = []
    for a in range(0xffd6, 0x10000, 2):
        v = struct.unpack_from('<H', img, a)[0]
        if 0xc000 <= v < 0xffd6: ents.append((v, 0, 0))
    ents += [(int(e, 16), 0, 0) for e in sys.argv[4:]]
    ents += [(0xb900, 0, 0), (0x080104, 0, 0), (0xe59a, 0, 0)]   # e59a: BIOS API reached via the sprog stub b912
    # script VM: track interpreter 0xd915/0xd92e/0xd967 (sprog stub b928 jumps here) and its 49 opcode handlers.
    # The handler table lives at DP 0x130.. = default image at BIOS 0xeda2 word 0x18.. ; dispatch is `pea d930; pha; rts` and the
    # M7700 RTS pulls the exact address (no +1), so each table value IS the handler address.
    ents += [(0xd915, 0, 0), (0xd92e, 0, 0), (0xd967, 0, 0), (0xe06f, 0, 0)]
    # BIOS default service-vector images: RAM 0xbee2.. (100 words, BIOS 0xc40e) and DP 0x100.. (words 0..0x17 of BIOS 0xeda2)
    for base, n in ((0xc40e, 100), (0xeda2, 0x18)):
        for i in range(n):
            v = struct.unpack_from('<H', img, base + 2 * i)[0]
            if 0xc000 <= v < 0xffd6: ents.append((v, 0, 0))
    # per-op sub-handlers: the group ops (da36 .. e28c) park their per-voice step in DP $f0 (`ldm #addr,$f0`) and da3a/dc0f/... jump through it
    for i in range(len(img) - 4):
        if img[i] == 0x64 and img[i + 1] == 0xf0 and 0xc000 <= i < 0x10000:
            v = img[i + 2] | img[i + 3] << 8
            if 0xc000 <= v < 0xffd6: ents.append((v, 1, 0))   # da3a runs `sem` first: callbacks are entered with 8-bit accumulator
    # op 1f arithmetic (jump table BIOS 0xdceb) and op 20 compare (table 0xdd84), 10 handlers each, entered with 16-bit accumulator
    for base in (0xdceb, 0xdd84):
        for i in range(10):
            ents.append((struct.unpack_from('<H', img, base + 2 * i)[0], 0, 0))
    for i in range(0x31):
        v = struct.unpack_from('<H', img, 0xeda2 + 2 * (0x18 + i))[0]
        if 0xc000 <= v < 0xffd6: ents.append((v, 0, 0))
    # fixpoint: 16-bit immediates stored by LDM (vector/pointer setup) that point into code are more entry points
    import re
    while True:
        seen, labels, calls = D.run(img, ents)
        have = {e[0] for e in ents}
        new = []
        for a, d in seen.items():
            if d['mn'] == 'LDM' and d['imm'] is not None:
                v = d['imm']
                if (0xc000 <= v < 0xffd6 or 0xb900 <= v < 0xb999 or 0x80000 <= v < 0xc0000) and v not in have: new.append((v, 0, 0)); have.add(v)
        if not new: break
        ents += new
    with open(sys.argv[3], 'w') as out:
        out.write('; M7700 disassembly: C76 BIOS at 0xc000 (c76.bin) + sprog at 0x080000, flow-followed from the BIOS vectors %s\n; %d instructions\n' % ([hex(e[0]) for e in ents], len(seen)))
        for a in sorted(seen):
            d = seen[a]
            if a in labels: out.write('\n%s_%06x:   ; calls=%d\n' % (labels[a], a, calls.get(a, 0)))
            out.write('  %06x: %-14s %-5s %s\n' % (a, d['b'].hex(), d['mn'].lower(), d['txt']))
    with open(sys.argv[3] + '.funcs.txt', 'w') as f:
        for t, c in sorted(calls.items()): f.write('%06x calls=%d\n' % (t, c))
    print(len(seen), 'instrs', len(labels), 'labels', len(calls), 'subs')

if __name__ == '__main__':
    main()
