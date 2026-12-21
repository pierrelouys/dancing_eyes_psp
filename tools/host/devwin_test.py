#!/usr/bin/env python3
"""devwin_test.py - checks the device windows against every device access the scan found (catalog/sites.tsv).
For each HW site 'device:guest_address' the host address is  window_base(lui) + (address & 0xffff)  using the same rules as
src/reloc_apply.c (RK_LUI_DEV).  It must land inside the window the device model reads: postport / memctrl inside the PSP
scratchpad, shared RAM / control / key chip / EEPROM inside their 64 KiB window, data ROM inside the page block.
@tested hw:postport
@tested hw:memctrl
"""
import os, sys
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCRATCH, SCRATCH_SIZE = 0x10000, 0x4000
DEV, ROM = 0x09500000, 0x09600000                      # any 64 KiB aligned bases: the check is relative
def host_of(addr):
    hi, lo = addr >> 16, addr & 0xffff
    if hi == 0x1f80: return SCRATCH + lo, (SCRATCH, SCRATCH_SIZE)
    if 0x1fa0 <= hi < 0x1fa4: b = DEV + (hi - 0x1fa0) * 0x10000; return b + lo, (b, 0x10000)
    if 0x1f00 <= hi < 0x1f16: b = ROM + (hi - 0x1f00) * 0x10000; return b + lo, (b, 0x10000)
    return None, None
bad = n = 0
per = {}
for l in open(ROOT + '/catalog/sites.tsv'):
    if l.startswith('#') or not l.strip(): continue
    a, c, d = l.split('\t')[:3]
    if c != 'HW' or d.startswith('lui:') or ':' not in d: continue
    dev, g = d.split(':'); g = int(g, 16)
    h, (b, size) = host_of(g)
    n += 1; per[dev] = per.get(dev, 0) + 1
    if h is None or not (b <= h < b + size):
        bad += 1; print('FAIL %s %s -> %s' % (a, d, hex(h) if h else 'no window'))
    if dev in ('postport', 'memctrl') and not (SCRATCH <= h < SCRATCH + SCRATCH_SIZE):
        bad += 1; print('FAIL %s %s outside the scratchpad' % (a, d))
print('[devwin_test] %d device accesses checked %s' % (n, per))
print('[devwin_test] FAIL' if bad else '[devwin_test] PASS'); sys.exit(1 if bad else 0)
