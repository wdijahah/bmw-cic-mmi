#!/usr/bin/env python3
"""Cut a blob into the pieces the simulator loads: prepare.py (gcc|ti) BLOB_DIR OUT_DIR. Runs in the c6x-gcc container.
gcc: BLOB_DIR from ../build.sh; ti: from scripts/dsp_build.sh (blob.bin + blob.map)."""
import os
import re
import subprocess
import sys

kind, src, out = sys.argv[1:]
os.makedirs(out, exist_ok=True)
syms = {}
if kind == 'gcc':
    for line in subprocess.check_output(['c6x-linux-gnu-nm', src + '/blob.elf'], text=True).splitlines():
        a, t, n = line.split()
        if t in 'tTA' or n.startswith(('blob', 'c64')):
            syms[n] = int(a, 16)
else:
    text = open(src + '/blob.map', encoding='latin-1').read()
    for a, n in re.findall(r'^([0-9a-f]{8})   _(\w+)\s*$', text, re.M):
        syms[n] = int(a, 16)
    # the functions that are not global: from the section list
    for a, n in re.findall(r'^\s+([0-9a-f]{8})\s+[0-9a-f]{8}\s+.*?\((?:\.text|\.c64avc_hot):_(\w+)\)', text, re.M):
        syms.setdefault(n, int(a, 16))
    load, run = syms['c64hot_load'], syms['c64hot_run']
    for n, a in list(syms.items()):
        for k in ('c64hot', 'c64hot2'):
            if 0 <= a - syms[k + '_load'] < syms[k + '_size'] and not n.startswith('c64hot'):
                syms[n] = a - syms[k + '_load'] + syms[k + '_run']
    # the section list gives load addresses for .c64avc_hot; the global list run addresses. Both end up as run addresses.
blob = open(src + '/blob.bin', 'rb').read()
org = syms['blob_header']
pieces = {'main': (org, org, 0x81af1a00 - org),
          'hot2': (syms['c64hot2_load'], syms['c64hot2_run'], syms['c64hot2_size']),
          'hot': (syms['c64hot_load'], syms['c64hot_run'], syms['c64hot_size']),
          'ipc': (0x81b00000, 0x81b00000, syms.get('blob_end', org + len(blob)) - 0x81b00000)}
for name, (load, run, size) in pieces.items():
    with open(f'{out}/{name}.bin', 'wb') as f:
        f.write(blob[load - org:load - org + size])
    with open(f'{out}/{name}.dis', 'w') as f:
        subprocess.check_call(['c6x-linux-gnu-objdump', '-D', '-z', '-EL', '-b', 'binary', '-m', 'tic6x', f'--adjust-vma={run:#x}',
                               f'{out}/{name}.bin'], stdout=f)
with open(out + '/blob.bin', 'wb') as f:
    f.write(blob)
with open(out + '/syms', 'w') as f:
    f.writelines(f'{a:08x} {n}\n' for n, a in sorted(syms.items(), key=lambda x: x[1]))
