#!/usr/bin/env python3
"""Write kernels.la: the hot loops' bodies in linear assembly, for sched.cpp. usage: gen_la.py > kernels.la

Written from our own C (shim/c64x/yuvpack.c, hup.c, hscale.c, src/c64avc_mc.c, libc), whose macro names are used here.
The language: one C64x instruction per line, names instead of registers, no units and no order in time.
  kernel NAME         starts one
  in / ptr / var      the live-ins, in the order of the array k: constants, pointers, values carried from one iteration to
                      the next (a var is read before its new value is written on a line above, else after it)
  minii N             do not try shorter intervals
  x.l x.h             the low / high word of a register pair
  *p(8) *p++(8)       address p + 8; address p, then p += 8 (one such access per pointer: other offsets follow it)
  *p++[r] *s(r)       p += r * access size after the access; address s + r bytes
  @TAG                not in the same cycle as another instruction with this tag (they could hit the same L1D bank)
"""
out = ['# Made by gen_la.py, which describes the language. Do not edit.']
E = out.append


def rp(order):
    E(f'kernel k_rp_{order}\nin one rc\nptr pa pb pc qa qb')
    for p in 'abc':
        E(f'ldndw *p{p}++(8), y{p}')
    E('mpyu4 yc.l, one, c01\nmpyu4 yc.h, one, c23')
    for i, v in enumerate(('c01.l', 'c01.h', 'c23.l', 'c23.h')):
        E(f'rotl {v}, rc, k{i}')
    for r in 'ab':
        for w, h in (('l', 0), ('h', 2)):
            src = f'y{r}.{w}'
            if order >= 2:
                E(f'swap4 {src}, s{r}{h}')
                src = f's{r}{h}'
            E(f'mpyu4 {src}, one, l{r}{h}')
            for j, half in enumerate('lh'):
                i = h + j
                if order in (0, 2):                                 # WORD_CL
                    E(f'shl l{r}{h}.{half}, 8, t{r}{i}\nor k{i}, t{r}{i}, w{r}{h}.{half}')
                else:                                               # WORD_LC: the chroma's shift serves both rows
                    if r == 'a':
                        E(f'shl k{i}, 8, kk{i}')
                    E(f'or l{r}{h}.{half}, kk{i}, w{r}{h}.{half}')
        E(f'stdw w{r}0, *q{r}++(16) @s0\nstdw w{r}2, *q{r}(8) @s1')


def src_sum():
    """SRC_SUM"""
    for n, (a, b, c) in enumerate((('ya.l', 'yb.h', 'yc.l'), ('ya.h', 'yb.l', 'yc.h'))):
        E(f'add {a}, {b}, u{n}\nadd u{n}, {c}, v{n}\nadd h{n}, v{n}, h{n}\nadd h{n + 2}, h{n}, h{n + 2}')


def fl(order, swapc):
    E(f'kernel k_fl_{order}{"s" if swapc else ""}\nin ym yo yk cm co ck\nptr pa pb pc qa qb\nvar h0 h1 h2 h3')
    for p in 'abc':
        E(f'ldndw *p{p}++(8), y{p}')
    src_sum()
    for h, w in ((0, 'l'), (2, 'h')):
        E(f'mpyu4 yc.{w}, cm, c{h}')
        for j, half in enumerate('lh'):
            E(f'add2 c{h}.{half}, co, d{h + j}\nmpy2 d{h + j}, ck, q{h + j}')
    q1, q2 = ('h', 'l') if swapc else ('l', 'h')
    for r in 'ab':
        for h, w in ((0, 'l'), (2, 'h')):
            E(f'mpyu4 y{r}.{w}, ym, x{r}{h}')
            for j, half in enumerate('lh'):
                i, n = h + j, f'{r}{h + j}'
                E(f'add2 x{r}{h}.{half}, yo, z{n}\nmpy2 z{n}, yk, p{n}')
                p1, p0, c1, c2 = f'p{n}.h', f'p{n}.l', f'q{i}.{q1}', f'q{i}.{q2}'
                a, b = {0: ((p1, c2), (p0, c1)), 1: ((c2, p1), (c1, p0)),
                        2: ((p0, c1), (p1, c2)), 3: ((c1, p0), (c2, p1))}[order]       # FW_*
                E(f'packh2 {a[0]}, {a[1]}, e{n}\npackh2 {b[0]}, {b[1]}, f{n}\npackl4 e{n}, f{n}, w{r}{h}.{half}')
        E(f'stdw w{r}0, *q{r}++(16) @s0\nstdw w{r}2, *q{r}(8) @s1')


def gx(order):
    E(f'kernel k_gx_{order}\nminii 15\nin k1 k2 ke kt1 kt2 kte ky2\nptr pa pb pc qa qb')
    for p in 'abc':
        E(f'ldndw *p{p}++(8), y{p}')
    for h, w in ((0, 'l'), (2, 'h')):
        for j, un in enumerate(('unpklu4', 'unpkhu4')):             # G_BLOCK; s = [4Cr:4Cb]
            i = h + j
            s = f's{i}'
            E(f'{un} yc.{w}, r{i}\nshl r{i}, 2, {s}')
            for t in ('1', '2', 'e'):
                E(f'dotp2 {s}, k{t}, d{t}{i}\nadd d{t}{i}, kt{t}, e{t}{i}')
            E(f'packh2 e2{i}, e1{i}, cw{i}\npackh2 ee{i}, ee{i}, yt{i}')
    for r in 'ab':                                                  # G_ROW
        for h, w in ((0, 'l'), (2, 'h')):
            for j, (half, un) in enumerate((('l', 'unpklu4'), ('h', 'unpkhu4'))):
                i, n = h + j, f'{r}{h + j}'
                E(f'{un} y{r}.{w}, u{n}\nmpyhir u{n}, ky2, m{n}\nmpylir u{n}, ky2, n{n}\npack2 m{n}, n{n}, v{n}')
                E(f'add2 v{n}, yt{i}, z{n}')
                yy, cw = f'z{n}', f'cw{i}'
                a, b, hi, lo = {0: (yy, cw, 'packh2', 'pack2'), 1: (cw, yy, 'packh2', 'pack2'),
                                2: (yy, cw, 'pack2', 'packh2'), 3: (cw, yy, 'pack2', 'packh2')}[order]    # PAIR_*
                E(f'{hi} {a}, {b}, g{n}\n{lo} {a}, {b}, i{n}\nspacku4 g{n}, i{n}, w{r}{h}.{half}')
        E(f'stdw w{r}0, *q{r}++(16) @s0\nstdw w{r}2, *q{r}(8) @s1')


def hup():
    """row_do. The rounding and the shift are done on packed halfwords: |weights| sum to 80 at most, so 16 bits do."""
    E('kernel k_hup\nin s r32\nptr t d\n'
      'lddw *t++(32), w0\nlddw *t(8), c0\nlddw *t(16), w1\nlddw *t(24), c1')
    for i in '01':
        E(f'extu c{i}.h, 22, 22, oa{i}\nextu c{i}.h, 12, 22, ob{i}\nshru c{i}.h, 20, oc{i}')
        for v in 'abc':
            E(f'ldndw *s(o{v}{i}), {v}{i}x')
        E(f'packh4 a{i}x.h, a{i}x.l, ya{i}\npackh4 b{i}x.h, b{i}x.l, yb{i}\npackl4 c{i}x.h, c{i}x.l, u{i}\n'
          f'shl c{i}.l, 8, wv{i}\n'
          f'dotpsu4 w{i}.l, ya{i}, da{i}\ndotpsu4 w{i}.h, yb{i}, db{i}\n'
          f'dotpu4 u{i}, c{i}.l, dp{i}\ndotpu4 u{i}, wv{i}, dq{i}')
        for x, y, z in (('db', 'dq', 'h'), ('da', 'dp', 'l')):
            E(f'pack2 {x}{i}, {y}{i}, {x}e{i}\nadd2 {x}e{i}, r32, {x}f{i}\nshr2 {x}f{i}, 6, {x}g{i}')
    # _spacku4(_pack2(yb1, q1), _pack2(ya1, p1)) and the same for 0
    E('spacku4 dbg1, dag1, o.h\nspacku4 dbg0, dag0, o.l\nstdw o, *d++(8)')


def hscale():
    E('kernel k_hs_y\nin s r64\nptr ta tb d\n'
      'ldw *ta++(8), w\nldw *tb++(8), o\nadd s, o, p\nldnw *p(0), v\ndotpu4 v, w, m\nadd m, r64, n\nshru n, 7, b\nstb b, *d++(1)')
    E('kernel k_hs_uv\nin s r64\nptr ta tb du dv\n'
      'ldw *ta++(8), w\nldw *tb++(8), o\nadd o, o, oo\nadd s, oo, p\nldndw *p(0), v')
    for c, pk in (('u', 'packl4'), ('v', 'packh4')):
        E(f'{pk} v.h, v.l, x{c}\ndotpu4 x{c}, w, m{c}\nadd m{c}, r64, n{c}\nshru n{c}, 7, b{c}\nstb b{c}, *d{c}++(1)')


def wp(width):
    """Weighted prediction of one row of width bytes: ((x * w + rnd) >> log2) + o in 16-bit lanes, saturated."""
    E(f'kernel k_wp{width}\nin w4 rnd sh off step')
    n = max(width // 8, 1)
    E('ptr ' + ' '.join(f'p{i} q{i}' for i in range(n)))
    if width == 4:
        E('minii 4\nldnw *p0++[step], x\nmpysu4 w4, x, m')
        for h in 'lh':
            E(f'add2 m.{h}, rnd, a{h}\nshr2 a{h}, sh, b{h}\nadd2 b{h}, off, c{h}')
        E('spacku4 ch, cl, o\nstnw o, *q0++[step]')
        return
    for i in range(n):
        E(f'ldndw *p{i}++[step], x{i}')
        for w in 'lh':
            E(f'mpysu4 w4, x{i}.{w}, m{i}{w}')
            for h in 'lh':
                k = f'{i}{w}{h}'
                E(f'add2 m{i}{w}.{h}, rnd, a{k}\nshr2 a{k}, sh, b{k}\nadd2 b{k}, off, c{k}')
            E(f'spacku4 c{i}{w}h, c{i}{w}l, o{i}.{w}')
        E(f'stndw o{i}, *q{i}++[step]')


def small():
    E('kernel k_sum\nptr pa pb pc\nvar h0 h1 h2 h3')
    for p in 'abc':
        E(f'ldndw *p{p}++(8), y{p}')
    src_sum()
    E('kernel k_copy8\nptr s d\nldndw *s++(8), x\nstndw x, *d++(8)')
    E('kernel k_set64\nin v\nptr d\nmv v, w.l\nmv v, w.h')
    for i in range(8):
        E(f'stndw w, *d{"++(64)" if i == 0 else f"({8 * i})"}')


def scan():
    """8 bytes for find_start_code(): z becomes nonzero when two neighbouring bytes are both 0 (it reads one byte more)."""
    E('kernel k_scan\nin zero\nptr p q\nvar z\nldndw *p++(8), a\nldndw *q++(8), b')
    for h in 'lh':
        E(f'or a.{h}, b.{h}, o{h}\ncmpeq4 o{h}, zero, e{h}')
    E('or el, eh, e\nor z, e, z')


def plane():
    """One row of 16 bytes of plane prediction: eight packed pairs, shifted, saturated, and moved on by a row's step."""
    E('kernel k_plane\nin c step\nptr q0 q1\nvar ' + ' '.join(f's{i}' for i in range(8)))
    for i in range(8):
        E(f'shr2 s{i}, 5, t{i}\nadd2 s{i}, c, s{i}')
    for w in range(2):
        for j, h in enumerate('lh'):
            i = 4 * w + 2 * j
            E(f'spacku4 t{i + 1}, t{i}, o{w}.{h}')
        E(f'stndw o{w}, *q{w}++[step]')


def ctx():
    """Four contexts of c64avc_cabac_init(): (m, n) pairs of bytes in, state bytes out."""
    E('kernel k_ctx\nin qp16 one lim126 m64\nptr t d\nldndw *t++(8), x')
    for h in 'lh':
        E(f'mpysu4 x.{h}, qp16, p{h}\nshr2 p{h}.l, 4, a{h}\nshr2 p{h}.h, 4, b{h}\npack2 b{h}, a{h}, m{h}\npackh2 b{h}, a{h}, n{h}\n'
          f'add2 m{h}, n{h}, r{h}\nmax2 r{h}, one, u{h}\nmin2 u{h}, lim126, v{h}\nadd2 v{h}, m64, w{h}\nshr2 w{h}, 15, s{h}\n'
          f'xor w{h}, s{h}, y{h}\nadd2 y{h}, y{h}, yy{h}\nadd2 s{h}, one, l{h}\nadd2 yy{h}, l{h}, z{h}')
    E('packl4 zh, zl, o\nstnw o, *d++(4)')


for o in range(4):
    rp(o)
for sw in (False, True):
    for o in range(4):
        fl(o, sw)
for o in range(4):
    gx(o)
hup()
hscale()
for w in (4, 8, 16):
    wp(w)
small()
scan()
plane()
ctx()
print('\n'.join(out))
