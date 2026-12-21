#!/usr/bin/env python3
"""gtecov.py - GTE-only native-port coverage.  Replaces the old coverage.py.

Question answered: which game routines still contain GTE (cop2 / lwc2 / swc2) instructions and therefore still
depend on the per-instruction GTE shim, and in which order should they be reimplemented as native engine code.

  python3 tools/gtecov.py todo        priority list of routines still to convert (and the count)
  python3 tools/gtecov.py summary     counts only
  python3 tools/gtecov.py explain A   one routine: GTE instruction mix, callers, callees
  python3 tools/gtecov.py report      write catalog/GTE_PLAN.md and catalog/gte_routines.tsv

Input : disasm/jp/game_80008000.asm (never modified), catalog/gte_hot.cfg (profile roots), catalog/milestones.cfg, src/*.{c,h,S}.
Done  : a routine is native when a source file under src/ carries the tag   @native gte:<ADDR>   (ADDR = 8 hex digits of the
        guest routine it replaces).  Nothing else counts.  There is no half credit.
Order : 1 hot (reachable from a profiled hot root, gte_hot.cfg)   2 milestone M1..M6 (first milestone that reaches it)
        3 reached only through a data-word function pointer (data-ptr)   4 unrooted: has callers but no known root reaches it (kept in the list, last)   5 dead: no caller at all and nothing takes its address (never listed as work).   Inside a tier: more GTE instructions first, then more static callers.
"""
import os, re, sys, glob, collections

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ASM = os.path.join(ROOT, 'disasm/jp/game_80008000.asm')
CODE_LO, CODE_HI = 0x80008000, 0x8007e090          # code ends here; strings / data follow (see src/kernel_traps.c)
LINE = re.compile(r'^([0-9a-f]{8}): ([0-9a-f]{8})  (\S+)')

COP2_CMD = {0x01: 'RTPS', 0x06: 'NCLIP', 0x0C: 'OP', 0x10: 'DPCS', 0x11: 'INTPL', 0x12: 'MVMVA', 0x13: 'NCDS', 0x14: 'CDP',
            0x16: 'NCDT', 0x1B: 'NCCS', 0x1C: 'CC', 0x1E: 'NCS', 0x20: 'NCT', 0x28: 'SQR', 0x29: 'DCPL', 0x2A: 'DPCT',
            0x2D: 'AVSZ3', 0x2E: 'AVSZ4', 0x30: 'RTPT', 0x3D: 'GPF', 0x3E: 'GPL', 0x3F: 'NCCT'}
COP2_MOVE = {0: 'mfc2', 2: 'cfc2', 4: 'mtc2', 6: 'ctc2'}


def load():
    ins = {}                                         # addr -> raw word (decoded instructions only, .word data excluded)
    for l in open(ASM, errors='replace'):
        m = LINE.match(l)
        if not m: continue
        a = int(m.group(1), 16)
        if CODE_LO <= a < CODE_HI and m.group(3) != '.word': ins[a] = int(m.group(2), 16)
    return ins


def sext(v): return v - 0x10000 if v & 0x8000 else v


def discover(ins):
    """routine starts: jal targets, lui+addiu/ori code addresses (callbacks, task entries), code after `jr ra`"""
    jal, taken, btarget, aftret = set(), set(), set(), set()
    regs = {}                                        # reg -> (value, age)
    addrs = sorted(ins)
    for i, a in enumerate(addrs):
        w = ins[a]; op = w >> 26
        regs = {r: (v, g + 1) for r, (v, g) in regs.items() if g < 8}
        if op == 3: jal.add(((a & 0xf0000000) | ((w & 0x3ffffff) << 2)))
        elif op == 2: btarget.add(((a & 0xf0000000) | ((w & 0x3ffffff) << 2)))
        elif op in (4, 5, 6, 7) or (op == 1): btarget.add(a + 4 + (sext(w & 0xffff) << 2))
        elif op == 0x0f: regs[(w >> 16) & 31] = ((w & 0xffff) << 16, 0)
        elif op in (0x09, 0x0d):
            rs, rt = (w >> 21) & 31, (w >> 16) & 31
            if rs in regs:
                v = regs[rs][0]; v = (v + sext(w & 0xffff)) if op == 9 else (v | (w & 0xffff))
                v &= 0xffffffff
                if CODE_LO <= v < CODE_HI and v % 4 == 0: taken.add(v)
                regs[rt] = (v, 0)
        if w == 0x03e00008 and i + 2 < len(addrs): aftret.add(a + 8)      # jr ra ; delay slot ; next routine
    starts = {t for t in jal | taken if t in ins}
    starts |= {t for t in aftret if t in ins and t not in btarget and ins[t] != 0}
    starts.add(CODE_LO + 0x38)                       # boot entry
    return sorted(s for s in starts if s in ins), jal, taken


def build():
    ins = load()
    starts, jal, taken = discover(ins)
    addrs = sorted(ins)
    R = {}
    for k, s in enumerate(starts):
        e = starts[k + 1] if k + 1 < len(starts) else CODE_HI
        R[s] = dict(start=s, end=e, insn=0, gte=collections.Counter(), calls=set(), taken=set(), callers=set())
    import bisect
    for a in addrs:
        k = bisect.bisect_right(starts, a) - 1
        if k < 0: continue
        r = R[starts[k]]
        if a >= r['end']: continue
        w = ins[a]; op = w >> 26
        r['insn'] += 1
        if op == 0x12:
            if w & (1 << 25): r['gte'][COP2_CMD.get(w & 0x3f, 'cmd%02x' % (w & 0x3f))] += 1
            else: r['gte'][COP2_MOVE.get((w >> 21) & 31, 'cop2?')] += 1
        elif op == 0x32: r['gte']['lwc2'] += 1
        elif op == 0x3a: r['gte']['swc2'] += 1
        elif op == 3:
            t = ((a & 0xf0000000) | ((w & 0x3ffffff) << 2))
            if t in R: r['calls'].add(t); R[t]['callers'].add(r['start'])
    # address-taken edges (lui + addiu/ori inside the routine)
    regs = {}
    for a in addrs:
        k = bisect.bisect_right(starts, a) - 1
        if k < 0: continue
        r = R[starts[k]]; w = ins[a]; op = w >> 26
        regs = {x: (v, g + 1) for x, (v, g) in regs.items() if g < 8}
        if op == 0x0f: regs[(w >> 16) & 31] = ((w & 0xffff) << 16, 0)
        elif op in (0x09, 0x0d):
            rs, rt = (w >> 21) & 31, (w >> 16) & 31
            if rs in regs:
                v = regs[rs][0]; v = ((v + sext(w & 0xffff)) if op == 9 else (v | (w & 0xffff))) & 0xffffffff
                if v in R and v != r['start']: r['taken'].add(v); R[v]['callers'].add(r['start'])
                regs[rt] = (v, 0)
    return R


def reach(R, roots):
    seen, todo = {}, list(roots)
    while todo:
        a = todo.pop()
        if a in seen or a not in R: continue
        seen[a] = True
        todo += list(R[a]['calls']) + list(R[a]['taken'])
    return set(seen)


def read_roots(path, hexcol=1):
    out = []
    if os.path.exists(path):
        for l in open(path):
            l = l.split('#')[0].split()
            if len(l) > hexcol - 0:
                out.append((l[0], [int(x, 16) for x in l[1:]]))
    return out


def native_tags():
    done = {}
    for f in glob.glob(os.path.join(ROOT, 'src', '**', '*'), recursive=True):
        if not f.endswith(('.c', '.h', '.S')): continue
        for n, l in enumerate(open(f, errors='replace'), 1):
            for m in re.finditer(r'@native\s+gte:([0-9a-fA-F]{8})', l): done[int(m.group(1), 16)] = '%s:%d' % (os.path.relpath(f, ROOT), n)
    return done


def analyse():
    R = build()
    hot = reach(R, [a for _, v in read_roots(os.path.join(ROOT, 'catalog/gte_hot.cfg')) for a in v])
    tiers = {}
    for name, roots in read_roots(os.path.join(ROOT, 'catalog/milestones.cfg')):
        tiers[name] = reach(R, roots)
    names = sorted(tiers)
    # routines whose address sits in a data word (function-pointer tables, callbacks): roots the call graph cannot see
    dptr = set()
    for l in open(ASM, errors='replace'):
        m = LINE.match(l)
        if m and int(m.group(2), 16) in R and int(m.group(2), 16) % 4 == 0: dptr.add(int(m.group(2), 16))
    dreach = reach(R, dptr)
    # dead = nothing calls it and nothing takes its address (a routine with only dead callers stays listed as unrooted: its caller may be reached by a path this tool cannot see)
    taken_any = set(dptr)
    for r in R.values(): taken_any |= r['taken']
    orphan = {a for a in R if a not in taken_any and not R[a]['callers'] and a != CODE_LO + 0x38 and a not in set(x for v in tiers.values() for x in v) and a not in hot}
    done = native_tags()
    rows = []
    for a, r in R.items():
        n = sum(r['gte'].values())
        if not n: continue
        if a in hot: tier, rank = 'HOT', 0
        else:
            m = next((x for x in names if a in tiers[x]), None)
            if m: tier, rank = m, 1 + names.index(m)
            elif a in dreach: tier, rank = 'data-ptr', 50
            elif a in orphan: tier, rank = 'dead', 99
            else: tier, rank = 'unrooted', 90
        rows.append(dict(addr=a, tier=tier, rank=rank, insn=r['insn'], n=n, mix=r['gte'], callers=len(r['callers']), done=a in done, where=done.get(a, '')))
    rows.sort(key=lambda x: (x['rank'], -x['n'], -x['callers'], x['addr']))
    return R, rows, hot


def mix(c): return ' '.join('%s:%d' % kv for kv in sorted(c.items(), key=lambda kv: -kv[1]))


def cmd_todo(rows, hot):
    todo = [r for r in rows if not r['done'] and r['tier'] != 'dead']
    print('GTE routines still to convert to native: %d (dead library code not counted)' % len(todo))
    print('%-3s %-8s %-10s %5s %5s %4s  %s' % ('#', 'routine', 'tier', 'gte', 'insn', 'from', 'gte mix'))
    for i, r in enumerate(todo, 1):
        print('%-3d %08x %-10s %5d %5d %4d  %s' % (i, r['addr'], r['tier'], r['n'], r['insn'], r['callers'], mix(r['mix'])))


def cmd_summary(R, rows, hot):
    tot = collections.Counter()
    for r in R.values(): tot.update(r['gte'])
    live = [r for r in rows if r['tier'] != 'dead']
    todo = [r for r in live if not r['done']]
    dead = [r for r in rows if r['tier'] == 'dead']
    cmds = sum(v for k, v in tot.items() if k not in ('mfc2', 'cfc2', 'mtc2', 'ctc2', 'lwc2', 'swc2'))
    print('routines found %d, containing GTE %d (dead, never called: %d, %d GTE insn), live %d, native %d, TO CONVERT %d' % (len(R), len(rows), len(dead), sum(r['n'] for r in dead), len(live), len(live) - len(todo), len(todo)))
    lt = collections.Counter()
    for r in live: lt.update(r['mix'])
    print('live GTE instructions %d: commands %d, register moves %d, memory %d' % (sum(lt.values()), sum(v for k, v in lt.items() if k not in ('mfc2','cfc2','mtc2','ctc2','lwc2','swc2')), sum(lt[k] for k in ('mfc2','cfc2','mtc2','ctc2')), lt['lwc2'] + lt['swc2']))
    print('GTE instructions %d: commands %d, register moves %d, memory %d' % (sum(tot.values()), cmds,
          sum(tot[k] for k in ('mfc2', 'cfc2', 'mtc2', 'ctc2')), tot['lwc2'] + tot['swc2']))
    by = collections.Counter(r['tier'] for r in todo)
    for t in sorted(by, key=lambda t: next(r['rank'] for r in todo if r['tier'] == t)): print('  %-10s %4d routines  %5d GTE instructions' % (t, by[t], sum(r['n'] for r in todo if r['tier'] == t)))


def cmd_explain(R, a):
    r = R.get(a)
    if not r: print('no routine starts at %08x' % a); return
    print('%08x-%08x  %d insn  GTE %s' % (r['start'], r['end'], r['insn'], mix(r['gte']) or 'none'))
    print('callers : ' + ' '.join('%08x' % x for x in sorted(r['callers'])))
    print('calls   : ' + ' '.join('%08x' % x for x in sorted(r['calls'])))
    print('taken   : ' + ' '.join('%08x' % x for x in sorted(r['taken'])))


def cmd_report(R, rows, hot):
    todo = [r for r in rows if not r['done'] and r['tier'] != 'dead']
    with open(os.path.join(ROOT, 'catalog/gte_routines.tsv'), 'w') as f:
        f.write('# addr\ttier\tgte\tinsn\tcallers\tnative\tmix   (generated by tools/gtecov.py)\n')
        for r in rows: f.write('%08x\t%s\t%d\t%d\t%d\t%s\t%s\n' % (r['addr'], r['tier'], r['n'], r['insn'], r['callers'], r['where'] or '-', mix(r['mix'])))
    with open(os.path.join(ROOT, 'catalog/GTE_PLAN.md'), 'w') as f:
        f.write('# GTE port plan - generated by `python3 tools/gtecov.py report`; do not edit\n\n')
        f.write('**TO CONVERT: %d routines** (of %d containing GTE; native %d). Done = a `@native gte:<ADDR>` tag in src/.\n\n' % (len(todo), len(rows), len(rows) - len(todo)))
        f.write('| # | routine | tier | GTE | insn | callers | mix |\n|---|---|---|---|---|---|---|\n')
        for i, r in enumerate(todo, 1): f.write('| %d | %08x | %s | %d | %d | %d | %s |\n' % (i, r['addr'], r['tier'], r['n'], r['insn'], r['callers'], mix(r['mix'])))
    print('wrote catalog/GTE_PLAN.md and catalog/gte_routines.tsv: %d to convert' % len(todo))


if __name__ == '__main__':
    c = sys.argv[1] if len(sys.argv) > 1 else 'todo'
    R, rows, hot = analyse()
    if c == 'todo': cmd_todo(rows, hot)
    elif c == 'summary': cmd_summary(R, rows, hot)
    elif c == 'explain': cmd_explain(R, int(sys.argv[2], 16))
    elif c == 'report': cmd_report(R, rows, hot)
    else: sys.exit(__doc__)
