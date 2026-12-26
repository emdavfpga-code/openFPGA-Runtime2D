/* Reads the companion file of a game, see pak.h */
#include "pak.h"
#include "pool.h"
#include <stdio.h>
#include <string.h>

/* raw deflate. 1 = exactly n bytes came out */
typedef struct { const uint8_t *p, *e; uint32_t b; int nb; } Bits;
typedef struct { uint16_t cnt[16], sym[288]; } Huf;
static int bits(Bits *z, int n) { while (z->nb < n) { z->b |= (uint32_t)(z->p < z->e ? *z->p : 0) << z->nb; z->p++; z->nb += 8; } int v = z->b & ((1u << n) - 1); z->b >>= n; z->nb -= n; return v; }
static int hsym(Bits *z, const Huf *h) { int c = 0, f = 0, k = 0; for (int l = 1; l < 16; l++) { c |= bits(z, 1); int q = h->cnt[l]; if (c - q < f) return h->sym[k + c - f]; k += q; f += q; f <<= 1; c <<= 1; } return -1; }
static void hmake(Huf *h, const uint8_t *l, int n) { uint16_t o[16]; memset(h->cnt, 0, sizeof h->cnt); for (int i = 0; i < n; i++) h->cnt[l[i]]++; h->cnt[0] = 0; o[0] = o[1] = 0; for (int i = 1; i < 15; i++) o[i+1] = o[i] + h->cnt[i]; for (int i = 0; i < n; i++) if (l[i]) { if (o[l[i]] < 288) h->sym[o[l[i]]] = (uint16_t)i; o[l[i]]++; } }
static int unpack(const uint8_t *src, uint32_t zn, uint8_t *dst, uint32_t n) {
    static const uint16_t lb[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258}, db[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static const uint8_t lx[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0}, ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    static Huf L, D; Bits z = { src, src + zn, 0, 0 }; uint32_t o = 0; int last;
    do {
        last = bits(&z, 1); int t = bits(&z, 2); uint8_t l[320];
        if (t == 0) { z.b = 0; z.nb = 0; if (z.p > z.e || z.e - z.p < 4) return 0; uint32_t k = z.p[0] | z.p[1] << 8; z.p += 4; if (k > (uint32_t)(z.e - z.p) || k > n - o) return 0; memcpy(dst + o, z.p, k); o += k; z.p += k; continue; }
        if (t == 1) { int i = 0; for (; i < 144; i++) l[i] = 8; for (; i < 256; i++) l[i] = 9; for (; i < 280; i++) l[i] = 7; for (; i < 288; i++) l[i] = 8; hmake(&L, l, 288); memset(l, 5, 30); hmake(&D, l, 30); }
        else if (t == 2) {
            int a = bits(&z, 5) + 257, b = bits(&z, 5) + 1, c = bits(&z, 4) + 4, i = 0; if (a > 286 || b > 30) return 0; memset(l, 0, 19); for (; i < c; i++) l[ord[i]] = (uint8_t)bits(&z, 3); hmake(&L, l, 19);
            for (i = 0; i < a + b;) { int s = hsym(&z, &L), v = 0, r = 1; if (s < 0 || z.p > z.e + 4) return 0; if (s < 16) v = s; else if (s == 16) { if (!i) return 0; v = l[i-1]; r = 3 + bits(&z, 2); } else r = s == 17 ? 3 + bits(&z, 3) : 11 + bits(&z, 7); if (r > a + b - i) return 0; while (r--) l[i++] = (uint8_t)v; }
            hmake(&L, l, a); hmake(&D, l + a, b);
        } else return 0;
        for (;;) {
            int s = hsym(&z, &L); if (s < 0 || z.p > z.e + 4) return 0; if (s < 256) { if (o == n) return 0; dst[o++] = (uint8_t)s; continue; } if (s == 256) break; if (s > 285) return 0;
            uint32_t k = lb[s-257] + bits(&z, lx[s-257]); s = hsym(&z, &D); if (s < 0 || s > 29) return 0; uint32_t f = db[s]; int x = s < 2 ? 0 : (s >> 1) - 1; if (x > 8) { f += bits(&z, 8); f += (uint32_t)bits(&z, x - 8) << 8; } else f += bits(&z, x);
            if (f > o || k > n - o) return 0; uint8_t *q = dst + o; o += k; while (k--) { *q = q[-(int)f]; q++; }
        }
    } while (!last);
    return o == n;
}

#define FAIL(why) do { p->err = why; free(p->mem); p->mem = 0; p->nfile = p->nlazy = p->nsnd = 0; return -1; } while (0)
int pak_open(Pak *p, int (*rd)(void *, uint32_t, void *, uint32_t), void *f, uint32_t game) {
    uint32_t h[16]; memset(p, 0, sizeof *p); p->rd = rd; p->f = f;
    if (rd(f, 0, h, sizeof h) || memcmp(h, "EMPK", 4)) FAIL("This is not a companion file.");
    if (h[1] != 1) FAIL("It was made by another version of the tool.");
    if (h[2] > 20000 || h[3] > 99999 || h[4] > 20000 || h[5] > 4u << 20 || h[6] > 24u << 20) FAIL("It is damaged.");
    if (game && h[8] != game) FAIL("It belongs to another data.win.");
    uint32_t a = h[2] * (uint32_t)sizeof *p->file, b = h[3] * (uint32_t)sizeof *p->lazy, c = h[4] * (uint32_t)sizeof *p->snd, all = a + b + c + h[5] + h[6];
    if (!(p->mem = malloc((size_t)all + 1))) FAIL("Out of memory.");
    if (all && rd(f, 64, p->mem, all)) FAIL("It could not be read.");
    uint32_t crc = ~0u, t[16]; for (int i = 0; i < 16; i++) { uint32_t v = (uint32_t)i; for (int k = 0; k < 4; k++) v = v >> 1 ^ (v & 1 ? 0xEDB88320u : 0); t[i] = v; }
    for (uint32_t i = 0; i < all; i++) { crc ^= p->mem[i]; crc = crc >> 4 ^ t[crc & 15]; crc = crc >> 4 ^ t[crc & 15]; }
    if (~crc != h[7]) FAIL("It is damaged. Copy it again.");
    p->file = (const void *)p->mem; p->lazy = (const void *)(p->mem + a); p->snd = (const void *)(p->mem + a + b); p->names = (const char *)p->mem + a + b + c; p->blob = p->mem + a + b + c + h[5];
    p->nfile = h[2]; p->nlazy = h[3]; p->nsnd = h[4]; p->game = h[8]; p->fxpos = h[9]; p->fxbytes = h[10]; p->held = all;
    if (!h[5] || p->names[h[5]-1]) FAIL("It is damaged.");
    for (uint32_t i = 0; i < p->nfile; i++) if (p->file[i].name >= h[5] || p->file[i].at > h[6] || p->file[i].zn > h[6] - p->file[i].at || p->file[i].n > 64u << 20) FAIL("It is damaged.");
    for (uint32_t i = 0; i < p->nlazy; i++) if (p->lazy[i].at > h[6] || p->lazy[i].zn > h[6] - p->lazy[i].at || p->lazy[i].n > 64u << 20) FAIL("It is damaged.");
    for (uint32_t i = 0; i < p->nsnd; i++) { const PakSnd *s = &p->snd[i]; if (s->name >= h[5] || s->ch < 1 || s->ch > 2 || s->align <= 4 * s->ch || s->align > 1024 || s->spb != (s->align - 4 * s->ch) * 2 / s->ch + 1 || s->rate < 1000 || s->rate > 384000 || !s->len || s->len > (uint64_t)((s->bytes + s->align - 1) / s->align) * s->spb) FAIL("It is damaged."); }
    uint32_t n; p->conf = (char *)pak_file(p, "~config", &n); p->opened = 0; return 0;
}
static int low(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int alike(const char *a, const char *b, size_t n) { size_t i = 0; for (; i < n && a[i] && low((uint8_t)a[i]) == low((uint8_t)b[i]); i++) {} return i == n ? !a[i] : 0; }      /* b has n characters */
static const char *base(const char *s) { for (const char *t = s; *t; t++) if (*t == '/' || *t == '\\') s = t + 1; return s; }
uint8_t *pak_file(Pak *p, const char *name, uint32_t *len) {
    *len = 0; if (!p) return 0; name = base(name); size_t k = strlen(name);
    for (uint32_t i = 0; i < p->nfile; i++) if (alike(p->names + p->file[i].name, name, k)) {
        uint8_t *d = malloc((size_t)p->file[i].n + 1); if (!d) return 0;
        if (!unpack(p->blob + p->file[i].at, p->file[i].zn, d, p->file[i].n)) { free(d); return 0; }
        d[p->file[i].n] = 0; *len = p->file[i].n; p->opened++; return d;
    }
    return 0;
}
int pak_text(Pak *p, unsigned id, char *dst, uint32_t *n) {
    if (!p || id >= p->nlazy) return 0; if (!dst) { *n = p->lazy[id].n; return 1; }
    return *n == p->lazy[id].n && unpack(p->blob + p->lazy[id].at, p->lazy[id].zn, (uint8_t *)dst, *n);
}
static const char *line(Pak *p, const char *key, size_t *n) {
    size_t k = strlen(key); for (const char *s = p ? p->conf : 0; s && *s;) { const char *e = strchr(s, '\n'); if (!e) e = s + strlen(s); if ((size_t)(e - s) > k && !memcmp(s, key, k) && s[k] == '=') { *n = (size_t)(e - s) - k - 1; return s + k + 1; } s = *e ? e + 1 : e; }
    return 0;
}
const char *pak_conf(Pak *p, const char *key) { static char b[200]; size_t n; const char *s = line(p, key, &n); if (!s) return 0; if (n > sizeof b - 1) n = sizeof b - 1; memcpy(b, s, n); b[n] = 0; return b; }
int pak_conf_has(Pak *p, const char *key, const char *word) {
    size_t n, k = strlen(word); const char *s = line(p, key, &n), *e = s ? s + n : 0;
    while (s && s < e) { const char *q = memchr(s, ',', (size_t)(e - s)); if (!q) q = e; if ((size_t)(q - s) == k && !memcmp(s, word, k)) return 1; s = q + 1; }
    return 0;
}
const PakSnd *pak_sound(Pak *p, int group, int audio) { if (p && group >= 0) for (uint32_t i = 0; i < p->nsnd; i++) if (p->snd[i].audio == audio && p->snd[i].group == group) return &p->snd[i]; return 0; }
int pak_group(Pak *p, int group) { if (p && group >= 0) for (uint32_t i = 0; i < p->nsnd; i++) if (p->snd[i].group == group) return 1; return 0; }
const PakSnd *pak_stream(Pak *p, const char *name) {      /* with or without its ending */
    if (!p || !*name) return 0; name = base(name); size_t k = strlen(name), dot = k; for (size_t i = k; i > 0 && dot == k; i--) if (name[i-1] == '.') dot = i - 1;
    for (int t = 0; t < 2; t++) { size_t n = t ? dot : k; if (n && (!t || dot != k)) for (uint32_t i = 0; i < p->nsnd; i++) if (p->snd[i].group == -1 && alike(p->names + p->snd[i].name, name, n)) return &p->snd[i]; }
    return 0;
}
