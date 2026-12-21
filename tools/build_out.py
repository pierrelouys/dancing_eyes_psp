#!/usr/bin/env python3
"""build_out.py - regenerate ALL decoded data in out/ from rom/danceyes.zip (takes ~1 min). out/ is NOT shipped in zips (size limit).
usage: build_out.py [projdir]"""
import sys,os,zipfile,struct,subprocess
P=sys.argv[1] if len(sys.argv)>1 else '.'
os.chdir(P); sys.path.insert(0,'tools')
import s12rom,rsfdump
os.makedirs('rom/raw',exist_ok=True); os.makedirs('out',exist_ok=True)
zipfile.ZipFile('rom/danceyes.zip').extractall('rom/raw')
open('out/verb.bin','wb').write(s12rom.verb('rom/raw')); open('out/vera.bin','wb').write(s12rom.vera('rom/raw')); open('out/data.bin','wb').write(s12rom.data_rom('rom/raw'))
subprocess.run([sys.executable,'tools/dataextract.py','out/data.bin','out/data'],check=True,stdout=subprocess.DEVNULL)
subprocess.run([sys.executable,'tools/rsfdump.py','out/verb.bin','out/prog_rsf'],check=True)
verb=open('out/verb.bin','rb').read()
for n in range(16): open(f'out/arc{n:02d}.bin','wb').write(rsfdump.load_archive(verb,n))
print('done')
