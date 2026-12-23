#!/usr/bin/env python3
"""Host tool: turn a PRX into a C array (embedded_kcall) for the Media Engine core library. Usage: embed_prx.py in.prx out.c"""
import sys
d = open(sys.argv[1], 'rb').read()
with open(sys.argv[2], 'w', newline='\n') as f:
    f.write('unsigned char embedded_kcall[] = {' + ','.join('0x%02x' % b for b in d) + '};\n')
    f.write('unsigned int embedded_kcall_len = %d;\n' % len(d))
