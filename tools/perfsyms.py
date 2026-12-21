#!/usr/bin/env python3
"""perfsyms.py - name the functions behind the [PERF-GUEST] hot sites in de_log.txt.
usage: python3 tools/perfsyms.py de_log.txt [top]
Each [PERF-GUEST] entry is `guest_addr=ms_per_frame(xcalls)`: guest time spent before that trap / hook call.  Entries are summed per
containing routine (catalog/routines.tsv starts; names from catalog/symbols.tsv `addr<TAB>name` if present) over the whole log."""
import re, sys, bisect, os
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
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
for l in open(sys.argv[1], errors='replace'):
    if '[PERF-GUEST]' not in l: continue
    lines += 1
    for a, ms, n in re.findall(r'([0-9a-f]{8})=([0-9.]+)\(x(\d+)\)', l):
        a = int(a, 16)
        i = bisect.bisect_right(starts, a) - 1
        f = starts[i] if i >= 0 else a
        e = agg.setdefault(f, [0.0, 0, {}])
        e[0] += float(ms); e[1] += int(n); e[2][a] = e[2].get(a, 0) + float(ms)
top = int(sys.argv[2]) if len(sys.argv) > 2 else 20
tot = sum(e[0] for e in agg.values()) or 1
print(f'{lines} report lines; ms are summed over reports (relative weight matters)')
for f, e in sorted(agg.items(), key=lambda kv: -kv[1][0])[:top]:
    hot = max(e[2].items(), key=lambda kv: kv[1])[0]
    print(f'{f:08x} {names.get(f, ""):24s} {100*e[0]/tot:5.1f}%  calls/frame~{e[1]//max(lines,1):5d}  hottest site {hot:08x}')
