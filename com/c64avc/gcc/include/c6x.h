/*
 * TI's <c6x.h> intrinsics for GCC's C6000 port, plain C64x: only the ones the decoder and the shim use.
 * The semantics are those of shim/c64x/c6x_host.h (the PC models), exercised by the decoding tests in ../README.md.
 *
 * GCC has built-ins for a few of them only (add2, sub2, avgu4 ...). The rest is inline assembly on the A side. GCC
 * issues an asm statement alone and after every pending delay slot, and the .M ones carry their own NOPs, so this is
 * correct but slow. The loops where that matters are in ../kernels.
 */
#ifndef GCC_C6X_H
#define GCC_C6X_H
#include <stdint.h>

#define C6X_FN static inline __attribute__((always_inline))

typedef uint64_t __attribute__((may_alias, aligned(1))) c6x_u64_u;
typedef uint64_t __attribute__((may_alias, aligned(8))) c6x_u64_a;
typedef uint32_t __attribute__((may_alias, aligned(1))) c6x_u32_u;
typedef uint32_t __attribute__((may_alias, aligned(4))) c6x_u32_a;
typedef uint16_t __attribute__((may_alias, aligned(1))) c6x_u16_u;
typedef uint16_t __attribute__((may_alias, aligned(2))) c6x_u16_a;
typedef double __attribute__((may_alias, aligned(1))) c6x_f64_u;
typedef double __attribute__((may_alias, aligned(8))) c6x_f64_a;

#define _mem8(p)         (*(c6x_u64_u *)(p))
#define _mem8_const(p)   (*(const c6x_u64_u *)(p))
#define _amem8(p)        (*(c6x_u64_a *)(p))
#define _amem8_const(p)  (*(const c6x_u64_a *)(p))
#define _memd8_const(p)  (*(const c6x_f64_u *)(p))
#define _amemd8_const(p) (*(const c6x_f64_a *)(p))
#define _mem4(p)         (*(c6x_u32_u *)(p))
#define _mem4_const(p)   (*(const c6x_u32_u *)(p))
#define _amem4(p)        (*(c6x_u32_a *)(p))
#define _amem4_const(p)  (*(const c6x_u32_a *)(p))
#define _mem2(p)         (*(c6x_u16_u *)(p))
#define _amem2(p)        (*(c6x_u16_a *)(p))
#define _amem2_const(p)  (*(const c6x_u16_a *)(p))

typedef union { uint64_t ll; double d; struct { uint32_t lo, hi; } w; } c6x_pair_t;
C6X_FN uint32_t _hill(uint64_t x) { c6x_pair_t u; u.ll = x; return u.w.hi; }
C6X_FN uint32_t _loll(uint64_t x) { c6x_pair_t u; u.ll = x; return u.w.lo; }
C6X_FN uint32_t _hi(double x) { c6x_pair_t u; u.d = x; return u.w.hi; }
C6X_FN uint32_t _lo(double x) { c6x_pair_t u; u.d = x; return u.w.lo; }
C6X_FN int64_t _itoll(uint32_t hi, uint32_t lo) { c6x_pair_t u; u.w.hi = hi; u.w.lo = lo; return (int64_t)u.ll; }
#define _symval(p) ((void *)(p))

#define C6X_1(name, unit, tail, tr, ta) \
    C6X_FN tr _##name(ta a) { tr r; __asm__(#name "\t." unit "\t%1, %0" tail : "=a"(r) : "a"(a)); return r; }
#define C6X_2(name, unit, tail, tr, ta, tb) \
    C6X_FN tr _##name(ta a, tb b) { tr r; __asm__(#name "\t." unit "\t%1, %2, %0" tail : "=a"(r) : "a"(a), "a"(b)); return r; }
/* the shift count or select bit comes first or second in the assembly, as the instruction wants it */
#define NOP1 "\n\tnop\t1"
#define NOP3 "\n\tnop\t3"

/* GCC built-ins */
typedef short __attribute__((vector_size(4))) c6x_v2hi;
typedef signed char __attribute__((vector_size(4))) c6x_v4qi;
typedef unsigned char __attribute__((vector_size(4))) c6x_v4uqi;
C6X_FN int _add2(int a, int b) { return (int)((c6x_v2hi)a + (c6x_v2hi)b); }
C6X_FN int _sub2(int a, int b) { return (int)((c6x_v2hi)a - (c6x_v2hi)b); }
C6X_FN int _add4(int a, int b) { return (int)((c6x_v4qi)a + (c6x_v4qi)b); }
C6X_FN int _sub4(int a, int b) { return (int)((c6x_v4qi)a - (c6x_v4qi)b); }
C6X_FN int _sadd2(int a, int b) { return (int)__builtin_c6x_sadd2((c6x_v2hi)a, (c6x_v2hi)b); }
C6X_FN uint32_t _saddu4(uint32_t a, uint32_t b) { return (uint32_t)__builtin_c6x_saddu4((c6x_v4uqi)a, (c6x_v4uqi)b); }
C6X_FN uint32_t _avgu4(uint32_t a, uint32_t b) { return (uint32_t)__builtin_c6x_avgu4((c6x_v4uqi)a, (c6x_v4uqi)b); }
C6X_FN int _abs(int a) { return __builtin_c6x_abs(a); }

/* plain C that GCC maps to one instruction or two */
C6X_FN uint32_t _rotl(uint32_t a, uint32_t s) { s &= 31u; return (a << s) | (a >> ((32u - s) & 31u)); }
C6X_FN int _ext(int x, uint32_t l, uint32_t r) { return (int)((uint32_t)x << l) >> r; }
C6X_FN uint32_t _extu(uint32_t x, uint32_t l, uint32_t r) { return (x << l) >> r; }
C6X_FN uint32_t _pack2(uint32_t a, uint32_t b) { return a << 16 | (b & 0xffffu); }
C6X_FN int _mpy(int a, int b) { return (int)(int16_t)a * (int16_t)b; }
C6X_FN int _mpysu(int a, uint32_t b) { return (int)(int16_t)a * (int)(uint16_t)b; }

/* one cycle */
C6X_1(unpklu4, "s1", "", uint32_t, uint32_t)
C6X_1(unpkhu4, "s1", "", uint32_t, uint32_t)
C6X_1(swap4, "l1", "", uint32_t, uint32_t)
C6X_2(packh2, "s1", "", uint32_t, uint32_t, uint32_t)
C6X_2(packlh2, "s1", "", uint32_t, uint32_t, uint32_t)
C6X_2(packhl2, "s1", "", uint32_t, uint32_t, uint32_t)
C6X_2(packl4, "l1", "", uint32_t, uint32_t, uint32_t)
C6X_2(packh4, "l1", "", uint32_t, uint32_t, uint32_t)
C6X_2(spacku4, "s1", "", uint32_t, int, int)
C6X_2(spack2, "s1", "", int, int, int)
C6X_2(shr2, "s1", "", int, int, uint32_t)
C6X_2(shru2, "s1", "", uint32_t, uint32_t, uint32_t)
C6X_2(max2, "l1", "", int, int, int)
C6X_2(min2, "l1", "", int, int, int)
C6X_2(maxu4, "l1", "", uint32_t, uint32_t, uint32_t)
C6X_2(minu4, "l1", "", uint32_t, uint32_t, uint32_t)
C6X_2(subabs4, "l1", "", int, uint32_t, uint32_t)
C6X_2(cmpeq2, "s1", "", int, int, int)
C6X_2(cmpeq4, "s1", "", int, int, int)
C6X_2(cmpgtu4, "s1", "", uint32_t, uint32_t, uint32_t)
C6X_2(shlmb, "l1", "", uint32_t, uint32_t, uint32_t)
C6X_2(shrmb, "l1", "", uint32_t, uint32_t, uint32_t)
/* clz is LMBD in GCC's machine description */
C6X_FN uint32_t _lmbd1(uint32_t x) { return x ? (uint32_t)__builtin_clz(x) : 32u; }
#define _lmbd(bit, x) _lmbd1((bit) ? (uint32_t)(x) : ~(uint32_t)(x))
/* .M: one or three delay slots */
C6X_1(xpnd4, "m1", NOP1, uint32_t, uint32_t)
C6X_1(bitr, "m1", NOP1, uint32_t, uint32_t)
C6X_1(deal, "m1", NOP1, uint32_t, uint32_t)
C6X_2(dotp2, "m1", NOP3, int, int, int)
C6X_2(dotpn2, "m1", NOP3, int, int, int)
C6X_2(dotpu4, "m1", NOP3, uint32_t, uint32_t, uint32_t)
C6X_2(dotpsu4, "m1", NOP3, int, int, uint32_t)
C6X_FN int64_t _mpyu4ll(uint32_t a, uint32_t b)
{ int64_t r; __asm__("mpyu4\t.m1\t%1, %2, %0" NOP3 : "=a"(r) : "a"(a), "a"(b)); return r; }
C6X_FN int64_t _mpy2ll(int a, int b)
{ int64_t r; __asm__("mpy2\t.m1\t%1, %2, %0" NOP3 : "=a"(r) : "a"(a), "a"(b)); return r; }
C6X_2(mpyhir, "m1", NOP3, int, int, int)
C6X_2(mpylir, "m1", NOP3, int, int, int)

/* the control status register; ti2gcc.py turns the sources' "CSR = x" into c6x_set_csr(x) */
C6X_FN uint32_t c6x_get_csr(void)
{ uint32_t r; __asm__ volatile("mvc\t.s2\tCSR, %0" : "=b"(r) : : "memory"); return r; }
C6X_FN void c6x_set_csr(uint32_t v)
{ __asm__ volatile("mvc\t.s2\t%0, CSR" : : "b"(v) : "memory"); }
#define CSR c6x_get_csr()
#endif
