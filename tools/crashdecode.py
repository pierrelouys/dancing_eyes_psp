#!/usr/bin/env python3
"""crashdecode.py - annotate a de_log.txt with the original disassembly.
usage: crashdecode.py de_log.txt [context_lines=6]
Finds every guest code address (8000xxxx..8007xxxx) in the exception / fatal / stall reports, names the routine it sits in
(catalog/routines.tsv) and prints the disassembly around it (disasm/jp/game_80008000.asm), so one log is enough to see WHERE and WHY."""
import re, sys, os, bisect
root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
log = open(sys.argv[1], errors='replace').read().splitlines()
ctx = int(sys.argv[2]) if len(sys.argv) > 2 else 6
asm = {}; order = []
for l in open(os.path.join(root, 'disasm/jp/game_80008000.asm'), errors='replace'):
    m = re.match(r'([0-9a-f]{8}): ([0-9a-f]{8})  (.*)', l)
    if m: a = int(m.group(1), 16); asm[a] = (m.group(2), m.group(3).rstrip()); order.append(a)
routines = sorted(int(l.split('\t')[0], 16) for l in open(os.path.join(root, 'catalog/routines.tsv')) if re.match(r'[0-9a-f]{8}\t', l))
start = [i for i, l in enumerate(log) if re.search(r'CPU EXCEPTION|FATAL STOP|STALL|UNIMPLEMENTED|no device', l)]
if not start: print('no exception/fatal/stall report in this log; showing the last 30 lines:'); print('\n'.join(log[-30:])); sys.exit(0)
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
