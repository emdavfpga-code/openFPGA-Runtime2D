#define POOL_OFF
#include "pool.h"
#include <stdint.h>
#include <string.h>
#define REGION (6u << 20)
#define PAGE 4096u
#define TOP 1024u                                   /* the largest small block */
typedef struct Fre { struct Fre *next; } Fre;
static uint8_t *base; static size_t pages; static int off; static uint8_t class_of[REGION / PAGE]; static Fre *list[TOP / 16 + 1];
static int refill(unsigned c) {                     /* cut one more page into blocks of c * 16 bytes */
    if (off) return 0;
    if (!base) { uint8_t *m = malloc(REGION + PAGE); if (!m) { off = 1; return 0; } base = (uint8_t *)(((uintptr_t)m + PAGE - 1) & ~(uintptr_t)(PAGE - 1)); }
    if (pages == REGION / PAGE) return 0;
    uint8_t *p = base + pages * PAGE; class_of[pages++] = (uint8_t)c; Fre *l = 0;
    for (unsigned z = c * 16, i = PAGE / z; i--;) { Fre *f = (Fre *)(void *)(p + i * z); f->next = l; l = f; }
    list[c] = l; return 1;
}
void *pool_malloc(size_t n) {
    if (n <= TOP) { unsigned c = n ? (unsigned)(n + 15) >> 4 : 1; Fre *f = list[c]; if (f || (refill(c) && (f = list[c]))) { list[c] = f->next; return f; } }
    return malloc(n);
}
void *pool_calloc(size_t k, size_t n) {
    if (k <= TOP && n <= TOP && k * n <= TOP) { size_t z = (k * n + 7) & ~(size_t)7; void *p = pool_malloc(z); if (p) { if (z <= 128) { uint32_t *w = p, *e = (uint32_t *)(void *)((char *)p + z); while (w < e) { w[0] = 0; w[1] = 0; w += 2; } } else memset(p, 0, z); } return p; }
    return calloc(k, n);
}
static inline int ours(const void *p) { return base && (size_t)((const uint8_t *)p - base) < REGION; }
void pool_free(void *p) {
    if (!p) return; if (!ours(p)) { free(p); return; }
    unsigned c = class_of[(size_t)((uint8_t *)p - base) / PAGE]; Fre *f = p; f->next = list[c]; list[c] = f;
}
void *pool_realloc(void *p, size_t n) {
    if (!p) return pool_malloc(n); if (!ours(p)) return realloc(p, n);
    size_t z = class_of[(size_t)((uint8_t *)p - base) / PAGE] * 16u; if (n && n <= z) return p;
    void *q = pool_malloc(n); if (!q) return 0; memcpy(q, p, n < z ? n : z); pool_free(p); return q;
}
