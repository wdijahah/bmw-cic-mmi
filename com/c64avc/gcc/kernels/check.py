#!/usr/bin/env python3
"""Check a GNU assembly file against the C64x's resource rules that neither GNU as nor ../sim reports (SPRU732, "Constraints").

usage: check.py FILE.s...       independent of sched.cpp: it reads only the finished text

Per execute packet: one instruction per unit; one register over each cross path; one load or store per data path T1 / T2; a
non-aligned access is the only memory access; a register is read at most 4 times. Across packets, along the text and twice
round each loop that branches back: two writes to one register in one cycle, two results of one .M unit in one cycle, and
a branch through a register whose load is still under way.
"""
import collections
import re
import sys

LAT = {**dict.fromkeys('mpy mpyu mpysu mpyus mpyh mpyhu mpyhl mpylh mpyhlu mpylhu smpy rotl bitr deal shfl xpnd2 xpnd4 avgu4 avg2 mvd'.split(), 2),
       **dict.fromkeys('mpyu4 mpysu4 mpyus4 mpy2 dotp2 dotpn2 dotpu4 dotpsu4 dotpus4 mpyhir mpylir mpyhi mpyli'.split(), 4),
       **dict.fromkeys('ldb ldbu ldh ldhu ldw ldnw lddw ldndw'.split(), 5)}
LINE = re.compile(r'^\s*(?P<par>\|\|)?\s*(?:\[(?P<c>!?\w+)\])?\s*(?P<op>[a-z]\w*)\s*(?:\.(?P<u>[lsdm][12])(?P<x>x)?(?P<t>t[12])?)?\s*(?P<a>.*)$')
REG = re.compile(r'\b([ab]\d+)\b')


def parse(path):
    packets, labels = [], {}
    for n, line in enumerate(open(path, encoding='latin-1'), 1):
        line = line.split(';')[0].rstrip().lower()
        m = re.match(r'^([.\w$]+):', line)
        if m:
            labels[m[1]] = len(packets)
            line = line[m.end():]
        if not line.strip() or line.strip()[0] == '.' or re.match(r'\s*[.$\w]+\s*=', line):
            continue
        m = LINE.match(line)
        if not m:
            raise SystemExit(f'{path}:{n}: cannot read {line}')
        if not m['par']:
            packets.append([])
        packets[-1].append((n, m))
    return packets, labels


def writes(m):
    """(registers, latency) of one instruction, address updates included"""
    op, a = m['op'], m['a']
    out = []
    if op.startswith('st') or op in ('b', 'nop', 'bnop', 'callp', 'idle'):
        pass
    elif op in ('bdec', 'bpos'):
        out.append((REG.findall(a.split(',')[-1]) if op == 'bdec' else [], 1))
    elif op == 'addkpc':
        out.append((REG.findall(a.split(',')[1]), 1))
    else:
        out.append((REG.findall(a.split(',')[-1]), LAT.get(op, 1)))
    u = re.search(r'\*(?:(?:\+\+|--)(\w+)|(\w+)(?:\+\+|--))', a)
    if u:
        out.append(([u[1] or u[2]], 1))
    return out


def check(path):
    packets, labels = parse(path)
    bad = []

    def err(n, what):
        bad.append(f'{path}:{n}: {what}')
    for p in packets:
        n = p[0][0]
        units = collections.Counter(m['u'] for _, m in p if m['u'])
        for u, c in units.items():
            if c > 1 and len({m['c'] for _, m in p if m['u'] == u}) < c:
                err(n, f'{c} instructions on .{u}')
        ls = [m for _, m in p if m['t']]
        if sum(m['t'] == 't1' for m in ls) > 1 or sum(m['t'] == 't2' for m in ls) > 1:
            err(n, 'two accesses on one data path')
        if len(ls) > 1 and any(re.match(r'(ld|st)n', m['op']) for m in ls):
            err(n, 'a non-aligned access beside another')
        if len(p) > 8:
            err(n, 'more than 8 instructions')
        cross, reads = collections.defaultdict(set), collections.Counter()
        for _, m in p:
            args = m['a'].split(',')
            src = args if m['op'].startswith('st') or m['op'] in ('b', 'bdec') else args[:-1]
            r = REG.findall(','.join(src))
            reads.update(r)
            if m['x']:
                other = 'b' if m['u'][1] == '1' else 'a'
                c = [x for x in r if x[0] == other]
                if not c and m['op'] not in ('b',):
                    err(n, 'a cross path without a register of the other side')
                cross[m['u'][1]].update(c[:1] if len(c) > 1 and ':' in m['a'] else c)
        for side, c in cross.items():
            if len(c) > 1:
                err(n, f'cross path {side}X reads {sorted(c)}')
        for r, c in reads.items():
            if c > 4:
                err(n, f'{r} read {c} times')
    # along the text, each loop once more
    seq = []
    i = 0
    done = set()
    while i < len(packets):
        seq.append(i)
        for _, m in packets[i]:
            if m['op'] in ('bdec', 'b') and i not in done:
                t = labels.get(m['a'].split(',')[0].strip())
                # a loop kernel ends 5 cycles after its branch; branches of a short loop start in its prolog
                if t is not None and t <= i:
                    done.add(i)
                    end, c = i, 0
                    while c < 5 and end + 1 < len(packets):
                        end += 1
                        a = packets[end][0][1]
                        c += int(a['a'] or 1) if a['op'] == 'nop' else 1
                    seq += list(range(i + 1, end + 1)) + list(range(t, end + 1))
                    done |= set(range(i, end + 1))
                    i = end
                    break
        i += 1
    cyc, wr, mw = 0, {}, {}
    for i in seq:
        p = packets[i]
        for n, m in p:
            t = m['a'].strip()
            if m['op'] == 'b' and REG.fullmatch(t):
                late = [w[0] for (r, c), w in wr.items() if r == t and c > cyc]
                if late:
                    err(n, f'branches through {t} before the load in line {late[0]} has arrived')
        for n, m in p:
            for regs, lat in writes(m):
                for r in regs:
                    k = (r, cyc + lat)
                    if k in wr and not (m['c'] or wr[k][1]):
                        err(n, f'{r} is written in the same cycle by line {wr[k][0]}')
                    wr[k] = (n, m['c'])
                if m['u'] and m['u'][0] == 'm' and not m['c']:
                    k = (m['u'], cyc + lat)
                    if k in mw and mw[k] != n:
                        err(n, f'.{m["u"]} has two results in one cycle (line {mw[k]})')
                    mw[k] = n
        cyc += int(p[0][1]['a'] or 1) if p[0][1]['op'] == 'nop' and len(p) == 1 else 1
    return len(packets), bad


if __name__ == '__main__':
    fail = 0
    for f in sys.argv[1:]:
        n, bad = check(f)
        print('\n'.join(bad[:20]))
        print(f'{f}: {n} packets, {len(bad)} faults')
        fail |= bool(bad)
    sys.exit(fail)
