"""Puts the kernels of kernels.s into the copies of our C that the GCC build compiles (ti2gcc.py calls apply()).

Each entry names the C a kernel was written from. That text is checked by a hash: when somebody changes it, the build stops
here until the kernel (gen_la.py) has been looked at and the hash is renewed; it does not build a blob that differs from
its source. The C itself stays the definition, and the TI build does not see any of this.
"""
import hashlib

ROWS = ('const uint8_t *restrict pa, const uint8_t *restrict pb, const uint8_t *restrict pc,\n'
        '                 uint8_t *restrict qa, uint8_t *restrict qb, uint32_t n, ')
P = '(uint32_t)'


def decl(*names):
    return ''.join(f'extern void {n}(uint32_t *k, int32_t n);\n' for n in names)


def rp():
    out = decl(*(f'k_rp_{i}' for i in range(4)))
    for i in range(4):
        out += (f'static void rp_{i}({ROWS}uint32_t rc)\n{{\n    uint32_t k[] = {{ 0x01010101u, rc, {P}pa, {P}pb, {P}pc, '
                f'{P}qa, {P}qb }};\n    k_rp_{i}(k, (int32_t)n);\n}}\n')
    return out


def gx():
    out = decl(*(f'k_gx_{i}' for i in range(4)))
    for i in range(4):
        out += (f'static void gx_{i}({ROWS}const gen_k_t *g)\n{{\n    uint32_t k[] = {{ g->k1, g->k2, g->ke, {P}g->kt1, '
                f'{P}g->kt2, {P}g->kte, {P}g->ky2,\n                     {P}pa, {P}pb, {P}pc, {P}qa, {P}qb }};\n'
                f'    k_gx_{i}(k, (int32_t)n);\n}}\n')
    return out


def fl():
    names = [f'{i}{s}' for s in ('', 's') for i in range(4)]
    out = decl(*(f'k_fl_{n}' for n in names))
    for n in names:
        out += (f'static void fl_{n}({ROWS}uint32_t *restrict sum)\n{{\n    uint32_t k[] = {{ F2L_YM, F2L_YC, F2L_YK, F2L_CM, '
                f'F2L_CC, F2L_CK, {P}pa, {P}pb, {P}pc, {P}qa, {P}qb,\n                     sum[0], sum[1], sum[2], sum[3] }};\n'
                f'    k_fl_{n}(k, (int32_t)n);\n    sum[0] = k[11]; sum[1] = k[12]; sum[2] = k[13]; sum[3] = k[14];\n}}\n')
    return out


TOUCH = '''        if (e == 8u) {      /* straight-line, so that the loads overlap as in the pipelined loop */
            const volatile uint8_t *va = a + 64u * i, *vb = b + 64u * i, *vc = c + 64u * i;
            s += (uint32_t)va[0] + vb[0] + vc[0] + va[64] + vb[64] + vc[64] + va[128] + vb[128] + vc[128] +
                 va[192] + vb[192] + vc[192] + va[256] + vb[256] + vc[256] + va[320] + vb[320] + vc[320] +
                 va[384] + vb[384] + vc[384] + va[448] + vb[448] + vc[448];
            continue;
        }
        #pragma MUST_ITERATE(1, 8, 1)
'''
SUM = '''    uint32_t k[] = { (uint32_t)pa, (uint32_t)pb, (uint32_t)pc, sum[0], sum[1], sum[2], sum[3] };
    extern void k_sum(uint32_t *k, int32_t n);
    k_sum(k, (int32_t)n);
    sum[0] = k[3]; sum[1] = k[4]; sum[2] = k[5]; sum[3] = k[6];
}
'''
# sw / HUP_TILES without a division (sw: 720 or 800), and the row loop's call in place
HUP_DIV = '''#undef HUP_TILE_S
#define HUP_TILE_S(sw) (((sw) * 52429u) >> 18)
'''
PADS = '''    if (k == 0u) {
        uint8_t *p = src + 2u * HUP_PAD;
        uint32_t w = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 24;
        _mem8(src) = _itoll(w, w);
        _mem8(src + 8) = _itoll(w, w);
    }
    if (k + 1u == HUP_TILES) {
        uint8_t *p = src + 2u * (HUP_PAD + HUP_TILE_S(sw));
        uint32_t w = (uint32_t)p[-4] | (uint32_t)p[-1] << 8 | (uint32_t)p[-2] << 16 | (uint32_t)p[-1] << 24;
        _mem8(p) = _itoll(w, w);
        _mem8(p + 8) = _itoll(w, w);
    }
    (void)i;
'''
ISF2L = '''    return ((t->ky ^ F2L_KY) | (t->yo ^ F2L_YO) | t->ey | t->fy | (t->a ^ F2L_KC) | t->b | t->c | (t->d ^ F2L_KC)) == 0;
}
'''
# the case of every picture in the car (full to limited range, out of L2, whole blocks) without rows_do()'s preparations
FASTFL = '''    if ((layout & ~7u) == YUVPACK_SRC_L2 && w && w <= YUVPACK_MAX_W &&
        !((w | dst_strd | (uint32_t)dst) & 7u) && !(rows & 1u) && is_f2l(t)) {
        typedef void (*k_fn)(uint32_t *k, int32_t n);
        static const k_fn kf[8] = { k_fl_0, k_fl_1, k_fl_2, k_fl_3, k_fl_0s, k_fl_1s, k_fl_2s, k_fl_3s };
        const k_fn f = kf[layout & 7u];
        uint32_t k[15], r, x, n8 = w >> 3;
        k[0] = F2L_YM; k[1] = F2L_YC; k[2] = F2L_YK; k[3] = F2L_CM; k[4] = F2L_CC; k[5] = F2L_CK;
        k[11] = sum[0]; k[12] = sum[1]; k[13] = sum[2]; k[14] = sum[3];     /* the kernel keeps them there */
        for (r = 0; r < rows; r += 2u) {
            for (x = 0; x < n8; x += CHUNK) {
                k[6] = (uint32_t)(y + 8u * x);
                k[7] = k[6] + y_strd;
                k[8] = (uint32_t)(uv + 8u * x);
                k[9] = (uint32_t)(dst + 16u * x);
                k[10] = k[9] + dst_strd;
                f(k, (int32_t)(n8 - x < CHUNK ? n8 - x : CHUNK));
            }
            y += 2u * y_strd;
            uv += uv_strd;
            dst += 2u * dst_strd;
        }
        sum[0] = k[11]; sum[1] = k[12]; sum[2] = k[13]; sum[3] = k[14];
        return;
    }
'''
HUP = '''{
    uint32_t k[] = { (uint32_t)s, 0x00200020u, (uint32_t)t, (uint32_t)d };
    extern void k_hup(uint32_t *k, int32_t n);
    k_hup(k, (int32_t)(PAIRS / 2u));
}
'''
HS_Y = '''            (void)j;
            {
                uint32_t k[] = { (uint32_t)s, 64u, (uint32_t)tb, (uint32_t)(tb + 1), (uint32_t)dd };
                extern void k_hs_y(uint32_t *k, int32_t n);
                k_hs_y(k, n);
            }
'''
HS_UV = '''            (void)j;
            {
                uint32_t k[] = { (uint32_t)s, 64u, (uint32_t)tb, (uint32_t)(tb + 1), (uint32_t)du, (uint32_t)dv };
                extern void k_hs_uv(uint32_t *k, int32_t n);
                k_hs_uv(k, n);
            }
'''
WP = decl('k_wp4', 'k_wp8', 'k_wp16') + '''
/* rows of bytes whose even ones have weight w0, offset o0, the odd ones w1, o1. 0: not done, the C has to */
static C64_NOINLINE int wp_rows(uint8_t *d, uint32_t stride, int bytes, int h, int32_t w0, int32_t o0, int32_t w1,
                                int32_t o1, int log2_wd)
{
    const int32_t one = (int32_t)1 << log2_wd;
    const uint32_t rnd = (uint32_t)(one >> 1);
    uint32_t k[9];
    if (w0 == one && w1 == one && o0 == 0 && o1 == 0)
        return 1;               /* the default weights: every byte stays (128 does not fit in MPYSU4 either) */
    if (w0 < -128 || w0 > 127 || w1 < -128 || w1 > 127 || o0 < -128 || o0 > 127 || o1 < -128 || o1 > 127 ||
        log2_wd < 0 || log2_wd > 7 || (stride & 7u) || h <= 0 || bytes <= 0 || (bytes & 3))
        return 0;
    k[0] = ((uint32_t)w0 & 0xffu) | ((uint32_t)w1 & 0xffu) << 8;
    k[0] |= k[0] << 16;
    k[1] = rnd | rnd << 16;
    k[2] = (uint32_t)log2_wd;
    k[3] = ((uint32_t)o0 & 0xffffu) | (uint32_t)o1 << 16;
    k[4] = stride >> 3;
    for (; bytes > 0; ) {       /* in columns: skipped macroblocks in a row come as one block, up to 64 wide */
        k[5] = k[6] = (uint32_t)d;
        k[7] = k[8] = (uint32_t)(d + 8);
        if (bytes >= 16) {
            k_wp16(k, h);
            d += 16;
            bytes -= 16;
        } else if (bytes >= 8) {
            k_wp8(k, h);
            d += 8;
            bytes -= 8;
        } else {
            k[4] = stride >> 2;
            k_wp4(k, h);
            bytes -= 4;
        }
    }
    return 1;
}
'''
MEMSET = '''    if (n >= 64) {
        extern void k_set64(uint32_t *k, int32_t n);
        uint32_t a[2];
        a[0] = w;
        do {                        /* 2 KB at most with interrupts off, as below */
            m = n >> 6;
            if (m > 32)
                m = 32;
            a[1] = (uint32_t)d;
            k_set64(a, (int32_t)m);
            d += m << 6;
            n -= m << 6;
        } while (n >= 64);
    }
'''
MEMCPY = '''    if (n >= 64u) {
        extern void k_copy8(uint32_t *k, int32_t n);
        do {                        /* 2 KB at most with interrupts off */
            uint32_t k[2], m = n >> 3;
            if (m > 256u)
                m = 256u;
            k[0] = (uint32_t)s;
            k[1] = (uint32_t)d;
            k_copy8(k, (int32_t)m);
            s += m << 3;
            d += m << 3;
            n -= m << 3;
        } while (n >= 64u);
    }
'''

# find_start_code(): 512 bytes at a time while they hold no two zero bytes in a row, which every start code begins with
SCAN = '''    while (i < len && len - i > 512u) {
        extern void k_scan(uint32_t *k, int32_t n);
        uint32_t a[4], end = i + 512u;
        a[0] = a[3] = 0u;
        a[1] = (uint32_t)(buf + i);
        a[2] = a[1] + 1u;
        k_scan(a, 64);
        if (a[3] != 0u) {
            for (; i < end; i++) {
                if (buf[i] == 0u && i + 2u < len && buf[i + 1u] == 0u && buf[i + 2u] == 1u) {
                    return i;
                }
            }
        }
        i = end;
    }
'''
PLANE = '''    if (!(stride & 7u)) {
        extern void k_plane(uint32_t *k, int32_t n);
        uint32_t k[12];
        const int32_t v0 = a - 7 * c + 16 - 7 * b;
        k[0] = _pack2((uint32_t)c, (uint32_t)c);
        k[1] = stride >> 3;
        k[2] = (uint32_t)o;
        k[3] = (uint32_t)(o + 8);
        for (x = 0; x < 8; x++)
            k[4 + x] = _pack2((uint32_t)(v0 + (2 * x + 1) * b), (uint32_t)(v0 + 2 * x * b));
        k_plane(k, 16);
        return;
    }
'''
PLANE_UV = '''    if (!(stride & 7u)) {       /* [Cr:Cb] pairs: the kernel's bytes come out interleaved */
        extern void k_plane(uint32_t *k, int32_t n);
        uint32_t k[12];
        const int32_t u0 = a[0] - 3 * c[0] + 16 - 3 * b[0], v0 = a[1] - 3 * c[1] + 16 - 3 * b[1];
        k[0] = _pack2((uint32_t)c[1], (uint32_t)c[0]);
        k[1] = stride >> 3;
        k[2] = (uint32_t)o;
        k[3] = (uint32_t)(o + 8);
        for (x = 0; x < 8; x++)
            k[4 + x] = _pack2((uint32_t)(v0 + x * b[1]), (uint32_t)(u0 + x * b[0]));
        k_plane(k, 8);
        return;
    }
'''
CTX = '''    {
        extern void k_ctx(uint32_t *k, int32_t n);
        uint32_t k[6];
        (void)i;
        k[0] = (uint32_t)qp * 0x00010001u | 0x10001000u;    /* bytes qp, 16: m * qp and n * 16 */
        k[1] = 0x00010001u;
        k[2] = 0x007e007eu;
        k[3] = 0xffc0ffc0u;
        k[4] = (uint32_t)tab;
        k[5] = (uint32_t)c->ctx;
        k_ctx(k, 460 / 4);
    }

'''
# plain C, which GCC schedules: an inline-assembly SWAP4 waits for all loads under way
FETCH = '''#define CAB_FETCH(w) do {                                                               \\
        (w) = ((uint32_t)end[rel] << 8) | end[rel + 1];                                 \\
    } while (0)

'''
NORM = '#define NORM_SHIFT(r) ((uint32_t)__builtin_clz(r) - 23u)\n'
REFS0 = '''        PUT8(refs, 0u);
        PUT8(refs + 8, 0u);
'''
REFS = '''                {                       /* MB partitions are 2 or 4 blocks wide and high */
                    const uint32_t rw = (uint32_t)(uint8_t)ref[p] * 0x01010101u;
                    (void)x;
                    for (y = 0; y < h4; y += 2) {
                        if (w4 == 4) {
                            PUT8(&refs[r0 + 4 * y], rw);
                        } else {
                            PUT2(&refs[r0 + 4 * y], rw);
                            PUT2(&refs[r0 + 4 * y + 4], rw);
                        }
                    }
                }
'''
PSKIP = '''    const uint32_t mv = mvp_pskip(dec, mb_x, na, nb);
    uint8_t *const mp = (uint8_t *)mb->mv_l0, *const ap = (uint8_t *)mb->mvd_abs;
    PUT8(mp, mv); PUT8(mp + 8, mv); PUT8(mp + 16, mv); PUT8(mp + 24, mv);
    PUT8(mp + 32, mv); PUT8(mp + 40, mv); PUT8(mp + 48, mv); PUT8(mp + 56, mv);
    PUT8(ap, 0u); PUT8(ap + 8, 0u); PUT8(ap + 16, 0u); PUT8(ap + 24, 0u);
'''

# file: (first text of the C region, the text after it, hash of the region, how, new text)
#   replace: the region goes;  before: the region stays, the new text comes before it;  body: it comes after the first text;
#   after: nothing changes, only the check
EDITS = {
    'yuvpack.c': [
        # 104 iterations hold an 832 pixel row, at 16 cycles still below TI's 2000 cycles without interrupts
        ('#define CHUNK  80u', '     /* iterations', '7b974871', 'replace', '#define CHUNK  104u'),
        ('        #pragma MUST_ITERATE(1, 8, 1)\n', '        for (k = i;', '8ca67d3f', 'replace', TOUCH),
        ('#define LSW_N(x)', '/* ---- general: per block', 'a6ba4f5f', 'replace', rp()),
        ('#define G_BLOCK(', '/* the general loop\'s constants', 'be84c610', 'replace', ''),
        ('#define G_FUNC_HEAD', '/* The source sum (yuvpack_rows_sum)', '6dd83c3a', 'replace', gx()),
        ('#define SRC_SUM(', '/* ---- full -> limited (X_F2L)', '54e82d31', 'replace', ''),
        ('/* ---- full -> limited (X_F2L)', '/* a pair word from the luma products', '523e0701', 'after', ''),
        ('/* a pair word from the luma products', 'typedef void (*fl_fn)', '1cb13c28', 'replace', fl()),
        ('    uint32_t i, h0 = sum[0], h1 = sum[1], h2 = sum[2], h3 = sum[3];\n    #pragma',
         '\n/* the source sum of row pairs', '09d7373d', 'replace', SUM),
        ('    return t->ky == F2L_KY', '\ntypedef void (*rp_fn)', '8cf53571', 'replace', ISF2L),
        # FASTFL does what rows_do() does for the car's case: look at it too when rows_do() changes
        ('static void rows_do(', '\nvoid yuvpack_rows(', '1c07c860', 'after', ''),
        ('    rows_do(y, uv, y_strd, uv_strd, w, rows, dst, dst_strd, t, layout, sum, 1);', '\n}', '3c5bbc62', 'before', FASTFL),
    ],
    'hup.c': [
        ('static void tab_make(uint32_t sw)', '\n{', 'a99d46bc', 'replace', 'static __attribute__((noinline)) void tab_make(uint32_t sw)'),
        ('#define PAIRS (HUP_TILE_D / 2u)', '\n#ifdef _TMS320C6X', '75e0b5c5', 'before', HUP_DIV),
        ('{\n    uint32_t j;\n    #pragma MUST_ITERATE(64, 64, 64)', '\nvoid hup_tile(', '546777f6', 'replace', HUP),
        ('    if (k == 0u) {\n        uint8_t *p = src', '    row_do(src,', '0d93f49b', 'replace', PADS)],
    'hscale.c': [
        ('            #pragma MUST_ITERATE(1, HSCALE_PIECE, 1)\n            for (j = 0; j < n; j++) {\n'
         '                long long e = _mem8_const(&tb[2 * j]);\n                dd[j]',
         '        }\n    }\n    for (x = hi + 1; x < t->wout; x++)\n        dst[x]', 'ea2d7967', 'replace', HS_Y),
        ('            #pragma MUST_ITERATE(1, HSCALE_PIECE, 1)\n            for (j = 0; j < n; j++) {\n'
         '                long long e = _mem8_const(&tb[2 * j]);\n                long long p',
         '        }\n    }\n    for (x = hi + 1; x < t->wout; x++) {', 'afae002a', 'replace', HS_UV),
    ],
    'c64avc_mc.c': [
        ('static C64_NOINLINE void apply_wp_luma(', '    int x, y;\n    if (log2_wd >= 1) {', '106a10d4', 'before', WP),
        ('                                       int32_t weight, int32_t offset, int log2_wd)\n{\n',
         'static C64_NOINLINE void apply_wp_chroma_nv12(', '6777359e', 'body',
         '    if (wp_rows(dst, stride, w, h, weight, offset, weight, offset, log2_wd))\n        return;\n'),
        ('                                              int32_t w_cr, int32_t o_cr, int log2_wd)\n{\n',
         '/*\n * Motion-compensate one partition', '8d7429a9', 'body',
         '    if (wp_rows(dst_uv, stride, 2 * cw, ch, w_cb, o_cb, w_cr, o_cr, log2_wd))\n        return;\n'),
    ],
    'c64avc_dec.c': [
        ('    while (i + 2u < len) {', '\n}\n', '14faf779', 'before', SCAN),
    ],
    'c64avc_intra.c': [
        ('    for (y = 0; y < 16; y++) {\n        int32_t v0 = a + c * (y - 7)', '/* Cold helper (in .text SDRAM): Intra_Chroma', '90c7799a', 'before', PLANE),
        ('    for (y = 0; y < 8; y++) {\n        int32_t u0 = a[0] + c[0] * (y - 3)', '\n}\n', 'b7b1c18f', 'before', PLANE_UV),
    ],
    'c64avc_cabac.c': [
        ('#define NORM_SHIFT(r) ((uint32_t)_lmbd(', '#elif defined(__GNUC__)', '7d8c3a5f', 'replace', NORM),
        ('#define CAB_FETCH(w) do { (w) = _swap4(', '#define CAB_MERGE(w)', 'c47e5b18', 'replace', FETCH),
        ('    /* 9.3.1.1 */\n    for (i = 0; i < 460; i++) {', '    c->overflow = 0;\n    c->sdram_ptr', '569177b3', 'replace', CTX),
        ('HOT_STATIC int cabac_consumed_past_end(', 'const c64avc_cabac_t *c)', '95e21c1e', 'replace',
         'static __inline__ __attribute__((always_inline)) int cabac_consumed_past_end('),
        ('        for (i = 0; i < 16; i++) {\n            refs[i] = 0;', '        ref[0] = ref[1]', 'f643b6ce', 'replace', REFS0),
        ('                for (y = 0; y < h4; y++) {\n                    for (x = 0; x < w4; x++) {\n                        refs[r0',
         '            }\n        }\n        mvp_grid_init(', '3070da27', 'replace', REFS),
        ('    const uint32_t mv = mvp_pskip(dec, mb_x, na, nb);\n', '    return cabac_consumed', '6d0f70f1', 'replace', PSKIP),
    ],
    'libc_min.c': [('    /* unaligned doublewords, 256 (2 KB)', '    if (n & 4) {', 'a6cdf5f4', 'before', MEMSET)],
    'libc_gcc.c': [('    for (; n >= 32u;', '    for (; n >= 4u;', 'c8bc358f', 'before', MEMCPY)],
}


def apply(name, text, check=True):
    for first, end, want, how, new in EDITS.get(name, ()):
        if text.count(first) != 1:
            raise SystemExit(f'kernels/glue.py: {name}: "{first.strip().splitlines()[0][:60]}" is there {text.count(first)} times')
        i = text.index(first)
        j = text.find(end, i + len(first))
        if j < 0:
            raise SystemExit(f'kernels/glue.py: {name}: "{end.strip().splitlines()[0][:60]}", the end of the C at '
                             f'"{first.strip().splitlines()[0][:60]}", is not there')
        region = text[i:j]
        got = hashlib.sha256(region.encode()).hexdigest()[:8]
        if got != want:
            msg = f'kernels/glue.py: {name}: the C at "{first.strip().splitlines()[0][:60]}" is not the text its kernel was written from ({got})'
            if check:
                raise SystemExit(msg)
            print(msg)
        if how == 'replace':
            region = new
        elif how == 'before':
            region = new + region
        elif how == 'body':
            region = first + new + region[len(first):]
        text = text[:i] + region + text[j:]
    return text


if __name__ == '__main__':          # print the hashes: glue.py FILE.c...
    import sys
    for f in sys.argv[1:]:
        apply(f.rsplit('/', 1)[-1], open(f, encoding='utf-8').read(), False)
