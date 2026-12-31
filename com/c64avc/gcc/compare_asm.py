#!/usr/bin/env python3
"""Compare what GNU as makes of src/c64x/*.asm (through ti2gas.py) with asm6x's code, execute packet by packet.

usage: compare_asm.py TI_OBJ_DIR GNU_OBJ_DIR        (*.obj, TI COFF; *.o, ELF); runs in the c6x-gcc container

The machine code is not identical: asm6x pads with parallel NOPs so that no branch target spans two fetch packets, and
the two pick different encodings of the same offset. So both are disassembled by binutils and compared as text, with the
padding dropped, branch targets as packet numbers and offsets in bytes. The operand of a relocated instruction is NOT
compared (the linker fills it in), nor are the constant tables. Needs TI's objects: a developer's check, not a build step.
"""
import collections
import glob
import os
import re
import struct
import subprocess
import sys
import tempfile

SIZE = {'ldndw': 8, 'stndw': 8, 'lddw': 8, 'stdw': 8, 'ldnw': 4, 'stnw': 4, 'ldw': 4, 'stw': 4, 'ldh': 2, 'ldhu': 2,
        'sth': 2, 'ldb': 1, 'ldbu': 1, 'stb': 1}
BRANCH = re.compile(r'\b(b|bdec|bpos|bnop|addkpc) \.S\S+ (0x[0-9a-f]+)')

def coff(path):
    d = open(path, 'rb').read()
    ns, _, symptr, nsym, opt = struct.unpack_from('<HIIIH', d, 2)
    strtab = symptr + 18 * nsym

    def name(raw):
        if raw[:4] == b'\0\0\0\0':
            o = strtab + struct.unpack('<I', raw[4:8])[0]
            return d[o:d.index(b'\0', o)].decode()
        return raw.rstrip(b'\0').decode()
    secs, syms = [], {}
    for i in range(ns):
        o = 22 + opt + 48 * i
        _, _, size, ptr, rel, _, nrel = struct.unpack_from('<7I', d, o + 8)
        secs.append((name(d[o:o + 8]), d[ptr:ptr + size] if ptr else b'', rel, nrel))
    i = 0
    while i < nsym:
        o = symptr + 18 * i
        value, sec = struct.unpack_from('<Ih', d, o + 8)
        syms[i] = (name(d[o:o + 8]), value, sec)
        i += 1 + d[o + 17]
    out = {}
    for n, data, rel, nrel in secs:
        r = {}
        for k in range(nrel):
            va, si, _, t = struct.unpack_from('<IIHH', d, rel + 12 * k)
            r.setdefault(va, []).append((syms.get(si, ('?', 0, 0)), t))
        out[n] = (data, r)
    return out, {k + 1: s[0] for k, s in enumerate(secs)}


def elf(path):
    d = open(path, 'rb').read()
    shoff = struct.unpack_from('<I', d, 32)[0]
    n, sx = struct.unpack_from('<HH', d, 48)
    sh = [struct.unpack_from('<10I', d, shoff + 40 * i) for i in range(n)]
    cs = lambda t, o: d[sh[t][4] + o:d.index(b'\0', sh[t][4] + o)].decode()  # noqa: E731
    names = [cs(sx, s[0]) for s in sh]
    out = {names[i]: (d[s[4]:s[4] + s[5]], {}) for i, s in enumerate(sh) if s[1] == 1}
    for s in sh:
        if s[1] != 4:
            continue
        tab = sh[s[6]]
        for k in range(s[5] // 12):
            off, info, add = struct.unpack_from('<IIi', d, s[4] + 12 * k)
            nm, val, _, _, _, shn = struct.unpack_from('<IIIBBH', d, tab[4] + 16 * (info >> 8))
            sym = cs(tab[6], nm) or (names[shn] if shn < n else '?')
            out[names[s[7]]][1].setdefault(off, []).append((sym, val, names[shn] if shn < n else None, add, info & 255))
    return out


def packets(data, rel):
    """[sorted instruction texts] per execute packet"""
    with tempfile.NamedTemporaryFile(suffix='.bin') as f:
        f.write(data)
        f.flush()
        text = subprocess.check_output(['c6x-linux-gnu-objdump', '-D', '-z', '-EL', '-b', 'binary', '-m', 'tic6x', f.name],
                                       text=True)
    out, index = [], {}
    for line in text.splitlines():
        m = re.match(r'\s*([0-9a-f]+):\t[0-9a-f ]+\t(.*)', line)
        if not m:
            continue
        off, t = int(m[1], 16), m[2].strip()
        if not t.startswith('||') or not out:
            out.append([])
        index[off] = len(out) - 1
        t = t.lstrip('| ').strip()
        if t not in ('nop', 'nop 1'):
            out[-1].append((off, t))

    def norm(off, t):
        m = BRANCH.search(t)
        if off in rel:
            if m:
                return t[:m.start(2)] + 'REL' + t[m.end(2):]
            return re.sub(r'(mvk\w* \.\S+ )[^,]+', r'\1REL', t)
        if m:
            return t[:m.start(2)] + f'packet {index.get(int(m[2], 16))}' + t[m.end(2):]
        op = next((w for w in t.split() if w in SIZE), None)
        if op:
            t = re.sub(r'\[(\d+)\]', lambda k: f'({int(k[1]) * SIZE[op]})', t)
        return t
    res = [sorted(norm(*i) for i in p) for p in out]
    while res and not res[-1]:
        res.pop()
    return res


def main():
    tidir, gdir = sys.argv[1:]
    total = bad = rel = 0
    for src in sorted(glob.glob(os.path.dirname(os.path.abspath(__file__)) + '/../src/c64x/*.asm')):
        stem = os.path.basename(src)[:-4]
        ti, _ = coff(f'{tidir}/{stem}.obj')
        gnu = elf(f'{gdir}/{stem}.o')
        n = diff = 0
        for name, (a, ra) in ti.items():
            if not a or name.startswith(('.debug', '.TI', '.const', '.data', '.bss', '$build')):
                continue
            b, rb = gnu[name.replace(':', '.')]
            x, y = packets(a, ra), packets(b, rb)
            n += len(x)
            rel += len(ra)
            if len(x) != len(y):
                diff += 1
                print(f'{stem} {name}: {len(x)} packets (TI), {len(y)} (GNU)')
            for i, (p, q) in enumerate(zip(x, y)):
                if p != q:
                    diff += 1
                    d = collections.Counter(p), collections.Counter(q)
                    print(f'{stem} {name} packet {i}: TI {list((d[0] - d[1]))} GNU {list((d[1] - d[0]))}')
        print(f'{stem:22s} {n:5d} packets, {diff} differ')
        total, bad = total + n, bad + diff
    print(f'{total} packets, {bad} differ; {rel} relocated operands not compared')
    return 1 if bad or not total else 0


if __name__ == '__main__':
    sys.exit(main())
