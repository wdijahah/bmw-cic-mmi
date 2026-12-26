#!/usr/bin/env python3
"""Pad GNU as source so that branch targets do not straddle two fetch packets. usage: align.py [-b] IN.s OUT.s

A taken branch to an execute packet that spans two fetch packets (32 bytes) costs a cycle, every time round a loop. asm6x
pads for that, GNU as does not. Where a target would straddle, single-cycle NOPs are added IN PARALLEL to packets before
it, which takes room and no time. -b: only the targets of backward branches (loops). Every section with code is aligned
to 32 bytes, which this relies on. Only labels that a branch in the file names are looked at.
"""
import re
import sys

args = sys.argv[1:]
back = '-b' in args
src, dst = [a for a in args if a != '-b']
lines = open(src, encoding='utf-8').read().split('\n')
LABEL = re.compile(r'\s*([A-Za-z_.$][\w.$]*):')
DATA = re.compile(r'\s*\.(word|long|int|short|half|byte|ascii|asciz|string|space|skip|zero|hword|2byte|4byte|quad|fill)\b')
BRANCH = re.compile(r'\b(?:b|bnop|bdec|bpos|call|callp)\s+\.s[12]\s*(?:\(\s*)?([A-Za-z_.$][\w.$]*)', re.I)


def strip(line):
    return re.sub(r';.*', '', line)


# sections as lists of packets: [first line, last line, size, labels, may be padded]
secs, cur, labels, names = {}, None, [], {}
sec = '.text'
for n, raw in enumerate(lines):
    s = strip(raw)
    m = LABEL.match(s)
    while m:
        labels.append(m[1])
        s = s[m.end():]
        m = LABEL.match(s)
    t = s.strip()
    if not t or t[0] in '#*':
        continue
    if t[0] == '.':
        m = re.match(r'\.section\s+([^,\s]+)', t)
        if m or re.match(r'\.(text|data|bss)\b', t):
            sec = m[1] if m else t.split()[0]
            labels = []
        elif t.startswith(('.align', '.balign', '.p2align')) or DATA.match(t):
            secs.setdefault(sec, []).append(('stop', n, labels, t))
            labels = []
        continue
    p = secs.setdefault(sec, [])
    if t.startswith('||'):
        assert p and p[-1][0] == 'pack', (src, n + 1)
        p[-1][2] += 1
        p[-1][1].append(n)
        p[-1][4] += ' ' + t
    else:
        p.append(['pack', [n], 1, labels, t])
        labels = []

uses = {}
k = 0
for p in secs.values():
    for q in p:
        k += 1
        if q[0] == 'pack':
            for name in BRANCH.findall(q[4]):
                uses.setdefault(name, []).append(k)
k = 0
add = {}
left = 0
for name, p in secs.items():
    at = 0          # words from a 32-byte boundary; None: not known
    first = 0       # the packets since then
    size = []
    for i, q in enumerate(p):
        k += 1
        if q[0] == 'stop':
            # data or alignment: the place is not known after it, but ".align 2" at the start of a section moves nothing
            if re.match(r'\.balign\s+32$', q[3]):
                at = 0
            elif any(r[0] == 'pack' for r in p[:i]) or DATA.match(q[3]):
                at = None
            size.append(0)
            first = i + 1
            continue
        size.append(q[2])
        if at is None:
            continue
        hit = [u for l in q[3] for u in uses.get(l, ())]
        if hit and (not back or max(hit) >= k) and at % 8 + q[2] > 8:
            need = 8 - at % 8
            # nearest packets first; not one with a NOP
            new, a = {}, need
            for j in range(i - 1, first - 1, -1):
                r = p[j]
                if a == 0:
                    break
                if any(l in uses for l in r[3]):
                    # padding this packet or one before it moves nothing after it but itself: it has to keep its place
                    pos = (at - sum(size[j:i])) % 8
                    c = min(a, 8 - size[j], 8 - pos - size[j])
                    if c > 0 and not re.search(r'\bnop\b', r[4], re.I):
                        new[j] = c
                        a -= c
                    break
                if re.search(r'\bnop\b', r[4], re.I):
                    continue
                c = min(a, 8 - size[j])
                if c > 0:
                    new[j] = c
                    a -= c
            if a == 0:
                for j, c in new.items():
                    size[j] += c
                    add[p[j][1][-1]] = add.get(p[j][1][-1], 0) + c
                at += need
            else:
                left += 1
        at += size[i]
out = []
for n, raw in enumerate(lines):
    out.append(raw)
    out.extend(['        || nop'] * add.get(n, 0))
code = [s for s, p in secs.items() if any(q[0] == 'pack' for q in p)]
text = '\n'.join(out)
for s in code:
    text += f'\n        .section {s}\n        .balign 32\n' if s != '.text' else '\n        .text\n        .balign 32\n'
open(dst, 'w', encoding='utf-8').write(text)
print(f'{src.split("/")[-1]}: {sum(add.values())} NOPs, {left} targets left', file=sys.stderr)
