/* Sprites and backgrounds made while the game runs.
 * Their page entries look like the ones in the file, but live in g->dyn at "file offsets" from DYN on, so everything that draws
 * takes them as they are. The pixels are a Page whose cells are the frames; its number is negative and it is never dropped
 * to make room, because it could not be loaded again. A copy of a sprite from the file just uses the file's entries. */
#include "gfx_int.h"
#include <stdio.h>
#define IA(i) ((int)v_int(vm, a[i]))
#define ST(i) v_string(vm, a[i]).u.s->s
#define NUM(x) return v_real((gm_real)(x))
#define SLOT 32u                            /* bytes for a page entry: 22, and the last one tells whether it is in use */
#define MAXSIDE 16384
#define KEEPIDS 64                          /* so many deleted ids rest before one is used again */
int gm_dyn16(Gm *g, uint32_t o) { o -= DYN; return o < g->ndyn && g->ndyn - o >= 2 ? g->dyn[o] | g->dyn[o+1] << 8 : 0; }
static void say(Vm *vm, const char *what, const char *why) { char b[400]; snprintf(b, sizeof b, "%.250s: %.120s", what, why); if (vm->print) vm->print(b); }

/* ---------- pictures ---------- */
typedef struct Rows Rows;                   /* where pixels come from: fn writes w colours 0xAABBGGRR of row y of a frame */
struct Rows {
    Vm *vm; void (*fn)(Rows *, int f, int y, uint32_t *o); int w, h, smooth, back; uint32_t key;     /* back: colour key becomes clear */
    const Image *im; Src surf; int x, y; float ku, kv;                         /* picture in strips; part of a surface */
    int spr, first, spr2; uint32_t tp, tp2; float kx, ky, kx2, ky2;            /* sprite or page entry, stretched by 1/kx, 1/ky */
};
static uint32_t wide(uint32_t p, uint32_t a) { uint32_t r = p >> 11 & 31, g = p >> 5 & 63, b = p & 31; return a << 24 | (b << 3 | b >> 2) << 16 | (g << 2 | g >> 4) << 8 | (r << 3 | r >> 2); }
static void im_row(Rows *q, int f, int y, uint32_t *o) { const Image *m = q->im; size_t at = (size_t)y * m->w + (size_t)f * q->w; for (int x = 0; x < q->w; x++) o[x] = m->idx ? m->pal[m->idx[at + x]] : m->px[at + x]; }
static void surf_row(Rows *q, int f, int y, uint32_t *o) {
    Src *s = &q->surf; int v = (int)floorf((float)(q->y + y) * q->kv); if (v < 0 || v >= s->h) { memset(o, 0, (size_t)q->w * 4); return; }
    for (int x = 0; x < q->w; x++) { int u = (int)floorf((float)(q->x + x) * q->ku); size_t i = (size_t)v * ROW(s) + (size_t)u; o[x] = u < 0 || u >= s->w ? 0 : wide(s->px[i], s->al ? s->al[i] : 255); }
}
static void tp_row(Vm *vm, uint32_t tp, int w, int y, float kx, float ky, uint32_t *o) {
    Gm *g = vm->g; memset(o, 0, (size_t)w * 4); if (!tp) return; int sx = rd16(g, tp), sy = rd16(g, tp+2), sw = rd16(g, tp+4), sh = rd16(g, tp+6), tx = rd16(g, tp+8), ty = rd16(g, tp+10), tw = rd16(g, tp+12), th = rd16(g, tp+14); if (!sw || !sh || !tw || !th) return;
    int v = (int)(((float)y + 0.5f) * ky) - ty; if (v < 0 || v >= th) return; v = v * sh / th; Page *P = gx_page(GX, (int16_t)rd16(g, tp + 20)); if (!P) return;
    const Cell *k = P->im.idx ? 0 : gx_cell(GX, P, tp); if (!P->im.idx && !k) return; int W = k ? k->w : P->im.w, H = k ? k->h : P->im.h; if (k) { sx -= k->x; sy -= k->y; } v += sy; if (v < 0 || v >= H) return;
    for (int x = 0; x < w; x++) {
        int u = (int)(((float)x + 0.5f) * kx) - tx; if (u < 0 || u >= tw) continue; u = u * sw / tw + sx; if (u < 0 || u >= W) continue; size_t i = (size_t)v * W + u;
        o[x] = !k ? P->im.pal[P->im.idx[i]] : k->idx ? k->tab[k->npal + k->idx[i]] : wide(k->px[i], k->al ? k->al[i] : 255);
    }
}
static void spr_row(Rows *q, int f, int y, uint32_t *o) { tp_row(q->vm, q->tp ? q->tp : gx_frame(((Gfx *)q->vm->gfx), q->spr, (float)(f - q->first)), q->w, y, q->kx, q->ky, o); }
static void alpha_row(Rows *q, int f, int y, uint32_t *o) {       /* the brightness of the second picture becomes the alpha of the first */
    uint32_t t[256]; spr_row(q, f, y, o); uint32_t *l = q->w > 256 ? malloc((size_t)q->w * 4) : t; if (!l) return;
    tp_row(q->vm, q->tp2 ? q->tp2 : gx_frame(((Gfx *)q->vm->gfx), q->spr2, (float)f), q->w, y, q->kx2, q->ky2, l);
    for (int x = 0; x < q->w; x++) { uint32_t p = l[x], v = ((p & 255) + (p >> 8 & 255) + (p >> 16 & 255)) / 3 * (p >> 24) / 255; o[x] = o[x] >> 24 ? (o[x] & 0xFFFFFF) | v << 24 : 0; } if (l != t) free(l);
}
static void keyed(Rows *q, int f, int y, uint32_t *o) { q->fn(q, f, y, o); if (q->back) for (int x = 0; x < q->w; x++) if (!((o[x] ^ q->key) & 0xFFFFFF)) o[x] = 0; }
static void fetch(Rows *q, int f, int y, uint32_t *o, uint32_t *t) {     /* t: 2 rows of scratch, used when smoothing: every clear neighbour takes 32 from the alpha */
    keyed(q, f, y, o); if (!q->smooth) return; uint32_t *n[3] = { y ? t : 0, t + q->w, y < q->h - 1 ? t + q->w : 0 };
    uint8_t cut[MAXSIDE]; memset(cut, 0, (size_t)q->w); for (int x = 0; x < q->w; x++) if (!(o[x] >> 24)) { if (x) cut[x-1]++; if (x < q->w - 1) cut[x+1]++; }
    for (int k = 0; k < 3; k += 2) if (n[k]) { keyed(q, f, y + k - 1, n[k]); for (int x = 0; x < q->w; x++) if (!(n[k][x] >> 24)) { if (x) cut[x-1]++; cut[x]++; if (x < q->w - 1) cut[x+1]++; } }
    for (int x = 0; x < q->w; x++) { int A = (int)(o[x] >> 24) - 32 * cut[x]; o[x] = A <= 0 ? 0 : (o[x] & 0xFFFFFF) | (uint32_t)A << 24; }
}
static void set_key(Rows *q, int on) { if (!on) return; uint32_t *l = malloc((size_t)q->w * 4); if (!l) return; q->back = 0; q->fn(q, 0, q->h - 1, l); q->key = l[0]; q->back = 1; free(l); }        /* the pixel at the bottom left */

typedef struct { uint32_t pal[256]; struct { uint32_t c; int k; } h[512]; int n; } Pal;
static int pal_of(Pal *m, uint32_t p) {     /* -1: a 257th colour */
    uint32_t h = p * 0x9E3779B1u >> 23; while (m->h[h].k && m->h[h].c != p) h = (h + 1) & 511; if (m->h[h].k) return m->h[h].k - 1;
    if (m->n == 256) return -1; m->pal[m->n++] = p; m->h[h].c = p; m->h[h].k = m->n; return m->n - 1;
}
static void *room_for(Gfx *G, size_t n) { void *p; gx_makeroom(G, n); p = malloc(n ? n : 1); if (!p) { gx_makeroom(G, gfx_cache); p = malloc(n ? n : 1); } return p; }
static size_t cell_bytes(const Cell *c) { return sizeof(Cell) + 32 + (size_t)c->w * c->h * (c->idx ? 1 : c->al ? 3 : 2) + (c->idx ? (size_t)c->npal * 8 : 0); }
static void cell_free(Cell *c) { gx_fold(); free(c->idx); free(c->tab); free(c->px); free(c->al); *c = (Cell){0}; }
static int fits(Gfx *G, uint64_t n) { return G->held + n <= gfx_cache / 4 * 3; }
/* D13: a part of a surface without alpha, not stretched, up to 256 colours: what cell_make below would make, in one pass. 0 = not such a picture */
static int cell_plain(Rows *q, Cell *c) {
    typedef uint32_t __attribute__((may_alias)) Word; const Src *s = &q->surf;
    if (q->fn != surf_row || q->smooth || q->back || q->ku != 1 || q->kv != 1 || s->al || !s->px || q->x < 0 || q->y < 0 || q->x + q->w > s->w || q->y + q->h > s->h) return 0;
    Gfx *G = ((Gfx *)q->vm->gfx); size_t n = (size_t)q->w * q->h; if (!fits(G, n)) return 0; Pal *m = calloc(1, sizeof *m); if (!m) return 0; uint8_t *o = room_for(G, n); if (!o) { free(m); return 0; }
    *c = (Cell){ .x = 0, .y = 0, .w = q->w, .h = q->h, .idx = o }; uint32_t last = s->px[(size_t)q->y * ROW(s) + q->x], two = last * 0x10001u, four; int k = pal_of(m, wide(last, 255)); four = (uint32_t)k * 0x01010101u;
    for (int y = 0; y < q->h; y++, o += q->w) {
        const uint16_t *R = s->px + (size_t)(q->y + y) * ROW(s) + q->x; int x = 0;
        while (x < q->w) {
            if (x + 4 <= q->w && !((uintptr_t)(R + x) & 3) && !((uintptr_t)(o + x) & 3) && *(const Word *)(R + x) == two && *(const Word *)(R + x + 2) == two) { *(Word *)(o + x) = four; x += 4; continue; }
            uint32_t p = R[x]; if (p != last) { if ((k = pal_of(m, wide(p, 255))) < 0) { free(m); free(c->idx); *c = (Cell){0}; return 0; } last = p; two = p * 0x10001u; four = (uint32_t)k * 0x01010101u; }
            o[x++] = (uint8_t)k;
        }
    }
    c->npal = m->n; c->tab = malloc((size_t)m->n * 8 + 8); if (!c->tab) { free(m); cell_free(c); return 0; }
    for (int i = 0; i < m->n; i++) { uint32_t p = m->pal[i]; c->tab[i] = 255u << 16 | to565(p); c->tab[m->n + i] = p; }
    free(m); return 1;
}
static int cell_make(Rows *q, int f, Cell *c, uint32_t *l) {     /* the smallest box around everything that is not clear. l: 3 rows. 1 = ok */
    if (cell_plain(q, c)) return 1;
    Gfx *G = ((Gfx *)q->vm->gfx); int x0 = q->w, y0 = q->h, x1 = -1, y1 = -1, many = 0, solid = 1; Pal *m = calloc(1, sizeof *m); if (!m) return 0;
    for (int y = 0; y < q->h; y++) {
        fetch(q, f, y, l, l + q->w); uint32_t last = 0; int seen = 0, a = q->w, b = -1;
        for (int x = 0; x < q->w; x++) { uint32_t p = l[x]; if (!(p >> 24)) continue; if (b < 0) a = x; b = x; if (!many && (!seen || p != last)) { many = pal_of(m, p) < 0; last = p; seen = 1; } }
        if (b >= 0) { if (y0 > y) y0 = y; y1 = y; if (a < x0) x0 = a; if (b > x1) x1 = b; }
    }
    if (x1 < 0) x0 = y0 = x1 = y1 = 0; *c = (Cell){ .x = x0, .y = y0, .w = x1 - x0 + 1, .h = y1 - y0 + 1 }; size_t n = (size_t)c->w * c->h; int ok = fits(G, many ? n * 3 : n);
    if (ok && !many) c->idx = room_for(G, n), ok = c->idx != 0; else if (ok) { c->px = room_for(G, n * 2); c->al = room_for(G, n); ok = c->px && c->al; }
    for (int y = 0; ok && y < c->h; y++) {
        fetch(q, f, y0 + y, l, l + q->w); size_t at = (size_t)y * c->w;
        for (int x = 0; x < c->w; x++) { uint32_t p = l[x0 + x]; if (!(p >> 24)) p = 0; solid &= p >> 24 == 255; if (c->idx) { int k = pal_of(m, p); if (k < 0) { ok = 2; break; } c->idx[at + x] = (uint8_t)k; } else { c->px[at + x] = to565(p); c->al[at + x] = (uint8_t)(p >> 24); } }
        if (ok == 2) {                      /* 256 colours and clear pixels too */
            free(c->idx); c->idx = 0; c->px = room_for(G, n * 2); c->al = room_for(G, n); ok = c->px && c->al; y = -1;
        }
    }
    if (ok && c->idx) { c->npal = m->n; c->tab = malloc((size_t)m->n * 8 + 8); if (!c->tab) ok = 0; else for (int i = 0; i < m->n; i++) { uint32_t p = m->pal[i]; c->tab[i] = p >> 24 ? (p >> 24) << 16 | to565(p) : 0; c->tab[m->n + i] = p; } }
    if (ok && c->px && solid) { free(c->al); c->al = 0; }
    free(m); if (!ok) cell_free(c); return ok;
}
static int cell_copy(Gfx *G, const Cell *s, Cell *d) {
    size_t n = (size_t)s->w * s->h; *d = *s; d->idx = 0; d->tab = 0; d->px = 0; d->al = 0; if (!fits(G, cell_bytes(s))) return 0;
#define COPY(f, k) if (s->f) { if (!(d->f = room_for(G, k))) { cell_free(d); return 0; } memcpy(d->f, s->f, k); }
    COPY(idx, n) COPY(tab, (size_t)s->npal * 8) COPY(px, n * 2) COPY(al, n) return 1;
}

/* ---------- pages and entries ---------- */
static uint32_t slots(Gm *g, int n) {       /* n entries in a row; 0 = none left */
    uint32_t k = g->ndyn / SLOT, run = 0; for (uint32_t i = 0; i < k; i++) { run = g->dyn[i * SLOT + SLOT - 1] ? 0 : run + 1; if (run == (uint32_t)n) { k = i + 1; break; } }
    if (run != (uint32_t)n) {
        uint32_t more = (uint32_t)n - run + 64; if (g->total > DYN || more > 0x800000u - k) return 0; uint8_t *d = realloc(g->dyn, (size_t)(k + more) * SLOT); if (!d) return 0;
        g->dyn = d; memset(d + (size_t)k * SLOT, 0, (size_t)more * SLOT); k = k + more - 64; g->ndyn += more * SLOT;
    }
    k -= (uint32_t)n; for (int i = 0; i < n; i++) { uint8_t *e = g->dyn + (size_t)(k + (uint32_t)i) * SLOT; memset(e, 0, SLOT - 1); e[20] = e[21] = 0xFF; e[SLOT-1] = 1; } return DYN + k * SLOT;
}
static void unslot(Gm *g, uint32_t tp, int n) { for (int i = 0; i < n; i++) { uint8_t *e = g->dyn + (tp - DYN) + (size_t)i * SLOT; memset(e, 0, SLOT); e[20] = e[21] = 0xFF; } }     /* whoever still has the number finds page -1 */
static void own_free(Vm *vm, Own *w, int cells) { gx_fold();
    if (!w) return; Gfx *G = GX; Page *p = w->page; if (w->tp) unslot(vm->g, w->tp, w->n);
    if (p) { G->held -= p->bytes; G->cached -= p->bytes; if (cells) for (int i = 0; i < p->ncell; i++) cell_free(&p->cell[i]); free(p->cell); free(p->of); if (w->pno >= 0) G->made[w->pno] = 0; free(p); G->ctab = 0; shd_forget(vm); }
    free(w);
}
/* n frames of q->w x q->h. The first ones are those of old (moved, on success old is gone), or copies of the ones of from */
static Own *own_make(Rows *q, int n, Own *old, const Own *from, const char *what) {
    Vm *vm = q->vm; Gfx *G = GX; Gm *g = vm->g; int k = 0, have = old ? old->n : 0; const char *why = "not enough memory for this picture";
    if (q->w < 1 || q->h < 1 || q->w > MAXSIDE || q->h > MAXSIDE || n < 1 || n > 100000) { say(vm, what, "impossible picture size"); return 0; }
    if (g->total > DYN) { say(vm, what, "the game file is too big for new pictures"); return 0; }
    uint32_t *l = from ? 0 : malloc((size_t)q->w * 12); Own *w = calloc(1, sizeof *w); Page *p = calloc(1, sizeof *p); if (w) { w->pno = -1; w->page = p; } if (!w || !p || (!l && !from)) goto bad;
    p->cell = calloc((size_t)n, sizeof(Cell)); p->of = calloc((size_t)n, sizeof(CellOf)); if (!p->cell || !p->of) goto bad; p->ncell = n; p->im.w = q->w; p->im.h = q->h; p->state = 1; p->bytes = sizeof(Page) + sizeof(Own); G->held += p->bytes; G->cached += p->bytes;
    while (k < G->nmade && G->made[k]) k++; if (k > 32000) { why = "too many pictures"; goto bad; }
    if (k == G->nmade) { Page **m = realloc(G->made, (size_t)(k + 32) * sizeof *m); if (!m) goto bad; memset(m + k, 0, 32 * sizeof *m); G->made = m; G->nmade = k + 32; }
    for (int i = have; i < n; i++) { if (!(from ? cell_copy(G, &from->page->cell[i], &p->cell[i]) : cell_make(q, i, &p->cell[i], l))) goto bad; size_t b = cell_bytes(&p->cell[i]); p->bytes += b; G->held += b; G->cached += b; }
    if (!(w->tp = slots(g, n))) goto bad; w->n = n; w->pno = k; G->made[k] = p;
    if (old) { Page *o = old->page; memcpy(p->cell, o->cell, (size_t)have * sizeof(Cell)); for (int i = 0; i < have; i++) p->bytes += cell_bytes(&p->cell[i]); G->held += o->bytes; G->cached += o->bytes; o->ncell = 0; own_free(vm, old, 0); }
    w->box[0] = w->box[1] = MAXSIDE; w->box[2] = w->box[3] = -1;
    for (int i = 0; i < n; i++) {
        Cell *c = &p->cell[i]; int v[11] = { c->x, c->y, c->w, c->h, c->x, c->y, c->w, c->h, q->w, q->h, -2 - k }; uint32_t tp = w->tp + (uint32_t)i * SLOT; uint8_t *e = g->dyn + (tp - DYN); for (int j = 0; j < 11; j++) { e[2*j] = (uint8_t)v[j]; e[2*j+1] = (uint8_t)(v[j] >> 8); }
        p->of[i] = (CellOf){ tp, i }; if (c->x < w->box[0]) w->box[0] = c->x; if (c->y < w->box[1]) w->box[1] = c->y; if (c->x + c->w - 1 > w->box[2]) w->box[2] = c->x + c->w - 1; if (c->y + c->h - 1 > w->box[3]) w->box[3] = c->y + c->h - 1;
    }
    p->nof = n; free(l); G->ctab = 0; return w;
bad: free(l); if (w) own_free(vm, w, 1); else free(p); say(vm, what, why); return 0;
}

/* ---------- sprites ---------- */
static Sprite *spr(Vm *vm, int i) { return i >= 0 && i < vm->g->nspr && !vm->g->spr[i].gone ? &vm->g->spr[i] : 0; }
static void mask_free(Vm *vm, Sprite *s) { if (s->mask) { GX->held -= s->maskn; GX->cached -= s->maskn; free(s->mask); s->mask = 0; s->maskn = 0; } }
static int mask_new(Vm *vm, uint64_t n, uint8_t **m) { *m = n < 0x40000000u && fits(GX, n) ? room_for(GX, (size_t)n) : 0; if (!*m) return 0; GX->held += (size_t)n; GX->cached += (size_t)n; return 1; }
static void wipe(Vm *vm, Sprite *s) { own_free(vm, s->own, 1); s->own = 0; mask_free(vm, s); }
static int newid(Vm *vm) {                  /* -1 = no memory */
    Gfx *G = GX; Gm *g = vm->g; if (!G->capspr) G->spr0 = G->capspr = g->nspr; int i = -1, n = g->nspr - G->spr0;
    if (G->ngone >= KEEPIDS) for (int k = 0; k < n && i < 0; k++) { int j = G->spr0 + (G->idat + k) % n; if (g->spr[j].gone) { i = j; G->idat = j - G->spr0 + 1; G->ngone--; } }
    if (i < 0) { if (g->nspr == G->capspr) { Sprite *s = realloc(g->spr, (size_t)(G->capspr + 64) * sizeof *s); if (!s) return -1; g->spr = s; G->capspr += 64; } i = g->nspr++; }
    g->spr[i] = (Sprite){ .name = "", .speed = 1, .speed_unit = 1 }; inst_forget(vm); return i;
}
static void drop(Vm *vm, int i) { Gm *g = vm->g; wipe(vm, &g->spr[i]); g->spr[i] = (Sprite){ .name = "<undefined>", .gone = 1 }; inst_forget(vm); if (i >= GX->spr0 && GX->capspr) GX->ngone++; }
static void autobox(Sprite *s) { Own *w = s->own; s->l = w->box[0]; s->t = w->box[1]; s->r = w->box[2]; s->b = w->box[3]; }
static void name(Sprite *s, int i) { if (s->own) { snprintf(s->own->name, sizeof s->own->name, "__newsprite%d", i); s->name = s->own->name; } else s->name = "__newsprite"; }
static int made(Vm *vm, int at, Own *w, int width, int height, int ox, int oy) {      /* at: the sprite to change, -1 = a new one */
    int i = at >= 0 ? at : newid(vm); if (i < 0) { own_free(vm, w, 1); return -1; } Sprite *s = &vm->g->spr[i]; const char *nm = s->name; float sp = s->speed; int un = s->speed_unit, was = s->own && s->name == s->own->name; if (at >= 0) wipe(vm, s);
    *s = (Sprite){ .name = nm, .w = width, .h = height, .ox = ox, .oy = oy, .nframes = w->n, .speed = sp, .speed_unit = un, .mw = width, .mh = height, .own = w }; inst_forget(vm); autobox(s); if (at < 0 || was) name(s, i); return i;
}
static int http(const char *f) { return !strncmp(f, "http://", 7) || !strncmp(f, "https://", 8); }
static int load(Vm *vm, const char *f, Image *im) {
    uint32_t n = 0; if (http(f)) { say(vm, f, "there is no internet here"); return 0; } uint8_t *d = data_load(vm, f, &n); if (!d) { say(vm, f, "this picture file is not there"); return 0; } char err[100]; int rc;
    gx_makeroom(GX, gfx_cache / 4); if (n > 3 && (!memcmp(d, "\xFF\xD8\xFF", 3) || !memcmp(d, "GIF", 3) || !memcmp(d, "BM", 2))) { rc = -1; snprintf(err, sizeof err, "only PNG pictures can be loaded, not JPEG, GIF or BMP"); }
    else { rc = img_decode(d, n, im, err, sizeof err); if (rc && !strncmp(err, "not enough memory", 17)) { gx_makeroom(GX, gfx_cache); rc = img_decode(d, n, im, err, sizeof err); } }
    free(d); if (rc) say(vm, f, err); return !rc;
}
static int add(Vm *vm, int at, const char *f, int n, int back, int smooth, int ox, int oy) {
    Image im; if (!load(vm, f, &im)) return -1; if (n < 1) n = 1; if (n > im.w) n = im.w;
    Rows q = { .vm = vm, .fn = im_row, .w = im.w / n, .h = im.h, .smooth = smooth, .im = &im }; set_key(&q, back); Own *w = own_make(&q, n, 0, 0, f); img_free(&im); return w ? made(vm, at, w, q.w, q.h, ox, oy) : -1;
}
#define B(i) (c > (i) && v_true(a[i]))
#define O(i) (c > (i) ? IA(i) : 0)
FN(s_add) { NEED(2); int n = IA(1), b = B(2), s = B(3), x = O(4), y = O(5); NUM(add(vm, -1, ST(0), n, b, s, x, y)); }
FN(s_addext) { NEED(4); int n = IA(1), x = IA(2), y = IA(3); Str *f = v_string(vm, a[0]).u.s; int i = add(vm, -1, f->s, n, 0, 0, x, y); async_post(vm, AS_IMAGE, i, i < 0 ? -1 : 0, 0, v_str(f)); NUM(i); }
FN(s_replace) { NEED(3); int i = IA(0), n = IA(2), b = B(3), s = B(4), x = O(5), y = O(6); return v_bool(spr(vm, i) && add(vm, i, ST(1), n, b, s, x, y) >= 0); }
FN(s_delete) { NEED(1); int i = IA(0); if (!spr(vm, i)) return v_bool(0); drop(vm, i); return v_bool(1); }
static int copy(Vm *vm, int at, int from) {
    Sprite *s = spr(vm, from); if (!s || at == from) return s ? at : -1; Own *w = 0; uint8_t *m = 0; size_t mn = s->maskn;
    if (s->own) { Rows q = { .vm = vm, .w = s->w, .h = s->h }; if (!(w = own_make(&q, s->own->n, 0, s->own, "sprite copy"))) return -1; }
    if (s->mask && !mask_new(vm, mn, &m)) { own_free(vm, w, 1); say(vm, "sprite copy", "not enough memory for its mask"); return -1; } if (m) memcpy(m, s->mask, mn);
    int i = at >= 0 ? at : newid(vm); if (i < 0) { own_free(vm, w, 1); if (m) { GX->held -= mn; GX->cached -= mn; free(m); } return -1; }
    s = &vm->g->spr[from]; Sprite *d = &vm->g->spr[i]; const char *nm = d->name; int was = d->own && d->name == d->own->name; if (at >= 0) wipe(vm, d); *d = *s; inst_forget(vm); d->own = w; d->mask = m; d->name = nm; if (at < 0 || was) name(d, i); return i;
}
FN(s_dup) { NEED(1); NUM(copy(vm, -1, IA(0))); }
FN(s_assign) { NEED(2); int i = IA(0), j = IA(1); if (spr(vm, i)) copy(vm, i, j); return V_U; }
/* more frames behind the ones that sprite i has. more: rows of the new ones, counted from frame first */
static int append(Vm *vm, int i, Rows *more, int n) {
    Sprite *s = &vm->g->spr[i]; if (!s->own) {            /* the frames in the file stay as they are: take a copy of the pixels */
        Rows q = { .vm = vm, .fn = spr_row, .w = s->w, .h = s->h, .spr = i, .kx = 1, .ky = 1 }; if (s->nframes < 1) return 0; Own *w = own_make(&q, s->nframes, 0, 0, s->name); if (!w) return 0; s->own = w; s->frames = 0; memset(w->box, 0xFF, sizeof w->box); }
    Own *w = s->own; int was = s->name == w->name, box = !s->mask && !s->nmask && s->l == w->box[0] && s->t == w->box[1] && s->r == w->box[2] && s->b == w->box[3];
    if (!(w = own_make(more, w->n + n, w, 0, was ? "sprite" : s->name))) return 0; s->own = w; s->nframes = w->n; inst_forget(vm); if (box) autobox(s); if (was) name(s, i); return 1;
}
FN(s_merge) {
    NEED(2); int i = IA(0), j = IA(1); Sprite *s = spr(vm, i), *t = spr(vm, j); if (!s || !t || t->nframes < 1 || s->w < 1 || s->h < 1) return V_U; if (i == j) { if ((j = copy(vm, -1, i)) < 0) return V_U; s = spr(vm, i); t = spr(vm, j); }
    Rows q = { .vm = vm, .fn = spr_row, .w = s->w, .h = s->h, .spr = j, .first = s->nframes, .kx = (float)t->w / s->w, .ky = (float)t->h / s->h }; append(vm, i, &q, t->nframes); if (j != IA(1)) drop(vm, j); return V_U;
}
static int surf(Vm *vm, int id, int x, int y, int w, int h, int back, int smooth, Rows *q) {
    Gfx *G = GX; *q = (Rows){ .vm = vm, .fn = surf_row, .w = w, .h = h, .smooth = smooth, .x = x, .y = y }; if (!gx_surf_src(G, id, &q->surf)) { say(vm, "picture from a surface", "this surface does not exist"); return 0; } if (w < 1 || h < 1 || w > MAXSIDE || h > MAXSIDE || x < -1000000 || y < -1000000 || x > 1000000 || y > 1000000) { say(vm, "picture from a surface", "impossible picture size"); return 0; }
    Surf *s = &G->surf[id]; q->ku = (float)s->w / s->lw; q->kv = (float)s->h / s->lh; set_key(q, back); return 1;
}
FN(s_fromsurf) { NEED(5); Rows q; int ox = O(7), oy = O(8); if (!surf(vm, IA(0), IA(1), IA(2), IA(3), IA(4), B(5), B(6), &q)) NUM(-1); Own *w = own_make(&q, 1, 0, 0, "sprite from a surface"); NUM(w ? made(vm, -1, w, q.w, q.h, ox, oy) : -1); }
FN(s_addsurf) {                             /* another size is stretched to that of the sprite */
    NEED(6); Rows q; int i = IA(0); Sprite *s = spr(vm, i); if (!s || !surf(vm, IA(1), IA(2), IA(3), IA(4), IA(5), B(6), B(7), &q)) return V_U;
    if (q.w != s->w || q.h != s->h) { Own *w = own_make(&q, 1, 0, 0, "sprite from a surface"); if (!w) return V_U; Rows r = { .vm = vm, .fn = spr_row, .w = s->w, .h = s->h, .tp = w->tp, .kx = (float)q.w / s->w, .ky = (float)q.h / s->h }; append(vm, i, &r, 1); own_free(vm, w, 1); }
    else append(vm, i, &q, 1);
    return V_U;
}
FN(s_alpha) {
    NEED(2); int i = IA(0), j = IA(1); Sprite *s = spr(vm, i), *t = spr(vm, j); if (!s || !t || s->nframes < 1 || t->nframes < 1) return V_U;
    Rows q = { .vm = vm, .fn = alpha_row, .w = s->w, .h = s->h, .spr = i, .kx = 1, .ky = 1, .spr2 = j, .kx2 = (float)t->w / s->w, .ky2 = (float)t->h / s->h }; Own *w = own_make(&q, s->nframes, 0, 0, s->name); if (!w) return V_U;
    int was = s->own && s->name == s->own->name; own_free(vm, s->own, 1); s->own = w; s->frames = 0; if (was) name(s, i); return V_U;
}
FN(s_mask) {                                /* sprite, one mask per frame, box: 0 automatic, 1 all, 2 given; left, top, right, bottom, kind: 0 exact, 1 box, 2 ellipse, 3 diamond, 4 exact per frame, 5 box that turns; tolerance */
    NEED(9); int i = IA(0), sep = v_true(a[1]), mode = IA(2), box[4], kind = IA(7), tol = IA(8); for (int k = 0; k < 4; k++) { int v = IA(3 + k); box[k] = v < -30000 ? -30000 : v > 30000 ? 30000 : v; } Sprite *s = spr(vm, i); if (!s || s->w < 1 || s->h < 1 || s->nframes < 1 || s->w > MAXSIDE || s->h > MAXSIDE) return V_U;
    if (kind == 4) { sep = 1; kind = 0; } int W = s->w, H = s->h, n = kind == 0 && sep ? s->nframes : 1, st = (W + 7) >> 3; size_t one = (size_t)st * H; uint32_t *l = malloc((size_t)W * 4); uint8_t *m = 0; uint64_t all = kind == 1 || kind == 5 ? 0 : (uint64_t)one * n; mask_free(vm, s);
    if (!l || (all && !mask_new(vm, all, &m))) { free(l); say(vm, s->name, "not enough memory for its mask"); s->nmask = 0; s->mkind = 0; return V_U; } if (m) memset(m, 0, (size_t)all);
    if (mode == 1) { box[0] = box[1] = 0; box[2] = W - 1; box[3] = H - 1; } else if (mode == 0) { box[0] = W; box[1] = H; box[2] = box[3] = -1; }
    if (mode == 0 || kind == 0) for (int f = 0; f < s->nframes; f++) { uint32_t tp = gx_frame(GX, i, (float)f); for (int y = 0; y < H; y++) {
        tp_row(vm, tp, W, y, 1, 1, l); uint8_t *R = kind == 0 ? m + (n > 1 ? (size_t)f * one : 0) + (size_t)y * st : 0;
        for (int x = 0; x < W; x++) if ((int)(l[x] >> 24) > tol) { if (R) R[x >> 3] |= (uint8_t)(128 >> (x & 7)); if (mode == 0) { if (x < box[0]) box[0] = x; if (y < box[1]) box[1] = y; if (x > box[2]) box[2] = x; if (y > box[3]) box[3] = y; } } } }
    if (box[2] < box[0] || box[3] < box[1]) box[0] = box[1] = box[2] = box[3] = 0; free(l);
    if (kind == 2 || kind == 3) { float cx = (float)(box[0] + box[2] + 1) / 2, cy = (float)(box[1] + box[3] + 1) / 2, rx = (float)(box[2] + 1 - box[0]) / 2, ry = (float)(box[3] + 1 - box[1]) / 2; for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { float u = fabsf((float)x + 0.5f - cx) / rx, v = fabsf((float)y + 0.5f - cy) / ry; if (kind == 2 ? u * u + v * v <= 1 : u + v <= 1) m[(size_t)y * st + (x >> 3)] |= (uint8_t)(128 >> (x & 7)); } }
    inst_forget(vm); s->l = box[0]; s->t = box[1]; s->r = box[2]; s->b = box[3]; s->mask = m; s->maskn = (size_t)all; s->nmask = m ? n : 0; s->mkind = m ? 1 : kind == 5 ? 2 : 0; s->mcrop = 0; s->mx = s->my = 0; s->mw = W; s->mh = H; return V_U;
}

/* ---------- PNG files ---------- */
typedef struct { uint8_t *d; size_t n, cap; uint32_t bb; int nb, bad; } Out;
static void byte(Out *o, uint32_t v) { if (o->n == o->cap) { size_t k = o->cap ? o->cap + o->cap / 2 : 4096; uint8_t *d = o->bad ? 0 : realloc(o->d, k); if (!d) { o->bad = 1; o->n = 0; if (!o->cap) return; } else { o->d = d; o->cap = k; } } o->d[o->n++] = (uint8_t)v; }
static void word(Out *o, uint32_t v) { for (int k = 24; k >= 0; k -= 8) byte(o, v >> k); }
static void bits(Out *o, uint32_t v, int n) { o->bb |= v << o->nb; o->nb += n; while (o->nb >= 8) { byte(o, o->bb); o->bb >>= 8; o->nb -= 8; } }
static void code(Out *o, uint32_t v, int n) { uint32_t r = 0; for (int i = 0; i < n; i++) r |= (v >> i & 1) << (n - 1 - i); bits(o, r, n); }
static void lit(Out *o, int s) { if (s < 144) code(o, 48u + (uint32_t)s, 8); else if (s < 256) code(o, 400u + (uint32_t)s - 144, 9); else if (s < 280) code(o, (uint32_t)s - 256, 7); else code(o, 192u + (uint32_t)s - 280, 8); }
static void pack(Out *o, const uint8_t *s, size_t n) {              /* zlib data: one block with the fixed codes */
    uint32_t *last = calloc(4096, 4), A = 1, D = 0; byte(o, 0x78); byte(o, 1); bits(o, 3, 3);
    for (size_t i = 0; i < n; ) {
        uint32_t len = 0; size_t from = 0; if (last && n - i >= 3) { uint32_t h = (s[i] | (uint32_t)s[i+1] << 8 | (uint32_t)s[i+2] << 16) * 0x9E3779B1u >> 20; from = last[h]; last[h] = (uint32_t)i + 1; if (from-- && i - from <= 32768) while (len < 258 && i + len < n && s[from + len] == s[i + len]) len++; }
        if (len < 4) { lit(o, s[i++]); continue; }
        uint32_t v = len - 3, d = (uint32_t)(i - from) - 1; int e = 0; if (len == 258) lit(o, 285); else { while (v >> (e + 3)) e++; if (v < 8) lit(o, 257 + (int)v); else { lit(o, 257 + 4 * e + (int)(v >> e)); bits(o, v & ((1u << e) - 1), e); } }
        e = 0; while (d >> (e + 2)) e++; if (d < 4) code(o, d, 5); else { code(o, (uint32_t)(2 * e) + (d >> e), 5); bits(o, d & ((1u << e) - 1), e); } i += len;
    }
    lit(o, 256); if (o->nb) bits(o, 0, 8 - o->nb); for (size_t i = 0; i < n; i++) { A += s[i]; if (A >= 65521) A -= 65521; D += A; if (D >= 65521) D -= 65521; } word(o, D << 16 | A); free(last);
}
static void chunk(Out *o, const char *t, const uint8_t *d, size_t n) { word(o, (uint32_t)n); size_t at = o->n; for (int i = 0; i < 4; i++) byte(o, (uint8_t)t[i]); for (size_t i = 0; i < n; i++) byte(o, d[i]); if (o->bad) return; uint32_t c = ~0u; for (size_t i = at; i < o->n; i++) { c ^= o->d[i]; for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); } word(o, ~c); }
static int save(Rows *q, int first, int n, const char *file) {      /* n frames side by side; 1 = saved */
    Vm *vm = q->vm; uint64_t W = (uint64_t)q->w * n, size = (W * 4 + 1) * (uint64_t)q->h; if (q->w < 1 || q->h < 1 || W > MAXSIDE || q->h > MAXSIDE || size > 0x10000000u) { say(vm, file, "the picture is too big to save"); return 0; }
    gx_makeroom(GX, (size_t)size); uint32_t *l = malloc((size_t)W * 4); Pal *m = calloc(1, sizeof *m); uint8_t *r = 0; Out z = {0}, o = {0}; int few = 1, ok = 0; if (!l || !m) goto end;
#define LINE for (int f = 0; f < n; f++) q->fn(q, first + f, y, l + (size_t)f * q->w); for (size_t x = 0; x < W; x++) if (!(l[x] >> 24)) l[x] = 0;
    for (int y = 0; y < q->h && few; y++) { LINE for (size_t x = 0; x < W && few; x++) if (!x || l[x] != l[x-1]) few = pal_of(m, l[x]) >= 0; }
    size_t row = (size_t)W * (few ? 1 : 4) + 1; if (!(r = malloc(row * q->h))) goto end;
    for (int y = 0; y < q->h; y++) { uint8_t *d = r + row * y; *d++ = 0; LINE for (size_t x = 0; x < W; x++) if (few) *d++ = (uint8_t)pal_of(m, l[x]); else for (int k = 0; k < 32; k += 8) *d++ = (uint8_t)(l[x] >> k); }
    pack(&z, r, row * q->h); free(r); r = 0; if (z.bad) goto end; uint8_t h[13] = { 0, 0, (uint8_t)(W >> 8), (uint8_t)W, 0, 0, (uint8_t)(q->h >> 8), (uint8_t)q->h, 8, few ? 3 : 6, 0, 0, 0 }, t[768] = {0};
    for (int i = 0; i < 8; i++) byte(&o, (uint8_t)"\x89PNG\r\n\x1a\n"[i]); chunk(&o, "IHDR", h, 13);
    if (few) { for (int i = 0; i < m->n; i++) for (int k = 0; k < 3; k++) t[3*i+k] = (uint8_t)(m->pal[i] >> 8 * k); chunk(&o, "PLTE", t, (size_t)m->n * 3); for (int i = 0; i < m->n; i++) t[i] = (uint8_t)(m->pal[i] >> 24); chunk(&o, "tRNS", t, (size_t)m->n); }
    chunk(&o, "IDAT", z.d, z.n); chunk(&o, "IEND", 0, 0); if (o.bad) goto end; ok = 1; free(z.d); z.d = 0; free(l); l = 0; free(m); m = 0; if (data_save(vm, file, o.d, o.n)) { say(vm, file, "the picture could not be saved"); ok = 0; } goto out;
end: say(vm, file, "not enough memory to save the picture");
out: free(l); free(m); free(r); free(z.d); free(o.d); return ok;
}
FN(s_save) { NEED(3); int i = IA(0), f = IA(1); const char *n = ST(2); Sprite *s = spr(vm, i); if (!s || s->nframes < 1) return v_bool(0); f %= s->nframes; if (f < 0) f += s->nframes; Rows q = { .vm = vm, .fn = spr_row, .w = s->w, .h = s->h, .spr = i, .kx = 1, .ky = 1 }; return v_bool(save(&q, f, 1, n)); }
FN(s_strip) { NEED(2); int i = IA(0); const char *n = ST(1); Sprite *s = spr(vm, i); if (!s || s->nframes < 1) return v_bool(0); Rows q = { .vm = vm, .fn = spr_row, .w = s->w, .h = s->h, .spr = i, .kx = 1, .ky = 1 }; return v_bool(save(&q, 0, s->nframes, n)); }
FN(u_save) { NEED(2); Rows q; int i = IA(0); const char *n = ST(1); Gfx *G = GX; int ok = G && i >= 0 && i < G->nsurf && G->surf[i].px; return v_bool(ok && surf(vm, i, 0, 0, G->surf[i].lw, G->surf[i].lh, 0, 0, &q) && save(&q, 0, 1, n)); }
FN(u_savepart) { NEED(6); Rows q; int i = IA(0), x = IA(2), y = IA(3), w = IA(4), h = IA(5); const char *n = ST(1); return v_bool(surf(vm, i, x, y, w, h, 0, 0, &q) && save(&q, 0, 1, n)); }

/* ---------- backgrounds (GameMaker 1) ---------- */
static int back_file(Gfx *G) { const Chunk *c = gm_chunk(G->g, "BGND"); return c && c->len >= 4 && gm_u32(G->g, c->off) <= c->len / 4 ? (int)gm_u32(G->g, c->off) : 0; }
static int back_set(Vm *vm, int i, uint32_t tp, Own *w) {     /* i < 0: a new one. tp 0: no longer there */
    Gfx *G = GX; int n0 = back_file(G); if (i < 0) for (i = n0; i < G->nbk && G->bk[i].tp; i++) {}
    if (i >= G->nbk) { int k = i + 16; Bk *b = realloc(G->bk, (size_t)k * sizeof *b); if (!b) { own_free(vm, w, 1); return -1; } memset(b + G->nbk, 0, (size_t)(k - G->nbk) * sizeof *b); G->bk = b; G->nbk = k; }
    Bk *b = &G->bk[i]; own_free(vm, b->own, 1); *b = (Bk){ tp, w, 1 }; if (w) snprintf(w->name, sizeof w->name, "__newbackground%d", i); return i;
}
static uint32_t back(Vm *vm, int i) { return GX ? gx_back(GX, i) : 0; }
static int back_new(Vm *vm, int at, Rows *q, const char *what) { Own *w = own_make(q, 1, 0, 0, what); return w ? back_set(vm, at, w->tp, w) : -1; }
static int back_load(Vm *vm, int at, const char *f, int key, int smooth) { Image im; if (!load(vm, f, &im)) return -1; Rows q = { .vm = vm, .fn = im_row, .w = im.w, .h = im.h, .smooth = smooth, .im = &im }; set_key(&q, key); int i = back_new(vm, at, &q, f); img_free(&im); return i; }
FN(k_add) { NEED(1); int b = B(1), s = B(2); NUM(back_load(vm, -1, ST(0), b, s)); }
FN(k_replace) { NEED(2); int i = IA(0), b = B(2), s = B(3); return v_bool(back(vm, i) && back_load(vm, i, ST(1), b, s) >= 0); }
FN(k_delete) { NEED(1); int i = IA(0); if (!back(vm, i)) return v_bool(0); return v_bool(back_set(vm, i, 0, 0) >= 0); }
static int back_copy(Vm *vm, int at, int from) {
    uint32_t tp = back(vm, from); if (!tp || at == from) return tp ? at : -1; Own *o = from < GX->nbk ? GX->bk[from].own : 0; if (!o) return back_set(vm, at, tp, 0);
    Rows q = { .vm = vm, .w = o->page->im.w, .h = o->page->im.h }; Own *w = own_make(&q, 1, 0, o, "background copy"); return w ? back_set(vm, at, w->tp, w) : -1;
}
FN(k_dup) { NEED(1); NUM(back_copy(vm, -1, IA(0))); }
FN(k_assign) { NEED(2); int i = IA(0), j = IA(1); if (back(vm, i)) back_copy(vm, i, j); return V_U; }
FN(k_fromsurf) { NEED(5); Rows q; if (!surf(vm, IA(0), IA(1), IA(2), IA(3), IA(4), B(5), B(6), &q)) NUM(-1); NUM(back_new(vm, -1, &q, "background from a surface")); }
static void one_row(Rows *q, int f, int y, uint32_t *o) { for (int x = 0; x < q->w; x++) o[x] = q->tp; }
FN(k_color) { NEED(3); Rows q = { .vm = vm, .fn = one_row, .w = IA(0), .h = IA(1), .tp = 0xFF000000u | ((uint32_t)v_int(vm, a[2]) & 0xFFFFFF) }; NUM(back_new(vm, -1, &q, "background_create_color")); }
FN(k_alpha) {
    NEED(2); int i = IA(0); uint32_t s = back(vm, i), t = back(vm, IA(1)); if (!s || !t) return V_U; Gm *g = vm->g; int w = rd16(g, s+16), h = rd16(g, s+18); if (!w || !h) return V_U;
    Rows q = { .vm = vm, .fn = alpha_row, .w = w, .h = h, .tp = s, .kx = 1, .ky = 1, .tp2 = t, .kx2 = (float)rd16(g, t+16) / (float)w, .ky2 = (float)rd16(g, t+18) / (float)h }; back_new(vm, i, &q, "background"); return V_U;
}
FN(k_save) { NEED(2); uint32_t t = back(vm, IA(0)); const char *n = ST(1); if (!t) return v_bool(0); Rows q = { .vm = vm, .fn = spr_row, .w = rd16(vm->g, t+16), .h = rd16(vm->g, t+18), .tp = t, .kx = 1, .ky = 1 }; return v_bool(save(&q, 0, 1, n)); }

const Builtin bi_spr[] = {
    {"sprite_add",s_add},{"sprite_add_ext",s_addext},{"sprite_replace",s_replace},{"sprite_delete",s_delete},{"sprite_duplicate",s_dup},{"sprite_assign",s_assign},{"sprite_merge",s_merge},{"sprite_create_from_surface",s_fromsurf},{"sprite_add_from_surface",s_addsurf},
    {"sprite_collision_mask",s_mask},{"sprite_set_alpha_from_sprite",s_alpha},{"sprite_save",s_save},{"sprite_save_strip",s_strip},{"surface_save",u_save},{"surface_save_part",u_savepart},
    {"background_add",k_add},{"background_replace",k_replace},{"background_delete",k_delete},{"background_duplicate",k_dup},{"background_assign",k_assign},{"background_create_from_surface",k_fromsurf},{"background_create_color",k_color},{"background_create_colour",k_color},{"background_set_alpha_from_background",k_alpha},{"background_save",k_save},{0,0}
};
