#!/usr/bin/env python3
"""delog.py - read a de_log.txt against the disassembly and catalog/routines.tsv.
usage: delog.py crash de_log.txt [context_lines=6]   annotate the exception / fatal / stall report with disassembly
       delog.py perf  de_log.txt [top=20]            sum the [PERF-GUEST] hot sites per routine
perf entries are `guest_addr=ms_per_frame(xcalls)`; names come from catalog/symbols.tsv (`addr<TAB>name`) if present."""
import bisect, os, re, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def crash(path, ctx=6):
    log = open(path, errors='replace').read().splitlines()
    asm = {}; order = []
    for l in open(os.path.join(root, 'disasm/jp/game_80008000.asm'), errors='replace'):
        m = re.match(r'([0-9a-f]{8}): ([0-9a-f]{8})  (.*)', l)
        if m: a = int(m.group(1), 16); asm[a] = (m.group(2), m.group(3).rstrip()); order.append(a)
    routines = sorted(int(l.split('\t')[0], 16) for l in open(os.path.join(root, 'catalog/routines.tsv')) if re.match(r'[0-9a-f]{8}\t', l))
    start = [i for i, l in enumerate(log) if re.search(r'CPU EXCEPTION|FATAL STOP|STALL|UNIMPLEMENTED|no device', l)]
    if not start: print('no exception/fatal/stall report in this log; showing the last 30 lines:'); print('\n'.join(log[-30:])); return
    first = start[0]
    print('\n'.join(log[first:first + 14])); print('...')
    addrs = []
    for l in log[first:]:
        if 'ring #' in l and not re.search(r'pc=|ra=', l): continue
        for m in re.finditer(r'\b(8[0-7][0-9a-f]{6})\b', l):
            a = int(m.group(1), 16)
            if 0x80008000 <= a < 0x80080000 and a not in addrs: addrs.append(a)
    for a in addrs[:12]:
        i = bisect.bisect_right(routines, a) - 1
        r = routines[i] if i >= 0 else None
        print('\n== guest %08x  in routine %s (+0x%x)' % (a, '%08x' % r if r else '?', a - r if r else 0))
        if a not in asm: print('   (not in the disassembly)'); continue
        k = order.index(a)
        for b in order[max(0, k - ctx):k + ctx + 1]:
            print('  %s %08x: %s  %s' % ('>>' if b == a else '  ', b, asm[b][0], asm[b][1]))

def perf(path, top=20):
    starts = []
    for l in open(os.path.join(root, 'catalog/routines.tsv')):
        if l[0] != '#' and l.strip():
            starts.append(int(l.split('\t')[0], 16))
    starts.sort()
    names = {}
    sp = os.path.join(root, 'catalog/symbols.tsv')
    if os.path.exists(sp):
        for l in open(sp):
            p = l.rstrip('\n').split('\t')
            if len(p) >= 2 and l[0] != '#': names[int(p[0], 16)] = p[1]
    agg, lines = {}, 0
    for l in open(path, errors='replace'):
        if '[PERF-GUEST]' not in l: continue
        lines += 1
        for a, ms, n in re.findall(r'([0-9a-f]{8})=([0-9.]+)\(x(\d+)\)', l):
            a = int(a, 16)
            i = bisect.bisect_right(starts, a) - 1
            f = starts[i] if i >= 0 else a
            e = agg.setdefault(f, [0.0, 0, {}])
            e[0] += float(ms); e[1] += int(n); e[2][a] = e[2].get(a, 0) + float(ms)
    tot = sum(e[0] for e in agg.values()) or 1
    print(f'{lines} report lines; ms are summed over reports (relative weight matters)')
    for f, e in sorted(agg.items(), key=lambda kv: -kv[1][0])[:top]:
        hot = max(e[2].items(), key=lambda kv: kv[1])[0]
        print(f'{f:08x} {names.get(f, ""):24s} {100*e[0]/tot:5.1f}%  calls/frame~{e[1]//max(lines,1):5d}  hottest site {hot:08x}')

if __name__ == '__main__':
    a = sys.argv[1:]
    cmd = {'crash': crash, 'perf': perf}.get(a[0] if a else '')
    if not cmd or len(a) < 2: sys.exit(__doc__)
    cmd(a[1], *map(int, a[2:3]))
