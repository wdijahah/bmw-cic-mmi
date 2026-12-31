#!/usr/bin/env python3
"""Host test of the picture modes (cpl/src/common/cpl_picture.h): the DSP's widening against its definition, tvofree's pace,
the plan by DSP image and by picture.txt, and the video route with the stretch, its fallbacks and the default mode (test_picture_modes.c).

Usage:  python3 cpl/tools/test_picture_modes.py            (needs a C compiler: CC, else cc)
        python3 cpl/tools/test_picture_modes.py render W H IN OUT
            IN: a packed Cb Y Cr Y 4:2:2 picture of 1280x480, 800x320 or 720x240; OUT: 1280x480, as the screen shows it
"""
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERE = ROOT / 'tools'

CASES = [('hup',), ('vwait',), ('plan',), ('choice',), ('default',), ('stretch', '1'), ('stretch', '2'),
         *((('small', m, why)) for m in '12' for why in '01234'), ('mirror',), ('handler',)]


def main():
    with tempfile.TemporaryDirectory() as d:
        exe = Path(d) / 'test'
        subprocess.run([os.environ.get('CC', 'cc'), '-O1', '-g', '-w', '-D_GNU_SOURCE', '-I' + str(ROOT / 'src'),
                        '-I' + str(ROOT / 'src/cic'), '-I' + str(ROOT / 'src/common'), '-I' + str(ROOT.parent / 'com/c64avc'),
                        str(HERE / 'test_picture_modes.c'), '-o', str(exe), '-lpthread', '-lm', '-ldl'], check=True)
        if sys.argv[1:2] == ['render']:
            args = sys.argv[2:4] + [os.path.abspath(p) for p in sys.argv[4:]]
            raise SystemExit(subprocess.run([exe, 'render', *args], cwd=d).returncode)

        def run(where, *case):             # each group of cases in a directory of its own: the CIC's disk and RAM
            where.mkdir(exist_ok=True)
            r = subprocess.run([exe, *case], cwd=where, capture_output=True, text=True)
            print(('ok    ' if r.returncode == 0 else 'FAILED') + ' ' + ' '.join(case), r.stdout.strip(), flush=True)
            return r.returncode == 0

        def hang():                        # in this order, with restarts of the CIC: its RAM is gone, its disk is not
            where, good = Path(d) / 'hang', []
            for case in (('hang',), ('after_hang', '1'), ('after_hang', '2')):
                (where / 'quad.state').unlink(missing_ok=True)
                good.append(run(where, *case))
            return all(good)

        with ThreadPoolExecutor(8) as pool:
            jobs = [pool.submit(hang)] + [pool.submit(run, Path(d) / '-'.join(c), *c) for c in CASES + [('hang_early',)]]
            good = [j.result() for j in jobs]
    raise SystemExit(0 if all(good) else 1)


if __name__ == '__main__':
    main()
