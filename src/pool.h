/* D14: small blocks come from one region in pages of one size each, which is several times quicker than the C library. Everything else, and
 * everything once the region is full, still comes from the library: pool_free knows the difference by the address. One thread only. */
#ifndef POOL_H
#define POOL_H
#include <stdlib.h>
#include <stddef.h>
void *pool_malloc(size_t n), *pool_calloc(size_t k, size_t n), *pool_realloc(void *p, size_t n); void pool_free(void *p);
#if !defined(__SANITIZE_ADDRESS__) && !defined(POOL_OFF)        /* the sanitizer has to see every block */
#define malloc(n) pool_malloc(n)
#define calloc(k, n) pool_calloc(k, n)
#define realloc(p, n) pool_realloc(p, n)
#define free(p) pool_free(p)
#endif
#endif
