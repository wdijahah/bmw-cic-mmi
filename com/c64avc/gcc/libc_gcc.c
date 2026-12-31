/* What TI's rts6400.lib gives the TI build and libc_min.c lacks: memcpy (and GCC may call memcmp). */
#include <stddef.h>
#include <stdint.h>
#include <c6x.h>

void *memcpy(void *restrict dst, const void *restrict src, size_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (; n >= 32u; n -= 32u, d += 32, s += 32) {
        uint64_t a = _mem8_const(s), b = _mem8_const(s + 8), c = _mem8_const(s + 16), e = _mem8_const(s + 24);
        _mem8(d) = a;
        _mem8(d + 8) = b;
        _mem8(d + 16) = c;
        _mem8(d + 24) = e;
    }
    for (; n >= 4u; n -= 4u, d += 4, s += 4)
        _mem4(d) = _mem4_const(s);
    while (n--)
        *d++ = *s++;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *p = (const uint8_t *)a, *q = (const uint8_t *)b;
    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p - *q;
    return 0;
}
