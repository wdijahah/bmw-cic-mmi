#!/usr/bin/env python3
"""Copy a C source of the decoder or the shim with TI's pragmas and register writes put into GCC's form.

usage: ti2gcc.py [-k] IN.c OUT.c        (line numbers stay, a #line names the original)

  #pragma DATA_ALIGN(x, n)         __attribute__((aligned(n))) on x's definition
  #pragma DATA_SECTION(x, "s")     __attribute__((section("s")))
  #pragma CODE_SECTION(f, "s")     the same, on f's definition
  #pragma FUNC_CANNOT_INLINE(f)    __attribute__((noinline))
  C64_HOT f() {...}                section(".c64avc_hot.f"), one section per function as cl6x makes them
  CSR = x;  CSR |= x;              c6x_set_csr(...)
MUST_ITERATE, UNROLL and FUNCTION_OPTIONS have no counterpart that matters here: GCC ignores them.
"""
import os
import re
import sys

sys.dont_write_bytecode = True

kernels = sys.argv[1] == '-k'          # use the hand-written loops of kernels/
src, dst = sys.argv[1 + kernels:]
text = open(src, encoding='utf-8').read()
if kernels:
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'kernels'))
    import glue
    text = glue.apply(os.path.basename(src), text)
FUNC, DATA = {}, {}
if os.path.basename(src) == 'c64avc_dec.c':
    FUNC['find_start_code'] = ['noipa']         # stays a function of its own, which sim/loops.cpp calls
    text, n = re.subn(r'(extern int c64avc_setjmp\([^)]*\));', r'\1 __attribute__((returns_twice));', text)
    if n != 1:
        raise SystemExit(f'{src}: no declaration of c64avc_setjmp()')


def pragma(m):
    kind, name, arg = m[1], m[2], (m[3] or '').strip()
    if kind == 'DATA_ALIGN':
        DATA.setdefault(name, []).append(f'aligned({arg})')
    elif kind == 'DATA_SECTION':
        DATA.setdefault(name, []).append(f'section({arg})')
    elif kind == 'CODE_SECTION':
        FUNC.setdefault(name, []).append(f'section({arg})')
    else:
        FUNC.setdefault(name, []).append('noinline')
    return ''


text = re.sub(r'^[ \t]*#pragma[ \t]+(DATA_ALIGN|DATA_SECTION|CODE_SECTION|FUNC_CANNOT_INLINE)'
              r'\(\s*(\w+)\s*(?:,\s*([^)]+))?\)', pragma, text, flags=re.M)
if src.endswith('.h'):
    # c64avc_internal.h: the definitions alone carry the section
    text = re.sub(r'(#define C64_HOT)\b.*', r'\1', text)
else:
    text = re.sub(r'^(?:C64_HOT|HOT_STATIC|C64_HOT static)\b(?=[^;{(]*?\b(\w+)\([^;{]*\)\s*\{)',
                  lambda m: f'__attribute__((section(".c64avc_hot.{m[1]}")))' + (' HOT_STATIC' if m[0] == 'HOT_STATIC' else ''),
                  text, flags=re.M)
for name, attrs in FUNC.items():
    pat = re.compile(rf'^((?!\s)[^;\n#/]*?\b{name}\()', re.M)
    if not pat.search(text):
        raise SystemExit(f'{src}: no definition of {name}()')
    text = pat.sub(lambda m: f'__attribute__(({", ".join(attrs)})) ' + m[1], text, count=1)
for name, attrs in DATA.items():
    # the declarator: name, its array bounds, then "," ";" or "="
    pat = re.compile(rf'^((?:static|const|volatile|uint|int|blob|[a-z]\w*)\b(?:[^;\n(]|__attribute__\(\([^;\n]*?\)\))*?\b{name}\b(?:\[[^\]]*\])*)(?=\s*[,;=])', re.M)
    if not pat.search(text):
        pat = re.compile(rf'^(\}} {name})(?=;)', re.M)      # struct { ... } name;
    if not pat.search(text):
        raise SystemExit(f'{src}: no definition of {name}')
    text = pat.sub(lambda m: m[1] + f' __attribute__(({", ".join(attrs)}))', text, count=1)
text = re.sub(r'\bCSR\s*\|=\s*([^;]+);', r'c6x_set_csr(CSR | (\1));', text)
text = re.sub(r'\bCSR\s*=\s*([^;=][^;]*);', r'c6x_set_csr(\1);', text)
with open(dst, 'w', encoding='utf-8') as f:
    f.write(f'#line 1 "{src}"\n' + text)
