/* Rooms on screen: layers, tiles, backgrounds, views, cameras, and the drawing part of a frame (sections 5 and 10.3). */
#include "gfx_int.h"
#include <stdio.h>
#ifndef GFX_MAXW
#define GFX_MAXW 800                            /* largest picture; bigger games are drawn smaller */
#define GFX_MAXH 600
#endif
#define FA(i) ((float)v_num(vm, a[i]))
#define IA(i) ((int)v_int(vm, a[i]))
#define NUM(x) return v_real((gm_real)(x))
static int ver(Gm *g, int a, int b, int c) { return g->major != a ? g->major > a : g->minor != b ? g->minor > b : g->rel >= c; }

/* ---------- small helpers for the view_* and background_* arrays ---------- */
static float ga(Vm *vm, int g, int i) { Val v = vm->gv[g]; return v.t == V_ARR ? v.u.a->n > i ? (float)v_num(vm, v.u.a->v[i]) : 0 : (float)v_num(vm, v); }
static void sa(Vm *vm, int g, int i, float x) { Val *v = &vm->gv[g]; if (v->t != V_ARR) { *v = v_arr(arr_new(vm, 8)); v->u.a->owned = 1; } if (v->u.a->n <= i) arr_grow(vm, v->u.a, i + 1); v->u.a->v[i] = v_real(x); }

/* ---------- layers ---------- */
Layer *layer_new(Gfx *G, const char *name, int type, int depth) {
    G->layer = realloc(G->layer, (G->nlayer + 1) * sizeof(Layer)); if (!G->layer) vm_err(G->vm, "out of memory"); Layer *l = &G->layer[G->nlayer++]; memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name); l->type = type; l->depth = depth; l->visible = 1; l->id = ++G->nextid; return l;
}
static int mapid(Gfx *G) { return TMAP0 + G->nmaps++ % (ID0 - TMAP0); }
static unsigned elgen;        /* a new number whenever a part of a layer may have changed that layer_plain looks at */
static Elem *newelem(Gfx *G, Layer *l) { elgen++; l->el = realloc(l->el, (l->nel + 1) * sizeof(Elem)); if (!l->el) vm_err(G->vm, "out of memory"); Elem *e = &l->el[l->nel++]; memset(e, 0, sizeof *e); e->id = ++G->nextid; e->visible = 1; e->xs = e->ys = e->alpha = 1; e->color = 0xFFFFFF; e->sprite = -1; e->back = -1; return e; }
static Layer *findlayer(Vm *vm, Val v) {
    Gfx *G = GX; if (!G) return 0; if (v.t == V_STR) { for (int i = 0; i < G->nlayer; i++) if (!G->layer[i].dead && !strcmp(G->layer[i].name, v.u.s->s)) return &G->layer[i]; return 0; }
    int n = (int)v_int(vm, v); for (int i = 0; i < G->nlayer; i++) if (!G->layer[i].dead && G->layer[i].id == n) return &G->layer[i]; return 0;
}
int layer_lookup(Vm *vm, Val v) { Layer *l = findlayer(vm, v); return l ? l->id : -1; }
int layer_depth_of(Vm *vm, int id) { Layer *l = findlayer(vm, v_i32(id)); return l ? l->depth : 0; }
static void setcolor(Elem *e, uint32_t c) { e->color = c & 0xFFFFFF; e->alpha = (c >> 24) / 255.0f; }
static void load_layers(Gfx *G, uint32_t list) {
    Gm *g = G->g; Vm *vm = G->vm; uint32_t n = gm_u32(g, list); if (n > 100000 || n > g->n / 4) return;
    int fx = ver(g, 2022, 1, 0);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t p = gm_u32(g, list + 4 + 4*i), q; if (!p) continue; Layer *l = layer_new(G, gm_strptr(g, gm_u32(g, p)), (int)gm_u32(g, p+8), (int)gm_u32(g, p+12));
        l->id = (int)gm_u32(g, p+4); if (l->id >= G->nextid && l->id < 1000000000) G->nextid = l->id + 1; l->x = rdf(g, p+16); l->y = rdf(g, p+20); l->hs = rdf(g, p+24); l->vs = rdf(g, p+28); l->visible = gm_u32(g, p+32) != 0; q = p + 36; if (fx) q += 12 + 12 * gm_u32(g, q + 8);
        if (l->type == LY_BACK) { Elem *e = newelem(G, l); e->visible = gm_u32(g, q) != 0; e->sprite = (int)gm_u32(g, q+8); e->htile = gm_u32(g, q+12) != 0; e->vtile = gm_u32(g, q+16) != 0; e->stretch = gm_u32(g, q+20) != 0; setcolor(e, gm_u32(g, q+24)); e->frame = rdf(g, q+28); e->speed = rdf(g, q+32); e->unit = (int)gm_u32(g, q+36); e->kind = LY_BACK; }
        else if (l->type == LY_TILE) {
            l->bg = (int)gm_u32(g, q); l->cols = (int)gm_u32(g, q+4); l->rows = (int)gm_u32(g, q+8); q += 12; l->tmid = mapid(G); if (l->cols < 0 || l->rows < 0 || l->cols > 20000 || l->rows > 20000 || (int64_t)l->cols * l->rows > 64 * (int64_t)g->n) { l->cols = l->rows = 0; continue; }
            size_t want = (size_t)l->cols * l->rows, k = 0; l->tile = calloc(want + 1, 4); if (!l->tile) vm_err(vm, "out of memory for a tile layer");
            if (!ver(g, 2024, 2, 0)) for (; k < want; k++) l->tile[k] = gm_u32(g, q + 4*(uint32_t)k);
            else while (k < want && q < g->n) { int b = (int)(gm_u32(g, q++) & 255); if (b >= 128) { uint32_t w = gm_u32(g, q); q += 4; for (b = (b & 127) + 1; b-- && k < want; ) l->tile[k++] = w; } else for (; b-- && k < want; q += 4) l->tile[k++] = gm_u32(g, q); }
        }
        else if (l->type == LY_ASSET) {
            uint32_t t = gm_u32(g, q), s = gm_u32(g, q+4), c = t ? gm_u32(g, t) : 0; if (c > g->n / 4) c = 0;
            for (uint32_t k = 0; k < c; k++) { uint32_t r = gm_u32(g, t + 4 + 4*k); Elem *e = newelem(G, l); e->kind = LY_TILE; e->x = (float)(int)gm_u32(g, r); e->y = (float)(int)gm_u32(g, r+4); e->sprite = (int)gm_u32(g, r+8); e->sx = (int)gm_u32(g, r+12); e->sy = (int)gm_u32(g, r+16); e->sw = (int)gm_u32(g, r+20); e->sh = (int)gm_u32(g, r+24); e->xs = rdf(g, r+36); e->ys = rdf(g, r+40); setcolor(e, gm_u32(g, r+44)); }
            c = s ? gm_u32(g, s) : 0; if (c > g->n / 4) c = 0;
            for (uint32_t k = 0; k < c; k++) { uint32_t r = gm_u32(g, s + 4 + 4*k); Elem *e = newelem(G, l); e->kind = LY_ASSET; e->sprite = (int)gm_u32(g, r+4); e->x = (float)(int)gm_u32(g, r+8); e->y = (float)(int)gm_u32(g, r+12); e->xs = rdf(g, r+16); e->ys = rdf(g, r+20); setcolor(e, gm_u32(g, r+24)); e->speed = rdf(g, r+28); e->unit = (int)gm_u32(g, r+32); e->frame = rdf(g, r+36); e->rot = rdf(g, r+40); }
            s = g->v23 ? gm_u32(g, q+8) : 0; c = s && s < g->n - 4 ? gm_u32(g, s) : 0; if (c > g->n / 4) c = 0;
            for (uint32_t k = 0; k < c && s + 8 + 4*k <= g->n; k++) { uint32_t r = gm_u32(g, s + 4 + 4*k); if (!r || r > g->n - 44) continue; Elem *e = newelem(G, l); e->kind = LY_SEQ; e->x = (float)(int)gm_u32(g, r+8); e->y = (float)(int)gm_u32(g, r+12); e->xs = rdf(g, r+16); e->ys = rdf(g, r+20); setcolor(e, gm_u32(g, r+24)); e->rot = rdf(g, r+40); e->back = seq_make(vm, e->id, (int)gm_u32(g, r+4), rdf(g, r+36), rdf(g, r+28)); }
        }
    }
}
void layer_init(Vm *vm) { Gfx *G = GX; G->cam = calloc(8, sizeof(Cam)); G->ncam = 8; vm->gv[G_application_surface] = v_real(0); }
static void unload(Gfx *G) { for (int i = 0; i < G->nlayer; i++) { free(G->layer[i].el); free(G->layer[i].tile); } free(G->layer); G->layer = 0; G->nlayer = 0; free(G->old); G->old = 0; G->nold = 0; }
/* a persistent room keeps its layers, views and backgrounds. The head and the values come first: rooms_mark in rooms.c reads them */
enum { GV0 = G_view_enabled, GVN = G_background_height - G_view_enabled + 1 };
typedef struct { union { int n; Val pad; } head; Val v[GVN]; Layer *layer; int nlayer, nold, bgshow; Elem *old, gmback[8]; uint32_t bgcol; Cam cam[8]; } Stash;
static void seqs_away(Vm *vm, Stash *s, int on) { for (int i = 0; i < s->nlayer; i++) for (int k = 0; k < s->layer[i].nel; k++) if (s->layer[i].el[k].kind == LY_SEQ && !s->layer[i].el[k].dead && s->layer[i].el[k].back >= 0) seq_away(vm, s->layer[i].el[k].back, on); }
void *gfx_stash(Vm *vm) {
    Gfx *G = GX; if (!G) return 0; Stash *s = calloc(1, sizeof *s); if (!s) vm_err(vm, "out of memory"); s->head.n = GVN; memcpy(s->v, vm->gv + GV0, sizeof s->v); for (int i = 0; i < GVN; i++) vm->gv[GV0 + i] = v_real(0);
    s->layer = G->layer; s->nlayer = G->nlayer; s->old = G->old; s->nold = G->nold; s->bgcol = G->bgcol; s->bgshow = G->bgshow; memcpy(s->gmback, G->gmback, sizeof s->gmback); memcpy(s->cam, G->cam, sizeof s->cam); G->layer = 0; G->nlayer = 0; G->old = 0; G->nold = 0; seqs_away(vm, s, 1); return s;
}
void gfx_unstash(Vm *vm, void *p) {
    gx_tilegen++; Gfx *G = GX; Stash *s = p; if (!G || !s) return; seq_room(vm); seqs_away(vm, s, 0); unload(G); memcpy(vm->gv + GV0, s->v, sizeof s->v);
    G->layer = s->layer; G->nlayer = s->nlayer; G->old = s->old; G->nold = s->nold; G->bgcol = s->bgcol; G->bgshow = s->bgshow; memcpy(G->gmback, s->gmback, sizeof s->gmback); memcpy(G->cam, s->cam, sizeof s->cam); free(s);
}
void gfx_forget(void *p) { Stash *s = p; if (!s) return; for (int i = 0; i < s->nlayer; i++) { free(s->layer[i].el); free(s->layer[i].tile); } free(s->layer); free(s->old); free(s); }
/* background_width and background_height: the size of what background_index names; scripts only read them */
static void back_sizes(Vm *vm) { Gfx *G = GX; for (int i = 0; i < 8; i++) { int k = (int)ga(vm, G_background_index, i); uint32_t t = k >= 0 ? gx_back(G, k) : 0; sa(vm, G_background_width, i, t ? (float)rd16(G->g, t + 16) : 0); sa(vm, G_background_height, i, t ? (float)rd16(G->g, t + 18) : 0); } }
void gfx_room(Vm *vm) {                          /* a room starts: before its instances are made */
    gx_tilegen++; Gfx *G = GX; if (!G) return; Gm *g = G->g; Room *r = &g->room[vm->room]; uint32_t p = r->off, q, n; seq_room(vm); unload(G); if (!p) return;
    uint32_t fl = gm_u32(g, p + 36); G->bgcol = gm_u32(g, p + 24) & 0xFFFFFF; G->bgshow = gm_u32(g, p + 28) != 0; vm->gv[G_view_enabled] = v_bool(fl & 1); vm->gv[G_background_color] = vm->gv[G_background_colour] = v_real(G->bgcol); vm->gv[G_background_showcolor] = vm->gv[G_background_showcolour] = v_bool(G->bgshow);
    q = gm_u32(g, p + 44); n = q ? gm_u32(g, q) : 0;
    for (int i = 0; i < 8; i++) {
        uint32_t e = i < (int)n ? gm_u32(g, q + 4 + 4*i) : 0; int32_t f[14] = {0}; if (e) for (int k = 0; k < 14; k++) f[k] = (int32_t)gm_u32(g, e + 4*k); else f[13] = -1;
        static const int gi[14] = { G_view_visible, G_view_xview, G_view_yview, G_view_wview, G_view_hview, G_view_xport, G_view_yport, G_view_wport, G_view_hport, G_view_hborder, G_view_vborder, G_view_hspeed, G_view_vspeed, G_view_object };
        for (int k = 0; k < 14; k++) sa(vm, gi[k], i, (float)f[k]); sa(vm, G_view_camera, i, (float)i); sa(vm, G_view_angle, i, 0);
        G->cam[i] = (Cam){ (float)f[1], (float)f[2], (float)f[3], (float)f[4], 0, (float)f[11], (float)f[12], (float)f[9], (float)f[10], f[13], 1 };
    }
    q = gm_u32(g, p + 40); n = q ? gm_u32(g, q) : 0; memset(G->gmback, 0, sizeof G->gmback);
    for (int i = 0; i < 8; i++) {
        uint32_t e = i < (int)n ? gm_u32(g, q + 4 + 4*i) : 0; int32_t f[10] = {0}; if (e) for (int k = 0; k < 10; k++) f[k] = (int32_t)gm_u32(g, e + 4*k); else f[2] = -1;
        static const int gi[9] = { G_background_visible, G_background_foreground, G_background_index, G_background_x, G_background_y, G_background_htiled, G_background_vtiled, G_background_hspeed, G_background_vspeed };
        for (int k = 0; k < 9; k++) sa(vm, gi[k], i, (float)f[k]); G->gmback[i].stretch = f[9] != 0; sa(vm, G_background_alpha, i, 1); sa(vm, G_background_blend, i, 0xFFFFFF); sa(vm, G_background_xscale, i, 1); sa(vm, G_background_yscale, i, 1);
    }
    if (g->major < 2) back_sizes(vm);
    q = gm_u32(g, p + 52); n = q ? gm_u32(g, q) : 0; if (n > g->n / 4) n = 0; G->old = calloc(n + 1, sizeof(Elem)); G->nold = (int)n;
    for (uint32_t k = 0; k < n; k++) { uint32_t e = gm_u32(g, q + 4 + 4*k); Elem *t = &G->old[k]; t->kind = LY_TILE; t->visible = 1; t->x = (float)(int)gm_u32(g, e); t->y = (float)(int)gm_u32(g, e+4); t->back = g->major < 2 ? (int)gm_u32(g, e+8) : -1; t->sprite = g->major < 2 ? -1 : (int)gm_u32(g, e+8); t->sx = (int)gm_u32(g, e+12); t->sy = (int)gm_u32(g, e+16); t->sw = (int)gm_u32(g, e+20); t->sh = (int)gm_u32(g, e+24); t->depth = (int)gm_u32(g, e+28); t->id = (int)gm_u32(g, e+32); t->xs = rdf(g, e+36); t->ys = rdf(g, e+40); setcolor(t, gm_u32(g, e+44)); }
    if (g->major >= 2) { q = gm_u32(g, p + 88 + (fl & 0x40000 ? 4 : 0)); if (q) load_layers(G, q); }
}

/* ---------- drawing layers ---------- */
static void area(Gfx *G, float *l, float *t, float *r, float *b) { Xf *f = &G->xf; *l = -f->dx / f->sx; *t = -f->dy / f->sy; *r = (G->tgt->w - f->dx) / f->sx; *b = (G->tgt->h - f->dy) / f->sy; }
static void tiled(Gfx *G, uint32_t tp, float ox, float oy, float x, float y, float w, float h, float xs, float ys, int ht, int vt, uint32_t col, float al) {
    float l, t, r, b; area(G, &l, &t, &r, &b); w = fabsf(w * xs); h = fabsf(h * ys); if (!(w >= 1) || !(h >= 1)) return; float x0 = x, x1 = x, y0 = y, y1 = y;
    if (ht) { x0 = x + floorf((l - x) / w) * w; x1 = r + ox * xs; } if (vt) { y0 = y + floorf((t - y) / h) * h; y1 = b + oy * ys; }
    int nx = (int)fminf((x1 - x0) / w, 5000), ny = (int)fminf((y1 - y0) / h, 5000); if (x1 < x0 || y1 < y0) return;      /* counted, because far away X + w can equal X */
    for (int j = 0; j <= ny; j++) for (int i = 0; i <= nx; i++) gx_tp(G, tp, ox, oy, x0 + i * w, y0 + j * h, xs, ys, 0, col, al, 0);
}
static void drawtile(Gfx *G, Elem *e, float ox, float oy) { float r[4] = { (float)e->sx, (float)e->sy, (float)e->sw, (float)e->sh }; gx_tp(G, e->back >= 0 ? gx_back(G, e->back) : gx_frame(G, e->sprite, 0), 0, 0, e->x + ox, e->y + oy, e->xs, e->ys, 0, e->color, e->alpha, r); }
typedef struct { uint32_t tp, frames; int tw, th, bx, by, cols, n, count; int64_t len; } Tset;
static int tset(Gfx *G, int bg, Tset *t) {
    Gm *g = G->g; const Chunk *c = gm_chunk(g, "BGND"); if (!c || c->len < 4 || bg < 0 || (uint32_t)bg >= gm_u32(g, c->off)) return 0; uint32_t e = gm_u32(g, c->off + 4 + 4*bg); if (!e || g->major < 2) return 0;
    t->tp = gm_u32(g, e+16); t->tw = (int)gm_u32(g, e+24); t->th = (int)gm_u32(g, e+28); uint32_t k = e + 32 + (ver(g, 2024, 14, 1) ? 8 : 0); t->bx = (int)gm_u32(g, k); t->by = (int)gm_u32(g, k+4); t->cols = (int)gm_u32(g, k+8); t->n = (int)gm_u32(g, k+12); t->count = (int)gm_u32(g, k+16); t->len = (int64_t)(gm_u32(g, k+24) | (uint64_t)gm_u32(g, k+28) << 32); t->frames = k + 32;
    return t->tw > 0 && t->th > 0 && t->cols > 0 && t->n > 0 && t->tw < 5000 && t->th < 5000 && t->bx >= 0 && t->bx < 1000 && t->by >= 0 && t->by < 1000 && t->cols < 100000 && t->n < 100000;
}
static void onetile(Gfx *G, Tset *t, uint32_t w, float x, float y, uint32_t col, float al) {
    int i = w & 0x7FFFF; if (!i || i >= t->count) return; if (t->n > 1) { int64_t us = (int64_t)(v_num(G->vm, G->vm->gv[G_current_time]) * 1000), f = t->len > 0 ? us / t->len % t->n : 0; i = (int)gm_u32(G->g, t->frames + 4 * ((uint32_t)i * (uint32_t)t->n + (uint32_t)f)); }
    float r[4] = { (float)(i % t->cols * (t->tw + 2 * t->bx) + t->bx), (float)(i / t->cols * (t->th + 2 * t->by) + t->by), (float)t->tw, (float)t->th }, ox = w >> 28 & 1 ? (float)t->tw : 0, oy = w >> 29 & 1 ? (float)t->th : 0, xs = ox ? -1 : 1, ys = oy ? -1 : 1;
    if (w >> 30 & 1) gx_tp(G, t->tp, 0, 0, x + t->th - oy, y + ox, xs, ys, -90, col, al, r); else gx_tp(G, t->tp, 0, 0, x + ox, y + oy, xs, ys, 0, col, al, r);
}
static void drawmap(Gfx *G, Layer *l, float ox, float oy) {
    Tset t; if (!l->tile || !tset(G, l->bg, &t)) return; float L, T, R, B; area(G, &L, &T, &R, &B); int x0 = (int)floorf((L - ox) / t.tw), x1 = (int)floorf((R - ox) / t.tw), y0 = (int)floorf((T - oy) / t.th), y1 = (int)floorf((B - oy) / t.th);
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 >= l->cols) x1 = l->cols - 1; if (y1 >= l->rows) y1 = l->rows - 1;
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) { uint32_t w = l->tile[(size_t)y * l->cols + x]; if (w & 0x7FFFF) onetile(G, &t, w, ox + x * t.tw, oy + y * t.th, 0xFFFFFF, 1); }
}
static void back_draw(Gfx *, Layer *, Elem *);
void layer_draw(Gfx *G, Layer *l) {
    if (l->type == LY_TILE) { drawmap(G, l, l->x + l->tx, l->y + l->ty); return; }
    for (int i = 0; i < l->nel; i++) {
        Elem *e = &l->el[i]; if (e->dead || !e->visible) continue;
        if (e->kind == LY_TILE) drawtile(G, e, l->x, l->y);
        else if (e->kind == LY_SEQ) { ptrdiff_t n = l - G->layer; seq_draw(G, e, l->x, l->y); l = &G->layer[n]; }      /* its instances run scripts, which can add layers */
        else if (e->kind == LY_ASSET) gx_sprite(G, e->sprite, e->frame, l->x + e->x, l->y + e->y, e->xs, e->ys, e->rot, e->color, e->alpha);
        else back_draw(G, l, e);
    }
}
static void back_draw(Gfx *G, Layer *l, Elem *e) {
        { float L, T, R, B; area(G, &L, &T, &R, &B); if (e->sprite < 0) { gx_rect(G, L, T, R, B, e->color, e->alpha); return; } if (e->sprite >= G->g->nspr) return; Sprite *s = &G->g->spr[e->sprite]; uint32_t tp = gx_frame(G, e->sprite, e->frame);
            if (e->stretch) { float xs = (float)v_num(G->vm, G->vm->gv[G_room_width]) / s->w, ys = (float)v_num(G->vm, G->vm->gv[G_room_height]) / s->h; gx_tp(G, tp, 0, 0, l->x, l->y, xs, ys, 0, e->color, e->alpha, 0); }
            else tiled(G, tp, (float)s->ox, (float)s->oy, l->x + e->x, l->y + e->y, (float)s->w, (float)s->h, e->xs, e->ys, e->htile, e->vtile, e->color, e->alpha); }
}
static void oldbacks(Gfx *G, int fore) {
    Vm *vm = G->vm; if (G->g->major >= 2) return;
    for (int i = 0; i < 8; i++) { if (!ga(vm, G_background_visible, i) || (ga(vm, G_background_foreground, i) != 0) != fore) continue; uint32_t tp = gx_back(G, (int)ga(vm, G_background_index, i)); if (!tp) continue; float w = (float)rd16(G->g, tp+16), h = (float)rd16(G->g, tp+18), xs = ga(vm, G_background_xscale, i), ys = ga(vm, G_background_yscale, i); if (G->gmback[i].stretch) { xs = (float)v_num(vm, vm->gv[G_room_width]) / w; ys = (float)v_num(vm, vm->gv[G_room_height]) / h; }
        tiled(G, tp, 0, 0, ga(vm, G_background_x, i), ga(vm, G_background_y, i), w, h, xs, ys, ga(vm, G_background_htiled, i) != 0, ga(vm, G_background_vtiled, i) != 0, (uint32_t)ga(vm, G_background_blend, i), ga(vm, G_background_alpha, i)); }
}

/* ---------- views ---------- */
static void follow(Vm *vm, Cam *c) {
    if (c->target < 0) return; Obj *o = inst_find(vm, c->target); if (!o) return;
    float rw = (float)v_num(vm, vm->gv[G_room_width]), rh = (float)v_num(vm, vm->gv[G_room_height]);
    for (int k = 0; k < 2; k++) { float p = (float)R(o, k ? I_y : I_x), v = k ? c->y : c->x, w = k ? c->h : c->w, b = k ? c->vb : c->hb, s = k ? c->vs : c->hs, m = (k ? rh : rw) - w, n = v; if (2 * b >= w) n = floorf(p - w / 2); else { if (p < v + b) n = p - b; if (p > v + w - b) n = p - w + b; } if (n > m) n = m; if (n < 0) n = 0; if (s >= 0) { if (n > v + s) n = v + s; if (n < v - s) n = v - s; } if (k) c->y = n; else c->x = n; }
}
static void views(Vm *vm) {
    Gfx *G = GX; G->views_on = v_true(vm->gv[G_view_enabled]); G->portw = G->porth = 0; G->vout = 0; int first = -1, old = G->g->major < 2;
    for (int i = 0; i < 8; i++) {
        View *v = &G->view[i]; v->vis = ga(vm, G_view_visible, i) != 0; if (!G->views_on || !v->vis) continue; v->xp = ga(vm, G_view_xport, i); v->yp = ga(vm, G_view_yport, i); v->wp = ga(vm, G_view_wport, i); v->hp = ga(vm, G_view_hport, i); v->cam = old ? i : (int)ga(vm, G_view_camera, i);
        if (v->cam < 0 || v->cam >= G->ncam || !G->cam[v->cam].used) { v->vis = 0; continue; } Cam *c = &G->cam[v->cam];
        if (old) *c = (Cam){ ga(vm, G_view_xview, i), ga(vm, G_view_yview, i), ga(vm, G_view_wview, i), ga(vm, G_view_hview, i), 0, ga(vm, G_view_hspeed, i), ga(vm, G_view_vspeed, i), ga(vm, G_view_hborder, i), ga(vm, G_view_vborder, i), (int)ga(vm, G_view_object, i), 1 };
        follow(vm, c); if (old) { sa(vm, G_view_xview, i, c->x); sa(vm, G_view_yview, i, c->y); }
        if (!(c->w > 0) || !(c->h > 0) || !(v->wp > 0) || !(v->hp > 0)) { v->vis = 0; continue; } if (first < 0) first = i; G->portw = (int)fmaxf((float)G->portw, v->xp + v->wp); G->porth = (int)fmaxf((float)G->porth, v->yp + v->hp);
    }
    if (first >= 0) { int s = G->vsurf[first]; if (s > 0 && s < G->nsurf && G->surf[s].px) { G->vout = s; Surf *f = &G->surf[s]; if (f->al) { free(f->al); f->al = 0; f->flat = 0; } } }     /* a view fills all of it: no alpha needed */
    if (first < 0) { G->views_on = 0; G->portw = (int)v_num(vm, vm->gv[G_room_width]); G->porth = (int)v_num(vm, vm->gv[G_room_height]); }
    if (G->portw < 1) G->portw = 1; if (G->porth < 1) G->porth = 1;
    /* the application surface keeps the size of the first room; the ports of later rooms are stretched to fill it (DELTARUNE's town asks for 640x320 and fills 640x480) */
    if (!G->basew && G->portw >= 160 && G->porth >= 120) { G->basew = G->portw; G->baseh = G->porth; }
    int lw = G->appw ? G->appw : G->basew ? G->basew : G->portw, lh = G->appw ? G->apph : G->basew ? G->baseh : G->porth; float k = 1; if (first >= 0 && !G->vout) { View *v = &G->view[first]; k = fminf(1, G->cam[v->cam].w / v->wp * G->portw / lw); }      /* never draw more pixels than the view has */
    k = fminf(k, fminf((float)GFX_MAXW / lw, (float)GFX_MAXH / lh)); int w = (int)(lw * k + 0.5f), h = (int)(lh * k + 0.5f); if (w < 1) w = 1; if (h < 1) h = 1;
    G->cropx = 0; G->fullw = w; Surf *s[2] = { &G->surf[0], &G->back }; int W = w, L = lw; if (!G->app_auto && G->window && w == lw && w > G->window) { G->cropx = ((w - G->window) / 2 + 1) & ~1;     /* even: rows are copied two pixels at a time */ }
    for (int i = 0; i < (G->app_auto ? 1 : 2); i++) { if (i && G->cropx) W = L = G->window; w = W; lw = L; if (s[i]->w != w || s[i]->h != h || !s[i]->px) { free(s[i]->px); s[i]->px = calloc((size_t)w * h, 2); if (!s[i]->px) { s[i]->w = s[i]->h = 0; vm_err(vm, "out of memory for the screen"); } s[i]->w = w; s[i]->h = h; gx_resized(s[i]); } s[i]->lw = lw; s[i]->lh = lh; }
}
static float guiw(Gfx *G) { return (float)(G->guiw ? G->guiw : G->appw ? G->appw : G->basew ? G->basew : G->portw ? G->portw : 1); }
static float guih(Gfx *G) { return (float)(G->guih ? G->guih : G->appw ? G->apph : G->basew ? G->baseh : G->porth ? G->porth : 1); }
void gfx_mouse(Vm *vm) {
    Gfx *G = GX; if (!G || !G->surf[0].px) return; float x = (float)vm->in.mx / G->surf[0].w, y = (float)vm->in.my / G->surf[0].h, X = x * G->portw, Y = y * G->porth;
    if (G->views_on) for (int i = 0; i < 8; i++) { View *v = &G->view[i]; if (!v->vis || X < v->xp || Y < v->yp || X >= v->xp + v->wp || Y >= v->yp + v->hp) continue; Cam *c = &G->cam[v->cam]; X = c->x + (X - v->xp) * c->w / v->wp; Y = c->y + (Y - v->yp) * c->h / v->hp; break; }
    vm->gv[G_mouse_x] = v_real(X); vm->gv[G_mouse_y] = v_real(Y);
}

/* ---------- one frame ---------- */
void d8_clear_late(Gfx *), d8_clear_now(Gfx *);
typedef struct { float depth; int16_t kind, rank; int seq; void *p; } Item;      /* rank: the order of what has the same depth */
/* From GameMaker 2 on, what a script creates at a depth, or moves to one, gets a layer of its own there, which is drawn before (so behind) the room's layers of the
 * same depth. DELTARUNE needs this: the text of the car scene has to be drawn before the car, which reads what the text worked out. */
static int inst_rank(Vm *vm, Obj *o) {
    static int id; static const Layer *y; if (vm->g->major < 2) return 2; int k = (int)R(o, I_layer); if (k < 0) return -1;
    if (!y || id != k || y < GX->layer || y >= GX->layer + GX->nlayer || y->id != k || y->dead) { y = findlayer(vm, v_i32(k)); id = k; } return y && (float)y->depth == (float)R(o, I_depth) ? 2 : -1;
}
static int byd(const void *a, const void *b) { const Item *x = a, *y = b; return x->depth != y->depth ? (x->depth > y->depth ? -1 : 1) : x->rank != y->rank ? x->rank - y->rank : x->seq - y->seq; }
static void pass_from(Vm *vm, Item *l, int n, int sub, int from) { if (!vm->has_draw[sub]) return; for (int i = from; i < n; i++) if (l[i].kind == 2) { Obj *o = l[i].p; if (!o->dead && o->obj>=0 && vm->evtab[(size_t)o->obj*vm->nslot+vm->evslot[8][sub]].code>=0 && R(o, I_visible) > (gm_real)0.5) vm_event(vm, o, o, 8, sub, o->obj); } }
/* D8: few objects have the special draw events. They are picked out once per frame; when an object changes on the way, everything is looked at again. */
static uint8_t *quiet;      /* per object: its Draw event only draws */
/* D16: nodraw: its Draw event is empty and it has none of the special ones, so it is not even listed. actor: its Draw event does nothing but call a
 * script that draws the object the usual way with its own picture number (variable actor_name); that is done here without running the script. */
static uint8_t *nodraw, *actor; static int actor_name = -1; static Vm *nodraw_of;
int code_empty(Vm *vm, int ci) { return ci >= 0 && ci < vm->g->ncode && vm->g->code[ci].start >= vm->g->code[ci].len; }
static int actor_draw(Vm *vm, int ci, int *name) {
    static const int16_t IV[9] = { I_image_alpha, I_image_blend, I_image_angle, I_image_yscale, I_image_xscale, I_y, I_x, -1, I_sprite_index };
    Gm *g = vm->g; uint32_t w, v; if (ci < 0 || ci >= g->ncode) return 0; const Code *c = &g->code[ci]; const uint8_t *B = gm_at(g, c->base) + c->start;
#define TWO(p) memcpy(&w, B + (p), 4), memcpy(&v, B + (p) + 4, 4)
    if (c->len - c->start != 12 || c->len < c->start) return 0; TWO(0); if (w >> 24 != 0xD9 || (w & 0xFFFF) || v >= (uint32_t)g->nfunc || g->func[v].code < 0 || g->func[v].code >= g->ncode) return 0; int body = g->func[v].code; memcpy(&w, B + 8, 4); if (w >> 24 != 0x9E) return 0;
    c = &g->code[body]; B = gm_at(g, c->base) + c->start; if (c->len < c->start || c->len - c->start != 84) return 0;
    for (int k = 0; k < 9; k++) { TWO(8 * k); uint32_t n = v & 0x7FFFFFF; if (w != 0xC005FFFFu || (v >> 24 & 0xF8) != 0xA0 || n >= (uint32_t)vm->nni) return 0; if (k == 7) { if (vm->ni[n].ibv >= 0 || vm->ni[n].gbv >= 0 || vm->ni[n].arg >= 0) return 0; *name = (int)n; } else if (vm->ni[n].ibv != IV[k]) return 0; }
    TWO(72); if (w >> 24 != 0xD9 || (w & 0xFFFF) != 9 || v >= (uint32_t)g->nfunc || g->func[v].code >= 0 || strcmp(g->func[v].name, "draw_sprite_ext")) return 0; memcpy(&w, B + 80, 4); return w >> 24 == 0x9E;
#undef TWO
}
static int *few, nfew, capfew; static unsigned few_epoch; static uint8_t *special; static Vm *special_of;
static const uint8_t SPECIAL[7] = { 76, 72, 73, 77, 74, 64, 75 };
static int draws_only(Vm *, int, int);
static void pick(Vm *vm, Item *l, int n) {
    if (special_of != vm || !GX->picked) { GX->picked = 1; free(special); special = calloc((size_t)vm->g->nobj + 1, 1); if (!special) vm_err(vm, "out of memory"); special_of = vm; free(quiet); quiet = calloc((size_t)vm->g->nobj + 1, 1); if (!quiet) vm_err(vm, "out of memory"); if (vm->evslot[8][0] >= 0) for (int o = 0; o < vm->g->nobj; o++) quiet[o] = (uint8_t)draws_only(vm, vm->evtab[(size_t)o * vm->nslot + vm->evslot[8][0]].code, 0);
        for (int k = 0; k < 7; k++) { int s = vm->evslot[8][SPECIAL[k]]; if (s >= 0) for (int o = 0; o < vm->g->nobj; o++) { int c = vm->evtab[(size_t)o * vm->nslot + s].code; if (c >= 0 && !code_empty(vm, c)) special[o] = 1; } }
        Gm *g = vm->g; int d = vm->evslot[8][0]; free(nodraw); free(actor); nodraw = calloc((size_t)g->nobj + 1, 1); actor = calloc((size_t)g->nobj + 1, 1); if (!nodraw || !actor) vm_err(vm, "out of memory"); nodraw_of = vm; actor_name = -1;
        if (d >= 0) for (int o = 0; o < g->nobj; o++) { int c = vm->evtab[(size_t)o * vm->nslot + d].code, k = -1; if (!special[o] && code_empty(vm, c)) nodraw[o] = 1; if (actor_draw(vm, c, &k) && (actor_name < 0 || actor_name == k)) { actor_name = k; actor[o] = 1; } } }
    if (n > capfew) { int *q = realloc(few, (size_t)n * sizeof *q); if (!q) vm_err(vm, "out of memory"); few = q; capfew = n; }
    nfew = 0; for (int i = 0; i < n; i++) if (l[i].kind == 2) { int o = ((Obj *)l[i].p)->obj; if (o >= 0 && special[o]) few[nfew++] = i; } few_epoch = d8_epoch;
}
static void pass(Vm *vm, Item *l, int n, int sub) {
    if (!vm->has_draw[sub]) return; if (few_epoch != d8_epoch) { pass_from(vm, l, n, sub, 0); return; }
    const struct EvRef *t = vm->evtab + vm->evslot[8][sub];
    for (int k = 0; k < nfew; k++) { int i = few[k]; Obj *o = l[i].p; if (!o->dead && o->obj >= 0 && t[(size_t)o->obj * vm->nslot].code >= 0 && R(o, I_visible) > (gm_real)0.5) { vm_event(vm, o, o, 8, sub, o->obj); if (few_epoch != d8_epoch) { pass_from(vm, l, n, sub, i + 1); return; } } }
}
void draw_self(Gfx *G, Obj *o) { if (gx_skipped(G)) return; gx_sprite(G, (int)R(o, I_sprite_index), (float)R(o, I_image_index), (float)R(o, I_x), (float)R(o, I_y), (float)R(o, I_image_xscale), (float)R(o, I_image_yscale), (float)R(o, I_image_angle), (uint32_t)(int32_t)R(o, I_image_blend), (float)R(o, I_image_alpha)); }
/* 1 = this code only draws: it writes nothing but its own local variables and calls nothing but functions that draw or work something out. It need not
 * run when the picture is not shown. Whatever is not known here counts as no: with, random numbers, drawing settings, surfaces, sound, arrays written to. */
static int draws_only(Vm *vm, int ci, int depth) {
    static const char OK[] = " draw_self draw_sprite draw_sprite_ext draw_sprite_part draw_sprite_part_ext draw_sprite_stretched draw_sprite_stretched_ext draw_rectangle draw_line draw_line_width draw_circle draw_point draw_text draw_text_ext draw_text_transformed"
        " abs sin cos dsin dcos degtorad radtodeg floor ceil round sign min max clamp lerp real string string_char_at string_length string_width string_height lengthdir_x lengthdir_y point_distance point_direction instance_exists sprite_get_width sprite_get_height sprite_get_number ds_list_find_value ds_list_size ds_grid_get ds_grid_width ds_grid_height ";
    Gm *g = vm->g; if (ci < 0 || ci >= g->ncode || depth > 6) return 0; Code *c = &g->code[ci]; const uint8_t *B = gm_at(g, c->base);
    for (uint32_t p = c->start; p < c->len; ) {
        uint32_t w, v = 0; if (p + 4 > c->len) return 0; memcpy(&w, B + p, 4); p += 4; int op = w >> 24, t = w >> 16 & 15; if (p + 4 <= c->len) memcpy(&v, B + p, 4);
        if (op >= 0xC0 && op <= 0xC3) p += t == 0 || t == 3 ? 8 : t == 15 ? 0 : 4;
        else if (op == 0x45) { if (t == 15 || (int16_t)w != -7 || (v >> 24 & 0xF8) != 0xA0) return 0; p += 4; }
        else if (op == 0xD9) {
            if (v >= (uint32_t)g->nfunc) return 0; p += 4; const Func *f = &g->func[v]; if (f->code >= 0) { if (!draws_only(vm, f->code, depth + 1)) return 0; continue; }
            size_t n = strlen(f->name); if (!n) return 0; const char *q = OK; while ((q = strstr(q, f->name)) && !(n && q > OK && q[-1] == ' ' && q[n] == ' ')) q++; if (!q) return 0;
        } else if (!((op >= 7 && op <= 21) || op == 0x84 || op == 0x86 || (op >= 0x9C && op <= 0x9E) || (op >= 0xB6 && op <= 0xB8))) return 0;
    }
    return 1;
}
/* D16: the list is mostly in order already: the runs in it are found and merged. The order is complete (no two are equal), so it is the same as qsort's */
static inline __attribute__((always_inline)) int after(const Item *x, const Item *y) { return x->depth != y->depth ? x->depth < y->depth : x->rank != y->rank ? x->rank > y->rank : x->seq > y->seq; }
static void in_order(Item *l, int n) {
    static Item *t; static int *run, cap; if (n < 2) return;
    if (n > cap) { free(t); free(run); cap = n + 256; t = malloc((size_t)cap * sizeof *t); run = malloc(((size_t)cap + 2) * sizeof *run); if (!t || !run) { free(t); free(run); t = 0; run = 0; cap = 0; qsort(l, (size_t)n, sizeof *l, byd); return; } }
    int r = 0; run[r++] = 0; for (int i = 0; i < n; i++) { if (l[i].depth != l[i].depth) { qsort(l, (size_t)n, sizeof *l, byd); return; } if (i && after(&l[i-1], &l[i])) run[r++] = i; } run[r] = n;
    Item *a = l, *b = t;
    while (r > 1) {
        int w = 0; for (int k = 0; k < r; k += 2) {
            int i = run[k], m = run[k+1], e = k + 1 < r ? run[k+2] : m, j = m, o = i; run[w++] = i;
            while (i < m && j < e) b[o++] = after(&a[i], &a[j]) ? a[j++] : a[i++];
            while (i < m) b[o++] = a[i++]; while (j < e) b[o++] = a[j++];
        }
        run[w] = n; r = w; Item *x = a; a = b; b = x;
    }
    if (a != l) memcpy(l, a, (size_t)n * sizeof *l);
}
/* D16: places of the instances that were not listed because they draw nothing. When an object changes while the frame is drawn, those that would still have had their turn are put in after all */
static int *unlisted, nunlisted, capunlisted, list_changed; static unsigned unlisted_epoch;
static int readmit(Vm *vm, Item *l, int n, int i) {     /* l[i] is next. The list has room for every instance */
    int m = n; for (int k = 0; k < nunlisted; k++) { Obj *o = unlisted[k] < vm->ninst ? vm->inst[unlisted[k]] : 0; if (!o || o->dead) continue; Item x = { (float)R(o, I_depth), 2, (int16_t)inst_rank(vm, o), o->iid, o }; if (!i || after(&x, &l[i-1])) l[m++] = x; }
    nunlisted = 0; list_changed = 1; in_order(l + i, m - i); return m;
}
void draw_actor(Vm *, Obj *, const Val *);
/* 0: not plain. Otherwise 1 + the number of parts, which are all single tiles or backgrounds with one picture (counted as 48), on nothing or on a plain colour (part pcol, -1 = none) */
static int layer_plain(Gfx *G, Layer *y) {
    unsigned g = elgen + gx_tilegen + 1; if (y->pgen == g) return y->plain; y->pgen = g; y->plain = 0; y->pcol = -1; y->nback = 0; if (y->type == LY_TILE) return 0; int n = 0;
    for (int k = 0; k < y->nel; k++) { const Elem *e = &y->el[k]; if (e->dead) continue; if (e->kind == LY_TILE && !e->speed) n++; else if (e->kind == LY_BACK && e->sprite < 0 && e->visible && e->alpha >= 1 && !n && y->pcol < 0) y->pcol = k;
        else if (e->kind == LY_BACK && e->sprite >= 0 && e->sprite < G->g->nspr && !e->stretch && (!e->speed || G->g->spr[e->sprite].nframes == 1)) { n += 48; y->nback++; } else return 0; }
    return y->plain = 1 + n;
}
/* The plate: old rooms often begin with hundreds of small tiles that never change. Their picture, on the colour the screen is cleared with, is kept, and
 * only the edges that come into view are drawn. A pixel of the room at (x, y) lies at (x mod W, y mod H). Only for tiles at whole places, not stretched. */
static struct { uint16_t *px; int W, H, state, x, y, count, wait, age, back; uint32_t hash, col; unsigned gen, id; } plate = { .age = 1000 }; static int plated;     /* state: 1 right, -1 these tiles cannot be kept, 0 nothing there. plated: so many items of the list are done */
static int wrap(int v, int n) { v %= n; return v < 0 ? v + n : v; }
static void plate_fill(Gfx *G, const Item *l, int n, int x0, int y0, int x1, int y1) {
    Surf *t = G->tgt; Xf f = G->xf; int W = plate.W, H = plate.H;
    for (int y = y0, ye; y < y1; y = ye) { int oy = wrap(y, H); ye = y + H - oy; if (ye > y1) ye = y1;
        for (int x = x0, xe; x < x1; x = xe) { int ox = wrap(x, W); xe = x + W - ox; if (xe > x1) xe = x1;
            Surf s = { xe - x, ye - y, xe - x, ye - y, plate.px + (size_t)oy * W + ox, 0, W }; G->tgt = &s; G->xf = (Xf){ 1, 1, -(float)x, -(float)y }; gx_clear(G, plate.col, 255);
            for (int i = 0; i < n; i++) if (l[i].kind == 1) { Elem *e = &G->old[l[i].seq]; if (e->dead || !e->visible || e->x >= (float)xe || e->y >= (float)ye || e->x + (float)e->sw <= (float)x || e->y + (float)e->sh <= (float)y) continue; drawtile(G, e, 0, 0); }
            else if (l[i].kind == 0) { Layer *q = &G->layer[l[i].seq]; if (!q->visible) continue; if (q->pcol >= 0) gx_clear(G, q->el[q->pcol].color, 255); float lx = q->x, ly = q->y;
                for (int k = 0; k < q->nel; k++) { Elem *e = &q->el[k]; if (e->dead || !e->visible) continue; if (e->kind == LY_BACK && e->sprite >= 0) { back_draw(G, q, e); continue; } if (e->kind != LY_TILE || e->x + lx >= (float)xe || e->y + ly >= (float)ye || e->x + lx + (float)e->sw <= (float)x || e->y + ly + (float)e->sh <= (float)y) continue; drawtile(G, e, lx, ly); } } } }
    G->tgt = t; G->xf = f;
}
static int tile_fits(Gfx *G, const Elem *e) {
    int back = e->kind == LY_BACK && e->sprite >= 0; if (e->dead || !e->visible || (e->kind != LY_TILE && !back)) return 1; if (e->xs != 1 || e->ys != 1 || !(fabsf(e->x) < 1e6f) || !(fabsf(e->y) < 1e6f) || e->x != floorf(e->x) || e->y != floorf(e->y) || e->sw < 0 || e->sh < 0) return 0;
        uint32_t tp = !back && e->back >= 0 ? gx_back(G, e->back) : gx_frame(G, e->sprite, back ? e->frame : 0); if (tp && (tp > G->g->n - 22 || rd16(G->g, tp + 4) != rd16(G->g, tp + 12) || rd16(G->g, tp + 6) != rd16(G->g, tp + 14))) return 0;
    return 1;
}
static int plate_fits(Gfx *G, const Item *l, int n) {
    for (int i = 0; i < n; i++) if (l[i].kind == 1) { if (!tile_fits(G, &G->old[l[i].seq])) return 0; }
        else if (l[i].kind == 0) { Layer *y = &G->layer[l[i].seq]; if (!y->visible) continue; if (!(fabsf(y->x) < 1e6f) || !(fabsf(y->y) < 1e6f) || y->x != floorf(y->x) || y->y != floorf(y->y)) return 0; for (int k = 0; k < y->nel; k++) if (!tile_fits(G, &y->el[k])) return 0; }
    return 1;
}
static int plate_draw(Vm *vm, const Item *l, int n, uint32_t col) {          /* instead of clearing: 1 = the first tiles are on the screen, on that colour */
    Gfx *G = GX; Surf *t = G->tgt; plated = 0; if ((G->g->major < 2 && (!G->nold || n < 48)) || t != &G->surf[0] || t->al || !t->px || gx_skipped(G) || G->mode || G->fog || G->shd || vm->has_draw[72] || (nunlisted && d8_epoch != unlisted_epoch)) return 0;
    const Xf *f = &G->xf; if (f->sx != 1 || f->sy != 1 || !(fabsf(f->dx) < 16384) || !(fabsf(f->dy) < 16384)) return 0;
    /* between two pixels: every tile goes to the pixel its middle rounds to, so all of them move by the same whole number. Not near the half, where the sum with the place of a tile could round the other way */
    float dx_ = f->dx - 0.5f, dy_ = f->dy - 0.5f, qx = dx_ - floorf(dx_), qy = dy_ - floorf(dy_); if (qx < 0.03125f || qx > 0.96875f || qy < 0.03125f || qy > 0.96875f) return 0;
    int i = 0, m = 0, k = 0; uint32_t h = 0; for (; i < n; i++) { if (l[i].kind == 2) { Obj *o = l[i].p; if (o->dead || o->inseq || !(R(o, I_visible) > (gm_real)0.5)) continue; break; } if (l[i].kind == 0) { Layer *y = l[i].seq < G->nlayer ? &G->layer[l[i].seq] : 0; int q; uint32_t a, b; if (!y || y->dead) break; if (!y->visible) continue; if (!(q = layer_plain(G, y))) break; memcpy(&a, &y->x, 4); memcpy(&b, &y->y, 4);
            h = (((h * 0x9E3779B1u + (uint32_t)y->id) * 0x9E3779B1u ^ a) * 0x9E3779B1u ^ b) * 0x9E3779B1u + elgen; if (y->nback) for (int j = 0; j < y->nel; j++) { const Elem *e = &y->el[j]; if (e->dead || e->kind != LY_BACK || e->sprite < 0) continue; if (e->sprite >= G->g->nspr) return 0; const Sprite *s = &G->g->spr[e->sprite]; h = ((h ^ gx_frame(G, e->sprite, e->frame)) * 0x9E3779B1u + (uint32_t)s->ox * 4099u + (uint32_t)s->oy) * 0x9E3779B1u + (uint32_t)s->w * 4099u + (uint32_t)s->h; }
            k += q - 1; m = i + 1; continue; }
        if (l[i].kind != 1 || l[i].seq >= G->nold) break; h = h * 0x9E3779B1u + (uint32_t)l[i].seq + 1; k++; m = i + 1; }
    if (k < 48) return 0; if (G->g->major < 2) for (int b = 0; b < 8; b++) if (ga(vm, G_background_visible, b) && !ga(vm, G_background_foreground, b)) return 0;
    if (plate.age < 1000 && ++plate.age == 30) plate.back = 0;
    if (plate.gen != gx_tilegen || plate.hash != h || plate.count != k || plate.col != col || plate.W != t->w || plate.H != t->h || !plate.state) {
        if (plate.wait) { plate.wait--; return 0; } if (plate.age < 4) { plate.wait = plate.back = plate.back ? plate.back < 240 ? plate.back * 2 : 480 : 30; plate.age = 1000; return 0; } plate.age = 0;     /* tiles that change all the time */
        if (plate.W != t->w || plate.H != t->h || !plate.px) { free(plate.px); plate.px = 0; plate.state = 0; plate.W = t->w; plate.H = t->h; if ((size_t)t->w * t->h > 640 * 480 || !(plate.px = malloc((size_t)t->w * t->h * 2))) { plate.wait = 1000; return 0; } }
        plate.hash = h; plate.count = k; plate.col = col; plate.state = plate_fits(G, l, m) ? 2 : -1; plate.gen = gx_tilegen;
    }
    if (plate.state < 0) return 0; int x = -(int)ceilf(dx_), y = -(int)ceilf(dy_), W = plate.W, H = plate.H, dx = x - plate.x, dy = y - plate.y;
    if (plate.state == 2 || dx || dy) if (!++plate.id) plate.id = 1;
    if (plate.state == 2 || dx >= W || dx <= -W || dy >= H || dy <= -H) plate_fill(G, l, m, x, y, x + W, y + H);
    else {
        if (dx) plate_fill(G, l, m, dx > 0 ? plate.x + W : x, y, dx > 0 ? x + W : plate.x, y + H);
        if (dy) { int a = dx > 0 ? x : x - dx, b = a + W - (dx > 0 ? dx : -dx); plate_fill(G, l, m, a, dy > 0 ? plate.y + H : y, b, dy > 0 ? y + H : plate.y); }
    }
    plate.x = x; plate.y = y; plate.state = plate.gen == gx_tilegen; if (!plate.state) plate.age = 1000;        /* a picture was thrown out while drawing: right now, but to be made again */
    gx_from_plate(G, t, plate.px, wrap(x, W), wrap(y, H), plate.id); plated = m; return 1;
}
/* The place in inst_q of each instance on the list, so that those far from the screen are passed over without touching them */
static int *place, placed, capplace; static unsigned place_gen;
static void places(Vm *vm, const Item *l, int n, int same_) {
    unsigned gen = inst_order(vm); if (same_ && placed == n && place_gen == gen) return; placed = 0; place_gen = gen;
    if (n > capplace) { free(place); capplace = n + 256; place = malloc((size_t)capplace * sizeof *place); if (!place) { capplace = 0; return; } }
    for (int i = 0; i < n; i++) place[i] = l[i].kind == 2 ? ((Obj *)l[i].p)->pos : -1; placed = n;
}
/* remember where o can be seen. i: its picture; whole: it is visible */
static void seen(Vm *vm, Obj *o, int i, int whole) {
    int p = o->pos; if (p >= inst_q.n || vm->inst[p] != o) return; SeeBox *s = &inst_q.see[p]; float x = (float)R(o, I_x), y = (float)R(o, I_y);
    if (!whole) *s = (SeeBox){ -1e30f, -1e30f, -1e30f, -1e30f }; else if (!gx_extent(GX, i, (float)R(o, I_image_xscale), (float)R(o, I_image_yscale), (float)R(o, I_image_angle), &s->l, &s->t, &s->r, &s->b)) return; else { s->l += x; s->r += x; s->t += y; s->b += y; }
    o->gc.still |= Q_SEEN; inst_q.q[p] |= Q_SEEN;
}
static int world(Vm *vm, Item *l, int n) {              /* the length of the list afterwards */
    Gfx *G = GX; oldbacks(G, 0); pass(vm, l, n, 72); const struct EvRef *own = vm->evslot[8][0] < 0 ? 0 : vm->evtab + vm->evslot[8][0];
    /* the part of the room on the screen with a good margin: what lies outside is surely far away, without the exact sum. known: no script ran since, which could have changed it */
    int known = 0, hid = 0; float L = 0, T = 0, R_ = 0, B = 0;
    for (int i = plated; i < n || (nunlisted && d8_epoch != unlisted_epoch); i++) {       /* what comes before plated is on the screen already, or not visible */
        if (__builtin_expect(nunlisted && d8_epoch != unlisted_epoch, 0)) { n = readmit(vm, l, n, i); placed = 0; if (i >= n) break; }
        int at; if (i < placed && (at = place[i]) >= 0 && inst_q.q[at] & Q_SEEN) { const SeeBox *s = &inst_q.see[at];
            if (!known) { const Xf *f = &G->xf; known = 1; hid = gx_skipped(G); L = T = -INFINITY; R_ = B = INFINITY;
                if (G->tgt && f->sx >= 0.0625f && f->sy >= 0.0625f && fabsf(f->dx) < 65536 && fabsf(f->dy) < 65536) { L = (-8 - f->dx) / f->sx; R_ = ((float)G->tgt->w + 8 - f->dx) / f->sx; T = (-8 - f->dy) / f->sy; B = ((float)G->tgt->h + 8 - f->dy) / f->sy; } }
#ifdef LISTCHECK        /* tests: what is remembered must be what the instance says now */
            { Obj *o = l[i].p; SeeBox w; float x = (float)R(o, I_x), y = (float)R(o, I_y); if (vm->inst[at] != o) { fprintf(stderr, "LISTCHECK place %d\n", at); abort(); }
              if (!o->dead && !o->inseq) { int vis = R(o, I_visible) > (gm_real)0.5; if (s->l == -1e30f && s->r == -1e30f) { if (vis && R(o, I_sprite_index) >= 0 && R(o, I_sprite_index) < vm->g->nspr) { fprintf(stderr, "LISTCHECK hidden\n"); abort(); } }
                else if (vis && gx_extent(G, (int)R(o, I_sprite_index), (float)R(o, I_image_xscale), (float)R(o, I_image_yscale), (float)R(o, I_image_angle), &w.l, &w.t, &w.r, &w.b) && (w.l + x != s->l || w.r + x != s->r || w.t + y != s->t || w.b + y != s->b)) { fprintf(stderr, "LISTCHECK box of %d\n", o->iid); abort(); } } }
#endif
            if (hid || (s->r < L && s->l < L) || (s->l > R_ && s->r > R_) || (s->b < T && s->t < T) || (s->t > B && s->b > B) || gx_far(G, s->l, s->t, s->r, s->b)) continue; }
        if (l[i].kind == 2) { Obj *o = l[i].p; if (o->dead || o->inseq) continue; int vis = R(o, I_visible) > (gm_real)0.5; if (!vis) { if (!(o->gc.still & Q_SEEN)) seen(vm, o, 0, 0); continue; } if (o->obj >= 0 && quiet[o->obj] && gx_skipped(G)) continue; const Val *ix; if (o->obj >= 0 && actor[o->obj] && (ix = map_get(&o->m, actor_name))) { const Val *b = o->bv + I_sprite_index; if (!(o->gc.still & Q_SEEN) && (ix->t == V_REAL || ix->t == V_I32) && b->t == V_REAL && b->u.r == (gm_real)(int)b->u.r) seen(vm, o, (int)b->u.r, 1); draw_actor(vm, o, ix); continue; } known = 0; if ((!own || o->obj < 0 || own[(size_t)o->obj * vm->nslot].code < 0 || !vm_event(vm, o, o, 8, 0, o->obj)) && R(o, I_sprite_index) >= 0) { vm->ndraw++; if (!(o->gc.still & Q_SEEN) && (!own || o->obj < 0 || own[(size_t)o->obj * vm->nslot].code < 0)) seen(vm, o, (int)R(o, I_sprite_index), 1); draw_self(G, o); } }
        else if (known = 0, l[i].kind == 1) { if (l[i].seq < G->nold && !G->old[l[i].seq].dead && G->old[l[i].seq].visible) drawtile(G, &G->old[l[i].seq], 0, 0); } else if (l[i].kind == 3) part_draw(vm, l[i].seq); else { Layer *y = &G->layer[l[i].seq]; if (l[i].seq < G->nlayer && y->visible && !y->dead) layer_draw(G, y); }
    }
    pass(vm, l, n, 73); oldbacks(G, 1); return n;
}
/* 1 when the first thing drawn is a plain colour over the whole screen, so clearing first would be wasted */
static int covered(Vm *vm, Item *l, int n) {
    Gfx *G = GX; if (G->g->major < 2 || G->mode || G->fog || G->shd || vm->has_draw[72]) return 0;
    if (G->views_on) { int i = 0; while (i < 8 && !G->view[i].vis) i++; if (i == 8) return 0; View *v = &G->view[i]; if (v->xp > 0 || v->yp > 0 || v->xp + v->wp < G->portw || v->yp + v->hp < G->porth) return 0; }
    for (int i = 0; i < n; i++) {
        if (l[i].kind == 3) return 0;
        if (l[i].kind == 2) { if (R((Obj *)l[i].p, I_visible) > (gm_real)0.5) return 0; continue; }
        if (l[i].kind == 1) return 0;
        Layer *y = &G->layer[l[i].seq]; if (!y->visible) continue; if (y->type == LY_TILE) return 0;
        for (int k = 0; k < y->nel; k++) { Elem *e = &y->el[k]; if (e->dead || !e->visible) continue; return e->kind == LY_BACK && e->sprite < 0 && e->alpha >= 1; }
    }
    return 0;
}
/* Reuse sorted output only after matching the complete input sequence.
   A changed depth, pointer, instance ID, or layer invalidates the previous order. */
static int keep_order(Gfx *G, Item **items, int n){      /* 1 = nothing changed */
    static Item prior[768];
    static int count=-1;
    static Gfx *owner;
    Item *l=*items;
    if(list_changed){list_changed=0;count=-1;}
    if(n<=768 && G==owner && G->items && count==n){
        int i=0; while(i<n && l[i].depth==prior[i].depth && l[i].kind==prior[i].kind && l[i].rank==prior[i].rank && l[i].seq==prior[i].seq && l[i].p==prior[i].p)i++;
        if(i==n){free(l); *items=G->items; return 1;}
    }
    owner=G;
    count=n<=768?n:-1;
    if(count>=0) memcpy(prior,l,(size_t)n*sizeof *l);
    in_order(l,n);
    free(G->items); G->items=l; return 0;
}
void gfx_frame(Vm *vm) { gx_fold();
    Gfx *G = GX; if (!G) return; Gm *g = vm->g; gm_real fps = v_num(vm, vm->gv[G_room_speed]); if (fps < 1) fps = 60; vm->ev_other = 0;
    for (int i = 0; i < G->nlayer; i++) { Layer *l = &G->layer[i]; l->x += l->hs; l->y += l->vs; if (!layer_plain(G, l) || l->pcol >= 0 || l->nback) for (int k = 0; k < l->nel; k++) if (l->el[k].speed) l->el[k].frame += l->el[k].unit ? l->el[k].speed : l->el[k].speed / (float)fps; }
    if (g->major < 2) back_sizes(vm);
    if (g->major < 2) for (int i = 0; i < 8; i++) { float h = ga(vm, G_background_hspeed, i), v = ga(vm, G_background_vspeed, i); if (h) sa(vm, G_background_x, i, ga(vm, G_background_x, i) + h); if (v) sa(vm, G_background_y, i, ga(vm, G_background_y, i) + v); }
    uint16_t *last = G->own ? G->own->px : 0; int lastst = G->own ? G->own->st : 0, lastw = G->own ? G->own->w : 0, lasth = G->own ? G->own->h : 0; const Surf *owner = G->own; if (G->own) { G->own->px = G->ownpx; G->own->st = 0; G->own = 0; } views(vm);
    /* The application surface may lie in the host's screen memory too: every frame starts it anew below. Until then, and in a frame that is not shown, scripts can still read the last picture, so it stays where that was drawn */
    { Surf *s = &G->surf[0]; if (G->app_auto && last && owner == s && s->px == G->ownpx && s->w == lastw && s->h == lasth) { G->own = s; s->px = last; s->st = lastst; } gx_track(G); }
    { Surf *s = &G->back; if (!G->app_auto && G->ext && s->w == G->extw && s->h == G->exth) { gx_plain(s); G->own = s; G->ownpx = s->px; s->px = G->ext; s->st = G->extst; G->ext = 0; } }
    int n = 0; Item *l = malloc((size_t)(vm->ninst + G->nlayer + G->nold + part_count(vm) + 1) * sizeof *l); if (!l) vm_err(vm, "out of memory");
    for (int i = 0; i < G->nlayer; i++) if (!G->layer[i].dead && G->layer[i].type != LY_INST) l[n++] = (Item){ (float)G->layer[i].depth, 0, 0, i, 0 };
    if (G->nold) {          /* the old tiles, listed again only when one may have changed */
        static Item *shown; static int nshown, cap; static unsigned gen; static const Elem *of; if (gen != gx_tilegen || of != G->old || !shown) {
            if (G->nold > cap) { free(shown); shown = malloc((size_t)G->nold * sizeof *shown); cap = shown ? G->nold : 0; if (!shown) vm_err(vm, "out of memory"); }
            nshown = 0; gen = gx_tilegen; of = G->old; for (int i = 0; i < G->nold; i++) if (!G->old[i].dead && G->old[i].visible) shown[nshown++] = (Item){ (float)G->old[i].depth, 1, 1, i, &G->old[i] }; }
        memcpy(l + n, shown, (size_t)nshown * sizeof *l); n += nshown; }
    inst_order(vm); const uint8_t *nd = nodraw_of == vm && G->picked ? nodraw : 0; nunlisted = 0; unlisted_epoch = d8_epoch;
    if (nd && vm->ninst > capunlisted) { int *q = realloc(unlisted, ((size_t)vm->ninst + 256) * sizeof *q); if (q) { unlisted = q; capunlisted = vm->ninst + 256; } else nd = 0; }
    /* the instances, looked at again only when one may have changed */
    static Item *keep; static int *keepat, nkeep, capkeep, kepthid, keptn; static unsigned keptgen;      /* keepat: their places */ static const uint8_t *keptnd; unsigned gen = inst_order(vm);
    if (keep && !inst_relist && !inst_dying && keptgen == gen && keptn == vm->ninst && keptnd == nd) { memcpy(l + n, keep, (size_t)nkeep * sizeof *l); n += nkeep; nunlisted = kepthid;
#ifdef LISTCHECK
        { int k = n - nkeep, h = 0; for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (o->dead) continue; if (k < n && l[k].p == (void *)o) { if (l[k].depth != (float)R(o, I_depth)) { fprintf(stderr, "LISTCHECK depth\n"); abort(); } k++; } else { while (h < nunlisted && unlisted[h] < i) h++; if (h >= nunlisted || unlisted[h] != i) { fprintf(stderr, "LISTCHECK %d is not listed\n", o->iid); abort(); } } } if (k != n) { fprintf(stderr, "LISTCHECK too many\n"); abort(); } }
#endif
        goto listed; }
    int from = n, same = 0;     /* when some only came or went, those before the first of them stay as they are listed */
    if (keep && !inst_relist && !inst_dying && keptnd == nd) { same = inst_kept(keptgen); if (same > keptn) same = keptn; while (nkeep && keepat[nkeep-1] >= same) nkeep--; while (kepthid && unlisted[kepthid-1] >= same) kepthid--; memcpy(l + n, keep, (size_t)nkeep * sizeof *l); n += nkeep; nunlisted = kepthid; } else nkeep = 0;
    if (vm->ninst > capkeep) { int k = vm->ninst + 256; Item *p = realloc(keep, (size_t)k * sizeof *p); if (p) keep = p; int *q = realloc(keepat, (size_t)k * sizeof *q); if (q) keepat = q; if (p && q) capkeep = k; else { free(keep); keep = 0; capkeep = 0; } }
    for (int i = same; i < vm->ninst; i++) if (nd && inst_q.ob[i] >= 0 && nd[inst_q.ob[i]]) unlisted[nunlisted++] = i; else if (!vm->inst[i]->dead) { if (keep) keepat[n - from] = i; l[n++] = (Item){ (float)R(vm->inst[i], I_depth), 2, (int16_t)inst_rank(vm, vm->inst[i]), vm->inst[i]->iid, vm->inst[i] }; }
    if (keep) { memcpy(keep + nkeep, l + from + nkeep, (size_t)(n - from - nkeep) * sizeof *keep); nkeep = n - from; kepthid = nunlisted; keptn = vm->ninst; keptgen = gen; keptnd = nd; inst_relist = 0; for (int i = same; i < vm->ninst; i++) { vm->inst[i]->gc.still |= Q_LISTED; inst_q.q[i] |= Q_LISTED; } }
listed:
    for (int i = 0; i < part_count(vm); i++) { float d; if (part_shown(vm, i, &d)) l[n++] = (Item){ d, 3, 3, i, 0 }; }
    int same_ = keep_order(G,&l,n); places(vm, l, n, same_);
    if (!same_ || few_epoch != d8_epoch || special_of != vm) pick(vm, l, n);        /* freed next time, so an error in a script does not leak it */
    gx_fold(); G->nstack = 0; Surf *scr = G->app_auto ? &G->surf[0] : &G->back; Xf win = { (float)scr->w / scr->lw, (float)scr->h / scr->lh, scr == &G->back ? -(float)G->cropx : 0, 0 };
    G->tgt = scr; G->xf = win; pass(vm, l, n, 76);
    gx_fold(); if (G->app_auto && !gfx_skip) { Surf *s = &G->surf[0]; if (G->own == s) { s->px = G->ownpx; s->st = 0; G->own = 0; } if (G->ext && !G->vout && !s->al && s->w == G->extw && s->h == G->exth) { gx_plain(s); G->own = s; G->ownpx = s->px; s->px = G->ext; s->st = G->extst; } gx_track(G); }
    G->ext = 0;
    G->tgt = &G->surf[0]; int first = 1; if (G->vout) gx_clear(G, 0, 255);
    for (int i = 0; i < 8; i++) {
        View *v = &G->view[i]; if (G->views_on ? !v->vis : i > 0) continue; float px = 0, py = 0, pw = (float)G->portw, ph = (float)G->porth, x = 0, y = 0, w = (float)G->portw, h = (float)G->porth; if (G->views_on) { Cam *c = &G->cam[v->cam]; px = v->xp; py = v->yp; pw = v->wp; ph = v->hp; x = c->x; y = c->y; w = c->w; h = c->h; }
        int vs = G->views_on ? G->vsurf[i] : 0; if (vs <= 0 || vs >= G->nsurf || !G->surf[vs].px) vs = 0; Surf *t = &G->surf[vs]; float kx = (float)t->w / G->portw, ky = (float)t->h / G->porth; if (vs) { px = py = 0; pw = (float)t->w; ph = (float)t->h; kx = ky = 1; } G->tgt = t; int top = first || vs, empty = top && !covered(vm, l, n), was = first && !vs; first = 0; plated = 0;
        G->xf.sx = pw * kx / w; G->xf.sy = ph * ky / h; G->xf.dx = px * kx - x * G->xf.sx; G->xf.dy = py * ky - y * G->xf.sy; G->curview = i;
        int l0 = (int)(px * kx + 0.5f), t0 = (int)(py * ky + 0.5f), l1 = (int)((px + pw) * kx + 0.5f), t1 = (int)((py + ph) * ky + 0.5f); if (l0 < 0) l0 = 0; if (t0 < 0) t0 = 0; if (l1 > t->w) l1 = t->w; if (t1 > t->h) t1 = t->h;
        if (top) { uint32_t c = g->major < 2 && v_true(vm->gv[G_background_showcolor]) ? (uint32_t)v_int(vm, vm->gv[G_background_color]) : 0; if (!was || l0 || t0 || l1 < t->w || t1 < t->h || !plate_draw(vm, l, n, c)) if (empty) gx_clear(G, c, 255); } if (l0 >= l1 || t0 >= t1) continue;
        if (l0 || t0 || l1 < t->w || t1 < t->h) { gx_plain(t); gx_fold(); gx_mark(t, l0, t0, l1, t1); G->sub = (Surf){ l1 - l0, t1 - t0, l1 - l0, t1 - t0, t->px + t0 * ROW(t) + l0, 0, (int)ROW(t) }; G->tgt = &G->sub; G->xf.dx -= (float)l0; G->xf.dy -= (float)t0; }     /* a view does not draw outside its part of the window */
        vm->gv[G_view_current] = v_real(i); G->nstack = 0; n = world(vm, l, n); plated = 0;
    }
    gx_fold(); scr = G->app_auto ? &G->surf[0] : &G->back; if (!G->app_auto) { G->tgt = scr; d8_clear_late(G); } G->nstack = 0; G->tgt = scr; G->xf = win; pass(vm, l, n, 77);
    G->nstack = 0; G->tgt = scr; G->xf = (Xf){ (scr == &G->back ? G->fullw : scr->w) / guiw(G), scr->h / guih(G), win.dx, 0 }; pass(vm, l, n, 74); pass(vm, l, n, 64); pass(vm, l, n, 75);
    G->tgt = scr; d8_clear_now(G); gx_track_end(G); G->tgt = 0; G->nstack = 0;
}

/* ---------- functions ---------- */
FN(v_setsurf) { NEED(2); Gfx *G = GX; int i = IA(0), s = IA(1); if (G && i >= 0 && i < 8) G->vsurf[i] = s > 0 ? s : 0; return V_U; }
FN(v_getsurf) { NEED(1); Gfx *G = GX; int i = IA(0); NUM(G && i >= 0 && i < 8 && G->vsurf[i] ? G->vsurf[i] : -1); }
#define LAY Layer *l = c ? findlayer(vm, a[0]) : 0
FN(l_id) { NEED(1); LAY; NUM(l ? l->id : -1); } FN(l_exists) { NEED(1); LAY; return v_bool(l != 0); }
FN(l_name) { NEED(1); LAY; const char *s = l ? l->name : ""; return v_str(str_new(vm, s, strlen(s))); }
FN(l_getdepth) { NEED(1); LAY; NUM(l ? l->depth : 0); }
FN(l_depth) { NEED(2); LAY; if (l) { l->depth = IA(1); inst_relist = 1; for (int i = 0; i < vm->ninst; i++) if ((int)R(vm->inst[i], I_layer) == l->id) { vm->inst[i]->bv[I_depth] = v_real(l->depth); WROTE(vm->inst[i], I_depth); } } return V_U; }
#define LSET(n, f) FN(n) { NEED(2); LAY; if (l) l->f = FA(1); return V_U; }
#define LGET(n, f) FN(n) { NEED(1); LAY; NUM(l ? l->f : 0); }
LSET(l_x, x) LSET(l_y, y) LSET(l_hs, hs) LSET(l_vs, vs) LGET(l_gx, x) LGET(l_gy, y) LGET(l_ghs, hs) LGET(l_gvs, vs)
FN(l_setvis) { NEED(2); LAY; if (l) l->visible = v_true(a[1]); return V_U; } FN(l_getvis) { NEED(1); LAY; return v_bool(l && l->visible); }
FN(l_create) { NEED(1); Gfx *G = GX; if (!G) NUM(-1); char b[32]; snprintf(b, sizeof b, "_layer_%d", G->nextid + 1); Layer *l = layer_new(G, c > 1 ? v_string(vm, a[1]).u.s->s : b, LY_ASSET, IA(0)); NUM(l->id); }
FN(l_destroy) { NEED(1); LAY; if (l) { l->dead = 1; for (int i = 0; i < vm->ninst; i++) if ((int)R(vm->inst[i], I_layer) == l->id) vm->inst[i]->dead = 1; inst_dying = 1; inst_lowest = 0; } return V_U; }
FN(l_all) { UNUSED; Gfx *G = GX; Arr *r = arr_new(vm, 0); if (G) for (int i = 0; i < G->nlayer; i++) if (!G->layer[i].dead) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_real(G->layer[i].id); } return v_arr(r); }
FN(l_atdepth) { NEED(1); Gfx *G = GX; Arr *r = arr_new(vm, 0); int d = IA(0); if (G) for (int i = 0; i < G->nlayer; i++) if (!G->layer[i].dead && G->layer[i].depth == d) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_real(G->layer[i].id); } if (!r->n) { arr_grow(vm, r, 1); r->v[0] = v_real(-1); } return v_arr(r); }      /* a list, [-1] when there is none */
FN(l_addinst) { NEED(2); LAY; Obj *o = inst_find(vm, v_int(vm, a[1])); if (l && o) { o->bv[I_layer] = v_real(l->id); inst_relist = 1; o->bv[I_depth] = v_real(l->depth); WROTE(o, I_depth); } return V_U; }
static Elem *elem(Vm *vm, Val v) { Gfx *G = GX; int n = (int)v_int(vm, v); if (G) for (int i = 0; i < G->nlayer; i++) for (int k = 0; k < G->layer[i].nel; k++) if (G->layer[i].el[k].id == n && !G->layer[i].el[k].dead) return &G->layer[i].el[k]; return 0; }
Elem *layer_elem(Vm *vm, int id, int *layer) { Gfx *G = GX; if (G) for (int i = 0; i < G->nlayer; i++) if (!G->layer[i].dead) for (int k = 0; k < G->layer[i].nel; k++) if (G->layer[i].el[k].id == id && !G->layer[i].el[k].dead) { if (layer) *layer = G->layer[i].id; return &G->layer[i].el[k]; } return 0; }
Elem *layer_newelem(Vm *vm, Val v) { Layer *l = findlayer(vm, v); return l ? newelem(GX, l) : 0; }
FN(l_bgid) { NEED(1); LAY; if (l) for (int k = 0; k < l->nel; k++) if (l->el[k].kind == LY_BACK && !l->el[k].dead) NUM(l->el[k].id); NUM(-1); }
FN(l_mkbg) { NEED(2); LAY; if (!l) NUM(-1); Elem *e = newelem(GX, l); e->kind = LY_BACK; e->sprite = IA(1); NUM(e->id); }
FN(l_mkspr) { NEED(4); LAY; if (!l) NUM(-1); Elem *e = newelem(GX, l); e->kind = LY_ASSET; e->x = FA(1); e->y = FA(2); e->sprite = IA(3); if (e->sprite >= 0 && e->sprite < vm->g->nspr) { e->speed = vm->g->spr[e->sprite].speed; e->unit = vm->g->spr[e->sprite].speed_unit; } NUM(e->id); }
FN(l_sprid) { NEED(2); LAY; Str *s = v_string(vm, a[1]).u.s; (void)s; if (l) for (int k = 0; k < l->nel; k++) if (l->el[k].kind == LY_ASSET && !l->el[k].dead) NUM(l->el[k].id); NUM(-1); }
FN(l_eldel) { NEED(1); Elem *e = elem(vm, a[0]); if (e) { e->dead = 1; elgen++; } return V_U; } FN(l_elexists) { NEED(1); return v_bool(elem(vm, a[c-1]) != 0); }
#define ESET(n, f, x) FN(n) { NEED(2); Elem *e = elem(vm, a[0]); if (e) { e->f = x; if (e->kind != LY_ASSET) elgen++; } return V_U; }
#define EGET(n, f) FN(n) { NEED(1); Elem *e = elem(vm, a[0]); NUM(e ? e->f : 0); }
ESET(e_vis, visible, v_true(a[1])) ESET(e_spr, sprite, IA(1)) ESET(e_ht, htile, v_true(a[1])) ESET(e_vt, vtile, v_true(a[1])) ESET(e_st, stretch, v_true(a[1])) ESET(e_col, color, (uint32_t)v_int(vm, a[1]) & 0xFFFFFF) ESET(e_al, alpha, FA(1)) ESET(e_fr, frame, FA(1)) ESET(e_sp, speed, FA(1)) ESET(e_xs, xs, FA(1)) ESET(e_ys, ys, FA(1)) ESET(e_x, x, FA(1)) ESET(e_y, y, FA(1)) ESET(e_rot, rot, FA(1))
EGET(e_gvis, visible) EGET(e_gspr, sprite) EGET(e_gfr, frame) EGET(e_gsp, speed) EGET(e_gal, alpha) EGET(e_gcol, color) EGET(e_gx, x) EGET(e_gy, y) EGET(e_gxs, xs) EGET(e_gys, ys)
static Layer *tmap(Vm *vm, Val v) { Gfx *G = GX; int n = (int)v_int(vm, v); if (G) for (int i = 0; i < G->nlayer; i++) if (G->layer[i].type == LY_TILE && !G->layer[i].dead && G->layer[i].tmid == n) return &G->layer[i]; return 0; }
FN(t_id) { NEED(1); LAY; NUM(l && l->type == LY_TILE ? l->tmid : -1); }
static Val cell(Layer *l, int x, int y) { return v_real(l && l->tile && x >= 0 && y >= 0 && x < l->cols && y < l->rows ? (gm_real)(int32_t)l->tile[(size_t)y * l->cols + x] : -1); }
static int px2c(Vm *vm, Layer *l, float x, float y, int *cx, int *cy) { Tset t; *cx = *cy = -1; if (!l || !tset(GX, l->bg, &t)) return 0; *cx = (int)floorf((x - l->x - l->tx) / t.tw); *cy = (int)floorf((y - l->y - l->ty) / t.th); return *cx >= 0 && *cy >= 0 && *cx < l->cols && *cy < l->rows; }
FN(t_get) { NEED(3); return cell(tmap(vm, a[0]), IA(1), IA(2)); }
FN(t_getpx) { NEED(3); Layer *l = tmap(vm, a[0]); int x, y; px2c(vm, l, FA(1), FA(2), &x, &y); return cell(l, x, y); }
FN(t_cellx) { NEED(3); int x, y; NUM(px2c(vm, tmap(vm, a[0]), FA(1), FA(2), &x, &y) ? x : -1); } FN(t_celly) { NEED(3); int x, y; NUM(px2c(vm, tmap(vm, a[0]), FA(1), FA(2), &x, &y) ? y : -1); }
static Val setcell(Layer *l, int x, int y, uint32_t w) { if (!l || !l->tile || x < 0 || y < 0 || x >= l->cols || y >= l->rows) return v_bool(0); l->tile[(size_t)y * l->cols + x] = w; return v_bool(1); }
FN(t_set) { NEED(4); return setcell(tmap(vm, a[0]), IA(2), IA(3), (uint32_t)v_int(vm, a[1])); }
FN(t_setpx) { NEED(4); Layer *l = tmap(vm, a[0]); int x, y; px2c(vm, l, FA(2), FA(3), &x, &y); return setcell(l, x, y, (uint32_t)v_int(vm, a[1])); }
FN(t_w) { NEED(1); Layer *l = tmap(vm, a[0]); NUM(l ? l->cols : -1); } FN(t_h) { NEED(1); Layer *l = tmap(vm, a[0]); NUM(l ? l->rows : -1); }
FN(t_tw) { NEED(1); Layer *l = tmap(vm, a[0]); Tset t; NUM(l && tset(GX, l->bg, &t) ? t.tw : -1); } FN(t_th) { NEED(1); Layer *l = tmap(vm, a[0]); Tset t; NUM(l && tset(GX, l->bg, &t) ? t.th : -1); }
FN(t_x) { NEED(2); Layer *l = tmap(vm, a[0]); if (l) l->tx = FA(1); return V_U; } FN(t_y) { NEED(2); Layer *l = tmap(vm, a[0]); if (l) l->ty = FA(1); return V_U; } FN(t_gx) { NEED(1); Layer *l = tmap(vm, a[0]); NUM(l ? l->tx : 0); } FN(t_gy) { NEED(1); Layer *l = tmap(vm, a[0]); NUM(l ? l->ty : 0); }
FN(t_tileset) { NEED(1); Layer *l = tmap(vm, a[0]); NUM(l ? l->bg : -1); } FN(t_settileset) { NEED(2); Layer *l = tmap(vm, a[0]); if (l) l->bg = IA(1); return V_U; }
FN(t_create) { NEED(6); LAY; if (!l) NUM(-1); int w = IA(4), h = IA(5); if (w < 1 || h < 1 || w > 20000 || h > 20000 || (int64_t)w * h > 4000000) vm_err(vm, "a tile map of %d x %d is not possible", w, h); int d = l->depth; Gfx *G = GX; Layer *n = layer_new(G, "", LY_TILE, d); n->tx = FA(1); n->ty = FA(2); n->bg = IA(3); n->cols = w; n->rows = h; n->tile = calloc((size_t)w * h, 4); if (!n->tile) vm_err(vm, "out of memory for a tile map"); n->tmid = mapid(G); NUM(n->tmid); }
FN(t_draw) { NEED(3); Layer *l = tmap(vm, a[0]); Gfx *G = GX; if (l && G->tgt) drawmap(G, l, FA(1), FA(2)); return V_U; }
FN(t_drawtile) { NEED(5); Gfx *G = GX; Tset t; if (G->tgt && tset(G, IA(0), &t)) onetile(G, &t, (uint32_t)v_int(vm, a[1]), FA(3), FA(4), 0xFFFFFF, G->alpha); return V_U; }
FN(t_index) { NEED(1); NUM(v_int(vm, a[0]) & 0x7FFFF); } FN(t_empty) { NEED(1); return v_bool(!(v_int(vm, a[0]) & 0x7FFFF)); } FN(t_setindex) { NEED(2); NUM((int32_t)((v_int(vm, a[0]) & ~0x7FFFF) | (v_int(vm, a[1]) & 0x7FFFF))); } FN(t_setempty) { NEED(1); NUM((int32_t)(v_int(vm, a[0]) & ~0x7FFFF)); }
#define TBIT(n, b) FN(n##g) { NEED(1); return v_bool(v_int(vm, a[0]) >> b & 1); } FN(n##s) { NEED(2); int64_t w = v_int(vm, a[0]); NUM((int32_t)(v_true(a[1]) ? w | 1 << b : w & ~(1 << b))); }
TBIT(t_mir, 28) TBIT(t_flp, 29) TBIT(t_rot, 30)

static Cam *cam(Vm *vm, Val v) { Gfx *G = GX; int n = (int)v_int(vm, v); return G && n >= 0 && n < G->ncam && G->cam[n].used ? &G->cam[n] : 0; }
FN(c_create) { Gfx *G = GX; if (!G) NUM(-1); int i = 8; while (i < G->ncam && G->cam[i].used) i++; if (i >= G->ncam) { G->cam = realloc(G->cam, (i + 1) * sizeof(Cam)); G->ncam = i + 1; } Cam *k = &G->cam[i]; *k = (Cam){ .target = -1, .hs = -1, .vs = -1, .used = 1 }; if (c >= 4) { k->x = FA(0); k->y = FA(1); k->w = FA(2); k->h = FA(3); } if (c > 4) k->angle = FA(4); if (c > 5) k->target = IA(5); if (c > 7) { k->hs = FA(6); k->vs = FA(7); } if (c > 9) { k->hb = FA(8); k->vb = FA(9); } NUM(i); }
FN(c_destroy) { NEED(1); Cam *k = cam(vm, a[0]); if (k && k - GX->cam >= 8) k->used = 0; return V_U; }
#define CSET2(n, p, q) FN(n) { NEED(3); Cam *k = cam(vm, a[0]); if (k) { k->p = FA(1); k->q = FA(2); } return V_U; }
CSET2(c_pos, x, y) CSET2(c_size, w, h) CSET2(c_speed, hs, vs) CSET2(c_border, hb, vb)
FN(c_target) { NEED(2); Cam *k = cam(vm, a[0]); if (k) k->target = IA(1); return V_U; } FN(c_angle) { NEED(2); Cam *k = cam(vm, a[0]); if (k) k->angle = FA(1); return V_U; }
#define CGET(n, f) FN(n) { NEED(1); Cam *k = cam(vm, a[0]); NUM(k ? k->f : 0); }
CGET(c_gx, x) CGET(c_gy, y) CGET(c_gw, w) CGET(c_gh, h) CGET(c_ga, angle) CGET(c_gt, target) CGET(c_ghs, hs) CGET(c_gvs, vs) CGET(c_ghb, hb) CGET(c_gvb, vb)
FN(c_active) { UNUSED; Gfx *G = GX; NUM(G ? G->view[G->curview].cam : -1); }
FN(c_apply) { NEED(1); Cam *k = cam(vm, a[0]); Gfx *G = GX; if (k && G->tgt && k->w > 0 && k->h > 0) { G->xf.sx = G->tgt->w / k->w; G->xf.sy = G->tgt->h / k->h; G->xf.dx = -k->x * G->xf.sx; G->xf.dy = -k->y * G->xf.sy; } return V_U; }
#define VSET(n, g) FN(n) { NEED(2); int i = IA(0); if (i >= 0 && i < 8) sa(vm, G_##g, i, FA(1)); return V_U; }
#define VGET(n, g) FN(n) { NEED(1); int i = IA(0); NUM(i >= 0 && i < 8 ? ga(vm, G_##g, i) : -1); }
VSET(v_scam, view_camera) VGET(v_gcam, view_camera) VSET(v_svis, view_visible) VGET(v_gvis, view_visible) VSET(v_sxp, view_xport) VSET(v_syp, view_yport) VSET(v_swp, view_wport) VSET(v_shp, view_hport) VGET(v_gxp, view_xport) VGET(v_gyp, view_yport) VGET(v_gwp, view_wport) VGET(v_ghp, view_hport)
FN(d_setgui) { NEED(2); Gfx *G = GX; G->guiw = IA(0) > 0 ? IA(0) : 0; G->guih = IA(1) > 0 ? IA(1) : 0; return V_U; } FN(d_guiw) { UNUSED; NUM(guiw(GX)); } FN(d_guih) { UNUSED; NUM(guih(GX)); }
FN(d_portw) { UNUSED; Gfx *G = GX; NUM(!G->appw && G->basew ? G->basew : G->portw ? G->portw : vm->g->room[vm->room].w); } FN(d_porth) { UNUSED; Gfx *G = GX; NUM(!G->appw && G->basew ? G->baseh : G->porth ? G->porth : vm->g->room[vm->room].h); }
FN(d_auto) { NEED(1); GX->app_auto = v_true(a[0]); return V_U; } FN(d_isauto) { UNUSED; return v_bool(GX->app_auto); }
FN(d_apppos) { UNUSED; Gfx *G = GX; Arr *r = arr_new(vm, 4); int b = !G->appw && G->basew; r->v[2] = v_real(b ? G->basew : G->portw); r->v[3] = v_real(b ? G->baseh : G->porth); return v_arr(r); }
FN(nothing) { UNUSED; return v_real(0); } FN(yes) { UNUSED; return v_bool(1); } FN(sixty) { UNUSED; NUM(60); } FN(minus) { UNUSED; NUM(-1); } FN(dpi) { UNUSED; NUM(96); } FN(empty) { UNUSED; return v_str(str_new(vm, "", 0)); } FN(black) { UNUSED; NUM(GX ? GX->wincol : 0); } FN(setblack) { NEED(1); if (GX) GX->wincol = (int)(v_int(vm, a[0]) & 0xFFFFFF); return V_U; }

/* ---------- less common functions ---------- */
int tilemap_info(Vm *vm, int id, TMap *m) { Layer *l = GX ? tmap(vm, v_i32(id)) : 0; Tset t; if (!l || !l->tile || !tset(GX, l->bg, &t)) return 0; *m = (TMap){ l->x + l->tx, l->y + l->ty, t.tw, t.th, l->cols, l->rows, l->tile }; return 1; }
/* the mouse: in the window, in the room as one view shows it, in the GUI */
static void winmouse(Vm *vm, float *x, float *y) { Gfx *G = GX; *x = *y = 0; if (G && G->surf && G->surf[0].w > 0 && G->surf[0].h > 0) { *x = (float)vm->in.mx * G->portw / G->surf[0].w; *y = (float)vm->in.my * G->porth / G->surf[0].h; } }
FN(m_wx) { UNUSED; float x, y; winmouse(vm, &x, &y); NUM(floorf(x)); } FN(m_wy) { UNUSED; float x, y; winmouse(vm, &x, &y); NUM(floorf(y)); }
static Val viewmouse(Vm *vm, int i, int k) { Gfx *G = GX; float x, y; winmouse(vm, &x, &y); if (G && G->views_on && i >= 0 && i < 8 && G->view[i].vis) { View *v = &G->view[i]; Cam *q = &G->cam[v->cam]; x = q->x + (x - v->xp) * q->w / v->wp; y = q->y + (y - v->yp) * q->h / v->hp; } NUM(k ? y : x); }
FN(m_vx) { NEED(1); return viewmouse(vm, IA(0), 0); } FN(m_vy) { NEED(1); return viewmouse(vm, IA(0), 1); } FN(m_vsx) { UNUSED; return vm->gv[G_mouse_x]; } FN(m_vsy) { UNUSED; return vm->gv[G_mouse_y]; }
FN(m_gx) { NEED(1); float x, y; winmouse(vm, &x, &y); NUM(IA(0) || !GX || !GX->portw ? 0 : floorf(x * guiw(GX) / GX->portw)); } FN(m_gy) { NEED(1); float x, y; winmouse(vm, &x, &y); NUM(IA(0) || !GX || !GX->porth ? 0 : floorf(y * guih(GX) / GX->porth)); }
FN(m_rx) { NEED(1); return IA(0) ? v_real(0) : m_wx(vm, 0, 0); } FN(m_ry) { NEED(1); return IA(0) ? v_real(0) : m_wy(vm, 0, 0); }

/* elements of layers. Instances are their own elements here. */
static Layer *owner(Vm *vm, int id) { Gfx *G = GX; if (G) for (int i = 0; i < G->nlayer; i++) { Layer *l = &G->layer[i]; if (l->dead) continue; if (l->type == LY_TILE && l->tmid == id) return l; for (int k = 0; k < l->nel; k++) if (l->el[k].id == id && !l->el[k].dead) return l; } if (id >= ID0) { Obj *o = inst_find(vm, id); if (o) return findlayer(vm, o->bv[I_layer]); } return 0; }
FN(l_elall) {
    NEED(1); LAY; Arr *r = arr_new(vm, 0); if (!l) return v_arr(r);
    for (int k = 0; k < l->nel; k++) if (!l->el[k].dead) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_real(l->el[k].id); }
    if (l->type == LY_TILE) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_real(l->tmid); }
    for (int i = 0; i < vm->ninst; i++) if (!vm->inst[i]->dead && (int)R(vm->inst[i], I_layer) == l->id) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_real(vm->inst[i]->iid); }
    return v_arr(r);
}
FN(l_eltype) { NEED(1); int id = IA(0); if (id >= ID0) NUM(inst_find(vm, id) ? 2 : 0); Elem *e = elem(vm, a[0]); if (e) NUM(e->kind == LY_BACK ? 1 : e->kind == LY_ASSET ? 4 : 7); NUM(tmap(vm, a[0]) ? 5 : 0); }    /* the layerelementtype_ constants */
FN(l_ellayer) { NEED(1); Layer *l = owner(vm, IA(0)); NUM(l ? l->id : -1); }
FN(l_elinst) { NEED(1); Obj *o = IA(0) >= ID0 ? inst_find(vm, IA(0)) : 0; NUM(o ? o->iid : -4); }
FN(l_hasinst) { NEED(2); LAY; if (l) { int64_t n = v_int(vm, a[1]); for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (!o->dead && (n >= ID0 ? o->iid == n : obj_is(vm->g, o->obj, (int)n)) && (int)R(o, I_layer) == l->id) return v_bool(1); } } return v_bool(0); }
FN(l_elmove) { NEED(2); if (IA(0) >= ID0) { Val b[2] = { a[1], a[0] }; return l_addinst(vm, 2, b); } Elem *e = elem(vm, a[0]); Layer *l = findlayer(vm, a[1]); if (!e || !l || owner(vm, e->id) == l) return V_U; Elem t = *e; e->dead = 1; *newelem(GX, l) = t; elgen++; return V_U; }
FN(l_delinsts) { NEED(1); LAY; if (l) { int id = l->id, n = vm->ninst; for (int i = 0; i < n; i++) if (!vm->inst[i]->dead && (int)R(vm->inst[i], I_layer) == id) inst_destroy(vm, vm->inst[i], 1); } return V_U; }
EGET(e_ght, htile) EGET(e_gvt, vtile) EGET(e_gst, stretch) EGET(e_grot, rot)
FN(t_exists) { NEED(2); return v_bool(tmap(vm, a[1]) != 0); }
FN(t_destroy) { NEED(1); Layer *l = tmap(vm, a[0]); if (l) { free(l->tile); l->tile = 0; l->cols = l->rows = 0; l->tmid = -1; } return V_U; }
FN(t_clear) { NEED(2); Layer *l = tmap(vm, a[0]); uint32_t w = (uint32_t)v_int(vm, a[1]); if (l && l->tile) for (size_t i = 0, n = (size_t)l->cols * l->rows; i < n; i++) l->tile[i] = w; return V_U; }
static Val tresize(Vm *vm, Layer *l, int w, int h) {
    if (!l || w < 1 || h < 1 || w > 20000 || h > 20000 || (int64_t)w * h > 4000000) return V_U; uint32_t *p = calloc((size_t)w * h, 4); if (!p) vm_err(vm, "out of memory for a tile map");
    if (l->tile) for (int y = 0; y < h && y < l->rows; y++) memcpy(p + (size_t)y * w, l->tile + (size_t)y * l->cols, (size_t)(w < l->cols ? w : l->cols) * 4); free(l->tile); l->tile = p; l->cols = w; l->rows = h; return V_U;
}
FN(t_setw) { NEED(2); Layer *l = tmap(vm, a[0]); return tresize(vm, l, IA(1), l ? l->rows : 0); } FN(t_seth) { NEED(2); Layer *l = tmap(vm, a[0]); return tresize(vm, l, l ? l->cols : 0, IA(1)); }
FN(t_gframe) { NEED(1); Layer *l = tmap(vm, a[0]); Tset t; if (!l || !tset(GX, l->bg, &t) || t.n < 2 || t.len <= 0) NUM(0); NUM((int64_t)(v_num(vm, vm->gv[G_current_time]) * 1000) / t.len % t.n); }

/* tiles of GameMaker Studio 1 rooms */
static Elem *old(Vm *vm, Val v); static Elem *old_(Vm *vm, Val v) { gx_tilegen++; return old(vm, v); }          /* old_: to change it */
static Elem *old(Vm *vm, Val v) { Gfx *G = GX; int n = (int)v_int(vm, v); if (G) for (int i = 0; i < G->nold; i++) if (!G->old[i].dead && G->old[i].id == n) return &G->old[i]; return 0; }
#define OSET(n, f, x) FN(n) { NEED(2); Elem *e = old(vm, a[0]); if (e) { gx_tilegen++; e->f = x; } return V_U; }
#define OGET(n, f) FN(n) { NEED(1); Elem *e = old(vm, a[0]); NUM(e ? e->f : 0); }
OSET(o_vis, visible, v_true(a[1])) OSET(o_depth, depth, IA(1)) OSET(o_al, alpha, FA(1)) OSET(o_bl, color, (uint32_t)v_int(vm, a[1]) & 0xFFFFFF) OSET(o_bg, back, IA(1)) OGET(o_gvis, visible) OGET(o_gdepth, depth) OGET(o_gx, x) OGET(o_gy, y) OGET(o_gw, sw) OGET(o_gh, sh) OGET(o_gl, sx) OGET(o_gt, sy) OGET(o_gxs, xs) OGET(o_gys, ys) OGET(o_gal, alpha) OGET(o_gbl, color) OGET(o_gbg, back)
FN(o_exists) { NEED(1); return v_bool(old(vm, a[0]) != 0); } FN(o_del) { NEED(1); Elem *e = old_(vm, a[0]); if (e) e->dead = 1; return v_bool(e != 0); }
FN(o_pos) { NEED(3); Elem *e = old_(vm, a[0]); if (e) { e->x = FA(1); e->y = FA(2); } return V_U; } FN(o_scale) { NEED(3); Elem *e = old_(vm, a[0]); if (e) { e->xs = FA(1); e->ys = FA(2); } return V_U; }
FN(o_region) { NEED(5); Elem *e = old_(vm, a[0]); if (e) { e->sx = IA(1); e->sy = IA(2); e->sw = IA(3); e->sh = IA(4); } return V_U; }
FN(o_add) {                                 /* background, left, top, width, height, x, y, depth */
    NEED(8); Gfx *G = GX; if (!G) NUM(-1); gx_tilegen++; int i = 0; while (i < G->nold && !G->old[i].dead) i++;
    if (i == G->nold) { Elem *p = realloc(G->old, (i + 1) * sizeof(Elem)); if (!p) vm_err(vm, "out of memory"); G->old = p; G->nold++; }
    int s = vm->g->major < 2 ? -1 : IA(0); G->old[i] = (Elem){ .kind = LY_TILE, .visible = 1, .x = FA(5), .y = FA(6), .back = s < 0 ? IA(0) : -1, .sprite = s, .sx = IA(1), .sy = IA(2), .sw = IA(3), .sh = IA(4), .depth = IA(7), .xs = 1, .ys = 1, .color = 0xFFFFFF, .alpha = 1, .id = 10000000 + G->nmaps++ }; NUM(G->old[i].id);
}
#define OEACH(e) Gfx *G = GX; if (G) for (int i_ = 0, d_ = IA(0); i_ < G->nold; i_++) for (Elem *e = &G->old[i_]; e && !e->dead && e->depth == d_; e = 0)
FN(o_hide) { NEED(1); gx_tilegen++; OEACH(e) e->visible = 0; return V_U; } FN(o_show) { NEED(1); gx_tilegen++; OEACH(e) e->visible = 1; return V_U; } FN(o_layerdel) { NEED(1); gx_tilegen++; OEACH(e) e->dead = 1; return V_U; }
FN(o_layerdepth) { NEED(2); gx_tilegen++; int n = IA(1); OEACH(e) { e->depth = n; break; } return V_U; } FN(o_shift) { NEED(3); gx_tilegen++; float x = FA(1), y = FA(2); OEACH(e) { e->x += x; e->y += y; } return V_U; }
static Elem *oat(Vm *vm, Val *a) { float x = FA(1), y = FA(2); OEACH(e) if (x >= e->x && y >= e->y && x < e->x + e->sw * e->xs && y < e->y + e->sh * e->ys) return e; return 0; }
FN(o_find) { NEED(3); Elem *e = oat(vm, a); NUM(e ? e->id : -1); } FN(o_delat) { NEED(3); gx_tilegen++; Elem *e; while ((e = oat(vm, a))) e->dead = 1; return V_U; }
static Val oids(Vm *vm, int all, int d) { Gfx *G = GX; Arr *r = arr_new(vm, 0); if (G) for (int i = 0; i < G->nold; i++) if (!G->old[i].dead && (all || G->old[i].depth == d)) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_real(G->old[i].id); } return v_arr(r); }
FN(o_ids) { UNUSED; return oids(vm, 1, 0); } FN(o_idsat) { NEED(1); return oids(vm, 0, IA(0)); }

const Builtin bi_layer[] = {
    {"layer_get_id",l_id},{"layer_exists",l_exists},{"layer_get_name",l_name},{"layer_get_depth",l_getdepth},{"layer_depth",l_depth},{"layer_x",l_x},{"layer_y",l_y},{"layer_get_x",l_gx},{"layer_get_y",l_gy},{"layer_hspeed",l_hs},{"layer_vspeed",l_vs},{"layer_get_hspeed",l_ghs},{"layer_get_vspeed",l_gvs},
    {"layer_set_visible",l_setvis},{"layer_get_visible",l_getvis},{"layer_create",l_create},{"layer_destroy",l_destroy},{"layer_get_all",l_all},{"layer_get_id_at_depth",l_atdepth},{"layer_add_instance",l_addinst},{"layer_script_begin",nothing},{"layer_script_end",nothing},{"layer_shader",nothing},
    {"layer_background_get_id",l_bgid},{"layer_background_create",l_mkbg},{"layer_background_destroy",l_eldel},{"layer_background_exists",l_elexists},{"layer_background_visible",e_vis},{"layer_background_sprite",e_spr},{"layer_background_change",e_spr},{"layer_background_htiled",e_ht},{"layer_background_vtiled",e_vt},{"layer_background_stretch",e_st},{"layer_background_blend",e_col},{"layer_background_alpha",e_al},{"layer_background_index",e_fr},{"layer_background_speed",e_sp},{"layer_background_xscale",e_xs},{"layer_background_yscale",e_ys},{"layer_background_get_visible",e_gvis},{"layer_background_get_sprite",e_gspr},{"layer_background_get_index",e_gfr},{"layer_background_get_speed",e_gsp},{"layer_background_get_alpha",e_gal},{"layer_background_get_blend",e_gcol},
    {"layer_sprite_create",l_mkspr},{"layer_sprite_get_id",l_sprid},{"layer_sprite_destroy",l_eldel},{"layer_sprite_exists",l_elexists},{"layer_sprite_change",e_spr},{"layer_sprite_index",e_fr},{"layer_sprite_speed",e_sp},{"layer_sprite_xscale",e_xs},{"layer_sprite_yscale",e_ys},{"layer_sprite_x",e_x},{"layer_sprite_y",e_y},{"layer_sprite_angle",e_rot},{"layer_sprite_alpha",e_al},{"layer_sprite_blend",e_col},{"layer_sprite_get_sprite",e_gspr},{"layer_sprite_get_index",e_gfr},{"layer_sprite_get_x",e_gx},{"layer_sprite_get_y",e_gy},{"layer_sprite_get_xscale",e_gxs},{"layer_sprite_get_yscale",e_gys},{"layer_sprite_get_alpha",e_gal},
    {"layer_tilemap_get_id",t_id},{"layer_tilemap_create",t_create},{"tilemap_get",t_get},{"tilemap_get_at_pixel",t_getpx},{"tilemap_get_cell_x_at_pixel",t_cellx},{"tilemap_get_cell_y_at_pixel",t_celly},{"tilemap_set",t_set},{"tilemap_set_at_pixel",t_setpx},{"tilemap_get_width",t_w},{"tilemap_get_height",t_h},{"tilemap_get_tile_width",t_tw},{"tilemap_get_tile_height",t_th},{"tilemap_x",t_x},{"tilemap_y",t_y},{"tilemap_get_x",t_gx},{"tilemap_get_y",t_gy},{"tilemap_get_tileset",t_tileset},{"tilemap_tileset",t_settileset},{"draw_tilemap",t_draw},{"draw_tile",t_drawtile},
    {"tile_get_index",t_index},{"tile_get_empty",t_empty},{"tile_set_index",t_setindex},{"tile_set_empty",t_setempty},{"tile_get_mirror",t_mirg},{"tile_set_mirror",t_mirs},{"tile_get_flip",t_flpg},{"tile_set_flip",t_flps},{"tile_get_rotate",t_rotg},{"tile_set_rotate",t_rots},
    {"camera_create",c_create},{"camera_create_view",c_create},{"camera_destroy",c_destroy},{"camera_set_view_pos",c_pos},{"camera_set_view_size",c_size},{"camera_set_view_speed",c_speed},{"camera_set_view_border",c_border},{"camera_set_view_target",c_target},{"camera_set_view_angle",c_angle},{"camera_get_view_x",c_gx},{"camera_get_view_y",c_gy},{"camera_get_view_width",c_gw},{"camera_get_view_height",c_gh},{"camera_get_view_angle",c_ga},{"camera_get_view_target",c_gt},{"camera_get_view_speed_x",c_ghs},{"camera_get_view_speed_y",c_gvs},{"camera_get_view_border_x",c_ghb},{"camera_get_view_border_y",c_gvb},{"camera_get_active",c_active},{"camera_apply",c_apply},
    {"view_set_camera",v_scam},{"view_get_camera",v_gcam},{"view_set_visible",v_svis},{"view_get_visible",v_gvis},{"view_set_xport",v_sxp},{"view_set_yport",v_syp},{"view_set_wport",v_swp},{"view_set_hport",v_shp},{"view_get_xport",v_gxp},{"view_get_yport",v_gyp},{"view_get_wport",v_gwp},{"view_get_hport",v_ghp},
    {"display_set_gui_size",d_setgui},{"display_set_gui_maximise",nothing},{"display_set_gui_maximize",nothing},{"display_get_gui_width",d_guiw},{"display_get_gui_height",d_guih},{"display_get_width",d_portw},{"display_get_height",d_porth},{"window_get_width",d_portw},{"window_get_height",d_porth},{"application_surface_draw_enable",d_auto},{"application_surface_is_draw_enabled",d_isauto},{"application_surface_enable",nothing},{"application_get_position",d_apppos},
    {"window_mouse_get_x",m_wx},{"window_mouse_get_y",m_wy},{"window_view_mouse_get_x",m_vx},{"window_view_mouse_get_y",m_vy},{"window_views_mouse_get_x",m_vsx},{"window_views_mouse_get_y",m_vsy},{"display_mouse_get_x",m_wx},{"display_mouse_get_y",m_wy},{"device_mouse_raw_x",m_rx},{"device_mouse_raw_y",m_ry},{"device_mouse_x_to_gui",m_gx},{"device_mouse_y_to_gui",m_gy},
    {"layer_get_all_elements",l_elall},{"layer_get_element_type",l_eltype},{"layer_get_element_layer",l_ellayer},{"layer_instance_get_instance",l_elinst},{"layer_has_instance",l_hasinst},{"layer_element_move",l_elmove},{"layer_destroy_instances",l_delinsts},{"layer_background_get_htiled",e_ght},{"layer_background_get_vtiled",e_gvt},{"layer_background_get_stretch",e_gst},{"layer_background_get_xscale",e_gxs},{"layer_background_get_yscale",e_gys},{"layer_sprite_get_speed",e_gsp},{"layer_sprite_get_angle",e_grot},{"layer_sprite_get_blend",e_gcol},{"layer_set_target_room",nothing},{"layer_reset_target_room",nothing},{"layer_get_target_room",minus},{"layer_force_draw_depth",nothing},{"layer_is_draw_depth_forced",nothing},{"layer_get_shader",minus},{"layer_background_get_layer",l_ellayer},
    {"layer_tile_exists",l_elexists},{"layer_tile_destroy",l_eldel},{"layer_tile_visible",e_vis},{"layer_tile_x",e_x},{"layer_tile_y",e_y},{"layer_tile_xscale",e_xs},{"layer_tile_yscale",e_ys},{"layer_tile_blend",e_col},{"layer_tile_alpha",e_al},{"layer_tile_change",e_spr},{"layer_tile_get_visible",e_gvis},{"layer_tile_get_x",e_gx},{"layer_tile_get_y",e_gy},{"layer_tile_get_xscale",e_gxs},{"layer_tile_get_yscale",e_gys},{"layer_tile_get_blend",e_gcol},{"layer_tile_get_alpha",e_gal},{"layer_tile_get_sprite",e_gspr},
    {"layer_tilemap_exists",t_exists},{"layer_tilemap_destroy",t_destroy},{"tilemap_clear",t_clear},{"tilemap_set_width",t_setw},{"tilemap_set_height",t_seth},{"tilemap_get_frame",t_gframe},
    {"tile_add",o_add},{"tile_exists",o_exists},{"tile_delete",o_del},{"tile_set_visible",o_vis},{"tile_set_depth",o_depth},{"tile_set_alpha",o_al},{"tile_set_blend",o_bl},{"tile_set_background",o_bg},{"tile_set_position",o_pos},{"tile_set_scale",o_scale},{"tile_set_region",o_region},{"tile_get_visible",o_gvis},{"tile_get_depth",o_gdepth},{"tile_get_x",o_gx},{"tile_get_y",o_gy},{"tile_get_width",o_gw},{"tile_get_height",o_gh},{"tile_get_left",o_gl},{"tile_get_top",o_gt},{"tile_get_xscale",o_gxs},{"tile_get_yscale",o_gys},{"tile_get_alpha",o_gal},{"tile_get_blend",o_gbl},{"tile_get_background",o_gbg},
    {"tile_layer_hide",o_hide},{"tile_layer_show",o_show},{"tile_layer_delete",o_layerdel},{"tile_layer_depth",o_layerdepth},{"tile_layer_shift",o_shift},{"tile_layer_find",o_find},{"tile_layer_delete_at",o_delat},{"tile_get_ids",o_ids},{"tile_get_ids_at_depth",o_idsat},
    {"camera_get_default",minus},{"camera_set_default",nothing},{"camera_set_update_script",nothing},{"camera_set_begin_script",nothing},{"camera_set_end_script",nothing},{"camera_get_update_script",minus},{"camera_set_view_mat",nothing},{"camera_set_proj_mat",nothing},{"view_set_surface_id",v_setsurf},{"view_get_surface_id",v_getsurf},
    {"window_get_caption",empty},{"window_set_color",setblack},{"window_set_colour",setblack},{"window_get_color",black},{"window_get_colour",black},{"window_get_cursor",nothing},{"window_set_rectangle",nothing},{"window_set_max_width",nothing},{"window_set_max_height",nothing},{"window_set_showborder",nothing},{"window_get_showborder",nothing},{"window_enable_borderless_fullscreen",nothing},{"window_get_borderless_fullscreen",nothing},{"window_minimise",nothing},{"window_minimize",nothing},{"window_restore",nothing},{"window_get_visible_rects",nothing},{"window_mouse_set_locked",nothing},{"window_mouse_get_locked",nothing},{"window_mouse_get_delta_x",nothing},{"window_mouse_get_delta_y",nothing},
    {"display_mouse_set",nothing},{"display_get_dpi_x",dpi},{"display_get_dpi_y",dpi},{"display_get_orientation",nothing},{"display_get_timing_method",nothing},{"display_get_sleep_margin",nothing},{"display_set_sleep_margin",nothing},{"display_set_ui_visibility",nothing},
    {"window_set_size",nothing},{"window_set_fullscreen",nothing},{"window_get_fullscreen",nothing},{"window_center",nothing},{"window_set_position",nothing},{"window_set_caption",nothing},{"window_set_cursor",nothing},{"window_get_x",nothing},{"window_get_y",nothing},{"window_has_focus",yes},{"window_set_min_width",nothing},{"window_set_min_height",nothing},{"window_mouse_set",nothing},{"display_reset",nothing},{"display_set_timing_method",nothing},{"display_get_frequency",sixty},{"cursor_sprite",nothing},
    {0,0}
};
