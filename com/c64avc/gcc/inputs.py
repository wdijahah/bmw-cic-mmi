#!/usr/bin/env python3
"""The stamp of a blob of build.sh: a SHA-256 over what it was made from. build.sh writes it as its last step, build.py
compares it (DSP_PREBUILT=1), so that a blob older than the sources, or one built with other options, stays off the stick.

usage: inputs.py BLOB_DIR        print the stamp's text; the environment has build.sh's IMAGE, EXTRA_CFLAGS and C_LOOPS
"""
import hashlib
import os
import sys
from pathlib import Path

DSP = Path(__file__).resolve().parent.parent         # com/c64avc
NAME = 'blob.gcc.sha256'                             # not blob.sha256, build.py's stamp of a blob of TI's build
NOT_BUILD = ('sim', 'README.md', 'compare_asm.py')   # of gcc/: the tests and the text


def sha256(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def text(blob_dir, image, extra_cflags='', c_loops=''):
    """The stamp for the blob and map in blob_dir and today's sources. Contents only: dates and paths do not count."""
    lines = [f'IMAGE={image}', f'EXTRA_CFLAGS={extra_cflags}', f'C_LOOPS={c_loops}']
    for sub in ('src', 'shim', 'scripts', 'gcc'):
        for f in sorted((DSP / sub).rglob('*'), key=lambda f: f.as_posix()):
            rel = f.relative_to(DSP)
            if f.is_file() and '__pycache__' not in rel.parts and not (sub == 'gcc' and rel.parts[1] in NOT_BUILD):
                lines.append(f'{rel.as_posix()} {sha256(f)}')
    inputs = hashlib.sha256('\n'.join(lines).encode()).hexdigest()
    d = Path(blob_dir)
    return f'inputs {inputs}\nblob.bin {sha256(d / "blob.bin")}\nblob.map {sha256(d / "blob.map")}\n'


if __name__ == '__main__':
    e = os.environ.get
    sys.stdout.write(text(sys.argv[1], e('IMAGE', '2356132'), e('EXTRA_CFLAGS', ''), e('C_LOOPS', '')))
