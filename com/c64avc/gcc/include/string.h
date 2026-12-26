/* The libc functions the blob uses (libc_gcc.c, shim/c64x/libc_min.c); there is no C library in this build. */
#ifndef GCC_STRING_H
#define GCC_STRING_H
#include <stddef.h>
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
#endif
