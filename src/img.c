/* Texture page decoding (section 3.3): PNG, GameMaker QOI and BZ2-packed QOI.
 * The file is unpacked in small pieces straight into the picture. A picture starts as one byte per
 * pixel with a palette and grows to 32 bits only when a 257th colour turns up. */
#include "gm.h"
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t c; int32_t k; } Slot;      /* colour and palette place + 1 (0 = free) */
struct Bz; struct Png;
typedef struct {
    Image *o; uint32_t n, total;                    /* pixels done, pixels wanted */
    uint32_t last; int lastk;
    const uint8_t *p, *e; struct Bz *bz; struct Png *png;
    char *err; int errsize; jmp_buf jb;
    Slot h[512]; ImgRow row; void *ctx; uint32_t *line, lx;     /* line: the picture has many colours and goes out row by row */
} Dec;

#if defined(__GNUC__)
__attribute__((noreturn, format(printf, 2, 3)))
#endif
static void bad(Dec *d, const char *f, ...) { va_list a; va_start(a, f); if (d->err && d->errsize > 0) vsnprintf(d->err, d->errsize, f, a); va_end(a); longjmp(d->jb, 1); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* ---------- picture building ---------- */
static void rows(Dec *d) {                          /* from now on row by row, starting with what has been decoded */
    Image *o = d->o; uint32_t w = (uint32_t)o->w, y = 0; if (!(d->line = malloc(w * 4))) bad(d, "not enough memory for a row of a picture");
    for (uint32_t i = 0; i < d->n; i++) { d->line[d->lx++] = o->pal[o->idx[i]]; if (d->lx == w) { d->lx = 0; d->row(d->ctx, o, (int)y++, d->line); } }
    free(o->idx); o->idx = 0; o->npal = 0;
}
static void line(Dec *d, uint32_t c, uint32_t n) {
    uint32_t w = (uint32_t)d->o->w;
    while (n) { uint32_t k = w - d->lx, *q = d->line + d->lx; if (k > n) k = n; n -= k; d->n += k; d->lx += k; do *q++ = c; while (--k); if (d->lx == w) { d->lx = 0; d->row(d->ctx, d->o, (int)(d->n / w) - 1, d->line); } }
}
static void begin(Dec *d, int w, int h) {
    d->o->w = w; d->o->h = h; d->total = (uint32_t)w * h; d->lastk = -1;
    if (!(d->o->idx = malloc(d->total)) && d->row) { rows(d); return; }
    if (!d->o->idx) bad(d, "not enough memory for a %dx%d picture", w, h);
}
static void widen(Dec *d) {                         /* more than 256 colours: change to 32 bits in place, last pixel first */
    if (d->row) { rows(d); return; }
    Image *o = d->o; uint32_t *q = realloc(o->idx, (size_t)d->total * 4);      /* total is 2^28 at most */
    if (!q) bad(d, "not enough memory for a %dx%d picture with more than 256 colours", o->w, o->h);
    const uint8_t *s = (const uint8_t *)q; o->px = q; o->idx = 0;
    for (uint32_t i = d->n; i--;) { uint8_t k = s[i]; q[i] = o->pal[k]; }
    o->npal = 0;
}
static int colour(Dec *d, uint32_t c) {             /* palette place, or -1 if the picture is 32-bit (now) */
    Image *o = d->o; if (o->px || d->line) return -1;
    uint32_t i = c * 0x9E3779B1u >> 23; while (d->h[i].k && d->h[i].c != c) i = (i + 1) & 511;
    if (!d->h[i].k) { if (o->npal == 256) { widen(d); return -1; } o->pal[o->npal++] = c; d->h[i].c = c; d->h[i].k = o->npal; }
    return d->h[i].k - 1;
}
/* n equal pixels. The caller has checked that they fit. */
static inline void put(Dec *d, uint32_t c, uint32_t n) {
    if (!(c >> 24)) c = 0;
    if (d->line) { line(d, c, n); return; }
    Image *o = d->o; int k = d->lastk;
    if (!o->px && (k < 0 || c != d->last)) { k = colour(d, c); d->last = c; d->lastk = k; if (d->line) { line(d, c, n); return; } }
    if (o->px) { uint32_t *q = o->px + d->n; d->n += n; do *q++ = c; while (--n); }
    else if (n == 1) o->idx[d->n++] = (uint8_t)k;
    else { memset(o->idx + d->n, k, n); d->n += n; }
}

/* ---------- bzip2 ---------- */
typedef struct Bz {
    const uint8_t *p, *e; uint32_t bb; int nb;
    uint32_t cap, left, pos, crc, want; int prev, run;     /* block being output */
    int done, blocks;
    uint32_t limit[6][22], base[6][22]; uint16_t perm[6][258], fast[6][512];
    uint8_t sel[18002], out[4096]; uint32_t crct[256];
    uint32_t tt[];                                  /* low 8 bits: byte, high 24: next */
} Bz;
static inline uint32_t bits(Dec *d, Bz *z, int n) {  /* n up to 24 */
    while (z->nb < n) { if (z->p >= z->e) bad(d, "the bzip2 data is cut short"); z->bb = z->bb << 8 | *z->p++; z->nb += 8; }
    z->nb -= n; return z->bb >> z->nb & ((1u << n) - 1);
}
static Bz *bz_open(Dec *d, const uint8_t *p, const uint8_t *e) {
    if (e - p < 14 || memcmp(p, "BZh", 3) || p[3] < '1' || p[3] > '9') bad(d, "the bzip2 header is wrong");
    uint32_t cap = (p[3] - '0') * 100000u; Bz *z = malloc(sizeof *z + cap * 4);
    if (!z) bad(d, "not enough memory to unpack bzip2 data");
    d->bz = z; memset(z, 0, offsetof(Bz, sel)); z->cap = cap; z->p = p + 4; z->e = e;
    for (uint32_t i = 0; i < 256; i++) { uint32_t c = i << 24; for (int k = 0; k < 8; k++) c = c << 1 ^ (c >> 31 ? 0x04C11DB7u : 0); z->crct[i] = c; }
    return z;
}
static int bz_sym(Dec *d, Bz *z, int t) {
    while (z->nb < 20 && z->p < z->e) { z->bb = z->bb << 8 | *z->p++; z->nb += 8; }     /* bb keeps at most 27 useful bits */
    uint32_t v = z->nb >= 20 ? z->bb >> (z->nb - 20) & 0xFFFFF : z->bb << (20 - z->nb) & 0xFFFFF;
    int f = z->fast[t][v >> 11], l, s;
    if (f) { l = f >> 9; s = f & 511; }
    else { l = 10; while (l <= 20 && v >> (20 - l) >= z->limit[t][l]) l++; if (l > 20) bad(d, "damaged bzip2 data (code)"); s = z->perm[t][(v >> (20 - l)) - z->base[t][l]]; }
    if (l > z->nb) bad(d, "the bzip2 data is cut short");
    z->nb -= l; return s;
}
static int bz_block(Dec *d, Bz *z) {                /* 0 = end of data */
    uint32_t a = bits(d, z, 24), b = bits(d, z, 24);
    if (a == 0x177245 && b == 0x385090) return 0;
    if (a != 0x314159 || b != 0x265359) bad(d, "damaged bzip2 data (block start)");
    z->want = bits(d, z, 16) << 16; z->want |= bits(d, z, 16); z->crc = ~0u;
    if (bits(d, z, 1)) bad(d, "old randomised bzip2 data is not supported");
    uint32_t orig = bits(d, z, 24), map = bits(d, z, 16); uint8_t mtf[256]; int ns = 0;
    for (int i = 0; i < 16; i++) if (map >> (15 - i) & 1) { uint32_t m = bits(d, z, 16); for (int k = 0; k < 16; k++) if (m >> (15 - k) & 1) mtf[ns++] = (uint8_t)(i * 16 + k); }
    int alpha = ns + 2, nt = bits(d, z, 3), nsel = bits(d, z, 15); uint8_t ord[6] = { 0, 1, 2, 3, 4, 5 };
    if (!ns || nt < 2 || nt > 6 || !nsel) bad(d, "damaged bzip2 data (tables)");
    for (int i = 0; i < nsel; i++) { int k = 0; while (bits(d, z, 1)) if (++k >= nt) bad(d, "damaged bzip2 data (selectors)"); uint8_t t = ord[k]; for (; k; k--) ord[k] = ord[k-1]; ord[0] = t; if (i < 18002) z->sel[i] = t; }
    if (nsel > 18002) nsel = 18002;
    for (int t = 0; t < nt; t++) {
        uint8_t len[258]; int l = bits(d, z, 5), n = 0; uint32_t code = 0; memset(z->fast[t], 0, sizeof z->fast[t]);
        for (int i = 0; i < alpha; i++) { for (;;) { if (l < 1 || l > 20) bad(d, "damaged bzip2 data (lengths)"); if (!bits(d, z, 1)) break; l += bits(d, z, 1) ? -1 : 1; } len[i] = (uint8_t)l; }
        for (l = 1; l <= 20; l++) {                 /* canonical codes: length l covers code values from base+n up to limit */
            z->base[t][l] = code - n;
            for (int i = 0; i < alpha; i++) if (len[i] == l) {
                if (code >> l) bad(d, "damaged bzip2 data (codes)");
                z->perm[t][n++] = (uint16_t)i; if (l <= 9) for (uint32_t k = 0; k < 1u << (9 - l); k++) z->fast[t][(code << (9 - l)) + k] = (uint16_t)(l << 9 | i);
                code++;
            }
            z->limit[t][l] = code; code <<= 1;
        }
    }
    uint32_t cnt[256] = {0}, n = 0, rn = 0, rb = 1, *tt = z->tt; int s = 0, left = 0, t = 0;
    for (;;) {
        if (!left) { if (s >= nsel) bad(d, "damaged bzip2 data (too few selectors)"); t = z->sel[s++]; left = 50; }
        left--; int y = bz_sym(d, z, t);
        if (y < 2) { if (rb > z->cap) bad(d, "damaged bzip2 data (run)"); rn += rb << y; rb <<= 1; continue; }
        if (rn) { if (rn > z->cap - n) bad(d, "damaged bzip2 data (block too long)"); uint8_t c = mtf[0]; cnt[c] += rn; while (rn) { tt[n++] = c; rn--; } }
        rb = 1; if (y == alpha - 1) break;
        if (n >= z->cap) bad(d, "damaged bzip2 data (block too long)");
        uint8_t c = mtf[y-1]; if (y > 40) memmove(mtf + 1, mtf, y - 1); else for (int i = y - 1; i; i--) mtf[i] = mtf[i-1];
        mtf[0] = c; cnt[c]++; tt[n++] = c;
    }
    if (orig >= n) bad(d, "damaged bzip2 data (start)");
    for (uint32_t i = 0, k = 0; i < 256; i++) { uint32_t c = cnt[i]; cnt[i] = k; k += c; }
    for (uint32_t i = 0; i < n; i++) tt[cnt[tt[i] & 255]++] |= i << 8;
    z->pos = tt[orig] >> 8; z->left = n; z->prev = -1; z->run = 0; z->blocks++; return 1;
}
static void bz_more(Dec *d) {                       /* refill d->p from the next unpacked bytes */
    Bz *z = d->bz; uint8_t *o = z->out, *e = o + sizeof z->out; uint32_t crc, pos; const uint32_t *tt = z->tt;
    while (o == z->out && !z->done) {
        if (!z->left && !bz_block(d, z)) { z->done = 1; break; }
        crc = z->crc; pos = z->pos; uint32_t left = z->left; int prev = z->prev, run = z->run;
        while (left && e - o >= 256) {
            uint32_t v = tt[pos]; uint8_t c = v & 255; pos = v >> 8; left--;
            if (run == 4) { run = 0; for (int k = c; k--;) { *o++ = (uint8_t)prev; crc = crc << 8 ^ z->crct[crc >> 24 ^ (uint8_t)prev]; } prev = -1; continue; }
            run = c == prev ? run + 1 : 1; prev = c; *o++ = c; crc = crc << 8 ^ z->crct[crc >> 24 ^ c];
        }
        z->crc = crc; z->pos = pos; z->left = left; z->prev = prev; z->run = run;
        if (!left && ~crc != z->want) bad(d, "damaged bzip2 data (checksum)");
    }
    d->p = z->out; d->e = o;
}

/* ---------- GameMaker QOI ---------- */
static void qoi(Dec *d) {
    uint32_t tab[64] = {0}, r = 0, g = 0, b = 0, a = 255, c = 0xFF000000u, total = d->total; const uint8_t *p = d->p, *e = d->e;
#define GET(v) do { if (p == e) { d->p = p; if (d->bz) bz_more(d); p = d->p; e = d->e; if (p == e) bad(d, "the picture data is cut short after %u of %u pixels", (unsigned)d->n, (unsigned)total); } v = *p++; } while (0)
    while (d->n < total) {
        uint32_t x, y, n = 1; GET(x);
        if (x < 0x40) { c = tab[x]; r = c & 255; g = c >> 8 & 255; b = c >> 16 & 255; a = c >> 24; put(d, c, 1); continue; }
        if (x < 0x80) { n = (x & 31) + 1; if (x & 32) { GET(y); n = ((x & 31) << 8 | y) + 33; } if (n > total - d->n) n = total - d->n; put(d, c, n); continue; }
#define SX(v, k) ((uint32_t)((int32_t)((v) << (32 - (k))) >> (32 - (k))))       /* sign of a k-bit field */
        if (x < 0xC0) { r += SX(x >> 4 & 3, 2); g += SX(x >> 2 & 3, 2); b += SX(x & 3, 2); }
        else if (x < 0xE0) { GET(y); r += SX(x & 31, 5); g += SX(y >> 4, 4); b += SX(y & 15, 4); }
        else if (x < 0xF0) { GET(y); x = x << 8 | y; GET(y); x = x << 8 | y; r += SX(x >> 15 & 31, 5); g += SX(x >> 10 & 31, 5); b += SX(x >> 5 & 31, 5); a += SX(x & 31, 5); }
        else { if (x & 8) GET(r); if (x & 4) GET(g); if (x & 2) GET(b); if (x & 1) GET(a); }
        r &= 255; g &= 255; b &= 255; a &= 255; c = r | g << 8 | b << 16 | a << 24;
        tab[(r ^ g ^ b ^ a) & 63] = c; put(d, c, 1);
    }
}
static void size_ok(Dec *d, uint32_t w, uint32_t h) { if (!w || !h || w > 16384 || h > 16384) bad(d, "impossible picture size %ux%u", (unsigned)w, (unsigned)h); }
static void fioq(Dec *d, const uint8_t *s, uint32_t n) {
    if (n < 12) bad(d, "the picture header is cut short");
    uint32_t w = s[4] | s[5] << 8, h = s[6] | s[7] << 8, len = le32(s + 8); size_ok(d, w, h); if (len > n - 12) len = n - 12;
    if (w * h / 4112 > len) bad(d, "the picture data is cut short: %u bytes for %ux%u pixels", (unsigned)len, (unsigned)w, (unsigned)h);     /* best case: 8224 pixels in 2 bytes */
    d->p = s + 12; d->e = d->p + len; begin(d, w, h); qoi(d);
}
static void zoq2(Dec *d, const uint8_t *s, uint32_t n) {
    if (n < 26) bad(d, "the picture header is cut short");
    uint32_t w = s[4] | s[5] << 8, h = s[6] | s[7] << 8, at = memcmp(s + 8, "BZh", 3) ? 12 : 8; size_ok(d, w, h);
    bz_open(d, s + at, s + n); bz_more(d);
    /* the first piece is 12 bytes or more unless the block is that short; only a checked block gets memory for a picture */
    const uint8_t *p = d->p; if (d->e - p < 12 || memcmp(p, "fioq", 4)) bad(d, "the unpacked data is not a picture");
    if ((uint32_t)(p[4] | p[5] << 8) != w || (uint32_t)(p[6] | p[7] << 8) != h) bad(d, "the packed and unpacked picture sizes differ");
    if (w * h / 4112 > le32(p + 8)) bad(d, "the picture data is cut short");
    d->p += 12; begin(d, w, h); qoi(d);
}

/* ---------- PNG ---------- */
typedef struct Png {
    const uint8_t *p, *e, *end; uint32_t bb; int nb, fake;       /* IDAT bytes, bit buffer */
    uint32_t w, h, y, row, have, bpp; int depth, type;
    uint8_t *cur, *prev; uint32_t pal[256]; int16_t map[256]; int npal; int key, kr, kg, kb;
    uint16_t lt[1024], dt[512]; uint16_t lsym[288], dsym[32], lcnt[16], dcnt[16];
    uint8_t win[32768]; uint8_t mem[];              /* two rows, each with its filter byte in front */
} Png;
static void more_in(Dec *d, Png *z) {               /* next IDAT chunk, which must follow directly */
    while (z->p == z->e) {
        const uint8_t *q = z->e; if (z->end - q < 12 + 4 || memcmp(q + 8, "IDAT", 4)) { z->fake++; if (z->fake > 8) bad(d, "the PNG data is cut short"); return; }
        uint32_t len = be32(q + 4); if (len > (uint32_t)(z->end - q - 12)) len = (uint32_t)(z->end - q - 12);
        z->p = q + 12; z->e = z->p + len;
    }
}
static inline void fill(Dec *d, Png *z) {           /* 25 bits or more */
    while (z->nb <= 24) { if (z->p == z->e) more_in(d, z); if (z->p != z->e) z->bb |= (uint32_t)*z->p++ << z->nb; z->nb += 8; }
}
static inline uint32_t take(Png *z, int n) { uint32_t v = z->bb & ((1u << n) - 1); z->bb >>= n; z->nb -= n; return v; }
static void huff(Dec *d, const uint8_t *len, int n, uint16_t *cnt, uint16_t *sym, uint16_t *t, int tb) {
    uint16_t at[17], next[17]; memset(cnt, 0, 32); memset(t, 0, sizeof *t << tb);
    for (int i = 0; i < n; i++) cnt[len[i]]++;
    cnt[0] = 0; int left = 1; at[1] = 0; next[1] = 0;
    for (int l = 1; l < 16; l++) { left = left * 2 - cnt[l]; if (left < 0) bad(d, "damaged PNG data (codes)"); at[l+1] = at[l] + cnt[l]; next[l+1] = (uint16_t)((next[l] + cnt[l]) << 1); }
    for (int i = 0; i < n; i++) if (len[i]) {
        int l = len[i]; uint32_t c = next[l]++, r = 0; sym[at[l]++] = (uint16_t)i;
        if (l <= tb) { for (int k = 0; k < l; k++) r |= (c >> k & 1) << (l - 1 - k); for (; r < 1u << tb; r += 1u << l) t[r] = (uint16_t)(i << 4 | l); }
    }
}
static inline int sym(Dec *d, Png *z, const uint16_t *t, int tb, const uint16_t *cnt, const uint16_t *s) {
    uint32_t f = t[z->bb & ((1u << tb) - 1)]; if (f) { z->bb >>= f & 15; z->nb -= f & 15; return f >> 4; }
    int code = 0, first = 0, at = 0; uint32_t b = z->bb;            /* long code: one bit at a time */
    for (int l = 1; l < 16; l++) { code |= b & 1; b >>= 1; int c = cnt[l]; if (code - first < c) { z->bb = b; z->nb -= l; return s[at + code - first]; } at += c; first = (first + c) << 1; code <<= 1; }
    bad(d, "damaged PNG data (code)");
}
/* Four bytes at a time. Rows start at a multiple of 4 (see mem in png()). */
static inline uint32_t w4(const uint8_t *p) { uint32_t v; memcpy(&v, __builtin_assume_aligned(p, 4), 4); return v; }
static inline void s4(uint8_t *p, uint32_t v) { memcpy(__builtin_assume_aligned(p, 4), &v, 4); }
static inline uint32_t add4(uint32_t a, uint32_t b) { return ((a & 0x7F7F7F7Fu) + (b & 0x7F7F7F7Fu)) ^ ((a ^ b) & 0x80808080u); }
static int iabs(int x) { return x < 0 ? -x : x; }
#define LITTLE (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
static void png_row(Dec *d, Png *z) {               /* undo the filter, then convert */
    uint8_t *c = z->cur + 1; const uint8_t *u = z->prev + 1; uint32_t n = z->row, b = z->bpp, i;
    switch (z->cur[0]) {
    case 0: break;
    case 1: if (b == 4) { uint32_t v = 0; for (i = 0; i < n; i += 4) s4(c + i, v = add4(v, w4(c + i))); break; }
        for (i = b; i < n; i++) c[i] += c[i-b];
        break;
    case 2: for (i = 0; i + 4 <= n; i += 4) s4(c + i, add4(w4(c + i), w4(u + i)));
        for (; i < n; i++) c[i] += u[i];
        break;
    case 3: for (i = 0; i < b; i++) c[i] += u[i] >> 1; for (; i < n; i++) c[i] += (c[i-b] + u[i]) >> 1; break;
    case 4: for (i = 0; i < b; i++) c[i] += u[i];
        for (; i < n; i++) { int l = c[i-b], t = u[i], k = u[i-b], pa = iabs(t - k), pb = iabs(l - k), pc = iabs(l + t - 2 * k); c[i] += (uint8_t)(pa <= pb && pa <= pc ? l : pb <= pc ? t : k); }
        break;
    default: bad(d, "damaged PNG data (filter %d in row %u)", z->cur[0], (unsigned)z->y);
    }
    uint32_t w = z->w, v; int s = z->depth == 16 ? 2 : 1, key = z->key;
#define PX(i) (s == 2 ? c[i] << 8 | c[(i) + 1] : c[i])
    switch (z->type) {
    case 0: case 3:
        if (s == 2) { for (i = 0; i < w; i++, c += 2) put(d, key && PX(0) == z->kr ? 0 : c[0] * 0x010101u | 0xFF000000u, 1); break; }     /* up to 257 colours */
        for (i = 0; i < w; i++) {                   /* 256 values at most, so this never changes to 32 bits */
            if (z->depth == 8) v = c[i]; else v = c[i * z->depth >> 3] >> (8 - z->depth - (i * z->depth & 7)) & ((1u << z->depth) - 1);
            if (z->type == 3 && (int)v >= z->npal) bad(d, "damaged PNG data (colour %u of %d)", (unsigned)v, z->npal);
            if (d->line) { put(d, z->pal[v], 1); continue; }
            int k = z->map[v]; if (k < 0) { uint32_t p = z->pal[v]; if (!(p >> 24)) p = 0; k = z->map[v] = (int16_t)colour(d, p); }
            d->o->idx[d->n++] = (uint8_t)k;
        }
        break;
    case 2: for (i = 0; i < w; i++, c += 3 * s) put(d, key && PX(0) == z->kr && PX(s) == z->kg && PX(2*s) == z->kb ? 0 : c[0] | c[s] << 8 | c[2*s] << 16 | 0xFF000000u, 1); break;
    case 4: for (i = 0; i < w; i++, c += 2 * s) put(d, c[0] * 0x010101u | (uint32_t)c[s] << 24, 1); break;
    case 6: if (s == 1 && LITTLE) { for (i = 0; i < w;) { uint32_t p = w4(c), k = 1; while (i + k < w && w4(c + 4 * k) == p) k++; put(d, p, k); i += k; c += 4 * k; } break; }
        for (i = 0; i < w; i++, c += 4 * s) put(d, c[0] | c[s] << 8 | c[2*s] << 16 | (uint32_t)c[3*s] << 24, 1); break;
    }
    uint8_t *t = z->cur; z->cur = z->prev; z->prev = t; z->have = 0; z->y++;
}
static int sink(Dec *d, Png *z, const uint8_t *p, uint32_t n) {      /* 1 = all rows done */
    while (n && z->y < z->h) { uint32_t k = z->row + 1 - z->have; if (k > n) k = n; memcpy(z->cur + z->have, p, k); z->have += k; p += k; n -= k; if (z->have == z->row + 1) png_row(d, z); }
    return z->y == z->h;
}
static void inflate(Dec *d, Png *z) {
    static const uint8_t ord[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    static const uint16_t lb[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t lx[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const uint16_t db[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    uint32_t w = 0; int full = 0, last = 0; uint8_t *win = z->win, len[320];       /* w = place in the window, full = the window has been filled once */
    fill(d, z); uint32_t h = take(z, 16); if ((h & 15) != 8 || (h >> 4 & 15) > 7 || h >> 13 & 1 || ((h & 255) << 8 | h >> 8) % 31) bad(d, "damaged PNG data (zlib header)");
    while (!last) {
        fill(d, z); last = take(z, 1); int kind = take(z, 2);
        if (kind == 0) {
            take(z, z->nb & 7); fill(d, z); uint32_t n = take(z, 16); fill(d, z); if ((take(z, 16) ^ n) != 0xFFFF) bad(d, "damaged PNG data (stored block)");
            while (n--) { fill(d, z); win[w++] = (uint8_t)take(z, 8); if (w == 32768) { if (z->fake * 8 > z->nb) bad(d, "the PNG data is cut short"); if (sink(d, z, win, w)) return; w = 0; full = 1; } }
            continue;
        }
        if (kind == 3) bad(d, "damaged PNG data (block type)");
        if (kind == 1) { int i = 0; for (; i < 144; i++) len[i] = 8; for (; i < 256; i++) len[i] = 9; for (; i < 280; i++) len[i] = 7; for (; i < 288; i++) len[i] = 8; huff(d, len, 288, z->lcnt, z->lsym, z->lt, 10); memset(len, 5, 32); huff(d, len, 32, z->dcnt, z->dsym, z->dt, 9); }
        else {
            int nl = take(z, 5) + 257, nd = take(z, 5) + 1, nc = take(z, 4) + 4, i = 0; if (nl > 286) bad(d, "damaged PNG data (code counts)");
            memset(len, 0, 19); for (; i < nc; i++) { fill(d, z); len[ord[i]] = (uint8_t)take(z, 3); } huff(d, len, 19, z->dcnt, z->dsym, z->dt, 9);
            for (i = 0; i < nl + nd;) {
                fill(d, z); int s = sym(d, z, z->dt, 9, z->dcnt, z->dsym), v = 0, r = 1;
                if (s < 16) v = s; else if (s == 16) { if (!i) bad(d, "damaged PNG data (code lengths)"); v = len[i-1]; r = 3 + take(z, 2); } else r = s == 17 ? 3 + take(z, 3) : 11 + take(z, 7);
                if (r > nl + nd - i) bad(d, "damaged PNG data (code lengths)");
                while (r--) len[i++] = (uint8_t)v;
            }
            huff(d, len, nl, z->lcnt, z->lsym, z->lt, 10); huff(d, len + nl, nd, z->dcnt, z->dsym, z->dt, 9);
        }
        for (;;) {
            fill(d, z); if (z->fake && z->fake * 8 > z->nb) bad(d, "the PNG data is cut short");
            int s = sym(d, z, z->lt, 10, z->lcnt, z->lsym);
            if (s < 256) win[w++] = (uint8_t)s;
            else if (s == 256) break;
            else {
                if (s > 285) bad(d, "damaged PNG data (length)");
                uint32_t n = lb[s-257] + take(z, lx[s-257]); fill(d, z); int ds = sym(d, z, z->dt, 9, z->dcnt, z->dsym); if (ds > 29) bad(d, "damaged PNG data (distance)");
                int x = ds < 2 ? 0 : (ds >> 1) - 1; fill(d, z); uint32_t dist = db[ds] + take(z, x);
                if (!full && dist > w) bad(d, "damaged PNG data (distance)");
                if (w >= dist && w + n < 32768) { uint8_t *q = win + w; const uint8_t *f = q - dist; w += n; if (dist == 1) memset(q, *f, n); else if (dist >= n && n >= 16) memcpy(q, f, n); else { for (; n >= 4; n -= 4, q += 4, f += 4) { q[0] = f[0]; q[1] = f[1]; q[2] = f[2]; q[3] = f[3]; } while (n--) *q++ = *f++; } }
                else while (n--) { win[w] = win[(w - dist) & 32767]; if (++w == 32768) { if (sink(d, z, win, w)) return; w = 0; full = 1; } }
                continue;
            }
            if (w == 32768) { if (sink(d, z, win, w)) return; w = 0; full = 1; }
        }
    }
    if (z->fake * 8 > z->nb) bad(d, "the PNG data is cut short");
    if (!sink(d, z, win, w)) bad(d, "the PNG data ends after %u of %u rows", (unsigned)z->y, (unsigned)z->h);
}
static void png(Dec *d, const uint8_t *s, uint32_t n) {
    static const uint8_t ch[7] = { 1, 0, 3, 1, 2, 0, 4 };
    if (n < 33 || memcmp(s + 12, "IHDR", 4) || be32(s + 8) != 13) bad(d, "the PNG header is wrong");
    uint32_t w = be32(s + 16), h = be32(s + 20); int depth = s[24], type = s[25]; size_ok(d, w, h);
    int low = depth == 1 || depth == 2 || depth == 4; if (type > 6 || !ch[type] || !(depth == 8 || (depth == 16 && type != 3) || (low && (type == 0 || type == 3)))) bad(d, "unknown PNG colour type %d with %d bits", type, depth);
    if (s[26] || s[27]) bad(d, "unknown PNG compression or filter method");
    if (s[28]) bad(d, "interlaced PNG pictures are not supported");
    uint32_t bpp = ch[type] * depth, row = (w * bpp + 7) / 8, at = 33, first = 0, pack = 0, np = 0, nt = 0; const uint8_t *pal = 0, *tr = 0;
    while (n - at >= 12) {                          /* find the parts and add up the packed size */
        uint32_t len = be32(s + at), room = n - at - 12; const uint8_t *k = s + at + 4; int cut = len > room; if (cut) len = room;
        if (!memcmp(k, "IDAT", 4)) { if (!first) first = at; pack += len; }
        else if (!memcmp(k, "IEND", 4) || first) break;
        else if (!memcmp(k, "PLTE", 4)) { pal = k + 4; np = len / 3; } else if (!memcmp(k, "tRNS", 4)) { tr = k + 4; nt = len; }
        if (cut) break;
        at += 12 + len;
    }
    if (!first) bad(d, "the PNG file has no picture data");
    if (type == 3 && (!np || np > 256)) bad(d, "the PNG palette is missing or wrong");
    if (((uint64_t)row + 1) * h > (uint64_t)pack * 1032 + 1032) bad(d, "the PNG data is cut short: %u bytes for %ux%u pixels", (unsigned)pack, (unsigned)w, (unsigned)h);     /* deflate cannot shrink more */
    Png *z = malloc(sizeof *z + 2 * (row + 8) + 4); if (!z) bad(d, "not enough memory to unpack a PNG picture"); d->png = z;
    memset(z, 0, offsetof(Png, win)); memset(z->mem, 0, 2 * (row + 8) + 4); z->cur = (uint8_t *)(((uintptr_t)z->mem + 7) & ~(uintptr_t)3) - 1; z->prev = z->cur + ((row + 7) & ~3u);
    z->w = w; z->h = h; z->row = row; z->bpp = (bpp + 7) / 8; z->depth = depth; z->type = type; z->p = z->e = s + first - 4; z->end = s + n;
    for (int i = 0; i < 256; i++) { z->map[i] = -1; z->pal[i] = 0xFF000000u | 0x010101u * (uint32_t)(depth < 8 ? i * 255 / ((1 << depth) - 1) & 255 : i); }
    if (type == 3) { z->npal = np; for (uint32_t i = 0; i < np; i++) z->pal[i] = pal[3*i] | pal[3*i+1] << 8 | pal[3*i+2] << 16 | (uint32_t)(i < nt ? tr[i] : 255) << 24; }
    if (type == 0 && nt >= 2) { z->key = 1; z->kr = tr[0] << 8 | tr[1]; if (depth < 16) { z->kr &= (1 << depth) - 1; z->pal[z->kr] = 0; } }
    if (type == 2 && nt >= 6) { int m = depth == 8 ? 255 : 65535; z->key = 1; z->kr = (tr[0] << 8 | tr[1]) & m; z->kg = (tr[2] << 8 | tr[3]) & m; z->kb = (tr[4] << 8 | tr[5]) & m; }
    begin(d, w, h); inflate(d, z);
}

static int decode(Dec *d, const uint8_t *s, uint32_t n) {
    if (setjmp(d->jb)) return -1;
    if (n >= 8 && !memcmp(s, "\x89PNG\r\n\x1a\n", 8)) png(d, s, n);
    else if (n >= 4 && !memcmp(s, "fioq", 4)) fioq(d, s, n);
    else if (n >= 4 && !memcmp(s, "2zoq", 4)) zoq2(d, s, n);
    else if (n >= 4 && !memcmp(s, "DDS ", 4)) bad(d, "DDS texture pages are not supported");
    else bad(d, "unknown picture format");
    return 0;
}
int img_decode(const uint8_t *s, uint32_t n, Image *out, char *err, int errsize) { return img_decode_rows(s, n, out, 0, 0, err, errsize); }
int img_decode_rows(const uint8_t *s, uint32_t n, Image *out, ImgRow row, void *ctx, char *err, int errsize) {
    memset(out, 0, sizeof *out); if (err && errsize > 0) *err = 0;
    Dec *d = calloc(1, sizeof *d); if (!d) { if (err && errsize > 0) snprintf(err, errsize, "out of memory"); return -1; }
    d->o = out; d->row = row; d->ctx = ctx; d->err = err; d->errsize = errsize; int rc = decode(d, s, n);
    free(d->line); free(d->bz); free(d->png); free(d); if (rc) img_free(out);
    return rc;
}
void img_free(Image *o) { free(o->idx); free(o->px); memset(o, 0, sizeof *o); }
