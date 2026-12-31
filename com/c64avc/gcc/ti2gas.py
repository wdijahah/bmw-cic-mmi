#!/usr/bin/env python3
"""Translate the decoder's hand-written TI C6000 assembly (src/c64x/*.asm, cl6x syntax) to GNU as syntax.

usage: ti2gas.py IN.asm OUT.s [-D SYMBOL]... [-F FUNCTION]...

-F: branches to FUNCTION go to __far_FUNCTION, the veneer build.sh makes for one out of reach.

One TI instruction becomes one GNU instruction on the same line number (macro uses expand in place). The machine code is
not byte for byte asm6x's (padding, equivalent encodings); compare_asm.py checks that the
instructions are the same. The differences handled:
  [ B0]                      no blank inside a predicate
  _name                      ELF C symbols have no leading underscore (a local label that would clash keeps one)
  .sect ".s:sub" / .clink    .section .s.sub,"ax"
  .asg / NAME .set n / .if $isdefed / NAME .macro a, b    evaluated / expanded here
  ADD .L1 A3,2,A4            TI swaps operands to fit the encoding; GNU as wants them in encoding order
  *A6(8)                     *+A6(8)
"""
import re
import sys

COMMUTE = {'ADD', 'ADDU', 'AND', 'OR', 'XOR', 'CMPEQ', 'ADD2', 'ADD4', 'SADD', 'SADD2', 'SADDU4', 'MAX2', 'MIN2',
           'MAXU4', 'MINU4', 'SUBABS4', 'CMPEQ2', 'CMPEQ4', 'AVG2', 'AVGU4', 'MPY', 'MPYU', 'MPYH', 'MPYHU', 'MPY2',
           'MPYU4', 'DOTP2', 'DOTPU4'}
MIRROR = {'CMPLT': 'CMPGT', 'CMPGT': 'CMPLT', 'CMPLTU': 'CMPGTU', 'CMPGTU': 'CMPLTU', 'MPYLH': 'MPYHL', 'MPYHL': 'MPYLH',
          'MPYLHU': 'MPYHLU', 'MPYHLU': 'MPYLHU', 'MPYSU': 'MPYUS', 'MPYUS': 'MPYSU'}
REG = re.compile(r'([ABab])(\d+)$')
INSN = re.compile(r'^(?P<lead>\s*(?:\|\|\s*)?(?:\[[^\]]*\]\s*)?)(?P<op>[A-Za-z]\w*)(?P<gap>\s+)'
                  r'\.(?P<unit>[LSDMlsdm])(?P<side>[12])(?P<x>[Xx]?)(?P<gap2>\s+)(?P<args>.*?)(?P<tail>\s*)$')


def die(path, n, msg):
    raise SystemExit(f'{path}:{n}: {msg}')


def split_comment(line):
    if line.startswith('*'):
        return '', ';' + line[1:]
    q = False
    for i, c in enumerate(line):
        if c == '"':
            q = not q
        elif c == ';' and not q:
            return line[:i], line[i:]
    return line, ''


def section(arg):
    name = arg.strip().strip('"').replace(':', '.')
    flags = '"a"' if name.startswith('.const') else '"ax"'
    return f'        .section {name}, {flags}, @progbits'


def fix_operands(code):
    m = INSN.match(code)
    if not m:
        return code
    op, args = m['op'].upper(), [a.strip() for a in m['args'].split(',')]
    if op == 'SUB' and m['unit'].upper() == 'D' and m['x'] and len(args) == 3 and re.fullmatch(r'\d+', args[1]):
        return f"{m['lead']}ADD{m['gap']}.{m['unit']}{m['side']}{m['x']}{m['gap2']}{args[0]}, -{args[1]}, {args[2]}{m['tail']}"
    if len(args) != 3 or (op not in COMMUTE and op not in MIRROR):
        return code
    a, b, unit, side = args[0], args[1], m['unit'].upper(), 'AB'[int(m['side']) - 1]
    ra, rb = REG.match(a), REG.match(b)
    pair = ':' in a or ':' in b
    if pair:                                    # long operands: only constants move
        swap = not rb and ':' not in b
    elif unit == 'D' and op == 'ADD':
        # .D adds take the constant second
        swap = not ra or bool(rb and m['x'] and ra[1].upper() != side)
    elif unit == 'M':
        swap = False if not (ra and rb) else ra[1].upper() != side and rb[1].upper() == side
    elif ra and not rb:
        swap = True                             # .L/.S constants go first
    elif ra and rb:
        swap = ra[1].upper() != side and rb[1].upper() == side      # the cross path feeds src2
    else:
        swap = False
    if not swap:
        return code
    args[0], args[1] = b, a
    new = MIRROR.get(op, m['op'])
    return f"{m['lead']}{new}{m['gap']}.{m['unit']}{m['side']}{m['x']}{m['gap2']}{', '.join(args)}{m['tail']}"


def main():
    defs, far, files, it = set(), set(), [], iter(sys.argv[1:])
    for a in it:
        if a == '-D':
            defs.add(next(it))
        elif a == '-F':
            far.add(next(it))
        else:
            files.append(a)
    src, dst = files
    lines = open(src, encoding='utf-8').read().splitlines()
    macros, asg, out, cond, cur, need_section = {}, {}, [], [], None, False

    def rename(code):
        # C symbols: drop the one leading underscore cl6x's COFF ABI adds
        code = re.sub(r'(?<!\w)__(div|rem)([iu])\b', r'__c6xabi_\1\2', code)       # COFF -> EABI helper names
        code = re.sub(r'\$C\$(\w+)(?:\$[\w$]*)?', lambda m: '.L' + m[0].replace('$', '_'), code)      # cl6x -k: local labels
        return re.sub(r'(?<![\w$.])_([A-Za-z]\w*)', r'\1', code)

    def emit(code, comment, n):
        for k, v in asg.items():
            code = re.sub(rf'\b{k}\b', v, code)
        code = re.sub(r'\[\s*(!?)\s*([ABab]\d)\s*\]', r'[\1\2]', code)
        code = re.sub(r'\*(?=[AB]\d+\s*[(\[])', '*+', code)
        code = re.sub(r'\bRETNOP\b', 'BNOP', code)
        code = fix_operands(rename(code))
        m = re.search(r'\b(?:B|CALL)\s+\.S[12]\s+(\w+)', code)
        if m and m[1] in far:
            code = code[:m.start(1)] + '__far_' + m[1] + code[m.end(1):]
        out.append((code + comment).rstrip())

    for n, line in enumerate(lines, 1):
        code, comment = split_comment(line)
        s = code.strip()
        if re.match(r'\$C\$DW\$[\w$]+\s+\.(dw|tag)', s):       # cl6x -k: debug information
            out.append('')
            continue
        m = re.match(r'\.if\s+(!?)\$isdefed\("(\w+)"\)', s)
        if m:
            cond.append((m[2] in defs) != (m[1] == '!'))
            out.append('')
            continue
        if s in ('.else', '.endif'):
            if s == '.else':
                cond[-1] = not cond[-1]
            else:
                cond.pop()
            out.append('')
            continue
        if s.startswith('.if'):
            die(src, n, 'unsupported .if')
        if not all(cond):
            out.append('')
            continue
        m = re.match(r'(\S+?:)?\s*\.string\s+(".*")\s*,\s*0$', s)
        if m:
            out.append(rename(m[1] or '') + f' .asciz {m[2]}')
            continue
        m = re.match(r'(\w+):?\s+\.usect\s+"([^"]+)"\s*,\s*(\d+)\s*(?:,\s*(\d+))?', s)
        if m:                                       # cl6x -k: an uninitialised variable
            v = rename(m[1])
            out.append(f'        .section {m[2]}.{v},"aw",@nobits\n        .balign {m[4] or 1}\n{v}:\n        .space {m[3]}\n'
                       '        .previous')
            continue
        m = re.match(r'(\w+)\s+\.set\s+(\S+)$', s)
        if m and not cur:
            asg[m[1]] = m[2]
            out.append('')
            continue
        m = re.match(r'(\w+)\s+\.macro\s*(.*)', s)
        if m:
            cur = m[1]
            macros[cur] = ([p.strip() for p in m[2].split(',') if p.strip()], [])
            out.append('')
            continue
        if cur:
            if s == '.endm':
                cur = None
            else:
                macros[cur][1].append(code)
            out.append('')
            continue
        m = re.match(r'(\w+)\s+(.*)', s)
        if m and m[1] in macros:
            params, body = macros[m[1]]
            args = [a.strip() for a in m[2].split(',')]
            if len(args) != len(params):
                die(src, n, 'macro argument count')
            sub = dict(zip(params, args))
            for b in body:
                emit(re.sub(r'\b[a-z]\w*\b', lambda x: sub.get(x[0], x[0]), b), '', n)
            continue
        m = re.match(r'\.(\w+)\s*(.*)', s)
        if m:
            d, arg = m[1], m[2]
            if d == 'sect':
                out.append(section(arg))
            elif d == 'text':
                out.append('        .text')
            elif d in ('clink', 'end', 'compiler_opts', 'battr') or d.startswith('dw'):       # .dw*: cl6x -k
                out.append('')
            elif d in ('global', 'ref', 'def'):
                out.append(rename(f'        .global {arg}'))
            elif d == 'asg':
                v, k = re.match(r'"?([^",]*)"?\s*,\s*(\w+)', arg).groups()
                asg[k] = v
                out.append('')
            elif d == 'bits':                   # cl6x -k: value, width
                v, w = arg.rsplit(',', 1)
                out.append(rename("        " + {'8': '.byte', '16': '.short', '32': '.word'}[w.strip()] + ' ' + v))
            elif d in ('align', 'word', 'half', 'byte'):
                gas = {'align': '.balign', 'half': '.short'}.get(d, '.' + d)
                out.append(rename(f'        {gas} {arg}'))
            else:
                die(src, n, f'unsupported directive .{d}')
            continue
        emit(code, comment, n)
    with open(dst, 'w', encoding='utf-8') as f:
        f.write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
