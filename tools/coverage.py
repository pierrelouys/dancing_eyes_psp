#!/usr/bin/env python3
"""coverage.py - what is left to port before Dancing Eyes is playable on the PSP, with the original R3000 code running natively.

Pure Python 3 stdlib.  Inputs (all in the zip):
    disasm/game_80008000.asm, disasm/functions_jal_targets.txt   the game image (never modified)
    src/**, tools/host/**         tags in comments say what exists (see TAGS)
    catalog/milestones.cfg        milestone roots (order = play order, used to tier the plan)
    catalog/services.cfg          platform services that no instruction scan can reveal (gpu path, sound, input ...)
    catalog/decisions.cfg         human answers to ambiguities the scan cannot settle (see DECISIONS)

THE MODEL.  The game code is MIPS-I and runs on the Allegrex as it is.  Every instruction is classed:
    native   runs unchanged
    auto     mechanical load-time patch only: lui of a RAM address, j/jal target, ROM-window alias of the game image, scratchpad base
    site     needs a host shim: GTE (cop2), device access, BIOS/syscall, COP0, load-delay hazard ...
The work is a list of UNITS.  A unit is one deliverable (a shim family, a device, a platform service, a decision) with up to
three states: not implemented -> implemented -> tested.  The game is playable when every unit is tested and nothing is undecided:
`todo` prints REMAINING n and exits 0 only when n == 0.

TAGS (comment anywhere under src/; @tested also under tools/host/):
    @shim NAME      the host layer implements shim NAME (fnmatch patterns allowed, e.g. `@shim hw:rombank:*`)
    @service NAME   platform service NAME from catalog/services.cfg exists
    @tested NAME    unit NAME was checked (host R3000 comparison or on PSP).  NAME is a unit id, see `todo --all`
    @host ADDR why  routine ADDR is replaced by engine code (counts WORSE than native; the report shows how much code that is)
    @skip ADDR why  routine ADDR is not needed on the PSP
    @ran ADDR       routine ADDR was executed and compared with the original

DECISIONS (catalog/decisions.cfg, one per line):
    const ADDR            the lui at ADDR builds a constant, not an address
    addr ADDR             the lui at ADDR builds a RAM address
    jump ADDR T [T..]     the indirect jump at ADDR can go to these addresses

USAGE
    coverage.py [gen]            regenerate catalog/* and print the summary
    coverage.py todo [N] [--all] the plan: NEXT unit with why/where, then N more; exit status 0 only when nothing remains
    coverage.py shims [N]        unimplemented shims by routines blocked   (--milestone NAME to restrict)
    coverage.py explain ADDR     one routine in detail
    coverage.py next [N]         routines whose own shims exist but a callee is not complete
    coverage.py check            exit 1 when catalog/ is stale or a tag names something that does not exist
    coverage.py selftest         unit tests of the analysis on synthetic code
"""
import sys, os, re, fnmatch, collections, bisect

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASM = ROOT + '/disasm/jp/game_80008000.asm'
FUNCS = ROOT + '/disasm/jp/functions_jal_targets.txt'
CAT = ROOT + '/catalog'
BOOT = 0x80008038                       # entry word at ROM 0x20038 (the boot code runs in place at 0xbfc20038)
CODE_LO, CODE_HI = 0x80008000, 0x8007eb70   # code incl. the BIOS call stubs; strings/data start at 0x8007f004
IMG_LO = 0x80008000                     # image = ROM 0x20000..
ALIAS_PHYS = 0x1fc20000                 # the same image seen through the program-ROM window
RAM_TOP = 0x80400000                    # System 11 main RAM (stack starts at 0x803ffff0)

GTE = {0x01: 'RTPS', 0x06: 'NCLIP', 0x0C: 'OP', 0x10: 'DPCS', 0x11: 'INTPL', 0x12: 'MVMVA', 0x13: 'NCDS', 0x14: 'CDP', 0x16: 'NCDT',
       0x1B: 'NCCS', 0x1C: 'CC', 0x1E: 'NCS', 0x20: 'NCT', 0x28: 'SQR', 0x29: 'DCPL', 0x2A: 'DPCT', 0x2D: 'AVSZ3', 0x2E: 'AVSZ4',
       0x30: 'RTPT', 0x3D: 'GPF', 0x3E: 'GPL', 0x3F: 'NCCT'}
LOAD_OPS = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26}
STORE_OPS = {0x28, 0x29, 0x2A, 0x2B, 0x2E}
MEM_OPS = LOAD_OPS | STORE_OPS
CALLER_SAVED = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 24, 25, 31]
AUTO = ('RELOC', 'RELOC_J', 'SCRATCH', 'ALIAS', 'ALIAS_J')   # handled by the mechanical load-time patch pass (shim `reloc`)

# Device map (physical addresses) from docs/HARDWARE.md (MAME namcos11).  name, lo, hi  (first match wins)
DEVICES = [('memctrl', 0x1f801000, 0x1f802000), ('postport', 0x1f802000, 0x1f803000), ('rombank', 0x1fa10020, 0x1fa10030),
           ('sysio', 0x1fa00000, 0x1fa04000), ('sharedram', 0x1fa04000, 0x1fa10000), ('sysio', 0x1fa10000, 0x1fa20000),
           ('keycus', 0x1fa20000, 0x1fa30000), ('eeprom', 0x1fa30000, 0x1fa40000), ('romwin', 0x1f000000, 0x1f800000),
           ('kernelrom', 0x1fc00000, 0x1fc20000), ('progrom', 0x1fc20000, 0x1fc80000)]


def s16(x): return x - 65536 if x & 0x8000 else x


def dev_of(p):
    for n, lo, hi in DEVICES:
        if lo <= p < hi: return n
    return 'unmapped'


def load_asm():
    words = {}
    rx = re.compile(r'^([0-9a-f]{8}): ([0-9a-f]{8})')
    with open(ASM) as f:
        for l in f:
            m = rx.match(l)
            if m: words[int(m[1], 16)] = int(m[2], 16)
    return words


def img_end(words): return max(words) + 4


def alias_to_ram(p, end):
    """physical address inside the program-ROM window -> RAM address of the loaded image, or None"""
    off = p - ALIAS_PHYS
    return IMG_LO + off if 0 <= off < end - IMG_LO else None


def region_of(v, end):
    p = v & 0x1fffffff
    if (v >> 29) not in (0, 4, 5): return None      # only kuseg, kseg0, kseg1 are addresses (0x2000xxxx = GPU/bit-flag constant)
    if p < 0x00800000: return 'ram'
    if 0x1f800000 <= p < 0x1f800400: return 'scratch'
    if 0x1f801000 <= p < 0x1f804000: return 'hw'
    if 0x1f000000 <= p < 0x1f800000: return 'rom'
    if 0x1fa00000 <= p < 0x1fb00000: return 'io'
    if 0x1fc00000 <= p < 0x1fc20000: return 'bios'
    if alias_to_ram(p, end) is not None: return 'image'
    if 0x1fc20000 <= p < 0x1fc80000: return 'rom'
    return 'other'


def resolve_target(t, end):
    """j/jal target -> game RAM address.  The boot code is linked for the ROM window: 0x8fc2xxxx means image + xxxx."""
    if CODE_LO <= t < end: return t
    low = t & 0x0fffffff
    return alias_to_ram(0x10000000 | low if low >= 0x0fc00000 else t & 0x1fffffff, end)


def ctl(w, pc):
    """control transfer at pc: (kind, target); kinds jr jalr j jal b br bal"""
    op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; f = w & 63
    if op == 0 and f == 8: return 'jr', None
    if op == 0 and f == 9: return 'jalr', None
    if op in (2, 3): return ('j' if op == 2 else 'jal'), (pc & 0xf0000000) | ((w & 0x3ffffff) << 2)
    if op in (4, 5, 6, 7) or (op == 1 and rt in (0, 1, 0x10, 0x11)):
        t = pc + 4 + (s16(w & 0xffff) << 2)
        if op == 1 and rt >= 0x10: return 'bal', t
        if op == 4 and rs == rt: return 'b', t
        return 'br', t
    return None, None


def dest_reg(w):
    """GPR written by the instruction, or None"""
    op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; rd = (w >> 11) & 31
    if op == 0:
        f = w & 63
        if f in (8, 0x0c, 0x0d, 0x11, 0x13, 0x18, 0x19, 0x1a, 0x1b): return None
        return rd or None
    if op == 3: return 31
    if op in (2, 4, 5, 6, 7, 1) or op in STORE_OPS or op in (0x32, 0x3a): return None
    if op in (0x10, 0x12): return rt if rs in (0, 2) and rt else None
    return rt or None


def load_dest(w):
    """register that receives a value through the R3000 one-instruction load delay, or 0"""
    op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31
    if op in LOAD_OPS: return rt
    if op in (0x10, 0x12) and rs in (0, 2): return rt
    return 0


def reads(w):
    """GPRs read by the instruction"""
    op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; f = w & 63
    if op == 0:
        if f in (0, 2, 3): return {rt}
        if f in (8, 9, 0x11, 0x13): return {rs}
        if f in (0x0c, 0x0d, 0x10, 0x12): return set()
        return {rs, rt}
    if op in (2, 3, 0x0f): return set()
    if op in (4, 5): return {rs, rt}
    if op in (1, 6, 7) or 8 <= op <= 0x0e: return {rs}
    if op in (0x10, 0x12): return {rt} if rs in (4, 6) else set()
    if op in LOAD_OPS: return {rs} | ({rt} if op in (0x22, 0x26) else set())
    if op in STORE_OPS: return {rs, rt}
    return {rs}


# --------------------------------------------------------------------------------------------- discovery

def find_entries(words):
    end = img_end(words)
    ent = {}
    with open(FUNCS) as f:
        for l in f:
            m = re.match(r'([0-9a-f]{8}) ', l)
            if m:
                a = int(m[1], 16)
                if CODE_LO <= a < CODE_HI: ent[a] = 'jal'
    ent[BOOT] = 'boot'
    for a in sorted(x for x in words if CODE_LO <= x < CODE_HI):          # jal/j through the ROM-window alias (boot code)
        w = words[a]
        if w >> 26 in (2, 3):
            t = (a & 0xf0000000) | ((w & 0x3ffffff) << 2)
            r = resolve_target(t, end)
            if r is not None and r != t and CODE_LO <= r < CODE_HI: ent.setdefault(r, 'alias')
    hi = {}                                                                  # address-taken (lui+addiu/ori) right after a jr ra
    for a in sorted(x for x in words if CODE_LO <= x < CODE_HI):
        w = words[a]; op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; imm = w & 0xffff
        if op == 0x0f: hi[rt] = imm << 16; continue
        v = None
        if op == 9 and rs in hi: v = (hi[rs] + s16(imm)) & 0xffffffff
        elif op == 0x0d and rs in hi: v = hi[rs] | imm
        if v is not None:
            if CODE_LO <= v < CODE_HI and v % 4 == 0 and v not in ent and words.get(v - 8) == 0x03e00008: ent[v] = 'ptr'
            hi[rt] = v
        else:
            d = dest_reg(w)
            if d in hi: del hi[d]
    for a in sorted(x for x in words if CODE_HI <= x < end):                 # function pointers sitting in data (tables, callbacks)
        v = words[a]
        if CODE_LO <= v < CODE_HI and v % 4 == 0 and v not in ent and words.get(v - 8) == 0x03e00008: ent[v] = 'dptr'
    return ent


def function_extents(words, ent):
    starts = sorted(ent)
    ext = {}
    for i, s in enumerate(starts):
        nxt = starts[i + 1] if i + 1 < len(starts) else CODE_HI
        pc, maxt, end = s, 0, None
        while pc < nxt:
            w = words.get(pc)
            if w is None: end = pc; break
            op = w >> 26
            if op in (1, 4, 5, 6, 7):
                t = pc + 4 + (s16(w & 0xffff) << 2)
                if t > pc and t < nxt: maxt = max(maxt, t)
            elif op == 2:
                t = (pc & 0xf0000000) | ((w & 0x3ffffff) << 2)
                if pc < t < nxt: maxt = max(maxt, t)
                elif pc + 8 > maxt: end = pc + 8; break
            elif op == 0 and (w & 63) == 8 and ((w >> 21) & 31) == 31 and pc + 8 > maxt:
                end = pc + 8; break
            pc += 4
        if end is None or end > nxt: end = nxt
        ext[s] = end
    return ext


class Fn:
    __slots__ = ('addr', 'end', 'kind', 'ninsn', 'cls', 'sites', 'shims', 'calls', 'callers', 'status', 'complete', 'own_ok', 'missing', 'tags',
                 'indir', 'switch', 'unres', 'escapes', 'unconfirmed', 'data_use')

    def __init__(s, a, e, k):
        s.addr, s.end, s.kind = a, e, k
        s.ninsn = (e - a) // 4
        s.cls = collections.Counter(); s.sites = []; s.shims = set(); s.calls = set(); s.callers = set()
        s.status = 'todo'; s.complete = False; s.own_ok = False; s.missing = set(); s.tags = set()
        s.indir = 0; s.switch = {}; s.unres = []; s.escapes = []; s.unconfirmed = []; s.data_use = False


def find_tables(words, fn, decisions):
    """indirect jr/jalr sites: recognise `lui; addu; lw; jr` jump tables.  Fills fn.switch {site: [targets]} and fn.unres [site]."""
    for pc in range(fn.addr, fn.end, 4):
        w = words.get(pc, 0)
        if (w >> 26) != 0 or (w & 63) not in (8, 9) or ((w >> 21) & 31) == 31: continue
        fn.indir += 1
        if pc in decisions['jump']:
            fn.switch[pc] = list(decisions['jump'][pc]); continue
        rj = (w >> 21) & 31
        tgt = []
        for q in range(pc - 4, max(fn.addr, pc - 40) - 4, -4):              # `lw rj, lo(rb)` then the lui that built rb
            x = words.get(q, 0)
            if (x >> 26) == 0x23 and ((x >> 16) & 31) == rj:
                rb = (x >> 21) & 31; lo = s16(x & 0xffff)
                for q2 in range(q - 4, max(fn.addr, q - 40) - 4, -4):
                    y = words.get(q2, 0)
                    if (y >> 26) == 0x0f and ((y >> 16) & 31) == rb:
                        a = ((y & 0xffff) << 16) + lo
                        while a in words and len(tgt) < 512:
                            v = words[a]
                            if v % 4 or not (CODE_LO <= v < CODE_HI): break
                            tgt.append(v); a += 4
                        break
                    if (y >> 26) == 0x23 and ((y >> 16) & 31) == rb: break
                break
        if tgt: fn.switch[pc] = tgt
        else: fn.unres.append(pc)


# --------------------------------------------------------------------------------------------- constant flow

def transfer(st, pc, w):
    op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; rd = (w >> 11) & 31; imm = w & 0xffff; f = w & 63
    if op == 0x0f:
        n = dict(st)
        if rt: n[rt] = (imm << 16, frozenset((pc,)))
        return n
    if op in (9, 0x0d):
        n = dict(st)
        if rt:
            if rs == 0: n[rt] = ((s16(imm) & 0xffffffff) if op == 9 else imm, frozenset())
            elif rs in st:
                b, src = st[rs]
                n[rt] = (((b + s16(imm)) & 0xffffffff) if op == 9 else (b | imm), src)
            else: n.pop(rt, None)
        return n
    if op == 0 and f in (0x21, 0x25) and rd:                              # addu / or used as move
        if rt == 0 and rs in st: n = dict(st); n[rd] = st[rs]; return n
        if rs == 0 and rt in st: n = dict(st); n[rd] = st[rt]; return n
    d = dest_reg(w)
    if d and d in st:
        n = dict(st); del n[d]; return n
    return st


def clobber(st):
    n = dict(st)
    for r in CALLER_SAVED: n.pop(r, None)
    return n


def meet(a, b):
    out = {}
    for r, (v, s) in a.items():
        if r in b and b[r][0] == v: out[r] = (v, s | b[r][1])
    return out


def const_flow(words, fn, seeds):
    """forward constant propagation over the routine's CFG (delay slots honoured): {pc: {reg: (value, {lui pcs})}} before pc"""
    a0, a1 = fn.addr, fn.end
    slot = {}
    for pc in range(a0, a1, 4):
        k, t = ctl(words.get(pc, 0), pc)
        if k: slot[pc + 4] = (pc, k, t)
    states = {a0: {}}
    for s in seeds:
        if a0 <= s < a1: states.setdefault(s, {})
    work = list(states); steps = 0
    while work and steps < 300000:
        pc = work.pop(); steps += 1
        st = states[pc]; ns = transfer(st, pc, words.get(pc, 0))
        if pc in slot:
            b, k, t = slot[pc]
            if k == 'br': outs = [(t, ns), (b + 8, ns)]
            elif k == 'bal': outs = [(t, ns), (b + 8, clobber(ns))]
            elif k in ('b', 'j'): outs = [(t, ns)]
            elif k in ('jal', 'jalr'): outs = [(b + 8, clobber(ns))]
            else: outs = []
        else: outs = [(pc + 4, ns)]
        for tg, s2 in outs:
            if not (a0 <= tg < a1): continue
            old = states.get(tg)
            if old is None: states[tg] = s2; work.append(tg)
            else:
                m = meet(old, s2)
                if m != old: states[tg] = m; work.append(tg)
    return states


def hazard_sites(words, fn, end):
    """R3000 load-delay hazards: the instruction executed right after a load reads the loaded register (old value on the R3000, new
    value on the Allegrex).  A load in a branch/jal delay slot is followed by the target's first instruction."""
    out = []
    for pc in range(fn.addr, fn.end, 4):
        d = load_dest(words.get(pc, 0))
        if not d: continue
        k, t = ctl(words[pc - 4], pc - 4) if pc - 4 >= fn.addr and pc - 4 in words else (None, None)
        if k in ('br', 'bal'): succ = [pc + 4, t]
        elif k in ('b', 'j'): succ = [t]
        elif k == 'jal': succ = [resolve_target(t, end)]
        elif k in ('jr', 'jalr'): succ = []              # callee/caller unknown; the calling convention keeps these safe
        else: succ = [pc + 4]
        for s in succ:
            ws = words.get(s) if s is not None else None
            if ws is not None and d in reads(ws): out.append((pc, 'r%d' % d)); break
    return out


def analyse(words, fn, end, decisions, seeds=()):
    a0, a1 = fn.addr, fn.end
    states = const_flow(words, fn, seeds)
    flagged = {}; lui_info = {}

    def flag(a, c, d=''):
        if a not in flagged or flagged[a][0] in AUTO: flagged[a] = (c, d)

    for (a, d) in hazard_sites(words, fn, end): flag(a, 'HAZ', d)
    for pc in range(a0, a1, 4):
        w = words.get(pc, 0); st = states.get(pc, {})
        op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; imm = w & 0xffff; f = w & 63
        if op == 0x12:
            if w & (1 << 25): flag(pc, 'GTE', GTE.get(f, '%02x' % f))
            else: flag(pc, 'GTEREG', {0: 'mfc2', 2: 'cfc2', 4: 'mtc2', 6: 'ctc2'}.get(rs, '?'))
        elif op in (0x32, 0x3a): flag(pc, 'GTEMEM', 'lwc2' if op == 0x32 else 'swc2')
        elif op == 0x10: flag(pc, 'COP0', {0: 'mfc0', 4: 'mtc0'}.get(rs, 'rfe' if (w & (1 << 25)) else '?'))
        elif op in (0x11, 0x13, 0x30, 0x31, 0x33, 0x38, 0x39, 0x3b): flag(pc, 'COPX', '%02x' % op)
        elif op == 0 and f == 0x0c: flag(pc, 'SYSCALL', '%x' % ((w >> 6) & 0xfffff))
        elif op == 0 and f == 0x0d:
            code = (w >> 6) & 0xfffff
            if code not in (0x1800, 0x1c00): flag(pc, 'BREAK', '%x' % code)    # 0x1800/0x1c00: compiler div guards, same trap natively
        elif op == 0 and f == 8 and rs == 10:                                   # jr t2 : BIOS call (A0/B0/C0 tables)
            k = st.get(10, (None,))[0]
            dw = words.get(pc + 4, 0)
            n = (dw & 0xffff) if (dw >> 26) in (9, 0x0d) and ((dw >> 21) & 31) == 0 and ((dw >> 16) & 31) == 9 else None
            flag(pc, 'BIOS', ('%02X:%s' % (k, '%02X' % n if n is not None else '?')) if k in (0xa0, 0xb0, 0xc0) else '?')
        elif op in (2, 3):
            t = (pc & 0xf0000000) | ((w & 0x3ffffff) << 2)
            rt = resolve_target(t, end)
            if rt is not None:                                                  # None: string/table bytes that decode as a jump, not code
                flag(pc, 'RELOC_J' if rt == t else 'ALIAS_J', '%08x' % t)
        elif op == 0x0f:
            lui_info[pc] = {'imm': imm, 'uses': []}
        elif op in MEM_OPS and rs in st:
            v = (st[rs][0] + s16(imm)) & 0xffffffff
            r = region_of(v, end); p = v & 0x1fffffff
            for l in st[rs][1]:
                if l in lui_info: lui_info[l]['uses'].append(r)
            if r in ('hw', 'io', 'rom', 'bios'): flag(pc, 'HW', '%s:%08x' % (dev_of(p), p))
            elif r == 'ram' and CODE_HI <= v < end: fn.data_use = True
        if op in STORE_OPS and rt in st and rs in st:                            # constant written to a device register: not an address
            if region_of((st[rs][0] + s16(imm)) & 0xffffffff, end) in ('hw', 'io'):
                for l in st[rt][1]:
                    if l in lui_info: lui_info[l]['uses'].append('devval')
        if op in (0x2b, 0x29) and rt in st:                                      # device pointer stored to a global
            v = st[rt][0]
            if region_of(v, end) in ('hw', 'io', 'rom', 'bios'):
                g = (st[rs][0] + s16(imm)) & 0xffffffff if rs in st else None
                fn.escapes.append((pc, 'store', v & 0x1fffffff, g))
        if op == 3 or (op == 0 and f == 9):                                      # device pointer passed in a0-a3
            ns = transfer(states.get(pc + 4, {}), pc + 4, words.get(pc + 4, 0)) if (pc + 4) < a1 else st
            for r in (4, 5, 6, 7):
                if r in ns and region_of(ns[r][0], end) in ('hw', 'io', 'rom', 'bios'):
                    fn.escapes.append((pc, 'arg a%d' % (r - 4), ns[r][0] & 0x1fffffff, None))
    for la, info in lui_info.items():
        im = info['imm']; v = im << 16; uses = set(info['uses'])
        r = region_of(v, end)
        if r == 'ram':
            kuseg = im < 0x2000
            if la in decisions['const']: continue
            if kuseg and 'ram' not in uses and la not in decisions['addr']:                          # small lui: constant unless proven an address
                if 'devval' not in uses: fn.unconfirmed.append(la)
            else: flag(la, 'RELOC', '%08x' % v)
        elif r == 'scratch':
            if 'hw' in uses: flag(la, 'HW', 'lui:memctrl')
            else: flag(la, 'SCRATCH', '%08x' % v)
        elif r == 'image': flag(la, 'ALIAS', '%08x' % v)
        elif r in ('hw', 'io', 'rom', 'bios'):
            p = v & 0x1fffffff
            flag(la, 'HW', 'lui:%s' % ('memctrl' if r == 'hw' and p < 0x1f802000 else dev_of(p) if r != 'io' else 'dev%04x' % (p >> 16)))
    for a, (c, d) in sorted(flagged.items()):
        fn.sites.append((a, c, d)); fn.cls[c] += 1
    fn.cls['native'] = fn.ninsn - len(flagged)


def shim_for(c, d):
    if c in AUTO: return 'reloc'
    if c == 'GTE': return 'gte:' + d
    if c == 'GTEREG': return 'gte:regs'
    if c == 'GTEMEM': return 'gte:mem'
    if c == 'HW': return 'hw:' + d.replace('lui:', 'base:') if d.startswith('lui:') else 'hw:' + d
    if c == 'BIOS': return 'bios:' + d
    if c == 'SYSCALL': return 'sys:' + d
    if c == 'BREAK': return 'break:' + d
    if c == 'COP0': return 'cop0'
    if c == 'HAZ': return 'delay'
    if c == 'COPX': return 'copx'
    return c


def calls_of(words, fn, funcs, addr_taken, end):
    out = set()
    for a in range(fn.addr, fn.end, 4):
        w = words.get(a, 0)
        if w >> 26 in (2, 3):
            t = resolve_target((a & 0xf0000000) | ((w & 0x3ffffff) << 2), end)
            if t in funcs and t != fn.addr: out.add(t)
    out |= {t for t in addr_taken.get(fn.addr, ()) if t in funcs and t != fn.addr}
    for tg in fn.switch.values(): out |= {t for t in tg if t in funcs and t != fn.addr}
    return out


def addr_taken_edges(words, funcs):
    res = collections.defaultdict(set)
    ends = sorted(funcs)
    hi = {}
    for a in sorted(x for x in words if CODE_LO <= x < CODE_HI):
        w = words[a]; op = w >> 26; rs = (w >> 21) & 31; rt = (w >> 16) & 31; imm = w & 0xffff
        if op == 0x0f: hi[rt] = imm << 16; continue
        v = None
        if op == 9 and rs in hi: v = (hi[rs] + s16(imm)) & 0xffffffff
        elif op == 0x0d and rs in hi: v = hi[rs] | imm
        if v is not None:
            if v in funcs:
                i = bisect.bisect_right(ends, a) - 1
                if i >= 0 and ends[i] != v: res[ends[i]].add(v)
            hi[rt] = v
        else:
            d = dest_reg(w)
            if d in hi: del hi[d]
    return res


def data_pointers(words, end):
    """words in the initialised data that look like pointers: the data half of the load-time relocation"""
    code, data = [], []
    for a in sorted(x for x in words if CODE_HI <= x < end):
        v = words[a]
        if v % 4: continue
        if CODE_LO <= v < CODE_HI: code.append((a, v))
        elif CODE_HI <= v < RAM_TOP: data.append((a, v))
    return code, data


# --------------------------------------------------------------------------------------------- tags, config

def read_tags():
    tags = {'shim': [], 'service': [], 'tested': [], 'host': {}, 'skip': {}, 'ran': set()}
    bad = []
    for base in (ROOT + '/src', ROOT + '/tools/host'):
        for dp, dn, fns in os.walk(base):
            for fnm in fns:
                if not fnm.endswith(('.c', '.h', '.S', '.s', '.cpp', '.md', '.txt', '.py', '.sh')): continue
                p = os.path.join(dp, fnm)
                for ln, l in enumerate(open(p, errors='replace'), 1):
                    for m in re.finditer(r'@(shim|service|tested|host|skip|ran)\s+(\S+)(?:\s+(.*))?', l):
                        k, a, rest = m[1], m[2], (m[3] or '').strip()
                        if a.endswith('*/'): a = a[:-2]
                        if k in ('shim', 'service', 'tested'):
                            if base.endswith('host') and k != 'tested': continue
                            tags[k].append((a, p, ln))
                        else:
                            try: ad = int(a, 16)
                            except ValueError: bad.append('%s:%d bad address %r' % (p, ln, a)); continue
                            if k in ('host', 'skip'): tags[k][ad] = rest
                            else: tags['ran'].add(ad)
    return tags, bad


def read_cfg(path):
    rows = []
    if os.path.exists(path):
        for l in open(path):
            l = l.split('#')[0].strip()
            if l: rows.append(l.split(None, 3))
    return rows


def read_decisions():
    d = {'const': set(), 'addr': set(), 'jump': {}}
    for r in read_cfg(CAT + '/decisions.cfg'):
        try:
            if r[0] in ('const', 'addr'): d[r[0]].add(int(r[1], 16))
            elif r[0] == 'jump': d['jump'][int(r[1], 16)] = [int(x, 16) for x in ' '.join(r[2:]).split()]
        except (ValueError, IndexError): pass
    return d


# --------------------------------------------------------------------------------------------- build

def build():
    words = load_asm(); end = img_end(words)
    decisions = read_decisions()
    ent = find_entries(words)
    ext = function_extents(words, ent)
    funcs = {a: Fn(a, ext[a], ent[a]) for a in ext}
    for fn in funcs.values(): find_tables(words, fn, decisions)
    for fn in funcs.values(): analyse(words, fn, end, decisions, [t for tg in fn.switch.values() for t in tg])
    at = addr_taken_edges(words, funcs)
    for fn in funcs.values(): fn.calls = calls_of(words, fn, funcs, at, end)
    for fn in funcs.values():
        for c in fn.calls: funcs[c].callers.add(fn.addr)
        for (a, c, d) in fn.sites: fn.shims.add(shim_for(c, d))
        if fn.indir or fn.data_use: fn.shims.add('reloc:data')
    tags, bad = read_tags()
    impl = [s for s, _, _ in tags['shim']]

    def have(sh): return any(fnmatch.fnmatch(sh, p) for p in impl)
    for fn in funcs.values():
        if fn.addr in tags['host']: fn.status = 'host'
        elif fn.addr in tags['skip']: fn.status = 'skip'
        fn.missing = {s for s in fn.shims if not have(s)}
        fn.own_ok = fn.status in ('host', 'skip') or not fn.missing
        if fn.status == 'todo':
            if not fn.shims: fn.status = 'native'
            elif not fn.missing: fn.status = 'patched'
            else: fn.status = 'blocked'
        if fn.addr in tags['ran']: fn.tags.add('ran')
    compute_complete(funcs)
    return words, funcs, impl, tags, bad, decisions, end


def compute_complete(funcs):
    for fn in funcs.values(): fn.complete = fn.own_ok
    ch = True
    while ch:
        ch = False
        for fn in funcs.values():
            if fn.complete and fn.status not in ('host', 'skip') and any(not funcs[c].complete for c in fn.calls):
                fn.complete = False; ch = True


def read_milestones(funcs):
    ms = [(r[0], [int(x, 16) for x in ' '.join(r[1:]).split()]) for r in read_cfg(CAT + '/milestones.cfg')]
    ms.append(('M6_all', sorted(funcs)))
    return ms


def reach(funcs, roots):
    seen, st = set(), [r for r in roots if r in funcs]
    while st:
        a = st.pop()
        if a in seen: continue
        seen.add(a)
        if funcs[a].status in ('host', 'skip'): continue
        st.extend(funcs[a].calls)
    return seen


def pct(a, b): return 100.0 * a / b if b else 0.0


def totals(funcs, sel):
    t = collections.Counter()
    for a in sel:
        fn = funcs[a]
        t['routines'] += 1; t['insn'] += fn.ninsn
        if fn.status == 'host': t['host_insn'] += fn.ninsn; t['host'] += 1; continue
        if fn.status == 'skip': t['skip_insn'] += fn.ninsn; t['skip'] += 1; continue
        t['native_insn'] += fn.cls['native']
        for c in AUTO: t['auto_insn'] += fn.cls[c]
        for c, n in fn.cls.items():
            if c != 'native' and c not in AUTO: t['site_insn'] += n; t['c_' + c] += n
        if fn.complete: t['complete'] += 1; t['complete_insn'] += fn.ninsn
    return t


# --------------------------------------------------------------------------------------------- units (the work list)

SUGGEST = {'loader': 'src/loader.c', 'gte': 'src/gte_vfpu.c', 'hw': 'src/devices.c', 'bios': 'src/bios_calls.c', 'sys': 'src/kernel_traps.c',
           'break': 'src/kernel_traps.c', 'cop0': 'src/kernel_traps.c', 'copx': 'src/kernel_traps.c', 'delay': 'src/loader.c'}
BIOS_NAMES = {'A0:13': 'setjmp', 'A0:15': 'strcat', 'A0:17': 'strcmp', 'A0:19': 'strcpy', 'A0:1B': 'strlen', 'A0:25': 'toupper', 'A0:2B': 'memset',
              'A0:2F': 'rand', 'A0:3F': 'printf', 'A0:49': 'GPU_cw', 'A0:72': 'CdRemove', 'B0:17': 'ReturnFromException',
              'B0:19': 'SetDefaultExitFromException', 'C0:0A': 'ChangeClearRCnt'}     # standard Sony BIOS table names (A0/B0/C0)
HOW = {'gte': 'inline VFPU sequence at the patched site; GTE registers live in VFPU registers (see libpspmath for COP2 usage)',
       'hw': 'device model in C, reached through the patched load/store; window = host memory so native derefs of the same base still work',
       'bios': 'C function with the Sony BIOS semantics, entered from the patched call stub',
       'sys': 'trap handler in C (Sony kernel: a0 selects EnterCriticalSection / ExitCriticalSection)',
       'break': 'trap handler in C', 'cop0': 'status/cause handling in C; interrupts are delivered by the host',
       'copx': 'coprocessor 1/3 opcodes in the game code: find out what they are (data decoded as code?) before patching',
       'delay': 'patch the load/consumer pair so the Allegrex sees the R3000 order', 'loader': ''}


class Unit:
    def __init__(s, uid, kind, title, shims=(), tier=9, suggest='', how=''):
        s.id, s.kind, s.title, s.shims, s.tier, s.suggest, s.how = uid, kind, title, set(shims), tier, suggest, how
        s.sites = 0; s.routines = set(); s.impl = False; s.tested = False; s.items = 0; s.note = ''


def unit_key(shim):
    if shim in ('reloc', 'reloc:data'): return 'loader'
    p = shim.split(':')
    if p[0] == 'hw': return 'hw:base' if p[1] == 'base' else 'hw:' + p[1]
    return shim


def build_units(funcs, ms, tags, decisions, words, end):
    impl_pat = [a for a, _, _ in tags['shim']]
    svc_pat = [a for a, _, _ in tags['service']]
    test_pat = [a for a, _, _ in tags['tested']]

    def have(sh): return any(fnmatch.fnmatch(sh, p) for p in impl_pat)
    units = collections.OrderedDict()
    services = {r[0]: r for r in read_cfg(CAT + '/services.cfg')}
    for fn in funcs.values():
        for (a, c, d) in fn.sites:
            sh = shim_for(c, d); k = unit_key(sh)
            u = units.setdefault(k, Unit(k, 'shim', k))
            u.shims.add(sh); u.sites += 1; u.routines.add(fn.addr)
        for sh in fn.shims:
            if sh == 'reloc:data':
                u = units.setdefault('loader', Unit('loader', 'shim', 'loader')); u.shims.add(sh); u.routines.add(fn.addr)
    for name, r in services.items():
        u = units.setdefault(name, Unit(name, 'service', name))
        u.kind = 'service' if name != 'loader' else 'shim+service'
        u.suggest = r[2] if len(r) > 2 else ''; u.note = r[3] if len(r) > 3 else ''
        u.tier = int(r[1]) if r[1].isdigit() else 9
    # tiers: first milestone (in play order) whose call tree needs the unit
    reach_sets = [(n, reach(funcs, roots)) for n, roots in ms if n != 'M6_all'] + [('M6_all', set(funcs))]
    for u in units.values():
        if u.kind == 'service': continue
        u.tier = 99
        for i, (n, sel) in enumerate(reach_sets):
            if u.routines & sel: u.tier = i + 1; break
        if u.id == 'loader': u.tier = 0
    for u in units.values():
        fam = u.id.split(':')[0]
        if not u.suggest: u.suggest = SUGGEST.get(fam, 'src/')
        u.how = HOW.get(fam, '')
        if u.id.startswith('bios:'):
            nm = BIOS_NAMES.get(u.id[5:]); u.title = 'BIOS %s%s' % (u.id[5:], ' (%s)' % nm if nm else '')
        elif u.id.startswith('hw:'): u.title = 'device %s' % u.id[3:] if u.id != 'hw:base' else 'device window bases (lui of 0x1f00/0x1f15/0x1f80/0x1fa0..)'
        elif u.kind == 'shim': u.title = u.id
        if u.kind != 'service':
            u.impl = all(have(s) for s in u.shims)
        if u.kind in ('service', 'shim+service'):
            ok = any(fnmatch.fnmatch(u.id, p) for p in svc_pat)
            u.impl = ok if u.kind == 'service' else (u.impl and ok)
        u.tested = u.impl and any(fnmatch.fnmatch(u.id, p) for p in test_pat)
    # decision items: small lui that the scan cannot prove to be an address
    n = sum(1 for fn in funcs.values() for _ in fn.unconfirmed)
    d = Unit('decide:lui', 'decision', 'ambiguous small lui (%d): address or constant? add `const ADDR` / `addr ADDR` to catalog/decisions.cfg (list in catalog/blind.tsv)' % n, tier=0)
    d.items = n; d.impl = d.tested = (n == 0)
    units[d.id] = d
    return units


def simulate_gain(funcs, u, sel):
    """(routines newly complete, progress) within selection `sel` if unit u were implemented"""
    prog = 0.0
    own = {}
    for a in sel:
        fn = funcs[a]
        if fn.status in ('host', 'skip') or not fn.missing: continue
        hit = fn.missing & u.shims
        if hit: prog += fn.ninsn * len(hit) / len(fn.missing)
    saved = {a: (funcs[a].own_ok, funcs[a].complete, set(funcs[a].missing)) for a in funcs}
    before = sum(funcs[a].ninsn for a in sel if funcs[a].complete)
    for fn in funcs.values():
        fn.missing = fn.missing - u.shims; fn.own_ok = fn.status in ('host', 'skip') or not fn.missing
    compute_complete(funcs)
    after = sum(funcs[a].ninsn for a in sel if funcs[a].complete)
    for a, (o, c, m) in saved.items(): funcs[a].own_ok, funcs[a].complete, funcs[a].missing = o, c, m
    return after - before, prog


def make_plan(funcs, units, ms):
    pending = [u for u in units.values() if not u.impl]
    verify = [u for u in units.values() if u.impl and not u.tested]
    sel_all = set(funcs)
    scored = []
    for u in pending:
        if u.kind in ('service', 'decision') or not u.routines:
            scored.append((u.tier, 0 if u.kind == 'decision' else 1, 0, 0.0, u))
            continue
        g, p = simulate_gain(funcs, u, sel_all)
        scored.append((u.tier, 1, -g, -p, u))
    scored.sort(key=lambda t: (t[0], t[1], t[2], t[3], t[4].sites, t[4].id))
    plan = [t[4] for t in scored]
    plan += sorted(verify, key=lambda u: (u.tier, u.id))
    return plan, {id(t[4]): (-t[2], -t[3]) for t in scored}


def remaining_count(units):
    r = collections.Counter()
    for u in units.values():
        if u.kind == 'decision': r['decide'] += u.items
        elif not u.impl: r['implement'] += 1
        elif not u.tested: r['verify'] += 1
    r['total'] = r['decide'] + r['implement'] + r['verify']
    return r


def sample_sites(funcs, u, n=3):
    out = []
    for a in sorted(u.routines):
        for (sa, c, d) in funcs[a].sites:
            if unit_key(shim_for(c, d)) == u.id: out.append('%08x %s %s' % (sa, c, d)); break
        if len(out) >= n: break
    return out


def explain_unit(funcs, u, gain, state):
    L = []
    if state == 'decide':
        L.append('  what: %s' % u.title)
    elif state == 'verify':
        L.append('  what: %s is implemented but has no `@tested %s` (host R3000 comparison or PSP run)' % (u.id, u.id))
    else:
        L.append('  what: %s' % u.title)
        if u.note: L.append('        %s' % u.note)
        if u.how: L.append('  how:  %s' % u.how)
    if u.routines:
        L.append('  why:  needed by %d routines, %d patch sites%s' % (len(u.routines), u.sites,
                 ('; implementing it completes %d instructions now, moves %d insn-equivalents toward completion' % (gain[0], gain[1])) if gain else ''))
        ss = sample_sites(funcs, u)
        if ss: L.append('  sites: ' + ' | '.join(ss) + (' ...' if u.sites > len(ss) else '') + '   (all: catalog/sites.tsv)')
    if state != 'decide':
        fams = sorted({s.rsplit(':', 1)[0] + ':*' if s.startswith(('hw:', 'gte:')) and len(u.shims) > 1 and s not in ('gte:regs', 'gte:mem') else s for s in u.shims})
        tag = ' '.join('/* @shim %s */' % s for s in fams[:4]) + (' ...' if len(fams) > 4 else '')
        if u.kind in ('service', 'shim+service'): tag = '/* @service %s */ ' % u.id + tag
        if state == 'verify': tag = '/* @tested %s */' % u.id
        L.append('  where: %s   tags: %s' % (u.suggest, tag.strip()))
    return L


def cmd_todo(funcs, units, ms, n, show_all):
    plan, gains = make_plan(funcs, units, ms)
    rem = remaining_count(units)
    names = ['loader/boot'] + [m for m, _ in ms if m != 'M6_all'] + ['M6_all']
    print('REMAINING %d   (implement %d, verify %d, decide %d)   - the game is playable when this is 0' % (rem['total'], rem['implement'], rem['verify'], rem['decide']))
    if not plan: print('nothing left: every unit is implemented and tested'); return 0
    shown = plan if show_all else plan[:max(1, n) + 1]
    for i, u in enumerate(shown):
        state = 'decide' if u.kind == 'decision' else ('verify' if u.impl else 'implement')
        tier = names[u.tier] if u.tier < len(names) else 'later'
        print('\n%s [tier %s] %s  %s' % ('NEXT ' if i == 0 else 'then ', tier, state.upper(), u.id))
        for l in explain_unit(funcs, u, gains.get(id(u)), state): print(l)
    if not show_all and len(plan) > len(shown): print('\n... %d more (todo --all, catalog/PLAN.md)' % (len(plan) - len(shown)))
    return 1 if rem['total'] else 0


def write_plan(funcs, units, ms):
    plan, gains = make_plan(funcs, units, ms)
    rem = remaining_count(units)
    names = ['loader/boot'] + [m for m, _ in ms if m != 'M6_all'] + ['M6_all']
    L = ['# Plan - generated by `python3 tools/coverage.py`; do not edit', '',
         'REMAINING %d (implement %d, verify %d, decide %d). The game is playable when this is 0. Order = the order to work in.' % (rem['total'], rem['implement'], rem['verify'], rem['decide']), '',
         '| # | tier | state | unit | routines | sites | file |', '|---|---|---|---|---|---|---|']
    for i, u in enumerate(plan, 1):
        state = 'decide' if u.kind == 'decision' else ('verify' if u.impl else 'implement')
        L.append('| %d | %s | %s | %s | %d | %d | %s |' % (i, names[u.tier] if u.tier < len(names) else 'later', state, u.id, len(u.routines), u.sites, u.suggest))
    done = [u for u in units.values() if u.impl and u.tested]
    L += ['', 'Done and tested: %s' % (', '.join(u.id for u in done) or 'none yet')]
    open(CAT + '/PLAN.md', 'w').write('\n'.join(L) + '\n')
    with open(CAT + '/units.tsv', 'w') as f:
        f.write('# unit\tkind\ttier\timplemented\ttested\troutines\tsites\tshims\n')
        for u in units.values():
            f.write('%s\t%s\t%s\t%d\t%d\t%d\t%d\t%s\n' % (u.id, u.kind, names[u.tier] if u.tier < len(names) else 'later', u.impl, u.tested, len(u.routines), u.sites, ','.join(sorted(u.shims))))


# --------------------------------------------------------------------------------------------- reports

def write_catalog(funcs, impl, ms, words, end):
    os.makedirs(CAT, exist_ok=True)
    with open(CAT + '/routines.tsv', 'w') as f:
        f.write('# addr\tinsn\tkind\tstatus\tcomplete\tnative\tauto\tsites\tshims_needed\tmissing\tcalls\n')
        for a in sorted(funcs):
            fn = funcs[a]; auto = sum(fn.cls[c] for c in AUTO)
            f.write('%08x\t%d\t%s\t%s\t%d\t%d\t%d\t%d\t%s\t%s\t%d\n' % (a, fn.ninsn, fn.kind, fn.status, fn.complete, fn.cls['native'], auto,
                    fn.ninsn - fn.cls['native'] - auto, ','.join(sorted(fn.shims)), ','.join(sorted(fn.missing)), len(fn.calls)))
    with open(CAT + '/sites.tsv', 'w') as f:
        f.write('# addr\tclass\tdetail\troutine   (every instruction that is not "native"; AUTO classes are the load-time patch pass)\n')
        for a in sorted(funcs):
            for (sa, c, d) in funcs[a].sites: f.write('%08x\t%s\t%s\t%08x\n' % (sa, c, d, a))
    sh = collections.defaultdict(lambda: [0, set()])
    for fn in funcs.values():
        for (_, c, d) in fn.sites:
            s = shim_for(c, d); sh[s][0] += 1; sh[s][1].add(fn.addr)
        if 'reloc:data' in fn.shims: sh['reloc:data'][1].add(fn.addr)
    with open(CAT + '/shims.tsv', 'w') as f:
        f.write('# shim\tsites\troutines\timplemented\n')
        for s, (n, rs) in sorted(sh.items(), key=lambda kv: (-len(kv[1][1]), kv[0])):
            f.write('%s\t%d\t%d\t%d\n' % (s, n, len(rs), any(fnmatch.fnmatch(s, p) for p in impl)))
    cdat, ddat = data_pointers(words, end)
    with open(CAT + '/blind.tsv', 'w') as f:
        f.write('# what the instruction scan cannot settle.  kind\\taddr\\tdetail\\troutine\n')
        for fn in funcs.values():
            for la in fn.unconfirmed:
                w = words.get(la + 4, 0); f.write('small_lui\t%08x\tlui %04x; next %08x (decide: const|addr %08x)\t%08x\n' % (la, words[la] & 0xffff, w, la, fn.addr))
            for (a, k, v, g) in fn.escapes:
                f.write('device_pointer\t%08x\t%s value %08x%s\t%08x\n' % (a, k, v, (' stored in global %08x' % g) if g else '', fn.addr))
            for a in fn.unres: f.write('dynamic_jump\t%08x\tjr/jalr target not a recognised table (runs natively; callees assumed address-taken)\t%08x\n' % (a, fn.addr))
        for a, v in cdat: f.write('data_ptr_code\t%08x\t-> %08x\t-\n' % (a, v))
        for a, v in ddat: f.write('data_ptr_data\t%08x\t-> %08x\t-\n' % (a, v))
    return sh, len(cdat), len(ddat)


def render_md(funcs, ms, sh, impl, units, ndata):
    T = totals(funcs, set(funcs)); rem = remaining_count(units)
    nun = sum(len(f.unconfirmed) for f in funcs.values()); nesc = sum(len(f.escapes) for f in funcs.values())
    nunres = sum(len(f.unres) for f in funcs.values()); ntab = sum(len(f.switch) for f in funcs.values())
    L = ['# Native-execution coverage - generated by `python3 tools/coverage.py`; do not edit', '',
         '**REMAINING %d** (implement %d, verify %d, decide %d). Playable when 0. Order of work: `python3 tools/coverage.py todo` or catalog/PLAN.md.' % (rem['total'], rem['implement'], rem['verify'], rem['decide']), '',
         'Classes: **native** = runs unchanged; **auto** = load-time patch only (lui of RAM, j/jal, ROM-window alias, scratchpad base); **site** = host shim '
         '(GTE, device, BIOS, COP0, break, load-delay hazard); **host/skip** = routine replaced by engine code / dropped (not native). complete = routine and all it reaches addressable.', '',
         '## Whole game code (%d routines, %d instructions in %08x-%08x)' % (T['routines'], T['insn'], CODE_LO, CODE_HI), '',
         '| | instructions | % |', '|---|---|---|',
         '| native as-is | %d | %.1f |' % (T['native_insn'], pct(T['native_insn'], T['insn'])),
         '| auto (load-time patch) | %d | %.1f |' % (T['auto_insn'], pct(T['auto_insn'], T['insn'])),
         '| need a shim (sites) | %d | %.1f |' % (T['site_insn'], pct(T['site_insn'], T['insn'])),
         '| hosted (@host) | %d | %.1f |' % (T['host_insn'], pct(T['host_insn'], T['insn'])),
         '| skipped (@skip) | %d | %.1f |' % (T['skip_insn'], pct(T['skip_insn'], T['insn'])), '',
         'Site instructions by class: ' + ', '.join('%s %d' % (k[2:], v) for k, v in sorted(T.items(), key=lambda kv: -kv[1]) if k.startswith('c_')), '',
         '## Blind spots (catalog/blind.tsv)', '',
         '- ambiguous small `lui` (address or constant?): **%d** to decide' % nun,
         '- device pointers that escape through globals / call arguments (accesses derived from them are invisible to the scan): **%d**' % nesc,
         '- indirect jumps: %d sites, %d recognised as jump tables, %d dynamic (run natively; the functions they reach are found as address-taken or data-pointer entries)' % (ntab + nunres, ntab, nunres),
         '- data words that look like pointers (data half of the relocation): %d' % ndata, '',
         'Implemented (from tags in src/): ' + (', '.join('`%s`' % s for s in impl) if impl else '**none yet**'), '',
         '## Milestones', '', '| milestone | routines | instructions | native % | auto % | site % | host+skip % | complete routines | complete % (insn) |', '|---|---|---|---|---|---|---|---|---|']
    for name, roots in ms:
        sel = reach(funcs, roots); t = totals(funcs, sel)
        L.append('| %s | %d | %d | %.1f | %.1f | %.1f | %.1f | %d | %.1f |' % (name, t['routines'], t['insn'], pct(t['native_insn'], t['insn']), pct(t['auto_insn'], t['insn']),
                 pct(t['site_insn'], t['insn']), pct(t['host_insn'] + t['skip_insn'], t['insn']), t['complete'], pct(t['complete_insn'], t['insn'])))
    L += ['', '## Shims by routines needing them', '', '| shim | sites | routines | implemented |', '|---|---|---|---|']
    for s, (n, rs) in sorted(sh.items(), key=lambda kv: (-len(kv[1][1]), kv[0]))[:60]:
        L.append('| %s | %d | %d | %s |' % (s, n, len(rs), 'yes' if any(fnmatch.fnmatch(s, p) for p in impl) else '-'))
    return '\n'.join(L) + '\n'


def cmd_shims(funcs, ms, mname, n):
    roots = dict(ms)[mname]; sel = reach(funcs, roots)
    cnt = collections.Counter(); only = collections.Counter(); sites = collections.Counter()
    for a in sel:
        fn = funcs[a]
        if fn.status in ('host', 'skip'): continue
        for s in fn.missing: cnt[s] += 1
        if len(fn.missing) == 1: only[next(iter(fn.missing))] += 1
        for (_, c, d) in fn.sites:
            s = shim_for(c, d)
            if s in fn.missing: sites[s] += 1
    print('%s: unimplemented shims by routines blocked (alone = routines whose only missing shim is this one)' % mname)
    for s, c in cnt.most_common(n): print('  %-26s needed by %4d routines  alone-unblocks %4d  sites %5d' % (s, c, only[s], sites[s]))


def cmd_next(funcs, n):
    ready = [fn for fn in funcs.values() if fn.own_ok and not fn.complete]
    ready.sort(key=lambda f: (-len(f.callers), f.ninsn))
    print('routines whose own shims exist but a callee is not complete yet (fix the callee first):' if ready else 'nothing ready: implement shims first (see `todo`)')
    for fn in ready[:n]:
        bl = sorted(c for c in fn.calls if not funcs[c].complete)
        print('  %08x %4d insn  blocked by %s' % (fn.addr, fn.ninsn, ' '.join('%08x' % c for c in bl[:6])))


def cmd_explain(funcs, a):
    if a not in funcs: print('no routine at %08x' % a); return
    fn = funcs[a]
    print('%08x - %08x  %d insn  entry kind=%s  status=%s  complete=%s' % (fn.addr, fn.end, fn.ninsn, fn.kind, fn.status, fn.complete))
    print('classes:', dict(fn.cls))
    print('shims needed:', ', '.join(sorted(fn.shims)) or '-'); print('missing:', ', '.join(sorted(fn.missing)) or '-')
    print('calls   :', ' '.join('%08x%s' % (c, '' if funcs[c].complete else '*') for c in sorted(fn.calls)) or '-', '  (* = not complete)')
    print('callers :', ' '.join('%08x' % c for c in sorted(fn.callers)[:20]) or '-')
    for s in fn.sites[:40]: print('   %08x %-8s %s' % s)
    if len(fn.sites) > 40: print('   ... %d more in catalog/sites.tsv' % (len(fn.sites) - 40))


# --------------------------------------------------------------------------------------------- self test

def selftest():
    """synthetic checks of the analysis; every case names the property it pins down"""
    global CODE_LO, CODE_HI
    ok = True

    def chk(name, cond):
        nonlocal ok
        print('%s %s' % ('ok  ' if cond else 'FAIL', name)); ok = ok and cond

    def mk(code, base=0x80008000):
        words = {base + 4 * i: w for i, w in enumerate(code)}
        fn = Fn(base, base + 4 * len(code), 'jal')
        return words, fn
    dec = {'const': set(), 'addr': set(), 'jump': {}}
    end = 0x800b0000
    LW = lambda rt, off, rs: (0x23 << 26) | (rs << 21) | (rt << 16) | (off & 0xffff)
    NOP = 0
    # 1. lw v0,0(v0) right after a load into v0 is a hazard (old value used as base on the R3000)
    w, fn = mk([LW(2, 0, 4), LW(2, 0, 2), 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('hazard: lw v0,0(v0) right after a load into v0', fn.cls['HAZ'] == 1)
    # 2. load whose result is only used after a nop is clean
    w, fn = mk([LW(2, 0, 4), NOP, LW(3, 0, 2), 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('no hazard with a nop in between', fn.cls['HAZ'] == 0)
    # 3. load in a branch delay slot whose target uses it
    BEQ = lambda rs, rt, off: (4 << 26) | (rs << 21) | (rt << 16) | (off & 0xffff)
    w, fn = mk([BEQ(0, 0, 2), LW(2, 0, 4), NOP, 0x00421021, 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('hazard across a branch: delay-slot load used at the target', fn.cls['HAZ'] == 1)
    # 4. lui 0x8001 is a relocation, lui 0x0001 alone is a constant (unconfirmed, not patched)
    LUI = lambda rt, imm: (0x0f << 26) | (rt << 16) | imm
    w, fn = mk([LUI(2, 0x8001), LUI(3, 0x0001), 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('lui 0x8001 -> RELOC', fn.cls['RELOC'] == 1)
    chk('lui 0x0001 alone -> not a relocation, listed as unconfirmed', fn.cls['RELOC'] == 1 and len(fn.unconfirmed) == 1)
    # 5. lui 0x0001 used as a memory base proves it is an address
    w, fn = mk([LUI(2, 0x0001), LW(3, 0x10, 2), NOP, 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('small lui used as a load base -> RELOC', fn.cls['RELOC'] == 1 and not fn.unconfirmed)
    # 6. constants: straight line, and a join where the two paths disagree
    ORI = lambda rt, rs, imm: (0x0d << 26) | (rs << 21) | (rt << 16) | imm
    w, fn = mk([LUI(2, 0x1fa1), ORI(2, 2, 0x0020), LW(3, 0, 2), NOP, 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('device register through lui+ori found by flow', any(c == 'HW' and d.endswith('1fa10020') for _, c, d in fn.sites))
    w, fn = mk([BEQ(4, 0, 3), NOP, LUI(2, 0x1fa1), ORI(2, 2, 0x0020), LW(3, 0, 2), NOP, 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('join of a known and an unknown path: register not resolved (no wrong device address)', not any(c == 'HW' and d.endswith('1fa10020') for _, c, d in fn.sites))
    w, fn = mk([BEQ(4, 0, 3), NOP, LUI(2, 0x1fa1), ORI(2, 2, 0x0020), LUI(2, 0x1fa1), ORI(2, 2, 0x0020), LW(3, 0, 2), NOP, 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('both paths set the same constant before the use: resolved', any(c == 'HW' and d.endswith('1fa10020') for _, c, d in fn.sites))
    # 7. ROM window alias of the image is an auto patch, not a device
    w, fn = mk([LUI(2, 0x1fc2), LW(3, 0x7f4, 2), NOP, 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('lui 0x1fc2 (image in the ROM window) -> ALIAS', fn.cls['ALIAS'] == 1 and fn.cls['HW'] == 0)
    w, fn = mk([LUI(2, 0x1fc0), LW(3, 0x100, 2), NOP, 0x03e00008, NOP]); analyse(w, fn, end, dec)
    chk('lui 0x1fc0 (kernel ROM) -> HW kernelrom', any(d.startswith('kernelrom') for _, c, d in fn.sites if c == 'HW'))
    # 8. jal into the ROM window of the image resolves to the RAM address
    chk('resolve 0x8fc20258 -> 0x80008258', resolve_target(0x8fc20258, end) == 0x80008258)
    chk('resolve 0xbfc20258 -> 0x80008258', resolve_target(0xbfc20258, end) == 0x80008258)
    chk('resolve game address -> itself', resolve_target(0x80010000, end) == 0x80010000)
    print('selftest %s' % ('passed' if ok else 'FAILED')); return 0 if ok else 1


# --------------------------------------------------------------------------------------------- main

def main():
    args = sys.argv[1:]; mname = 'M6_all'
    if args[:1] == ['--milestone']: mname = args[1]; args = args[2:]
    cmd = args[0] if args else 'gen'
    if cmd == 'selftest': sys.exit(selftest())
    words, funcs, impl, tags, bad, decisions, end = build()
    ms = read_milestones(funcs)
    units = build_units(funcs, ms, tags, decisions, words, end)
    if cmd == 'shims': cmd_shims(funcs, ms, mname, int(args[1]) if len(args) > 1 else 25); return
    if cmd == 'next': cmd_next(funcs, int(args[1]) if len(args) > 1 else 15); return
    if cmd == 'explain': cmd_explain(funcs, int(args[1], 16)); return
    if cmd == 'todo':
        rest = [a for a in args[1:] if a != '--all']
        sys.exit(cmd_todo(funcs, units, ms, int(rest[0]) if rest else 4, '--all' in args)); return
    sh, ncode, ndata = write_catalog(funcs, impl, ms, words, end)
    md = render_md(funcs, ms, sh, impl, units, ncode + ndata)
    p = CAT + '/COVERAGE.md'
    if cmd == 'check':
        errs = list(bad)
        for a in list(tags['host']) + list(tags['skip']) + list(tags['ran']):
            if a not in funcs: errs.append('tag names unknown routine %08x' % a)
        allsh = set(sh)
        for pat, p_, ln in tags['shim']:
            if not any(fnmatch.fnmatch(s, pat) for s in allsh): errs.append('%s:%d shim pattern %r matches no shim in the game code' % (p_, ln, pat))
        uids = set(units)
        for pat, p_, ln in tags['service']:
            if not any(fnmatch.fnmatch(u, pat) for u in uids if units[u].kind in ('service', 'shim+service')): errs.append('%s:%d service %r is not in catalog/services.cfg' % (p_, ln, pat))
        for pat, p_, ln in tags['tested']:
            if not any(fnmatch.fnmatch(u, pat) for u in uids): errs.append('%s:%d @tested %r is not a unit id (see todo --all)' % (p_, ln, pat))
        if not os.path.exists(p) or open(p).read() != md: errs.append('catalog/COVERAGE.md is stale (run tools/coverage.py)')
        for e in errs: print('check:', e)
        sys.exit(1 if errs else 0)
    open(p, 'w').write(md)
    write_plan(funcs, units, ms)
    print(md.split('## Milestones')[0])
    print('catalog written (COVERAGE.md PLAN.md units.tsv routines.tsv sites.tsv shims.tsv blind.tsv).  Next: `python3 tools/coverage.py todo`')
    for b in bad: print('warning:', b)


if __name__ == '__main__':
    main()
