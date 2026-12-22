#!/usr/bin/env python3
"""Stage the read-only CIC /dev/fs0 extractor USB stick (copie_scr.sh + optional dspload).

Copies /dev/fs0 (CICVER/fs0.img) and version files from a BMW CIC HIGH to a FAT32 USB stick,
without modifying anything on the CIC. Extract HmiMain and dvd_dm642.bin from CICVER/fs0.img
on a PC with cpl/tools/extract_fs0.py.

Usage:
  python3 cpl/tools/build_fs0_stick.py [--out DIR] [--dspload PATH] [--zip PATH]
"""
import argparse
import shutil
import sys
import zipfile
from pathlib import Path

sys.dont_write_bytecode = True   # importing aa/'s encdec_sh leaves no __pycache__
TOOLS = Path(__file__).resolve().parent
ROOT = TOOLS.parent
REPO = ROOT.parent
AA = REPO / 'aa'
DSP_SRC = ROOT / 'src/dsp'


def stage_fs0_stick(out_dir, dspload=None, zip_path=None):
    out_dir = Path(out_dir)
    usb = out_dir / 'usb'
    if usb.exists():
        shutil.rmtree(usb)
    usb.mkdir(parents=True)

    sys.path.insert(0, str(AA / 'tools'))
    from encdec_sh import transform  # noqa: E402

    plain = (TOOLS / 'fs0_copie_scr.plain.sh').read_text().replace('\r\n', '\n').encode()
    (out_dir / 'copie_scr.plain.sh').write_bytes(plain)
    enc = transform(plain)
    if transform(enc) != plain:
        raise SystemExit('copie_scr.sh encode/decode round-trip mismatch')
    (usb / 'copie_scr.sh').write_bytes(enc)

    has_dspload = False
    if dspload is not None:
        dspload = Path(dspload)
        if not dspload.is_file():
            raise SystemExit(f'dspload not found: {dspload}')
        (usb / 'CICTOOLS').mkdir()
        shutil.copyfile(dspload, usb / 'CICTOOLS/dspload')
        has_dspload = True

    zip_file = Path(zip_path) if zip_path is not None else out_dir / 'cic_cpl-fs0.zip'
    with zipfile.ZipFile(zip_file, 'w', zipfile.ZIP_DEFLATED) as z:
        for f in sorted(usb.rglob('*')):
            if f.is_file():
                z.write(f, f.relative_to(usb).as_posix())
        z.write(ROOT / 'LICENSE', 'LICENSE')
        if has_dspload:
            z.write(DSP_SRC / 'LICENSE.md', 'AAPLUGIN-LICENSE.md')
            z.write(DSP_SRC / 'NOTICE.md', 'AAPLUGIN-NOTICE.md')

    return usb, zip_file, has_dspload


def main(argv=None):
    ap = argparse.ArgumentParser(description='Stage the read-only CIC /dev/fs0 extractor USB stick.')
    ap.add_argument('--out', default=str(ROOT / 'out/fs0'), help='output directory (default: cpl/out/fs0)')
    ap.add_argument('--dspload', help='compiled SH4 dspload binary for reboot-when-done '
                                      '(default: cpl/out/build/dspload if present)')
    ap.add_argument('--zip', dest='zip_path', help='output zip path (default: <out>/cic_cpl-fs0.zip)')
    args = ap.parse_args(argv)

    dspload = Path(args.dspload) if args.dspload else None
    if dspload is None:
        default_helper = ROOT / 'out/build/dspload'
        if default_helper.is_file():
            dspload = default_helper

    usb, zip_file, has_dspload = stage_fs0_stick(args.out, dspload=dspload, zip_path=args.zip_path)
    if has_dspload:
        print(f'fs0 extractor stick: {usb} (with CICTOOLS/dspload from {dspload})')
    else:
        print(f'fs0 extractor stick: {usb} (without CICTOOLS/dspload: uses /mnt/hbdebug/cpl/dspload '
              'if installed, otherwise no automatic reboot)')
    print(f'fs0 extractor zip: {zip_file}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
