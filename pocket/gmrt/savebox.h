/* Keeps a game's saved files together in one Pocket save slot (256 KB).
 * Layout: "EMSV", u32 used bytes, u32 checksum, then per file: u8 name length, name, u32 size, data. Plain C, tested on the PC.
 * Only when files no longer fit are they packed: then the top bit of the size is set, and the data is u32 real size and packed bytes. */
#ifndef SAVEBOX_H
#define SAVEBOX_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
enum { BOX_SIZE = 256 * 1024, BOX_HEAD = 12 };
#define BOX_PACKED 0x80000000u
typedef struct { uint8_t *d; uint32_t n; } Box;             /* d: BOX_SIZE bytes; n: bytes used, heading included */
static uint32_t box_g(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void box_p(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static uint32_t box_sum(const uint8_t *p, uint32_t n) { uint32_t h = 2166136261u; while (n--) h = (h ^ *p++) * 16777619u; return h; }
static uint32_t box_find(const Box *b, const char *name, uint32_t *size, uint32_t *start) {     /* offset of the data, 0 = not there */
    uint32_t p = BOX_HEAD, L = (uint32_t)strlen(name);
    while (p < b->n) { uint32_t s = p, l = b->d[p++]; if (b->n - p < l + 4) return 0; const uint8_t *q = b->d + p; uint32_t z = box_g(q + l) & ~BOX_PACKED; p += l + 4; if (b->n - p < z) return 0; if (l == L && !memcmp(q, name, l)) { *size = z; if (start) *start = s; return p; } p += z; }
    return 0;
}
/* call after filling d from the slot; anything damaged or empty becomes an empty box. 1 = good contents, 0 = empty or damaged */
static int box_open(Box *b) {
    b->n = box_g(b->d + 4); if (!memcmp(b->d, "EMSV", 4) && b->n >= BOX_HEAD && b->n <= BOX_SIZE && box_g(b->d + 8) == box_sum(b->d + BOX_HEAD, b->n - BOX_HEAD)) return 1;
    memcpy(b->d, "EMSV", 4); b->n = BOX_HEAD; box_p(b->d + 4, b->n); box_p(b->d + 8, box_sum(b->d + BOX_HEAD, 0)); return 0;
}
static void box_seal(Box *b) { memset(b->d + b->n, 0, BOX_SIZE - b->n); box_p(b->d + 4, b->n); box_p(b->d + 8, box_sum(b->d + BOX_HEAD, b->n - BOX_HEAD)); }
static int box_cut(Box *b, const char *name) { uint32_t z, s, p = box_find(b, name, &z, &s); if (!p) return -1; memmove(b->d + s, b->d + p + z, b->n - p - z); b->n -= p + z - s; return 0; }
static int box_del(Box *b, const char *name) { if (box_cut(b, name)) return -1; box_seal(b); return 0; }
/* c < 128: c + 1 bytes follow; else c - 124 bytes again from u16 back. Answers the packed size, 0 = not smaller than n */
static uint32_t box_pack(const uint8_t *s, uint32_t n, uint8_t *o) {
    uint32_t *h = malloc(4096 * sizeof *h), i = 0, from = 0, k = 0; if (!h) return 0; memset(h, 255, 4096 * sizeof *h);
    for (;;) {
        uint32_t m = 0, at = 0;
        if (i + 4 <= n) { uint32_t v = box_g(s + i), *e = &h[v * 2654435761u >> 20]; at = *e; *e = i; if (at != ~0u && i - at < 65536) while (m < 131 && i + m < n && s[at + m] == s[i + m]) m++; }
        if (m < 4 && i < n) { i++; continue; }
        while (from < i) { uint32_t r = i - from > 128 ? 128 : i - from; if (k + r + 5 > n) { free(h); return 0; } o[k++] = (uint8_t)(r - 1); memcpy(o + k, s + from, r); k += r; from += r; }
        if (i >= n) break; if (k + 5 > n) { free(h); return 0; } o[k++] = (uint8_t)(m + 124); o[k++] = (uint8_t)(i - at); o[k++] = (uint8_t)((i - at) >> 8); i += m; from = i;
    }
    free(h); return k;
}
static int box_unpack(const uint8_t *s, uint32_t n, uint8_t *o, uint32_t want) {        /* 1 = good */
    uint32_t p = 0, k = 0;
    while (p < n) {
        uint32_t c = s[p++]; if (c < 128) { c++; if (n - p < c || want - k < c) return 0; memcpy(o + k, s + p, c); p += c; k += c; continue; }
        if (n - p < 2) return 0; uint32_t back = s[p] | (uint32_t)s[p + 1] << 8; p += 2; c -= 124; if (!back || back > k || want - k < c) return 0; while (c--) { o[k] = o[k - back]; k++; }
    }
    return k == want;
}
static uint8_t *box_get(const Box *b, const char *name, uint32_t *len) {        /* a copy with a zero behind it, to be freed by the caller; 0 = not there */
    uint32_t z, p = box_find(b, name, &z, 0), n; if (!p) return 0; int packed = b->d[p - 1] >> 7; n = z;
    if (packed) { if (z < 4 || (n = box_g(b->d + p)) > BOX_SIZE) return 0; } uint8_t *d = malloc(n + 1); if (!d) return 0;
    if (packed) { if (!box_unpack(b->d + p + 4, z - 4, d, n)) { free(d); return 0; } } else memcpy(d, b->d + p, n);
    d[n] = 0; *len = n; return d;
}
static uint32_t box_add(uint8_t *q, const char *name, uint32_t L, uint32_t size, const void *d, uint32_t len) { *q++ = (uint8_t)L; memmove(q, name, L); q += L; box_p(q, size); if (len) memmove(q + 4, d, len); return L + 5 + len; }
static int box_squeeze(Box *b, const char *not, uint32_t L0) {      /* pack every file that is not packed yet, but not the one about to be replaced: into a new buffer first */
    uint8_t *t = malloc(BOX_SIZE + 4); uint32_t p = BOX_HEAD, k = 0; if (!t) return -1;
    while (p < b->n) {
        uint32_t s = p, L = b->d[p], z = box_g(b->d + p + 1 + L), n = z & ~BOX_PACKED, m = 0; const uint8_t *nm = b->d + p + 1, *d = nm + L + 4; p += L + 5 + n;
        if (!(z & BOX_PACKED) && n > 64 && !(L == L0 && !memcmp(nm, not, L))) { m = box_pack(d, n, t + 4); if (m && m + 4 < n) { box_p(t, n); m += 4; } else m = 0; }
        k += m ? box_add(b->d + BOX_HEAD + k, (const char *)nm, L, m | BOX_PACKED, t, m) : (memmove(b->d + BOX_HEAD + k, b->d + s, p - s), p - s);
    }
    b->n = BOX_HEAD + k; free(t); return 0;
}
static int box_put(Box *b, const char *name, const void *d, uint32_t len) {                     /* on failure the old file stays */
    uint32_t L = (uint32_t)strlen(name), z, s, p = box_find(b, name, &z, &s), old = p ? p + z - s : 0, size = len; uint8_t *t = 0; if (!L || L > 200 || len > BOX_SIZE) return -1;
    if (b->n - old + L + 5 + len > BOX_SIZE) {
        int bad = box_squeeze(b, name, L); p = box_find(b, name, &z, &s); old = p ? p + z - s : 0;
        if (bad || b->n - old + L + 5 + len > BOX_SIZE) { uint32_t m = 0; if (len > 64 && (t = malloc(len + 4)) && (m = box_pack(d, len, t + 4))) { box_p(t, len); d = t; len = m + 4; size = len | BOX_PACKED; } if (!m || b->n - old + L + 5 + len > BOX_SIZE) { free(t); box_seal(b); return -1; } }
    }
    if (p) box_cut(b, name); b->n += box_add(b->d + b->n, name, L, size, d, len); free(t); box_seal(b); return 0;
}
#endif
