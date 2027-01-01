/* Collision masks, tests and events.
 * One rule decides everything: a shape covers a screen pixel when the pixel's centre lies inside it, and two shapes collide
 * when they cover a common pixel. For unscaled sprites this equals rounding the position to whole pixels.
 * Files that switch on GameMaker 2022's newer collisions (OPTN flag) compare plain boxes with their fractions instead. */
#include "vm_int.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>
#ifdef GM_REAL32
#define MF(x) x##f
#else
#define MF(x) x
#endif
#define N(i) v_num(vm, a[i])
#define RET(x) return v_real((gm_real)(x))
#define HALF ((gm_real)0.5)
#define TIE ((gm_real)0.001953125)         /* a centre exactly on an edge counts for the shape to its right or below, as with boxes, also when mirrored or turned */
int data_list_add(Vm *, Val list, Val v);   /* data.c */

enum { BOX, MASK, ELL, LINE };
typedef struct {
    gm_real l, t, r, b;                     /* outer box; r and b are the edge, not the last pixel */
    int il, it, ir, ib;                     /* pixels covered by that box, ir and ib exclusive */
    int kind, rot, ready;                   /* MASK also stands for a rotated rectangle (bits = 0). ready: 0 not prepared, 1 whole pixels, 2 scaled, 3 rotated */
    gm_real x, y, xs, ys, c, s, ix, iy;     /* ELL: x, y centre, ix, iy = 1 / radius. LINE: x, y to xs, ys */
    int ox, oy, x0, y0, x1, y1, mx, my, stride, dx, dy; const uint8_t *bits;       /* x0..y1: usable sprite pixels */
} Shape;
typedef struct { Obj **v; int n, cap; } Vec;
typedef struct { int *v, n, cap, seen, slot; unsigned gen; } Lst;    /* places in vm->inst. slot: 1 + its bit in inst_watch */
typedef struct { int k, x, y, n; unsigned ver; int p[16]; } Cell;
typedef struct { int l, t, r, b; Obj *o; } Cand;
typedef struct {
    int nobj, exact, hasev, changes, *dfirst, *desc, *efirst, *evt; uint8_t *part;       /* desc[dfirst[k]..dfirst[k+1]) = object k and its descendants; evt: collision targets of k, own and inherited; part: 1 has such events, 2 is a target */
    Lst *of, *fam; int seen, npart, *plist, noseen; unsigned gen, nogen;     /* of: instances of exactly object k; fam: with its descendants, oldest first; plist: the objects with a part; noseen, nogen: state in which no instance had a collision event */
    Vec hits, ev; int *evslot; Cand *cand; int *ord; int capc; uint8_t *in;
    gm_real maxrot, rotstep, ahead; int onspot;
} Col;

static void *mem(Vm *vm, void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) vm_err(vm, "out of memory"); return p; }
static void vpush(Vm *vm, Vec *v, Obj *o) { if (v->n == v->cap) { int k = v->cap ? v->cap * 2 : 8; v->v = mem(vm, v->v, k * sizeof *v->v); v->cap = k; } v->v[v->n++] = o; }
static Col *C(Vm *vm) {
    if (vm->col) return vm->col;
    Gm *g = vm->g; int n = g->nobj; Col *c = calloc(1, sizeof *c); if (!c) vm_err(vm, "out of memory");
    c->nobj = n; c->maxrot = 30; c->rotstep = 10; c->ahead = 3; c->onspot = 1;
    c->fam = calloc(n + 1, sizeof(Lst)); c->in = calloc(n + 1, 1); c->plist = calloc(n + 1, sizeof(int)); if (!c->fam || !c->in || !c->plist) vm_err(vm, "out of memory");
    c->of = calloc(n + 1, sizeof(Lst)); c->part = calloc(n + 1, 1); c->dfirst = calloc(n + 2, sizeof(int)); c->efirst = calloc(n + 2, sizeof(int)); if (!c->of || !c->part || !c->dfirst || !c->efirst) vm_err(vm, "out of memory");
    for (int i = 0; i < n; i++) for (int p = i; p >= 0; p = g->obj[p].parent) c->dfirst[p+1]++;
    for (int i = 0; i < n; i++) c->dfirst[i+1] += c->dfirst[i];
    c->desc = mem(vm, 0, c->dfirst[n] * sizeof(int)); int *at = mem(vm, 0, (n + 1) * sizeof(int)); memcpy(at, c->dfirst, (n + 1) * sizeof(int));
    for (int i = 0; i < n; i++) for (int p = i; p >= 0; p = g->obj[p].parent) c->desc[at[p]++] = i;
    free(at); int ne = 0, cap = 0;
    for (int i = 0; i < n; i++) {
        for (int p = i; p >= 0; p = g->obj[p].parent) for (int k = 0; k < g->obj[p].nev; k++) {
            Event *e = &g->obj[p].ev[k]; if (e->type != 4 || e->sub < 0 || e->sub >= n) continue;
            int j = c->efirst[i]; while (j < ne && c->evt[j] != e->sub) j++;
            if (j < ne) continue;
            if (ne == cap) { cap = cap ? cap * 2 : 32; c->evt = mem(vm, c->evt, cap * sizeof(int)); }
            c->evt[ne++] = e->sub; c->part[i] |= 1; for (int d = c->dfirst[e->sub]; d < c->dfirst[e->sub+1]; d++) c->part[c->desc[d]] |= 2;
        }
        c->efirst[i+1] = ne;
    }
    for (int i = 0; i < n; i++) if (c->part[i]) c->plist[c->npart++] = i;
    c->hasev = ne > 0; for (int i = 0; i < g->nfunc; i++) if (!strcmp(g->func[i].name, "instance_change") || !strcmp(g->func[i].name, "position_change") || !strcmp(g->func[i].name, "action_change_object")) c->changes = 1;
    const Chunk *o = gm_chunk(g, "OPTN");
    if (o && o->len >= 16 && gm_u32(g, o->off) == 0x80000000u) { uint32_t f = gm_u32(g, o->off + 8); c->exact = (f & 0x04000000) && !(f & 0x08000000); }
    return vm->col = c;
}

/* The index follows vm->inst by places. inst_order's number says when places or objects are no longer the same; otherwise only the new
 * instances at the end need adding. Dead instances stay listed until they are removed and are skipped. */
void col_gc(Vm *vm) { (void)vm; }
static void ipush(Vm *vm, Lst *l, int i) { if (l->n == l->cap) { int k = l->cap ? l->cap * 2 : 8; l->v = mem(vm, l->v, k * sizeof *l->v); l->cap = k; } l->v[l->n++] = i; }
static Col *index_(Vm *vm) {
    Col *c = C(vm); unsigned g = inst_order(vm); if (c->gen == g && c->seen == inst_q.n) return c;
    if (c->gen != g) { int k = inst_kept(c->gen); c->gen = g; if (k < c->seen) { c->seen = k; for (int i = 0; i < c->nobj; i++) { Lst *l = &c->of[i]; while (l->n && l->v[l->n-1] >= k) l->n--; } } }
    for (; c->seen < inst_q.n; c->seen++) ipush(vm, &c->of[inst_q.ob[c->seen]], c->seen);
    return c;
}
static Lst *family(Vm *vm, Col *c, int n) {
    unsigned g = inst_order(vm); Lst *l = &c->fam[n]; if (l->gen == g && l->seen == inst_q.n) return l; if (l->gen != g) { int k = inst_kept(l->gen); l->gen = g; if (k < l->seen) { l->seen = k; if (l->n && l->v[l->n-1] >= k) { if (l->slot) inst_ver[l->slot-1]++; while (l->n && l->v[l->n-1] >= k) l->n--; } } if (l->seen == inst_q.n) return l; }
    int had = l->n;
    for (int d = c->dfirst[n]; d < c->dfirst[n+1]; d++) c->in[c->desc[d]] = 1;
    for (; l->seen < inst_q.n; l->seen++) if (c->in[inst_q.ob[l->seen]]) ipush(vm, l, l->seen);
    for (int d = c->dfirst[n]; d < c->dfirst[n+1]; d++) c->in[c->desc[d]] = 0;
    if (l->n != had && l->slot) inst_ver[l->slot-1]++;
    return l;
}
int inst_living_of(Vm *vm, int n, Obj **out, int *ob, int loose) {
    if (n < 0 || n >= vm->g->nobj) return 0; const Lst *l = family(vm, C(vm), n); const int *v = l->v; int k = 0, m = l->n;
    if (!inst_off && (loose || !inst_dying)) { if (out) for (; k < m; k++) out[k] = vm->inst[v[k]]; if (ob) for (int i = 0; i < m; i++) ob[i] = inst_q.ob[v[i]]; return m; }     /* all of them live: no need to look at them */
    for (int i = 0; i < m; i++) { Obj *o = vm->inst[v[i]]; if (!o->dead) { if (out) out[k] = o; if (ob) ob[k] = inst_q.ob[v[i]]; k++; } } return k;
}
int inst_living(Vm *vm, int n, Obj **out) { return inst_living_of(vm, n, out, 0, 0); }

/* call f for every live instance that v names; stops when f returns 1 */
typedef int (*Each)(void *, Obj *);
static int test(void *, Obj *), nearby(Vm *, void *, const int *, int);
static int listed(Vm *vm, const Lst *l, Each f, void *u) { if (f == test) return nearby(vm, u, l->v, l->n); for (int i = 0; i < l->n; i++) { Obj *o = vm->inst[l->v[i]]; if (!o->dead && f(u, o)) return 1; } return 0; }
static int tilemap(Vm *, int id, Each f, void *u);
static int each(Vm *vm, Val v, Each f, void *u) {
    if (v.t == V_ARR) { for (int i = 0; i < v.u.a->n; i++) if (v.u.a->v[i].t != V_ARR && each(vm, v.u.a->v[i], f, u)) return 1; return 0; }
    if (v.t == V_OBJ) return v.u.o->is_inst && !v.u.o->dead && f(u, v.u.o);
    if (v.t == V_UNDEF) return 0;
    int64_t n = v_int(vm, v); Obj *o = n == -1 ? vm->cur_self : n == -2 ? vm->cur_other : n >= ID0 ? inst_find(vm, n) : 0;
    if (o) return o->is_inst && !o->dead && f(u, o);
    if (n == -3 && f == test) { inst_order(vm); return nearby(vm, u, 0, vm->ninst); }
    if (n == -3) { for (int i = 0; i < vm->ninst; i++) if (!vm->inst[i]->dead && f(u, vm->inst[i])) return 1; return 0; }
    if (n < 0 || n >= vm->g->nobj) return n >= TMAP0 && n < ID0 ? tilemap(vm, (int)n, f, u) : 0;
    Col *c = C(vm);
    if (c->changes) return listed(vm, family(vm, c, (int)n), f, u);         /* games in which instances change their object see them oldest first */
    index_(vm); for (int d = c->dfirst[n]; d < c->dfirst[n+1]; d++) { const Lst *l = &c->of[c->desc[d]]; if (l->n && listed(vm, l, f, u)) return 1; }
    return 0;
}

/* ---------- shapes ---------- */
static inline int ifloor(gm_real v) { if (!(v > -1e9f)) return -1000000000; if (v > 1e9f) return 1000000000; int i = (int)v; return i - ((gm_real)i > v); }
static inline int iceil(gm_real v) { return -ifloor(-v); }
static inline int near_(gm_real v) { return iceil(v - HALF); }  /* first pixel whose centre is not left of v */
static void pixels(Shape *h) { h->il = near_(h->l); h->ir = near_(h->r); h->it = near_(h->t); h->ib = near_(h->b); }
static Sprite *msprite(Vm *vm, Obj *o) { int s = (int)R(o, I_mask_index); if (s < 0) s = (int)R(o, I_sprite_index); return s >= 0 && s < vm->g->nspr && !vm->g->spr[s].gone ? &vm->g->spr[s] : 0; }
/* shape of o as if it stood at x, y. q: give up early when the boxes are clearly apart. prec -1: only l, t, r, b, and those as if x and y were 0. 0 = nothing to hit */
static int shape_of(Vm *vm, Obj *o, gm_real x, gm_real y, int prec, Shape *h, const Shape *q) {
    Sprite *s = msprite(vm, o); if (!s) return 0;
    gm_real xs = R(o, I_image_xscale), ys = R(o, I_image_yscale), an = R(o, I_image_angle), a0 = (s->l - s->ox) * xs, a1 = (s->r + 1 - s->ox) * xs, b0 = (s->t - s->oy) * ys, b1 = (s->b + 1 - s->oy) * ys, k;
    if (a0 > a1) { k = a0; a0 = a1; a1 = k; } if (b0 > b1) { k = b0; b0 = b1; b1 = k; }
    h->rot = 0; if (an != 0 && (an = MF(fmod)(an, 360)) != 0) {
        gm_real c, z; if (an < 0) an += 360;
        if (an == 90) { c = 0; z = 1; } else if (an == 180) { c = -1; z = 0; } else if (an == 270) { c = 0; z = -1; } else { c = vm_cosd(an); z = vm_sind(an); }
        h->rot = 1; h->c = c; h->s = z; gm_real p0 = a0 * c, p1 = a1 * c, q0 = b0 * z, q1 = b1 * z, u0 = -a0 * z, u1 = -a1 * z, w0 = b0 * c, w1 = b1 * c;
#define ORDER(m, n) if (m > n) { k = m; m = n; n = k; }
        ORDER(p0, p1) ORDER(q0, q1) ORDER(u0, u1) ORDER(w0, w1) a0 = p0 + q0; a1 = p1 + q1; b0 = u0 + w0; b1 = u1 + w1;
    }
    if (prec < 0) { h->l = a0; h->t = b0; h->r = a1; h->b = b1; return 1; }
    h->l = x + a0; h->r = x + a1; if (q && (h->l > q->r + 1 || h->r < q->l - 1)) return 0;
    h->t = y + b0; h->b = y + b1; if (q && (h->t > q->b + 1 || h->b < q->t - 1)) return 0;
    pixels(h); h->kind = BOX; h->ready = 0; if (!prec || xs == 0 || ys == 0) return 1;
    if (s->mkind == 1 && s->nmask > 0) {
        int f = ifloor(R(o, I_image_index)) % s->nmask; if (f < 0) f += s->nmask;
        h->stride = (s->mw + 7) >> 3; h->bits = (s->mask ? s->mask : gm_at(vm->g, s->moff)) + (size_t)f * h->stride * s->mh; h->mx = s->mx; h->my = s->my;
        h->x0 = s->mx > s->l ? s->mx : s->l; h->y0 = s->my > s->t ? s->my : s->t; h->x1 = s->mx + s->mw < s->r + 1 ? s->mx + s->mw : s->r + 1; h->y1 = s->my + s->mh < s->b + 1 ? s->my + s->mh : s->b + 1;
    } else if (s->mkind == 2 && h->rot) { h->bits = 0; h->x0 = s->l; h->y0 = s->t; h->x1 = s->r + 1; h->y1 = s->b + 1; } else return 1;
    h->kind = MASK; h->x = x; h->y = y; h->xs = xs; h->ys = ys; h->ox = s->ox; h->oy = s->oy; return 1;
}
static void prepare(Shape *h) {
    if (!h->rot && h->xs == 1 && h->ys == 1) { h->dx = h->ox + ifloor(HALF - h->x); h->dy = h->oy + ifloor(HALF - h->y); h->ready = 1; return; }
    h->ix = 1 / h->xs; h->iy = 1 / h->ys; h->ready = h->rot ? 3 : 2;
}
static inline int bit(const Shape *h, int x, int y) { if (x < h->x0 || x >= h->x1 || y < h->y0 || y >= h->y1) return 0; if (!h->bits) return 1; x -= h->mx; return h->bits[(y - h->my) * h->stride + (x >> 3)] >> (7 - (x & 7)) & 1; }
/* coverage of n (up to 24) pixels from px on row py; bit 31 = px */
static uint32_t row(Shape *h, int px, int py, int n) {
    uint32_t v = 0;
    if (h->kind == BOX) return ~0u << (32 - n);
    if (h->kind == ELL) { gm_real y = (py - h->y) * h->iy; y *= y; for (int i = 0; i < n; i++) { gm_real x = (px + i - h->x) * h->ix; if (x*x + y <= 1) v |= 0x80000000u >> i; } return v; }
    if (!h->ready) prepare(h);
    if (h->ready == 1) {
        int y = py + h->dy, x = px + h->dx, lo = x < h->x0 ? h->x0 : x, hi = x + n > h->x1 ? h->x1 : x + n; if (y < h->y0 || y >= h->y1 || lo >= hi) return 0;
        int b = lo - h->mx, e = hi - h->mx - 1; const uint8_t *p = h->bits + (y - h->my) * h->stride + (b >> 3), *q = p + ((e >> 3) - (b >> 3)); int sh = 24;
        for (; p <= q; p++, sh -= 8) v |= (uint32_t)*p << sh;
        v <<= b & 7; v &= ~0u << (32 - (hi - lo)); return v >> (lo - x);
    }
    gm_real u = px + (HALF + TIE) - h->x, w = py + (HALF + TIE) - h->y;
    if (h->ready == 2) { int y = ifloor(w * h->iy) + h->oy; if (y < h->y0 || y >= h->y1) return 0; for (int i = 0; i < n; i++) if (bit(h, ifloor((u + i) * h->ix) + h->ox, y)) v |= 0x80000000u >> i; return v; }
    gm_real ax = (u * h->c - w * h->s) * h->ix, ay = (u * h->s + w * h->c) * h->iy, dx = h->c * h->ix, dy = h->s * h->iy;
    for (int i = 0; i < n; i++) if (bit(h, ifloor(ax + i * dx) + h->ox, ifloor(ay + i * dy) + h->oy)) v |= 0x80000000u >> i;
    return v;
}
static int line_hits(Shape *q, Shape *h) {  /* q is the line */
    gm_real t0 = 0, t1 = 1, d[2] = { q->xs - q->x, q->ys - q->y }, p[2] = { q->x, q->y }, lo[2] = { h->il, h->it }, hi[2] = { h->ir - (gm_real)0.0078125, h->ib - (gm_real)0.0078125 };
    if (h->il >= h->ir || h->it >= h->ib) return 0;
    for (int i = 0; i < 2; i++) { if (d[i] == 0) { if (p[i] < lo[i] || p[i] > hi[i]) return 0; continue; } gm_real k = 1 / d[i], a = (lo[i] - p[i]) * k, b = (hi[i] - p[i]) * k; if (a > b) { gm_real z = a; a = b; b = z; } if (a > t0) t0 = a; if (b < t1) t1 = b; if (t0 > t1) return 0; }
    if (h->kind == BOX) return 1;
    gm_real m = (t1 - t0) * MF(fmax)(MF(fabs)(d[0]), MF(fabs)(d[1])); int n = iceil(m); if (n < 1) n = 1; if (n > 100000) n = 100000; gm_real st = (t1 - t0) / n;
    for (int i = 0; i <= n; i++) { gm_real t = t0 + i * st; int x = ifloor(p[0] + d[0] * t), y = ifloor(p[1] + d[1] * t); if (x >= h->il && x < h->ir && y >= h->it && y < h->ib && row(h, x, y, 1)) return 1; }
    return 0;
}
static int overlap(Shape *p, Shape *q, int exact) {
    if (p->kind == LINE) return line_hits(p, q);
    if (exact && p->kind == BOX && q->kind == BOX) return p->l < q->r && q->l < p->r && p->t < q->b && q->t < p->b;
    int x0 = p->il > q->il ? p->il : q->il, x1 = p->ir < q->ir ? p->ir : q->ir, y0 = p->it > q->it ? p->it : q->it, y1 = p->ib < q->ib ? p->ib : q->ib; if (x0 >= x1 || y0 >= y1) return 0;
    if (q->kind == BOX) { if (p->kind == BOX) return 1; if (p->kind == ELL) { gm_real x = p->x < q->il ? q->il - p->x : p->x > q->ir - 1 ? p->x - (q->ir - 1) : 0, y = p->y < q->it ? q->it - p->y : p->y > q->ib - 1 ? p->y - (q->ib - 1) : 0; x *= p->ix; y *= p->iy; return x*x + y*y <= 1; } }
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x += 24) { int n = x1 - x < 24 ? x1 - x : 24; uint32_t v = row(p, x, y, n); if (v && v & row(q, x, y, n)) return 1; }
    return 0;
}
static int at_home(Vm *vm, Obj *o) { return o->pos < inst_q.n && o->pos < vm->ninst && vm->inst[o->pos] == o; }     /* inst_q knows it */
static const InstBox *extent(Vm *vm, Obj *o) {     /* o must be at home, as in boxit */
    InstBox *e = &inst_q.ext[o->pos]; if (o->gc.still & Q_EXT) return e;
    Shape h; if (shape_of(vm, o, 0, 0, -1, &h, 0)) *e = (InstBox){ h.l, h.t, h.r, h.b }; else *e = (InstBox){ INFINITY, 0, 0, 0 };
    o->gc.still |= Q_EXT; inst_q.q[o->pos] |= Q_EXT; return e;
}
/* D16: two numbers of 15 bits in each word: right and 32767 - left, bottom and 32767 - top. One subtraction compares both */
static inline __attribute__((always_inline)) uint32_t whole(int v) { v += 16384; return v < 0 ? 0 : v > 32767 ? 32767 : (uint32_t)v; }
#define PACK(lo, hi) (whole(hi) << 16 | (32767 - whole(lo)))
#define TOP2 0x80008000u
static void boxit(Vm *vm, Obj *o) {
    const InstBox *e = extent(vm, o); gm_real x = R(o, I_x), y = R(o, I_y); inst_q.box[o->pos] = (InstBox){ x + e->l, y + e->t, x + e->r, y + e->b };
    const InstBox *b = &inst_q.box[o->pos]; inst_q.pk[o->pos][0] = PACK(ifloor(b->l), iceil(b->r)); inst_q.pk[o->pos][1] = PACK(ifloor(b->t), iceil(b->b)); inst_q.bok[o->pos >> 4] = 0;
    o->gc.still |= Q_BOX; inst_q.q[o->pos] |= Q_BOX;
}
static int outer(Vm *vm, Obj *o, InstBox *b) {  /* 0 = no mask */
    if (at_home(vm, o)) { if (!(o->gc.still & Q_BOX)) boxit(vm, o); *b = inst_q.box[o->pos]; return inst_q.ext[o->pos].l != INFINITY; }
    Shape h; if (!shape_of(vm, o, R(o, I_x), R(o, I_y), 0, &h, 0)) return 0; *b = (InstBox){ h.l, h.t, h.r, h.b }; return 1;
}
void inst_bbox(Vm *vm, Obj *o, double b[4]) {
    InstBox h; if (!outer(vm, o, &h)) { b[0] = b[2] = R(o, I_x); b[1] = b[3] = R(o, I_y); return; } b[0] = h.l; b[1] = h.t; b[2] = h.r - 1; b[3] = h.b - 1;
}

/* ---------- queries ---------- */
typedef struct { Vm *vm; Shape me; Obj *skip, *hit; int prec, solid, exact, list, map, nmap, late, maps[8]; gm_real x, y; Cell *cell; } Q;      /* late: only the box of me is known, the rest of the shape of skip at x, y follows when something is near; map: the tile map that was hit; maps: the same for lists */
static void complete(Q *q) { if (q->late) { q->late = 0; shape_of(q->vm, q->skip, q->x, q->y, 1, &q->me, 0); } }
static int test(void *u, Obj *o) {
    Q *q = u; Vm *vm = q->vm; if (__builtin_expect(q->cell != 0, 0)) { if (q->cell->n == 16) { q->cell->n = -1; return 1; } q->cell->p[q->cell->n++] = o->pos; return 0; } if (o == q->skip || (q->solid && R(o, I_solid) <= HALF)) return 0;
    complete(q); Shape h; if (!shape_of(vm, o, R(o, I_x), R(o, I_y), q->prec, &h, &q->me) || !overlap(&q->me, &h, q->exact)) return 0;
    if (q->list) { vpush(vm, &C(vm)->hits, o); return 0; } q->hit = o; return 1;
}
/* test for the instances at n places (v = 0: all from the first on). Most are far away, which their boxes tell without touching them */
/* D16: 1 = none of the 16 places of block b is near */
static inline int away(Vm *vm, int b, uint32_t qx, uint32_t qy) {
    if (b * 16 + 16 > inst_q.n) return 0; typedef uint32_t __attribute__((may_alias)) W4; const W4 *w = (const W4 *)(const void *)(inst_q.q + b * 16); const uint32_t all = Q_BOX * 0x01010101u; uint32_t *e = inst_q.bk[b];
    if (__builtin_expect((w[0] & w[1] & w[2] & w[3] & all) != all, 0)) for (int i = b * 16; i < b * 16 + 16; i++) if (!(inst_q.q[i] & Q_BOX)) boxit(vm, vm->inst[i]);      /* after a door most boxes are not known yet */
    if (!inst_q.bok[b]) {
        uint32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0; for (int i = 0; i < 16; i++) { const uint32_t *p = inst_q.pk[b * 16 + i]; uint32_t a = p[0] >> 16, c = p[0] & 0xFFFF, d = p[1] >> 16, f = p[1] & 0xFFFF; if (a > x1) x1 = a; if (c > x0) x0 = c; if (d > y1) y1 = d; if (f > y0) y0 = f; }
        e[0] = x1 << 16 | x0; e[1] = y1 << 16 | y0; inst_q.bok[b] = 1;
    }
    return (((e[0] | TOP2) - qx) & TOP2) != TOP2 || (((e[1] | TOP2) - qy) & TOP2) != TOP2;
}
static int nearby(Vm *vm, void *u, const int *v, int n) {
    Q *q = u; const gm_real L = q->me.l - 1, T = q->me.t - 1, R_ = q->me.r + 1, B = q->me.b + 1; const uint8_t *k = inst_q.q; const InstBox *x = inst_q.box; const uint32_t (*pk)[2] = (const uint32_t (*)[2])inst_q.pk;
    const uint32_t qx = whole(ifloor(L)) << 16 | (32767 - whole(iceil(R_))), qy = whole(ifloor(T)) << 16 | (32767 - whole(iceil(B)));
    for (int i = 0, tested = -1; i < n; i++) {
        int p = v ? v[i] : i;
        if (p >> 4 != tested && (tested = p >> 4, i + 3 < n) && (v ? v[i+3] : i + 3) >> 4 == p >> 4 && away(vm, p >> 4, qx, qy)) { int j = i + 16 < n ? i + 15 : n - 1; if (v) while (v[j] >> 4 != p >> 4) j--; else j = (p | 15) < n - 1 ? p | 15 : n - 1; i = j; continue; }      /* places rise along a list */
        if (__builtin_expect(!(k[p] & Q_BOX), 0)) boxit(vm, vm->inst[p]);
        if ((((pk[p][0] | TOP2) - qx) & TOP2) != TOP2 || (((pk[p][1] | TOP2) - qy) & TOP2) != TOP2) continue;       /* surely apart; the exact test follows */
        const InstBox *b = &x[p]; if (b->l > R_ || b->r < L || b->t > B || b->b < T) continue; Obj *o = vm->inst[p]; if (!o->dead && test(q, o)) return 1;
    }
    return 0;
}
/* The same for everything on list l (object k and its descendants), by way of a map of what is near each spot of 16 by 16. It is made as
 * spots are asked for, and a spot counts until something on the list moves, comes or goes. Lists of things that move all the time go without */
static int around(Vm *vm, Q *q, int k, Lst *l) {
    static struct { unsigned uses, fills; } how[32]; static int nslot; static Vm *of; static Cell *map; Col *c = C(vm);
    if (l->n < 24 || inst_off) return nearby(vm, q, l->v, l->n);
    if (of != vm || !inst_watch) { of = vm; free(inst_watch); inst_watch = calloc((size_t)c->nobj + 1, sizeof *inst_watch); free(map); map = malloc(1024 * sizeof *map); if (!inst_watch || !map) vm_err(vm, "out of memory"); for (int i = 0; i < 1024; i++) map[i].k = -1; for (int i = 0; i < c->nobj; i++) c->fam[i].slot = 0; nslot = 0; memset(how, 0, sizeof how); }
    if (!l->slot) { if (nslot == 32) return nearby(vm, q, l->v, l->n); l->slot = ++nslot; for (int d = c->dfirst[k]; d < c->dfirst[k+1]; d++) inst_watch[c->desc[d]] |= 1u << (nslot - 1); }
    int s = l->slot - 1; if (++how[s].uses >= 1024) { how[s].uses /= 2; how[s].fills /= 2; } if (how[s].fills > 32 && how[s].fills * 2 > how[s].uses) return nearby(vm, q, l->v, l->n);
    int x = ifloor(q->me.l) >> 4, y = ifloor(q->me.t) >> 4; if (x < -100000 || x > 100000 || y < -100000 || y > 100000) return nearby(vm, q, l->v, l->n);
    gm_real w = q->me.r - x * 16, h = q->me.b - y * 16; if (w < h) w = h; int big = w > 24; if (!(w <= 56)) return nearby(vm, q, l->v, l->n);
    int key = k * 2 + big; Cell *e = &map[(((unsigned)x * 0x9E3779B1u + (unsigned)y) * 0x85EBCA77u + (unsigned)key) * 0xC2B2AE3Du >> 22];
    if (e->k != key || e->x != x || e->y != y || e->ver != inst_ver[s]) {
        how[s].fills++; Q f; f.vm = vm; f.cell = e; f.me.l = x * 16; f.me.t = y * 16; f.me.r = x * 16 + (big ? 56 : 24); f.me.b = y * 16 + (big ? 56 : 24);
        e->k = key; e->x = x; e->y = y; e->n = 0; e->ver = inst_ver[s]; nearby(vm, &f, l->v, l->n);
    }
#ifdef LISTCHECK
    if (e->n >= 0 && (e->n ? nearby(vm, q, e->p, e->n) : 0) != nearby(vm, q, l->v, l->n)) { fprintf(stderr, "LISTCHECK around\n"); abort(); }
#endif
    return e->n < 0 ? nearby(vm, q, l->v, l->n) : e->n ? nearby(vm, q, e->p, e->n) : 0;
}
/* ---------- tile maps: every cell that is not empty is solid over its whole area ---------- */
static int cells(gm_real from, gm_real to, gm_real size, int n, int *a, int *b) { *a = ifloor(from / size); *b = ifloor(to / size); if (*a < 0) *a = 0; if (*b >= n) *b = n - 1; return *a <= *b; }    /* cells from..to that exist */
static void boxed(Shape *h, gm_real l, gm_real t, gm_real r, gm_real b) { h->kind = BOX; h->l = l; h->t = t; h->r = r; h->b = b; pixels(h); }
static int tiles_hit(TMap *m, Shape *s, int exact) {
    int x0, x1, y0, y1; if (!cells(s->l - 1 - m->x, s->r + 1 - m->x, (gm_real)m->tw, m->cols, &x0, &x1) || !cells(s->t - 1 - m->y, s->b + 1 - m->y, (gm_real)m->th, m->rows, &y0, &y1)) return 0;
    for (int y = y0; y <= y1; y++) { const uint32_t *q = m->tile + (size_t)y * m->cols; for (int x = x0; x <= x1; x++) if (q[x] & 0x7FFFF) {
        int e = x + 1; while (e <= x1 && q[e] & 0x7FFFF) e++; Shape h; boxed(&h, m->x + x * m->tw, m->y + y * m->th, m->x + e * m->tw, m->y + (y + 1) * m->th); if (overlap(s, &h, exact)) return 1; x = e; } }      /* neighbours in a row are one box */
    return 0;
}
/* cells of a motion planning grid */
typedef struct { Vm *vm; MpGrid *g; int prec; } Mark;
static void block(MpGrid *g, Shape *h) {
    int x0, x1, y0, y1; if (h->il >= h->ir || h->it >= h->ib || !cells(h->il - g->left, h->ir - 1 - g->left, g->cw, g->hc, &x0, &x1) || !cells(h->it - g->top, h->ib - 1 - g->top, g->ch, g->vc, &y0, &y1)) return;
    for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) { uint8_t *q = &g->c[x + (size_t)y * g->hc]; if (*q) continue; if (h->kind != BOX) { Shape b; boxed(&b, g->left + x * g->cw, g->top + y * g->ch, g->left + (x + 1) * g->cw, g->top + (y + 1) * g->ch); if (!overlap(h, &b, 0)) continue; } *q = 1; }
}
static int marker(void *u, Obj *o) { Mark *m = u; Shape h; if (shape_of(m->vm, o, R(o, I_x), R(o, I_y), m->prec, &h, 0)) block(m->g, &h); return 0; }
void col_cells(Vm *vm, Val what, int prec, MpGrid *g) { Mark m = { vm, g, prec }; each(vm, what, marker, &m); }
static int tilemap(Vm *vm, int id, Each f, void *u) {
    TMap m; if ((f != test && f != marker) || !tilemap_info(vm, id, &m)) return 0;
    if (f == marker) { for (int y = 0; y < m.rows; y++) for (int x = 0; x < m.cols; x++) if (m.tile[x + (size_t)y * m.cols] & 0x7FFFF) { Shape h; boxed(&h, m.x + x * m.tw, m.y + y * m.th, m.x + (x + 1) * m.tw, m.y + (y + 1) * m.th); block(((Mark *)u)->g, &h); } return 0; }
    Q *q = u; complete(q); if (q->solid || !tiles_hit(&m, &q->me, q->exact)) return 0;
    if (!q->list) { q->map = id; return 1; }
    for (int i = 0; i < q->nmap; i++) if (q->maps[i] == id) return 0;
    if (q->nmap < 8) q->maps[q->nmap++] = id;
    return 0;
}
static Obj *me_(Vm *vm) { return vm->cur_self && vm->cur_self->is_inst ? vm->cur_self : 0; }
static void blank(Vm *vm, Q *q) { q->vm = vm; q->skip = q->hit = 0; q->prec = 1; q->solid = q->exact = q->list = q->map = q->nmap = q->late = 0; q->cell = 0; }        /* the shape comes later */
static int self_at(Vm *vm, Q *q, Obj *o, gm_real x, gm_real y, int solid) { blank(vm, q); q->solid = solid; q->exact = C(vm)->exact; q->skip = o;
    if (o && (o->gc.still & Q_EXT || at_home(vm, o))) { const InstBox *e = extent(vm, o); if (e->l == INFINITY) return 0; Shape *h = &q->me; h->l = x + e->l; h->t = y + e->t; h->r = x + e->r; h->b = y + e->b; q->x = x; q->y = y; q->late = 1; return 1; }
    return o && shape_of(vm, o, x, y, 1, &q->me, 0); }
static void box_at(Vm *vm, Q *q, gm_real x1, gm_real y1, gm_real x2, gm_real y2) { gm_real k; if (x1 > x2) { k = x1; x1 = x2; x2 = k; } if (y1 > y2) { k = y1; y1 = y2; y2 = k; } blank(vm, q); q->me.rot = q->me.ready = 0; q->me.kind = BOX; q->me.l = x1; q->me.t = y1; q->me.r = x2 + 1; q->me.b = y2 + 1; pixels(&q->me); }
static void point_at(Vm *vm, Q *q, gm_real x, gm_real y) { x = MF(floor)(x); y = MF(floor)(y); box_at(vm, q, x, y, x, y); }
static void ell_at(Vm *vm, Q *q, gm_real x1, gm_real y1, gm_real x2, gm_real y2) {
    box_at(vm, q, x1, y1, x2, y2); Shape *h = &q->me; gm_real rx = (h->r - 1 - h->l) / 2, ry = (h->b - 1 - h->t) / 2; h->kind = ELL; h->x = h->l + rx; h->y = h->t + ry; h->ix = rx > 0 ? 1 / rx : 1e6f; h->iy = ry > 0 ? 1 / ry : 1e6f;
    h->il = ifloor(h->l); h->it = ifloor(h->t); h->ir = iceil(h->r); h->ib = iceil(h->b);
}
static void line_at(Vm *vm, Q *q, gm_real x1, gm_real y1, gm_real x2, gm_real y2) { box_at(vm, q, x1, y1, x2, y2); Shape *h = &q->me; h->kind = LINE; h->x = x1; h->y = y1; h->xs = x2; h->ys = y2; }
static Val id_of(Obj *o) { RET(o ? o->iid : -4); }
static int run(Vm *vm, Q *q, Val v) {
    int k = v.t == V_I32 ? v.u.i : v.t == V_REAL && v.u.r >= 0 && v.u.r < ID0 ? (int)v.u.r : -1; Col *c = vm->col; if (c && c->changes && k >= 0 && k < c->nobj) { return around(vm, q, k, family(vm, c, k)); }
    return each(vm, v, test, q);
}
static Val what_hit(Q *q) { if (q->map) RET(q->map); return id_of(q->hit); }
static Val lister(Vm *vm, Q *q, Val v, Val list, int ordered, gm_real x, gm_real y) {
    Vec *h = &C(vm)->hits; h->n = 0; q->list = 1; each(vm, v, test, q);
    if (ordered) for (int i = 1; i < h->n; i++) { Obj *o = h->v[i]; gm_real p = R(o, I_x) - x, r = R(o, I_y) - y, d = p*p + r*r; int j = i; for (; j; j--) { gm_real s = R(h->v[j-1], I_x) - x, t = R(h->v[j-1], I_y) - y; if (s*s + t*t <= d) break; h->v[j] = h->v[j-1]; } h->v[j] = o; }
    int n = h->n; for (int i = 0; i < n; i++) data_list_add(vm, list, id_of(h->v[i]));
    for (int i = 0; i < q->nmap; i++) data_list_add(vm, list, v_real(q->maps[i]));      /* tile maps come last */
    RET(n + q->nmap);
}
#define ALLV v_i32(-3)
/* as run(), where which one it is does not matter */
static int meets(Vm *vm, Q *q, Val v) {
    int k = v.t == V_I32 ? v.u.i : v.t == V_REAL && v.u.r >= 0 && v.u.r < ID0 ? (int)v.u.r : -1; if (k < 0 || k >= vm->g->nobj) return run(vm, q, v);
    return around(vm, q, k, family(vm, C(vm), k));
}
FN(place_meeting) { NEED(3); Q q; return v_bool(self_at(vm, &q, me_(vm), N(0), N(1), 0) && meets(vm, &q, a[2])); }
FN(instance_place) { NEED(3); Q q; if (self_at(vm, &q, me_(vm), N(0), N(1), 0)) run(vm, &q, a[2]); return what_hit(&q); }
FN(instance_place_list) { NEED(5); Q q; if (!self_at(vm, &q, me_(vm), N(0), N(1), 0)) RET(0); return lister(vm, &q, a[2], a[3], v_true(a[4]), N(0), N(1)); }
FN(place_free) { NEED(2); Q q; return v_bool(!(self_at(vm, &q, me_(vm), N(0), N(1), 1) && run(vm, &q, ALLV))); }
FN(place_empty) { NEED(2); Q q; return v_bool(!(self_at(vm, &q, me_(vm), N(0), N(1), 0) && run(vm, &q, c > 2 ? a[2] : ALLV))); }
FN(instance_position) { NEED(3); Q q; point_at(vm, &q, N(0), N(1)); run(vm, &q, a[2]); return what_hit(&q); }
FN(position_meeting) { NEED(3); Q q; point_at(vm, &q, N(0), N(1)); return v_bool(run(vm, &q, a[2])); }
FN(position_empty) { NEED(2); Q q; point_at(vm, &q, N(0), N(1)); return v_bool(!run(vm, &q, ALLV)); }
FN(instance_position_list) { NEED(5); Q q; point_at(vm, &q, N(0), N(1)); return lister(vm, &q, a[2], a[3], v_true(a[4]), N(0), N(1)); }
static Val finish(Vm *vm, Q *q, int c, Val *a, int k, int list, gm_real x, gm_real y) {        /* a[k..]: object, precise, not me, [list, ordered] */
    q->prec = c > k + 1 ? v_true(a[k+1]) : 1; if (c > k + 2 && v_true(a[k+2])) q->skip = me_(vm);
    if (list) return lister(vm, q, a[k], a[k+3], v_true(a[k+4]), x, y);
    run(vm, q, a[k]); return what_hit(q);
}
static Val cpoint(Vm *vm, int c, Val *a, int l) { NEED(l ? 7 : 3); Q q; point_at(vm, &q, N(0), N(1)); return finish(vm, &q, c, a, 2, l, N(0), N(1)); }
static Val crect(Vm *vm, int c, Val *a, int l) { NEED(l ? 9 : 5); Q q; box_at(vm, &q, N(0), N(1), N(2), N(3)); return finish(vm, &q, c, a, 4, l, (N(0) + N(2)) / 2, (N(1) + N(3)) / 2); }
static Val cell_(Vm *vm, int c, Val *a, int l) { NEED(l ? 9 : 5); Q q; ell_at(vm, &q, N(0), N(1), N(2), N(3)); return finish(vm, &q, c, a, 4, l, (N(0) + N(2)) / 2, (N(1) + N(3)) / 2); }
static Val ccirc(Vm *vm, int c, Val *a, int l) { NEED(l ? 8 : 4); Q q; gm_real r = MF(fabs)(N(2)); ell_at(vm, &q, N(0) - r, N(1) - r, N(0) + r, N(1) + r); return finish(vm, &q, c, a, 3, l, N(0), N(1)); }
static Val cline(Vm *vm, int c, Val *a, int l) { NEED(l ? 9 : 5); Q q; line_at(vm, &q, N(0), N(1), N(2), N(3)); return finish(vm, &q, c, a, 4, l, N(0), N(1)); }
#define PAIR(n, f) FN(n) { return f(vm, c, a, 0); } FN(n##_list) { return f(vm, c, a, 1); }
PAIR(collision_point, cpoint) PAIR(collision_rectangle, crect) PAIR(collision_ellipse, cell_) PAIR(collision_circle, ccirc) PAIR(collision_line, cline)

/* distances */
typedef struct { Vm *vm; double b[4]; gm_real x, y, best; Obj *o; int far; } Dist;
static gm_real gap(gm_real al, gm_real ar, gm_real bl, gm_real br) { return bl > ar ? bl - ar : al > br ? al - br : 0; }
static int dbox(void *u, Obj *o) { Dist *d = u; double b[4]; inst_bbox(d->vm, o, b); gm_real x = gap((gm_real)d->b[0], (gm_real)d->b[2], (gm_real)b[0], (gm_real)b[2]), y = gap((gm_real)d->b[1], (gm_real)d->b[3], (gm_real)b[1], (gm_real)b[3]), k = x*x + y*y; if (!d->o || k < d->best) { d->best = k; d->o = o; } return 0; }
FN(distance_to_object) { NEED(1); Dist d = { .vm = vm }; Obj *m = me_(vm); if (!m) RET(0); inst_bbox(vm, m, d.b); each(vm, a[0], dbox, &d); RET(d.o ? MF(sqrt)(d.best) : 1000000); }
FN(distance_to_point) { NEED(2); Obj *m = me_(vm); if (!m) RET(0); double b[4]; inst_bbox(vm, m, b); gm_real x = gap((gm_real)b[0], (gm_real)b[2], N(0), N(0)), y = gap((gm_real)b[1], (gm_real)b[3], N(1), N(1)); RET(MF(sqrt)(x*x + y*y)); }
static int dorg(void *u, Obj *o) { Dist *d = u; gm_real x = R(o, I_x) - d->x, y = R(o, I_y) - d->y, k = x*x + y*y; if (!d->o || (d->far ? k > d->best : k < d->best)) { d->best = k; d->o = o; } return 0; }
static Val nearest(Vm *vm, int c, Val *a, int far) { NEED(3); Dist d = { .vm = vm, .x = N(0), .y = N(1), .far = far }; each(vm, a[2], dorg, &d); return id_of(d.o); }
FN(instance_nearest) { return nearest(vm, c, a, 0); } FN(instance_furthest) { return nearest(vm, c, a, 1); }

/* ---------- movement ---------- */
#define MEINST Obj *o = me_(vm); if (!o) return V_U
static int blocked(Vm *vm, Obj *o, gm_real x, gm_real y, int solid, Val what) { Q q; return self_at(vm, &q, o, x, y, solid) && run(vm, &q, what); }
static void vel(Vm *vm, Obj *o, gm_real h, gm_real v) { SETV(hspeed, h); SETV(vspeed, v); vm_stored(vm, o, I_hspeed, -1); }
static gm_real dir_to(gm_real x, gm_real y) { gm_real d = MF(atan2)(-y, x) / (gm_real)DEG; return d < 0 ? d + 360 : d; }
static void face(Vm *vm, Obj *o, gm_real d) { SETV(direction, d); vm_stored(vm, o, I_direction, -1); }
FN(motion_set) { NEED(2); MEINST; SETV(direction, N(0)); SETV(speed, N(1)); vm_stored(vm, o, I_speed, -1); return V_U; }
FN(motion_add) { NEED(2); MEINST; gm_real d = N(0) * (gm_real)DEG, s = N(1); vel(vm, o, R(o, I_hspeed) + s * MF(cos)(d), R(o, I_vspeed) - s * MF(sin)(d)); return V_U; }
FN(move_towards_point) { NEED(3); MEINST; SETV(direction, dir_to(N(0) - R(o, I_x), N(1) - R(o, I_y))); SETV(speed, N(2)); vm_stored(vm, o, I_speed, -1); return V_U; }
static Val contact(Vm *vm, int c, Val *a, int solid, int leave) {              /* leave: move while overlapping; else move until the next step would overlap */
    NEED(2); MEINST; gm_real d = N(0) * (gm_real)DEG, cx = MF(cos)(d), cy = -MF(sin)(d), x = R(o, I_x), y = R(o, I_y); int n = ifloor(N(1)); if (n <= 0) n = 1000; if (n > 10000) n = 10000; if (MF(fabs)(cx) < 1e-6f) cx = 0; if (MF(fabs)(cy) < 1e-6f) cy = 0;
    if (leave) { while (n-- > 0 && blocked(vm, o, x, y, solid, ALLV)) { x += cx; y += cy; } } else { if (blocked(vm, o, x, y, solid, ALLV)) return V_U; while (n-- > 0 && !blocked(vm, o, x + cx, y + cy, solid, ALLV)) { x += cx; y += cy; } }
    SETV(x, x); SETV(y, y); return V_U;
}
FN(move_contact_solid) { return contact(vm, c, a, 1, 0); } FN(move_contact_all) { return contact(vm, c, a, 0, 0); } FN(move_outside_solid) { return contact(vm, c, a, 1, 1); } FN(move_outside_all) { return contact(vm, c, a, 0, 1); }
static Val bounce(Vm *vm, int solid) {      /* along the axes only; the "advanced" argument is ignored */
    MEINST; gm_real x = R(o, I_x), y = R(o, I_y), h = R(o, I_hspeed), v = R(o, I_vspeed); if (blocked(vm, o, x, y, solid, ALLV)) { x = R(o, I_xprevious); y = R(o, I_yprevious); SETV(x, x); SETV(y, y); }
    int bx = h != 0 && blocked(vm, o, x + h, y, solid, ALLV), by = v != 0 && blocked(vm, o, x, y + v, solid, ALLV); if (!bx && !by && blocked(vm, o, x + h, y + v, solid, ALLV)) bx = by = 1; if (bx || by) vel(vm, o, bx ? -h : h, by ? -v : v); return V_U;
}
FN(move_bounce_solid) { return bounce(vm, 1); } FN(move_bounce_all) { return bounce(vm, 0); }
FN(move_snap) { NEED(2); MEINST; gm_real h = N(0), v = N(1); if (h > 0) SETV(x, MF(floor)(R(o, I_x) / h + HALF) * h); if (v > 0) SETV(y, MF(floor)(R(o, I_y) / v + HALF) * v); return V_U; }
FN(place_snapped) { NEED(2); Obj *o = me_(vm); if (!o) return v_bool(0); gm_real h = N(0), v = N(1), x = R(o, I_x), y = R(o, I_y); return v_bool((h <= 0 || MF(fabs)(x - MF(floor)(x / h + HALF) * h) < 1e-3f) && (v <= 0 || MF(fabs)(y - MF(floor)(y / v + HALF) * v) < 1e-3f)); }
FN(move_wrap) { NEED(3); MEINST; gm_real m = N(2), x = R(o, I_x), y = R(o, I_y), w = v_num(vm, vm->gv[G_room_width]) + 2*m, h = v_num(vm, vm->gv[G_room_height]) + 2*m; if (v_true(a[0]) && w > 0) { if (x < -m) SETV(x, x + w); else if (x > w - m) SETV(x, x - w); } if (v_true(a[1]) && h > 0) { if (y < -m) SETV(y, y + h); else if (y > h - m) SETV(y, y - h); } return V_U; }
static int go(Vm *vm, Obj *o, gm_real d, gm_real sp, int solid, Val w) {       /* one step in direction d if free */
    gm_real k = d * (gm_real)DEG, x = R(o, I_x) + sp * MF(cos)(k), y = R(o, I_y) - sp * MF(sin)(k); if (blocked(vm, o, x, y, solid, w)) return 0; face(vm, o, d < 0 ? d + 360 : d >= 360 ? d - 360 : d); SETV(x, x); SETV(y, y); return 1;
}
static Val mpstep(Vm *vm, int c, Val *a, int pot, int ob) {     /* x, y, step, check all / object. 1 = arrived */
    NEED(4); Obj *o = me_(vm); if (!o) return v_bool(0); int solid = !ob && !v_true(a[3]); Val w = ob ? a[3] : ALLV; gm_real gx = N(0), gy = N(1), sp = N(2), dx = gx - R(o, I_x), dy = gy - R(o, I_y), d2 = dx*dx + dy*dy; if (d2 == 0) return v_bool(1); if (sp <= 0) return v_bool(0);
    gm_real goal = dir_to(dx, dy); if (d2 <= sp*sp) { if (blocked(vm, o, gx, gy, solid, w)) return v_bool(!pot); face(vm, o, goal); SETV(x, gx); SETV(y, gy); return v_bool(1); }
    if (!pot) { go(vm, o, goal, sp, solid, w); return v_bool(0); }
    Col *k = C(vm); gm_real cur = R(o, I_direction);            /* try the goal's direction, then turn away from it on both sides, within reach of the present direction */
    for (gm_real t = 0; t < 180; t += k->rotstep) for (int s = 1; s >= -1; s -= 2) {
        gm_real d = goal + s * t, f = MF(fmod)(MF(fabs)(d - cur), 360); if (f > 180) f = 360 - f; if (f > k->maxrot || (t == 0 && s < 0)) continue;
        gm_real r = d * (gm_real)DEG, l = sp * k->ahead; if (blocked(vm, o, R(o, I_x) + l * MF(cos)(r), R(o, I_y) - l * MF(sin)(r), solid, w)) continue; if (go(vm, o, d, sp, solid, w)) return v_bool(0);
    }
    if (k->onspot) face(vm, o, MF(fmod)(cur + k->maxrot, 360));
    return v_bool(0);
}
FN(mp_linear_step) { return mpstep(vm, c, a, 0, 0); } FN(mp_linear_step_object) { return mpstep(vm, c, a, 0, 1); } FN(mp_potential_step) { return mpstep(vm, c, a, 1, 0); } FN(mp_potential_step_object) { return mpstep(vm, c, a, 1, 1); }
FN(mp_potential_settings) { NEED(4); Col *k = C(vm); k->maxrot = N(0); k->rotstep = MF(fmax)(N(1), 1); k->ahead = MF(fmax)(N(2), 0); k->onspot = v_true(a[3]); return V_U; }

/* what stands at a point: the ids first, because the events may change everything */
static Arr *at_point(Vm *vm, gm_real x, gm_real y) { Q q; point_at(vm, &q, x, y); Vec *h = &C(vm)->hits; h->n = 0; q.list = 1; run(vm, &q, ALLV); Arr *r = arr_new(vm, h->n); for (int i = 0; i < h->n; i++) r->v[i] = v_i32(h->v[i]->iid); return r; }
FN(position_destroy) { NEED(2); Arr *r = at_point(vm, N(0), N(1)); for (int i = 0; i < r->n; i++) { Obj *o = inst_find(vm, r->v[i].u.i); if (o) inst_destroy(vm, o, 1); } return V_U; }
FN(position_change) { NEED(4); int64_t k = v_int(vm, a[2]); if (k < 0 || k >= vm->g->nobj) return V_U; Arr *r = at_point(vm, N(0), N(1)); for (int i = 0; i < r->n; i++) { Obj *o = inst_find(vm, r->v[i].u.i); if (o) inst_change(vm, o, (int)k, v_true(a[3])); } return V_U; }

/* dx, dy, object, [iterations, xoff, yoff, max_x_move, max_y_move]: small steps; a blocked step also tries places beside it.
 * The result is an array of what stood in the way. */
FN(move_and_collide) {
    NEED(3); Arr *r = arr_new(vm, 0); Obj *o = me_(vm); if (!o) return v_arr(r);
    gm_real dx = N(0), dy = N(1), len = MF(sqrt)(dx*dx + dy*dy), px = c > 4 ? N(4) : 0, py = c > 5 ? N(5) : 0, mx = c > 6 ? N(6) : -1, my = c > 7 ? N(7) : -1, x0 = R(o, I_x), y0 = R(o, I_y), x = x0, y = y0; int n = c > 3 ? ifloor(N(3)) : 4; if (n < 1) n = 1; if (n > 100) n = 100;
    if (!(len > 0) || !(len < 1e9f)) return v_arr(r);
    gm_real st = len / n, sx = dx / n, sy = dy / n, pl = MF(sqrt)(px*px + py*py); if (pl > 0 && pl < 1e9f) { px *= st / pl; py *= st / pl; } else { px = -sy; py = sx; }
    for (int i = 0; i < n; i++) {
        gm_real bx = 0, by = 0; int ok = 0;
        for (int j = 0; j <= n - i && !ok; j++) for (int s = 1; s >= (j ? -1 : 1) && !ok; s -= 2) {
            gm_real X = x + sx + s * j * px, Y = y + sy + s * j * py;
            if (mx >= 0) X = MF(fmax)(x0 - mx, MF(fmin)(x0 + mx, X));
            if (my >= 0) Y = MF(fmax)(y0 - my, MF(fmin)(y0 + my, Y));
            Q q; if (self_at(vm, &q, o, X, Y, 0) && run(vm, &q, a[2])) { if (j) continue; Val id = what_hit(&q); int k = 0; while (k < r->n && r->v[k].u.r != id.u.r) k++; if (k == r->n) { arr_grow(vm, r, k + 1); r->v[k] = id; } continue; }
            bx = X; by = Y; ok = 1;
        }
        if (!ok) break;
        x = bx; y = by;
    }
    SETV(x, x); SETV(y, y); return v_arr(r);
}
/* whole paths, found by walking them: path, xgoal, ygoal, step, [factor,] check all / object */
static Val mppath(Vm *vm, int c, Val *a, int pot, int ob) {
    static const uint8_t KEEP[] = { I_x, I_y, I_direction, I_speed, I_hspeed, I_vspeed }; NEED(5 + pot); Obj *o = me_(vm); if (!o) return v_bool(0); Val was[6], b[4] = { a[1], a[2], a[3], a[4 + pot] }; for (int i = 0; i < 6; i++) was[i] = o->bv[KEEP[i]];
    gm_real gx = N(1), gy = N(2), sp = N(3), dx = gx - R(o, I_x), dy = gy - R(o, I_y), f = pot ? N(4) : 1; if (!(sp > 0)) return v_bool(0);
    int most = iceil(MF(sqrt)(dx*dx + dy*dy) / sp * MF(fmax)(f, 1)) + 2, n = 1, done = 0; if (most > 10000) most = 10000; if (most < 2) most = 2; float *p = mem(vm, 0, (size_t)(most + 1) * 2 * sizeof *p); p[0] = (float)R(o, I_x); p[1] = (float)R(o, I_y);
    while (n <= most && !done) { mpstep(vm, 4, b, pot, ob); gm_real x = R(o, I_x), y = R(o, I_y); done = x == gx && y == gy; if (!pot && !done && (float)x == p[2*n-2] && (float)y == p[2*n-1]) break; p[2*n] = (float)x; p[2*n+1] = (float)y; n++; }
    for (int i = 0; i < 6; i++) { o->bv[KEEP[i]] = was[i]; WROTE(o, KEEP[i]); }
    done &= path_fill(vm, a[0], p, n); free(p); return v_bool(done);
}
FN(mp_linear_path) { return mppath(vm, c, a, 0, 0); } FN(mp_linear_path_object) { return mppath(vm, c, a, 0, 1); } FN(mp_potential_path) { return mppath(vm, c, a, 1, 0); } FN(mp_potential_path_object) { return mppath(vm, c, a, 1, 1); }

/* ---------- collision events (10.2) ---------- */
static int resolve(Vm *vm, Col *c, int x, int y) {              /* which of x's events answers y: the closest in y's family; -1 = none */
    int b = c->efirst[x], e = c->efirst[x+1]; if (b == e) return -1;
    for (; y >= 0; y = vm->g->obj[y].parent) for (int i = b; i < e; i++) if (c->evt[i] == y) return y;
    return -1;
}
static int touching(Vm *vm, Col *c, Obj *p, Obj *q) { Shape s, t; return shape_of(vm, p, R(p, I_x), R(p, I_y), 1, &s, 0) && shape_of(vm, q, R(q, I_x), R(q, I_y), 1, &t, &s) && overlap(&s, &t, c->exact); }
static void bounds(Vm *vm, Cand *k) { InstBox h; if (k->o->dead || !outer(vm, k->o, &h)) { k->l = k->t = 1; k->r = k->b = 0; return; } k->l = ifloor(h.l); k->t = ifloor(h.t); k->r = iceil(h.r); k->b = iceil(h.b); }
static void moveto(Obj *o, Val x, Val y) { o->bv[I_x] = x; o->bv[I_y] = y; WROTE(o, I_x); }
int col_answer(Vm *vm, int x, int y) { return resolve(vm, C(vm), x, y); }
static void collide(Vm *vm, Col *c, Obj *p, Obj *q, int ep, int eq) {
    int solid = R(p, I_solid) > HALF || R(q, I_solid) > HALF;
    if (solid) { moveto(p, p->bv[I_xprevious], p->bv[I_yprevious]); moveto(q, q->bv[I_xprevious], q->bv[I_yprevious]); }
    if (ep >= 0) vm_event(vm, p, q, 4, ep, p->obj);
    if (eq >= 0 && !q->dead) vm_event(vm, q, p, 4, eq, q->obj);
    if (!solid || p->dead || q->dead) return;                   /* go on with the speed the events left, unless that still collides */
    Obj *o = p; SETV(x, R(o, I_x) + R(o, I_hspeed)); SETV(y, R(o, I_y) + R(o, I_vspeed)); o = q; SETV(x, R(o, I_x) + R(o, I_hspeed)); SETV(y, R(o, I_y) + R(o, I_vspeed));
    if (touching(vm, c, p, q)) { moveto(p, p->bv[I_xprevious], p->bv[I_yprevious]); moveto(q, q->bv[I_xprevious], q->bv[I_yprevious]); }
}
static int upto(Cand *k, int *ord, int n, int x) { int l = 0, r = n; while (l < r) { int m = (l + r) / 2; if (k[ord[m]].l < x) l = m + 1; else r = m; } return l; }    /* how many start left of x */
void col_events(Vm *vm) {
    if (!vm->ninst || (vm->col && !((Col *)vm->col)->hasev)) return;
    Col *c = C(vm); if (!c->hasev) return;
    if (c->nogen == inst_order(vm) && c->noseen == inst_q.n) return;
    index_(vm); int n = 0, need = 0, some = 0; for (int m = 0; m < c->npart; m++) if (c->part[c->plist[m]] & (vm->phys ? 3 : 1)) some += c->of[c->plist[m]].n;
    if (!some) { c->nogen = c->gen; c->noseen = c->seen; return; }
    for (int m = 0; m < c->npart; m++) need += c->of[c->plist[m]].n;
    if (need > c->capc) { c->capc = need * 2; c->cand = mem(vm, c->cand, c->capc * sizeof(Cand)); c->ord = mem(vm, c->ord, 2 * c->capc * sizeof(int)); c->evslot = mem(vm, c->evslot, c->capc * sizeof(int)); }
    c->ev.n = 0; for (int m = 0; m < c->npart; m++) { int i = c->plist[m]; if (c->part[i] & (vm->phys ? 3 : 1)) for (int j = 0; j < c->of[i].n; j++) { Obj *o = vm->inst[c->of[i].v[j]]; if (!o->dead && !o->body) goto some; } }      /* between bodies phys_step sees to them */
    return;
some:
    for (int m = 0; m < c->npart; m++) for (int i = c->plist[m], j = 0; j < c->of[i].n; j++) {      /* by object number, then by age */
        Obj *o = vm->inst[c->of[i].v[j]]; if (o->dead) continue; int slot = -1; if (c->part[i] & 2) { slot = n; c->cand[n].o = o; bounds(vm, &c->cand[n++]); }
        if (c->part[i] & 1) { c->evslot[c->ev.n] = slot; vpush(vm, &c->ev, o); }
    }
    /* many against many: sort the targets by their left side, so that each instance looks only at a strip */
    int strip = n > 16 && c->ev.n > 4, wide = 0, *ord = c->ord, *found = c->ord + c->capc;
    if (strip) { for (int i = 0; i < n; i++) { ord[i] = i; int w = c->cand[i].r - c->cand[i].l; if (w > wide) wide = w; }
        for (int g = n / 2; g; g = g == 2 ? 1 : (int)(g * 5 / 11)) for (int i = g; i < n; i++) { int v = ord[i], j = i, l = c->cand[v].l; for (; j >= g && c->cand[ord[j-g]].l > l; j -= g) ord[j] = ord[j-g]; ord[j] = v; } }
    int ne = c->ev.n;                       /* events may create instances; those wait for the next frame */
    for (int i = 0; i < ne; i++) {
        Obj *p = c->ev.v[i]; if (p->dead) continue; Cand me = { .o = p }; bounds(vm, &me); if (me.l >= me.r || me.t >= me.b) continue;
        int from = 0, to = n, nf = 0; if (strip) { from = upto(c->cand, ord, n, me.l - wide); to = upto(c->cand, ord, n, me.r); }
        for (int k = from; k < to; k++) { int s = strip ? ord[k] : k; Cand *t = &c->cand[s]; if (t->l >= me.r || t->r <= me.l || t->t >= me.b || t->b <= me.t || t->o == p) continue; int j = nf++; if (strip) for (; j && found[j-1] > s; j--) found[j] = found[j-1]; found[j] = s; }
        for (int k = 0; k < nf && !p->dead; k++) {
            Cand *t = &c->cand[found[k]]; Obj *q = t->o; if (q->dead || (p->body && q->body)) continue;
            int ep = resolve(vm, c, p->obj, q->obj); if (ep < 0) continue;
            int eq = resolve(vm, c, q->obj, p->obj); if (eq >= 0 && (p->obj != q->obj ? p->obj > q->obj : p->iid > q->iid)) continue;      /* done when q was first */
            if (!touching(vm, c, p, q)) continue;
            collide(vm, c, p, q, ep, eq); int l = t->l, w; bounds(vm, t); w = t->r - t->l; if (c->evslot[i] >= 0) { Cand *m = &c->cand[c->evslot[i]]; if (strip) { int z = m->l; bounds(vm, m); if (m->l != z || m->r - m->l > wide) strip = 0; } else bounds(vm, m); }
            if (strip && (t->l != l || w > wide)) strip = 0;    /* moved: the order is no longer right, look at all */
        }
    }
}

#define E(n) {#n, n}
const Builtin bi_col[] = {
    E(place_meeting),E(instance_place),E(instance_place_list),E(place_free),E(place_empty),E(instance_position),E(instance_position_list),E(position_meeting),E(position_empty),
    E(collision_point),E(collision_rectangle),E(collision_line),E(collision_circle),E(collision_ellipse),E(collision_point_list),E(collision_rectangle_list),E(collision_line_list),E(collision_circle_list),E(collision_ellipse_list),
    E(distance_to_object),E(distance_to_point),E(instance_nearest),E(instance_furthest),E(motion_set),E(motion_add),E(move_towards_point),E(move_contact_solid),E(move_contact_all),E(move_outside_solid),E(move_outside_all),E(move_bounce_solid),E(move_bounce_all),E(move_snap),E(place_snapped),E(move_wrap),
    E(mp_linear_step),E(mp_linear_step_object),E(mp_potential_step),E(mp_potential_step_object),E(mp_potential_settings),E(mp_linear_path),E(mp_linear_path_object),E(mp_potential_path),E(mp_potential_path_object),E(position_destroy),E(position_change),E(move_and_collide),
    {0,0}
};
