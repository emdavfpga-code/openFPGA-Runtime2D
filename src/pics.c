/* Pictures one by one from the picture file, see pics.h */
#include "gfx_int.h"
#include <stdio.h>

/* LZ4 blocks. 1 = exactly n bytes came out */
static int lz(const uint8_t *s, uint32_t zn, uint8_t *d, uint32_t n) {
    const uint8_t *e = s + zn; uint8_t *o = d, *oe = d + n;
    while (s < e) {
        unsigned t = *s++; size_t k = t >> 4; if (k == 15) { unsigned b; do { if (s == e) return 0; b = *s++; k += b; } while (b == 255); }
        if (k > (size_t)(e - s) || k > (size_t)(oe - o)) return 0;
        if (k < 16) for (; k; k--) *o++ = *s++; else { memcpy(o, s, k); o += k; s += k; }
        if (s == e) break;
        if (e - s < 2) return 0; size_t f = s[0] | (size_t)s[1] << 8; s += 2; k = t & 15; if (k == 15) { unsigned b; do { if (s == e) return 0; b = *s++; k += b; } while (b == 255); } k += 4;
        if (!f || f > (size_t)(o - d) || k > (size_t)(oe - o)) return 0; const uint8_t *q = o - f;
        if (f == 1 && k >= 12) { memset(o, *q, k); o += k; } else if (f >= k && k >= 24) { memcpy(o, q, k); o += k; }
        else { for (; k >= 4; k -= 4, o += 4, q += 4) { o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; o[3] = q[3]; } for (; k; k--) *o++ = *q++; }
    }
    return o == oe;
}
static uint32_t crc_of(const uint8_t *p, size_t n) {
    uint32_t c = ~0u, t[16]; for (int i = 0; i < 16; i++) { uint32_t v = (uint32_t)i; for (int k = 0; k < 4; k++) v = v >> 1 ^ (v & 1 ? 0xEDB88320u : 0); t[i] = v; }
    for (size_t i = 0; i < n; i++) { c ^= p[i]; c = c >> 4 ^ t[c & 15]; c = c >> 4 ^ t[c & 15]; } return ~c;
}
static size_t raw_size(const PicCell *c) { size_t n = (size_t)c->w * c->h; return c->flags & PIC_WIDE ? n * (c->flags & PIC_CLEAR ? 3 : 2) : n; }

const char *gfx_pics(Vm *vm, int (*rd)(void *, uint32_t, void *, uint32_t), void *f, uint32_t game) {
    Gfx *G = GX; uint32_t h[16]; if (!G || G->pics) return "Pictures are not in use."; if (rd(f, 0, h, sizeof h) || memcmp(h, "EMPC", 4)) return "This is not a picture file.";
    if (h[1] != 1) return "It was made by another version of the tool."; if (h[2] != game) return "It belongs to another data.win.";
    if (h[3] != (uint32_t)G->npage || h[4] > 200000 || h[5] > 200000 || h[8] < 64 || h[6] > h[8]) return "It is damaged.";
    size_t a = h[3] * sizeof(PicPage), b = h[4] * sizeof(PicCell), c = h[5] * sizeof(CellOf), all = a + b + c;
    Pics *P = calloc(1, sizeof *P); if (!P) return "Out of memory."; P->mem = malloc(all + 1); P->bad = calloc(h[4] + 1, 1); const char *why = 0;
    if (!P->mem || !P->bad) why = "Out of memory."; else if (rd(f, 64, P->mem, (uint32_t)all)) why = "It could not be read."; else if (crc_of(P->mem, all) != h[7]) why = "It is damaged. Copy it again.";
    if (!why) {
        P->G = G; P->rd = rd; P->f = f; P->npage = h[3]; P->ncell = h[4]; P->nof = h[5]; P->base = 64 + (uint32_t)all; P->page = (const void *)P->mem; P->cell = (const void *)(P->mem + a); P->of = (const void *)(P->mem + a + b); uint32_t size = h[8];
        if (size < P->base) why = "It is damaged.";
        for (uint32_t i = 0; i < P->npage && !why; i++) { const PicPage *p = &P->page[i]; if (p->cell > P->ncell || p->ncell > P->ncell - p->cell || p->of > P->nof || p->nof > P->nof - p->of) { why = "It is damaged."; break; } for (uint32_t k = 0; k < p->nof; k++) if ((uint32_t)P->of[p->of + k].cell >= p->ncell) why = "It is damaged."; }
        for (uint32_t i = 0; i < P->ncell && !why; i++) { const PicCell *q = &P->cell[i]; uint32_t left = size - P->base; if (!q->w || !q->h || q->npal > 256 || (!(q->flags & PIC_WIDE) && !q->npal) || q->pos > left || q->zn > left || q->npal * 4u + q->zn > left - q->pos || (size_t)q->w * q->h > 1u << 25) why = "It is damaged."; }
    }
    if (why) { free(P->mem); free(P->bad); free(P); return why; }
    size_t keep = all + P->ncell + P->ncell * sizeof(Cell) + P->npage * 16;      /* the lists themselves */
    if (h[6] && keep + h[6] + (7u << 19) <= gfx_cache && (P->data = malloc(h[6]))) { P->held = h[6]; for (uint32_t at = 0; at < P->held;) { uint32_t n = P->held - at > 1u << 20 ? 1u << 20 : P->held - at; if (rd(f, P->base + at, P->data + at, n)) { free(P->data); P->data = 0; P->held = 0; break; } at += n; } }
    keep += P->held; gfx_cache = gfx_cache > keep + (2u << 20) ? gfx_cache - keep : 2u << 20; G->pics = P; return 0;
}
int pics_page(Gfx *G, Page *p, int i) {             /* 1 = this page comes from the picture file */
    Pics *P = G->pics; if (!P || (uint32_t)i >= P->npage) return 0; const PicPage *q = &P->page[i]; if (!(p->cell = calloc((size_t)q->ncell + 1, sizeof(Cell)))) return 0;
    for (uint32_t k = 0; k < q->ncell; k++) { const PicCell *c = &P->cell[q->cell + k]; p->cell[k] = (Cell){ .x = c->x, .y = c->y, .w = c->w, .h = c->h }; }
    p->im.w = q->w; p->im.h = q->h; p->ncell = (int)q->ncell; p->of = (CellOf *)(uintptr_t)(P->of + q->of); p->nof = (int)q->nof; p->pic = (int)q->cell + 1; p->state = 1; p->bytes = 0; return 1;
}
static size_t bytes_of(const Cell *c) { size_t n = (size_t)c->w * c->h; return c->idx ? n + (size_t)c->npal * 8 : c->px ? n * (c->al ? 3 : 2) : 0; }
/* Lets the pictures go that were not drawn for the longest time. The newest ones stay: the drawing that needs the room may use them */
void pics_room(Gfx *G, size_t want) {
    Pics *P = G->pics; if (!P || G->cached + want <= gfx_cache) return; size_t goal = gfx_cache / 4 * 3; int any = 0;
    for (uint32_t age = 1u << 20; age >= 32 && G->cached + want > goal; age /= 4) for (int i = 0; i < G->npage; i++) {
        Page *p = &G->page[i]; if (!p->pic) continue;
        for (int k = 0; k < p->ncell; k++) { Cell *c = &p->cell[k]; if ((!c->idx && !c->px) || G->clock - c->used < age || (G->pin && c->used >= G->pin)) continue; G->cached -= bytes_of(c); gx_fold(); free(c->idx); free(c->tab); free(c->px); c->idx = 0; c->tab = 0; c->px = 0; c->al = 0; any = 1; }
    }
    if (any) { G->ctab = 0; shd_forget(G->vm); }
}
static void lost(Gfx *G, const PicCell *q, const char *why) { char m[120]; if (G->vm->print) { snprintf(m, sizeof m, "picture %d x %d: %s", q->w, q->h, why); G->vm->print(m); } }
const Cell *pics_cell(Gfx *G, const Page *p, int k) {       /* unpacked when first drawn; 0 = not there */
    Pics *P = G->pics; Cell *c = &p->cell[k]; c->used = G->clock; if (c->idx || c->px) return c; uint32_t no = (uint32_t)(p->pic - 1 + k); const PicCell *q = &P->cell[no]; if (P->bad[no]) return 0;
    size_t n = raw_size(q), pal = q->npal * 4u; pics_room(G, n + 2 * pal); uint8_t *own = 0, *o = malloc(n); uint32_t *tab = pal ? malloc(2 * pal) : 0;
    if (!o || (pal && !tab)) { free(o); free(tab); size_t was = gfx_cache; gfx_cache = 0; pics_room(G, 0); gfx_cache = was; o = malloc(n); tab = pal ? malloc(2 * pal) : 0; }
    if (!o || (pal && !tab)) { free(o); free(tab); lost(G, q, "not enough memory"); return 0; }
    const uint8_t *s = 0; int ok = 1; uint32_t len = (uint32_t)pal + q->zn;
    if (q->pos + len <= P->held) s = P->data + q->pos; else { s = own = malloc(len + 1); ok = own && !P->rd(P->f, P->base + q->pos, own, len); }
    if (ok) { if (q->flags & PIC_PLAIN) { ok = q->zn == n; if (ok) memcpy(o, s + pal, n); } else ok = lz(s + pal, q->zn, o, (uint32_t)n); }
    if (ok && pal) for (unsigned i = 0; i < q->npal; i++) { uint32_t v = s[4*i] | s[4*i+1] << 8 | s[4*i+2] << 16 | (uint32_t)s[4*i+3] << 24; tab[q->npal + i] = v; tab[i] = v >> 24 ? (v >> 24) << 16 | to565(v) : 0; }
    if (ok && !(q->flags & PIC_WIDE)) for (size_t i = 0; i < n && q->npal < 256; i++) if (o[i] >= q->npal) { ok = 0; break; }
    free(own); if (!ok) { free(o); free(tab); P->bad[no] = 1; lost(G, q, "it could not be read or is damaged"); return 0; }
    c->npal = q->npal; if (q->flags & PIC_WIDE) { free(tab); c->npal = 0; c->px = (uint16_t *)(void *)o; c->al = q->flags & PIC_CLEAR ? o + (size_t)q->w * q->h * 2 : 0; } else { c->idx = o; c->tab = tab; }       /* al lies behind px in the same block */
    G->cached += bytes_of(c); return c;
}
