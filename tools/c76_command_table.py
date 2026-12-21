#!/usr/bin/env python3
"""c76_command_table.py - dump the sound CPU's command -> script table.
BIOS routine d6d0 (new command, vector $0106): cmd = mailbox word & 0x7ff; entry = 3 bytes at data bank 0x21, address
(word at 0x210000) + 3*cmd, i.e. dc1sprog.6d offset 0x10000 + base + 3*cmd: {lo16, bank8}; script = bank:lo16 with 0x20|n = sprog offset n<<16|lo16.
usage: c76_command_table.py dc1sprog.6d [count]"""
import struct, sys
prog = open(sys.argv[1], 'rb').read()
count = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x200
base = struct.unpack_from('<H', prog, 0x10000)[0]
for cmd in range(count):
    o = 0x10000 + base + 3 * cmd
    lo, bank = struct.unpack_from('<H', prog, o)[0], prog[o + 2]
    off = ((bank & 3) << 16) | lo
    print('%03x\t%02x:%04x\tsprog+%05x\t%s' % (cmd, bank, lo, off, prog[off:off + 12].hex(' ') if 0x20 <= bank <= 0x23 else '-'))
