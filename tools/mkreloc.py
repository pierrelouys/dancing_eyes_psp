#!/usr/bin/env python3
"""mkreloc.py - generates src/image_relocs.c, the load-time relocation table of the game image (addresses + kinds only,
no ROM bytes), and holds the Python reference of the patch rules the C loader (src/reloc_apply.c) implements.

  mkreloc.py gen            write src/image_relocs.c from catalog/sites.tsv + catalog/blind.tsv (validated against the ROM)
  mkreloc.py ref OUT.bin RAM WIN DEV ROM TRAMP   apply the table to the program image with host bases RAM / WIN (hex), write the result
                                   (used by tools/host/reloc_test.sh to cross-check the C code)
The image is ROM 0x20000.. (guest 0x80008000..); table offsets are relative to that.  Rules (kind -> patch):
  LUI_RAM      lui imm  := hi16(RAM + (value & 0x1fffffff))          RAM, WIN: 64 KiB aligned host bases
  LUI_ALIAS    lui imm  := hi16(WIN + (value - 0x1fc20000))          ROM-window address of the image
  LUI_SCRATCH  lui imm  := hi16(SCRATCH + (value & 0x3ff))           PSP scratchpad replaces the 1 KiB guest one
  JUMP_RAM     j/jal    := (RAM + (t & 0x1fffffff)) >> 2             t = absolute guest target
  JUMP_ALIAS   j/jal    := (WIN + ((t & 0x0fffffff) - 0x0fc20000)) >> 2   boot code is linked for the ROM window
  WORD_RAM     word     := RAM + (w & 0x1fffffff)                    data pointer / jump-table entry
  WORD_ALIAS   word     := WIN + (w - 0x1fc20000)                    boot copy table source
  BIOS_STUB    jr t2    := j BIOS_TRAMP                              Sony BIOS call stub tail; delay slot keeps t1 = function number
  WORD_SCRATCH word    := SCRATCH + (w & 0x3fff)                    guest device pointer (I_STAT, I_MASK, timers, DICR) read through a data pointer: plain memory
  LUI_DEV      lui imm  := hi16(host window of the device base): 0x1f80 -> SCRATCH, 0x1fa0..0x1fa3 -> DEV + 64K*n, 0x1f00..0x1f7f -> ROM + 64K*n, 0x1fb0 -> DEV + 4*64K (watchdog)
"""
import sys, os, struct, zipfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT + '/tools')
IMG_BASE = 0x80008000
SCRATCH_HOST = 0x00010000
KINDS = ['LUI_RAM', 'LUI_ALIAS', 'LUI_SCRATCH', 'JUMP_RAM', 'JUMP_ALIAS', 'WORD_RAM', 'WORD_ALIAS', 'LUI_DEV', 'BIOS_STUB', 'WORD_SCRATCH']
K = {n: i for i, n in enumerate(KINDS)}
# boot tables the Sony crt0 in the image walks (docs/LOADER.md): clear {dst,count} at +0x7f0, copy {src,dst,count} at +0x800
BOOT_WORDS = [(0x7f0, 'WORD_RAM'), (0x800, 'WORD_ALIAS'), (0x804, 'WORD_RAM')]


def load_image():
    import s12rom
    z = zipfile.ZipFile(ROOT + '/rom/danceyes.zip')
    rd = lambda n: z.read(n)
    return s12rom.interleave(rd('dc1vera.2l'), rd('dc1vera.2j'))[0x20000:]


def read_table():
    ents = {}
    img = load_image()
    w = lambda o: struct.unpack_from('<I', img, o)[0]
    for l in open(ROOT + '/catalog/sites.tsv'):
        if l.startswith('#') or not l.strip(): continue
        a, c, d = l.split('\t')[:3]
        a = int(a, 16) - IMG_BASE
        kind = 'BIOS_STUB' if c == 'BIOS' else 'LUI_DEV' if c == 'HW' and d.startswith('lui:') else {'RELOC': 'LUI_RAM', 'ALIAS': 'LUI_ALIAS', 'SCRATCH': 'LUI_SCRATCH', 'RELOC_J': 'JUMP_RAM', 'ALIAS_J': 'JUMP_ALIAS'}.get(c)
        if not kind: continue
        if kind == 'BIOS_STUB':
            assert w(a) == 0x01400008, 'not the jr t2 of a BIOS stub at %x' % (a + IMG_BASE)
            assert a not in ents; ents[a] = K[kind]; continue
        v = int(d, 16) if kind != 'LUI_DEV' else (w(a) & 0xffff) << 16; ins = w(a)
        if kind.startswith('LUI'):
            assert ins >> 26 == 0x0f and (ins & 0xffff) == v >> 16, 'not the lui the tool saw at %x' % (a + IMG_BASE)
        else:
            assert ins >> 26 in (2, 3) and ((ins & 0x3ffffff) << 2) == (v & 0x0fffffff), 'not the jump at %x' % (a + IMG_BASE)
        assert a not in ents; ents[a] = K[kind]
    for l in open(ROOT + '/catalog/blind.tsv'):
        f = l.rstrip('\n').split('\t')
        if f[0] in ('data_ptr_code', 'data_ptr_data'):
            a = int(f[1], 16) - IMG_BASE
            assert 0x76b70 <= a and a not in ents and 0x80008000 <= w(a) < 0x80400000 and w(a) % 4 == 0
            ents[a] = K['WORD_RAM']
    # Initialised data pointers (function tables, jump tables, driver tables such as the GPU ops table at 0x800b9700).  The call-graph
    # analysis only sees address-taken pointers, so scan the data area: a run of 2+ guest-pointer words, or a lone word whose target is
    # below 0x800f0000 (code and the low data tables), is a pointer; lone words aimed higher are treated as plain data.
    cand = [a for a in range(0x75b70, 0xb7bb0, 4) if a not in ents and 0x80008000 <= w(a) < 0x80200000 and w(a) % 4 == 0]
    cs = set(cand)
    for a in cand:
        if (a - 4) in cs or (a + 4) in cs or w(a) < 0x800f0000: ents[a] = K['WORD_RAM']
    # Guest device pointers in the libapi/libgpu driver tables that are NOT trapped (interrupt status/mask, root counters, DICR): the
    # game only polls them and there are no interrupts, so they become plain scratchpad memory.  Trapped GPU/DMA pointers stay guest.
    trapped = set()
    for l in open(ROOT + '/catalog/hw_ptr_sites.tsv'):
        if l.startswith('#') or not l.strip(): continue
        trapped.add(int(l.split('\t')[3].split('+')[0], 16))
    for a in range(0x75b70, 0xb7bb0, 4):
        if a not in ents and 0x1f801000 <= w(a) < 0x1f803000 and w(a) not in trapped: ents[a] = K['WORD_SCRATCH']
    # device-window luis the analysis tool did not classify (the board watchdog at 0x1fb00000): found by scanning the image
    for a in range(0, 0x75c70, 4):      # code only: the model/motion archives behind it are compressed data and must stay byte-exact
        ins = w(a)
        if ins >> 26 == 0x0f and (ins & 0xffff) in (0x1fb0, 0x1fe0, 0x1ff0) and a not in ents: ents[a] = K['LUI_DEV']
        # 0x1fc00000..0x1fdfffff is the program ROM (dc2verb), the image itself: a lui 0x1fd0 (model/motion tables at ROM offset 0x100000) is a ROM-window alias
        if ins >> 26 == 0x0f and (ins & 0xffff) == 0x1fd0 and a not in ents: ents[a] = K['LUI_ALIAS']
    # The sound-driver island of the crt0 (image 0x538..0xf60): reached only through a function-pointer table and linked partly for
    # RAM 0x803fxxxx (copied there at run time), so the call-graph analysis never saw it.  Every lui/j/jal in it follows the same rules.
    ISLAND, ISLAND_DATA = (0x538, 0xf60), (0x82c, 0x894)      # code range; strings + the 5-entry pointer table inside it
    for a in range(ISLAND[0], ISLAND[1], 4):
        if ISLAND_DATA[0] <= a < ISLAND_DATA[1] or a in ents: continue
        ins = w(a); op = ins >> 26; imm = ins & 0xffff
        if op == 0x0f:
            if imm == 0x1f80 or imm == 0x1fb0 or 0x1fa0 <= imm <= 0x1fa3: ents[a] = K['LUI_DEV']
            elif imm == 0x1fc2: ents[a] = K['LUI_ALIAS']
            elif 0x8000 <= imm <= 0x803f: ents[a] = K['LUI_RAM']
        elif op in (2, 3):
            t = (ins & 0x3ffffff) << 2
            if 0x0fc20000 <= t < 0x0fc30000: ents[a] = K['JUMP_ALIAS']
            elif 0x8000 <= t < 0x400000: ents[a] = K['JUMP_RAM']
    # Code the call-graph analysis never reached (functions only called through pointer tables) still executes natively, so EVERY absolute
    # guest address in the code range must move: all j/jal, and every `lui` that builds a RAM address (its first consumer is a load/store
    # base, addiu/ori or addu).  A `lui at,0x8000` that only feeds a compare/and/or/slt is a constant (error checks), not an address.
    CODE_END = 0x75c70
    def lui_is_address(a):
        rt = (w(a) >> 16) & 31
        for d in range(4, 44, 4):
            if a + d >= CODE_END: return False
            n = w(a + d); op = n >> 26; rs = (n >> 21) & 31; rt2 = (n >> 16) & 31; rd = (n >> 11) & 31
            if op in (9, 13) and rs == rt: return True                          # addiu/ori rX,rt,lo
            if 0x20 <= op <= 0x2b and rs == rt: return True                     # load/store base
            if op == 0 and (n & 63) in (0x21, 0x20) and (rs == rt or rt2 == rt): return True       # addu/add base,index
            if op == 0x0f and rt2 == rt: return False                           # overwritten
            if op == 0 and (n & 63) in (0x24, 0x25, 0x26, 0x27, 0x2a, 0x2b) and (rs == rt or rt2 == rt): return False   # and/or/xor/nor/slt/sltu: a constant
            if op in (4, 5, 6, 7, 1) and (rs == rt or rt2 == rt): return False   # compared
            if op in (2, 3) or (op == 0 and (n & 63) in (8, 9)):
                # the delay slot executes before the transfer: a base-register use there is an address use (800796b0: j + sw v0,-3156(at))
                dn = w(a + d + 4); dop = dn >> 26; drs = (dn >> 21) & 31; drt = (dn >> 16) & 31
                if 0x20 <= dop <= 0x2b and drs == rt: return True
                if dop in (9, 13) and drs == rt: return True
                if dop == 0 and (dn & 63) in (0x21, 0x20) and (drs == rt or drt == rt): return True
                return False
        return False
    for a in range(0, CODE_END, 4):
        if a in ents: continue
        ins = w(a); op = ins >> 26
        if op == 0x0f and 0x8000 <= (ins & 0xffff) <= 0x803f and lui_is_address(a): ents[a] = K['LUI_RAM']
        elif op in (2, 3):
            t = (ins & 0x3ffffff) << 2
            if 0x0fc20000 <= t < 0x0fc30000: ents[a] = K['JUMP_ALIAS']
            elif 0x8000 <= t < 0x400000: ents[a] = K['JUMP_RAM']
    for a in range(0x880, 0x894, 4):
        assert w(a) >> 16 == 0x1fc2, hex(a); ents[a] = K['WORD_ALIAS']
    for o, kn in BOOT_WORDS:
        assert o not in ents; ents[o] = K[kn]
    return img, sorted(ents.items())


def apply_ref(img, ents, ram, win, dev, rom, tramp):
    b = bytearray(img)
    for off, k in ents:
        w = struct.unpack_from('<I', b, off)[0]
        if k in (K['LUI_RAM'], K['LUI_ALIAS'], K['LUI_SCRATCH']):
            v = (w & 0xffff) << 16
            h = {K['LUI_RAM']: ram + (v & 0x1fffffff), K['LUI_ALIAS']: win + (v - 0x1fc20000),
                 K['LUI_SCRATCH']: SCRATCH_HOST + (v & 0x3ff)}[k]
            assert h & 0xffff == 0 or k == K['LUI_SCRATCH']
            w = (w & 0xffff0000) | (h >> 16)
        elif k == K['BIOS_STUB']:
            assert w == 0x01400008 and tramp % 4 == 0
            w = 0x08000000 | ((tramp >> 2) & 0x3ffffff)
        elif k == K['LUI_DEV']:
            imm = w & 0xffff
            if imm == 0x1f80: h = SCRATCH_HOST
            elif 0x1fa0 <= imm < 0x1fa4: h = dev + (imm - 0x1fa0) * 0x10000
            elif imm == 0x1fb0: h = dev + 4 * 0x10000
            elif 0x1fe0 <= imm < 0x2000: h = rom + 0x800000 + (imm - 0x1fe0) * 0x10000
            elif 0x1f00 <= imm < 0x1f80: h = rom + (imm - 0x1f00) * 0x10000
            else: raise AssertionError('device lui %04x' % imm)
            w = (w & 0xffff0000) | (h >> 16)
        elif k in (K['JUMP_RAM'], K['JUMP_ALIAS']):
            t = (w & 0x3ffffff) << 2
            h = (ram + (t & 0x1fffffff)) if k == K['JUMP_RAM'] else (win + ((t & 0x0fffffff) - 0x0fc20000))
            assert (h >> 28) == (ram >> 28)
            w = (w & 0xfc000000) | ((h >> 2) & 0x3ffffff)
        elif k == K['WORD_SCRATCH']:
            w = SCRATCH_HOST + (w & 0x3fff)
        else:
            w = (ram + (w & 0x1fffffff)) if k == K['WORD_RAM'] else (win + (w - 0x1fc20000))
        struct.pack_into('<I', b, off, w & 0xffffffff)
    return bytes(b)


def gen():
    img, ents = read_table()
    cnt = {n: sum(1 for _, k in ents if k == K[n]) for n in KINDS}
    out = ['/* image_relocs.c - GENERATED by tools/mkreloc.py from catalog/sites.tsv + catalog/blind.tsv; do not edit.',
           ' * One word per patch site: (offset from the image start << 4) | kind.  Addresses and kinds only; no ROM bytes.',
           ' * Counts: ' + ', '.join('%s %d' % (n, cnt[n]) for n in KINDS) + ' (total %d) */' % len(ents),
           '#include "reloc_apply.h"', 'const uint32_t image_relocs[] = {']
    row = []
    for off, k in ents:
        row.append('0x%x' % ((off << 4) | k))
        if len(row) == 12: out.append(' ' + ','.join(row) + ','); row = []
    if row: out.append(' ' + ','.join(row) + ',')
    out.append('};')
    out.append('const uint32_t image_reloc_count = sizeof image_relocs / sizeof image_relocs[0];')
    open(ROOT + '/src/image_relocs.c', 'w').write('\n'.join(out) + '\n')
    print('image_relocs.c: %d entries' % len(ents), cnt)
    return len(ents)


if __name__ == '__main__':
    if len(sys.argv) >= 2 and sys.argv[1] == 'gen': gen()
    elif len(sys.argv) == 8 and sys.argv[1] == 'ref':
        img, ents = read_table()
        open(sys.argv[2], 'wb').write(apply_ref(img, ents, int(sys.argv[3], 16), int(sys.argv[4], 16), int(sys.argv[5], 16), int(sys.argv[6], 16), int(sys.argv[7], 16)))
    else: print(__doc__)
