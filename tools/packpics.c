/* gmrun pics data.win OUT: writes the picture file (src/pics.h). Part of src/main.c, for the PC only. The pages are unpacked by the runtime's own code. */
#include "../src/gfx_int.h"
#define HOLD_ONE (48u << 10)        /* pictures up to this packed size stay in memory ... */
#define HOLD_ALL (8u << 20)         /* ... up to this much of them together; the rest is read from the card when first drawn */
static uint32_t pk_crc(const uint8_t *p, size_t n) { uint32_t c = ~0u; for (size_t i = 0; i < n; i++) { c ^= p[i]; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); } return ~c; }
/* LZ4 block, longest match in a chain, looking one byte ahead */
static uint32_t pk_find(const uint8_t *s, uint32_t n, uint32_t i, const int32_t *head, const int32_t *prev, uint32_t *from) {
    uint32_t best = 0; if (i + 4 > n) return 0; uint32_t h = (s[i] | (uint32_t)s[i+1] << 8 | (uint32_t)s[i+2] << 16 | (uint32_t)s[i+3] << 24) * 2654435761u >> 16; int32_t c = head[h];
    for (int t = 0; c >= 0 && i - (uint32_t)c <= 65535 && t < 256; c = prev[c], t++) { if (best && s[c + best] != s[i + best]) continue; uint32_t k = 0; while (i + k < n && s[c + k] == s[i + k]) k++; if (k >= 4 && k > best) { best = k; *from = i - (uint32_t)c; if (i + k == n) break; } }
    return best;
}
static size_t pk_lz(const uint8_t *s, uint32_t n, uint8_t *o) {
    static int32_t head[65536]; memset(head, 255, sizeof head); int32_t *prev = malloc((size_t)n * 4 + 4); uint32_t i = 0, lit = 0; uint8_t *b = o;
#define PUT(p) do { if ((p) + 4 <= n) { uint32_t h_ = (s[p] | (uint32_t)s[(p)+1] << 8 | (uint32_t)s[(p)+2] << 16 | (uint32_t)s[(p)+3] << 24) * 2654435761u >> 16; prev[p] = head[h_]; head[h_] = (int32_t)(p); } } while (0)
#define LEN(v) do { uint32_t v_ = (v); while (v_ >= 255) { *o++ = 255; v_ -= 255; } *o++ = (uint8_t)v_; } while (0)
    while (i < n) {
        uint32_t f = 0, f2 = 0, k = pk_find(s, n, i, head, prev, &f); PUT(i); if (k < 4) { i++; continue; }
        while (i + 1 < n) { uint32_t k2 = pk_find(s, n, i + 1, head, prev, &f2); if (k2 <= k + 1) break; i++; PUT(i); k = k2; f = f2; }
        uint32_t l = i - lit, m = k - 4; *o++ = (uint8_t)((l > 14 ? 15 : l) << 4 | (m > 14 ? 15 : m)); if (l > 14) LEN(l - 15); memcpy(o, s + lit, l); o += l; *o++ = (uint8_t)f; *o++ = (uint8_t)(f >> 8); if (m > 14) LEN(m - 15);
        for (uint32_t q = i + 1; q < i + k; q++) PUT(q); i += k; lit = i;
    }
    uint32_t l = n - lit; if (l) { *o++ = (uint8_t)((l > 14 ? 15 : l) << 4); if (l > 14) LEN(l - 15); memcpy(o, s + lit, l); o += l; } free(prev); return (size_t)(o - b);
}
typedef struct { int x, y, w, h; uint32_t tp; } PkRect; typedef struct { PicCell c; uint8_t *d; } PkCell;
static int pk_byrect(const void *a, const void *b) { const PkRect *x = a, *y = b; return x->y != y->y ? x->y - y->y : x->x != y->x ? x->x - y->x : x->h != y->h ? x->h - y->h : x->w != y->w ? x->w - y->w : (x->tp > y->tp) - (x->tp < y->tp); }
static int pk_bytp(const void *a, const void *b) { const CellOf *x = a, *y = b; return (x->tp > y->tp) - (x->tp < y->tp); }
static PkCell *pk_cells;
static int pk_bysize(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b, p = pk_cells[x].c.zn + pk_cells[x].c.npal * 4u, q = pk_cells[y].c.zn + pk_cells[y].c.npal * 4u; return p != q ? (p > q) - (p < q) : (x > y) - (x < y); }
static int pack_pics(Vm *vm, uint32_t game, const char *out) {
    Gfx *G = GX; Gm *g = vm->g; const Chunk *c = gm_chunk(g, "TPAG"); uint32_t n = c && c->len >= 4 ? gm_u32(g, c->off) : 0, nc = 0, no = 0; if (!n || n > c->len / 4 || !G || !G->npage) { fprintf(stderr, "no pictures\n"); return 1; }
    PicPage *pg = calloc((size_t)G->npage, sizeof *pg); PkCell *cs = pk_cells = calloc(n, sizeof *cs); CellOf *of = calloc(n, sizeof *of); PkRect *r = calloc(n, sizeof *r); uint64_t raw = 0;
    for (int i = 0; i < G->npage; i++) {
        gfx_cache = 1; Page *P = gx_page(G, i); if (!P) { fprintf(stderr, "page %d cannot be unpacked\n", i); return 1; }
        uint32_t m = 0; for (uint32_t k = 0; k < n; k++) { uint32_t tp = gm_u32(g, c->off + 4 + 4*k); if (g->n < 22 || tp > g->n - 22 || (int16_t)rd16(g, tp + 20) != i) continue; PkRect q = { rd16(g, tp), rd16(g, tp + 2), rd16(g, tp + 4), rd16(g, tp + 6), tp }; if (q.x >= P->im.w || q.y >= P->im.h) continue; if (q.w > P->im.w - q.x) q.w = P->im.w - q.x; if (q.h > P->im.h - q.y) q.h = P->im.h - q.y; if (q.w && q.h) r[m++] = q; }
        qsort(r, m, sizeof *r, pk_byrect); pg[i] = (PicPage){ (uint16_t)P->im.w, (uint16_t)P->im.h, nc, 0, no, 0 };
        for (uint32_t k = 0; k < m; k++) {
            if (!k || r[k].x != r[k-1].x || r[k].y != r[k-1].y || r[k].w != r[k-1].w || r[k].h != r[k-1].h) {
                PkCell *q = &cs[nc++]; pg[i].ncell++; int w = r[k].w, h = r[k].h; size_t z = (size_t)w * h, len; q->c = (PicCell){ (uint16_t)r[k].x, (uint16_t)r[k].y, (uint16_t)w, (uint16_t)h, 0, 0, 0, 0 }; uint8_t *b = malloc(z * 3); uint32_t pal[256]; int np = 0;
                const Cell *e = P->im.idx ? 0 : gx_cell(G, P, r[k].tp); if (!P->im.idx && !e) { fprintf(stderr, "a picture on page %d is missing\n", i); return 1; }
                if (e && e->px) { q->c.flags = PIC_WIDE | (e->al ? PIC_CLEAR : 0); memcpy(b, e->px, z * 2); if (e->al) memcpy(b + z * 2, e->al, z); len = z * (e->al ? 3 : 2); }
                else {
                    int map[256]; memset(map, 255, sizeof map); const uint8_t *s = e ? e->idx : P->im.idx + (size_t)r[k].y * P->im.w + r[k].x; int st = e ? w : P->im.w; const uint32_t *from = e ? e->tab + e->npal : P->im.pal;
                    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { int v = s[(size_t)y * st + x]; if (map[v] < 0) { uint32_t p = from[v]; if (!(p >> 24)) p = 0; int t = 0; while (t < np && pal[t] != p) t++; if (t == np) pal[np++] = p; map[v] = t; } b[(size_t)y * w + x] = (uint8_t)map[v]; } len = z; q->c.npal = (uint16_t)np;
                }
                q->d = malloc(np * 4 + len + len / 200 + 64); for (int t = 0; t < np; t++) for (int j = 0; j < 4; j++) q->d[4*t+j] = (uint8_t)(pal[t] >> 8 * j); size_t zn = pk_lz(b, (uint32_t)len, q->d + np * 4); if (zn >= len) { memcpy(q->d + np * 4, b, len); zn = len; q->c.flags |= PIC_PLAIN; } q->c.zn = (uint32_t)zn; raw += len; free(b);
            }
            of[no++] = (CellOf){ r[k].tp, (int)(nc - 1 - pg[i].cell) }; pg[i].nof++;
        }
        qsort(of + pg[i].of, pg[i].nof, sizeof *of, pk_bytp);
    }
    uint32_t *o = malloc((size_t)nc * 4), held = 0; for (uint32_t i = 0; i < nc; i++) o[i] = i; qsort(o, nc, 4, pk_bysize); uint64_t at = 0;
    for (uint32_t i = 0; i < nc; i++) { PicCell *q = &cs[o[i]].c; uint32_t z = q->zn + q->npal * 4u; q->pos = (uint32_t)at; at += z; if (z <= HOLD_ONE && at <= HOLD_ALL) held = (uint32_t)at; }
    size_t a = (size_t)G->npage * sizeof *pg, b = nc * sizeof(PicCell), d = no * sizeof *of; if (at + a + b + d > 0x7FFFFF00u) { fprintf(stderr, "too many pictures\n"); return 1; }
    uint8_t *t = malloc(a + b + d); memcpy(t, pg, a); for (uint32_t i = 0; i < nc; i++) memcpy(t + a + i * sizeof(PicCell), &cs[i].c, sizeof(PicCell)); memcpy(t + a + b, of, d);
    uint32_t h[16] = { 0, 1, game, (uint32_t)G->npage, nc, no, held, pk_crc(t, a + b + d), (uint32_t)(64 + a + b + d + at) }; memcpy(h, "EMPC", 4);
    FILE *f = fopen(out, "wb"); if (!f) { fprintf(stderr, "cannot write %s\n", out); return 1; } int ok = fwrite(h, 1, 64, f) == 64 && fwrite(t, 1, a + b + d, f) == a + b + d; for (uint32_t i = 0; i < nc && ok; i++) { const PkCell *q = &cs[o[i]]; size_t z = q->c.zn + q->c.npal * 4u; ok = fwrite(q->d, 1, z, f) == z; }
    if (fclose(f) || !ok) { fprintf(stderr, "cannot write %s\n", out); return 1; } printf("%u pictures, %.1f MB unpacked, %.1f MB packed, %.1f MB of it stays in memory\n", nc, raw / 1048576.0, h[8] / 1048576.0, (held + a + b + d) / 1048576.0); return 0;
}
