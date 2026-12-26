/* Shared by gfx.c (pixels and resources), draw.c (drawing functions) and layer.c (rooms, layers, views, frame). */
#ifndef GFX_INT_H
#define GFX_INT_H
#include "vm_int.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
/* table colours: alpha << 16 | RGB565. File and script colours: 0xAABBGGRR. */
typedef struct { int w, h, lw, lh; uint16_t *px; uint8_t *al; int st;      /* al = 0: always opaque. lw, lh: size scripts see. st: pixels per row, 0 = w */
    uint8_t flat, fal, bit, wait, tries, good; uint16_t fcol; int box[4]; uint32_t *bits; int bst; uint32_t *ex; int exn; uint16_t exc; } Surf;       /* ex: only when exn: pixels that have the third colour exc, whatever bits says */      /* wait: so many pictures are drawn in full colour before bits are tried again, tries: the next wait, good: pictures that stayed in bits */ /* flat: outside box (x0, y0, x1, y1) all pixels are fcol with alpha fal. bit: the picture is in bits, one bit per pixel (0 black, 1 white; lowest first, bst words per row), and px is out of date until gx_plain */
#define ROW(s) ((size_t)((s)->st ? (s)->st : (s)->w))
typedef struct { int w, h; const uint8_t *idx; const uint32_t *tab, *rgba; const uint16_t *px; const uint8_t *al; int st; const uint32_t *pal; int npal, ox, oy, pw, ph; const int *box; const uint32_t *bits; int bst; } Src;      /* pal: the file colours behind tab. ox, oy, pw, ph: place on a page of that size, pw = 0: this is the whole picture. box: alpha is 0 outside, 0 = not known. bits: as in Surf; then px is out of date */
typedef struct { int x, y, w, h, npal; uint8_t *idx; uint32_t *tab; uint16_t *px; uint8_t *al; uint32_t used; } Cell;       /* one picture of a page with many colours: tab holds npal table colours, then npal file colours; px and al when it has more than 256 of its own */
typedef struct { uint32_t tp; int cell; } CellOf;
typedef struct { Image im; Cell *cell; int ncell; CellOf *of; int nof; uint32_t tab[256]; int state; uint32_t used; size_t bytes; int pic; } Page;      /* pic: number of its first picture in the picture file + 1, 0 = not from there */      /* made during play: no im.idx, never dropped. state 0 not loaded, 1 loaded, 2 failed */
typedef struct Own { uint32_t tp; int n, pno, box[4]; Page *page; char name[28]; } Own;      /* pictures made during play: n page entries, 32 bytes apart */
typedef struct { uint32_t tp; Own *own; int over; } Bk;                  /* over: used in place of the background in the file; tp 0 = deleted */
typedef struct { float sx, sy, dx, dy; } Xf;                            /* target = world * s + d */
typedef struct { uint32_t ch; uint32_t tp; int16_t x, y, w, h, shift, off; int frame; } Glyph;    /* tp: page entry; x, y: inside it */
typedef struct { const char *name; Glyph *g; int n, height, sprite; } Font;
typedef struct { float x, y, w, h, angle, hs, vs, hb, vb; int target, used; } Cam;
typedef struct { int vis, cam; float xp, yp, wp, hp; } View;
enum { LY_BACK = 1, LY_INST, LY_ASSET, LY_TILE, LY_SEQ = 20 };
typedef struct { int kind, visible, sprite, htile, vtile, stretch, unit; uint32_t color; float alpha, frame, speed, x, y, xs, ys, rot; int id; int back; int sx, sy, sw, sh, depth, dead; } Elem;   /* background, sprite asset or old tile */
typedef struct { char name[64]; int id, type, depth, visible, dead; float x, y, hs, vs; Elem *el; int nel; int bg, cols, rows, tmid; float tx, ty; uint32_t *tile; unsigned pgen; int plain, pcol, nback; } Layer;     /* plain, pcol: see layer_plain */
enum { MODE_NORMAL, MODE_ADD, MODE_SUB, MODE_MUL };
typedef struct {
    Vm *vm; Gm *g; Page *page; int npage; uint32_t *blob; size_t cached; uint32_t clock; Font *font; int nfont; int warned;
    Surf *surf; int nsurf; Surf *tgt; int stack[16]; int nstack; Xf xf, xfs[16]; Surf back, sub, *own; uint16_t *ownpx, *ext; int extw, exth, extst;     /* own: the screen surface while it borrows the host's memory */
        /* window: how many columns of the screen picture the host shows, 0 = all; then back is only the middle part, cropx columns from the left of fullw */
        /* vsurf: the surface a view draws on, 0 = the application surface; vout: the one of the first view, 0 = none */
        /* surf[0] = application surface; sub = the part of it that a view covers */
    uint32_t col; float alpha; int fnt, hal, val, mode, fog; uint32_t fogcol;
    const uint32_t *ctab; uint32_t ccol, cacol; uint32_t tint[256];
    Cam *cam; int ncam; View view[8]; int vsurf[8], vout, window, cropx, fullw; int views_on, curview; int guiw, guih, app_auto, portw, porth, appw, apph, basew, baseh;    /* app: the size a game gave the application surface. base: the size it has otherwise, that of the first room */
    Layer *layer; int nlayer, nextid; int nmaps, wincol; uint32_t bgcol; int bgshow; Elem *old; int nold; Elem gmback[8];
    struct { int mode, fog; uint32_t fogcol; } gst[16]; int ngst; float pv[3][2]; uint32_t pc[3]; float pa[3]; int pk, pn; void *items; uint32_t *fit; int nfit, picked;
    Page **made; int nmade; size_t held; int spr0, capspr, ngone, idat; Bk *bk; int nbk;     /* spr.c: pages made during play and their bytes, also part of cached */
    void *shd; int run, inshd, blank, coarse, step, blkx, blky; uint32_t blkid; uint32_t pin; void *pics; const Chunk *bgnd;     /* pics: pictures come from the picture file, see pics.h. shd: the shader in use, 0 = none; run: 1 = it runs for each pixel, 2 = for each new colour; pages used since pin stay in memory */
} Gfx;
#include "pics.h"
int pics_page(Gfx *, Page *, int i); void pics_room(Gfx *, size_t want); const Cell *pics_cell(Gfx *, const Page *, int k); void shd_forget(Vm *);
#define GX ((Gfx *)vm->gfx)
static inline uint16_t to565(uint32_t c) { return (uint16_t)((c & 0xF8) << 8 | (c >> 5 & 0x7E0) | (c >> 19 & 31)); }
static inline int rd16(Gm *g, uint32_t o) { return g->n >= 2 && o <= g->n - 2 ? gm_at(g, o)[0] | gm_at(g, o)[1] << 8 : __builtin_expect(o >= DYN, 0) ? gm_dyn16(g, o) : 0; }
static inline float rdf(Gm *g, uint32_t o) { uint32_t u = gm_u32(g, o); float f; memcpy(&f, &u, 4); return f; }
extern int fold_on; void gx_fold_(void); static inline void gx_fold(void) { if (__builtin_expect(fold_on, 0)) gx_fold_(); }      /* call before pixels of any surface are read or written, or the memory of a picture is freed */
void gx_plain_(Surf *); static inline void gx_plain(Surf *s) { if (__builtin_expect(s->bit | fold_on, 0)) gx_plain_(s); }      /* call before touching px. gx_surf_src does it */
Surf *gx_bitsrc(Gfx *, const Src *);          /* the surface behind a source in bits, 0 = none */
void gx_resized(Surf *);                /* call after giving a surface other memory */
extern int gfx_skip; static inline int gx_skipped(Gfx *g) { return gfx_skip && (g->tgt == &g->surf[0] || g->tgt == &g->back || g->tgt == &g->sub || (g->vout && g->tgt == &g->surf[g->vout])); }      /* 1: the picture of this frame is not shown, nothing has to be drawn */
void gx_quad(Gfx *, const Src *, float u0, float v0, float uw, float vh, float a, float b, float c, float d, float e, float f, uint32_t col, float alpha);
void gx_tp(Gfx *, uint32_t tp, float ox, float oy, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha, const float *part);
int gx_stamp(Gfx *, int spr, float frame, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha);      /* 1 = drawn, or off the screen */
int gx_far(Gfx *, float l, float t, float r, float b), gx_extent(Gfx *, int spr, float xs, float ys, float rot, float *l, float *t, float *r, float *b);
int gx_outside(Gfx *, int spr, float x, float y, float xs, float ys, float rot);       /* 1 = the sprite cannot touch the target there */ void gx_sprite_in(Gfx *, int spr, float frame, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha);      /* gx_sprite after both checks */
void gx_sprite(Gfx *, int spr, float frame, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha);
uint32_t gx_frame(Gfx *, int spr, float frame); uint32_t gx_back(Gfx *, int bg);
int  gx_surf_src(Gfx *, int id, Src *); void gx_surf(Gfx *, int id, float sx, float sy, float sw, float sh, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha);
void gx_rect(Gfx *, float x0, float y0, float x1, float y1, uint32_t col, float alpha);       /* world, exclusive right and bottom */
void gx_tri(Gfx *, const float p[3][2], uint32_t col, float alpha); void gx_line(Gfx *, float, float, float, float, float width, uint32_t col, float alpha);
void gx_clear(Gfx *, uint32_t col, int alpha); void gx_text(Gfx *, float x, float y, const char *s, float sep, float wrap, float xs, float ys, float rot, uint32_t col, float alpha);
void gx_textsize(Gfx *, const char *s, float sep, float wrap, float *w, float *h);
int  gx_surf_new(Gfx *, int w, int h, int alpha); void gx_target(Gfx *, int id); int gx_untarget(Gfx *);
Layer *layer_new(Gfx *, const char *name, int type, int depth); void layer_init(Vm *); int layer_lookup(Vm *, Val); void layer_draw(Gfx *, Layer *); 
Elem *layer_elem(Vm *, int id, int *layer), *layer_newelem(Vm *, Val layer);        /* 0 = none */
int  seq_make(Vm *, int el, int seq, float head, float scale); void seq_draw(Gfx *, const Elem *, float lx, float ly);     /* Elem.back is the number that seq_make returns */ void seq_away(Vm *, int i, int on);
void gx_makeroom(Gfx *, size_t);       /* forget decoded pages until so many bytes fit */
Page *gx_page(Gfx *, int); const Cell *gx_cell(Gfx *, const Page *, uint32_t tp); int shd_quad(Gfx *, const Src *, float u0, float v0, float uw, float vh, float a, float b, float c, float d, float e, float f, uint32_t col, float alpha); uint32_t shd_solid(Gfx *, uint32_t col, float alpha);     /* shader.c */
void shd_run(Gfx *, const Src *, int x, int y, int32_t u, int32_t v, int32_t du, int32_t dv, int n, uint32_t *out);
uint32_t shd_one(Gfx *, uint16_t); void shd_two(Gfx *, uint32_t out[2]);       /* what black and white become when run is 2 */
void shd_forget(Vm *); void gx_forget(Vm *);
extern unsigned gx_tilegen;                     /* a new number whenever old tiles or pictures may have changed */
void gx_track(Gfx *), gx_track_end(Gfx *), gx_from_plate(Gfx *, Surf *t, const uint16_t *p, int ox, int oy, unsigned id); void gx_mark(Surf *, int x0, int y0, int x1, int y1);
#endif
