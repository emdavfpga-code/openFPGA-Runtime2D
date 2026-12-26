/* A small rigid body engine: circles, convex polygons and edges, contacts and joints solved by repeated impulses. Own work; docs/physics-notes.md says how it goes.
 * One step: speeds from forces, contacts, groups that touch (they sleep and wake together). Then a few small steps for what touches or is
 * joined: speeds that keep every rule and also push overlaps apart, new positions, and a second round without the push so that it leaves
 * no speed behind. Bounces come last. */
#include "phys.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef GM_REAL32
#define SQ sqrtf
#else
#define SQ sqrt
#endif
#define SLOP K(0.005)
#define NEAR_ (4 * SLOP)
#define FATTER K(0.1)
#define MAXMOVE K(2)                        /* metres in one step */
#define MAXTURN K(1.5707963)
#define PUSH K(0.2)
#define INF K(1e30)
#define R2D K(57.29577951308232)
static inline V2 V(num x, num y) { return (V2){ x, y }; }
static inline V2 add(V2 a, V2 b) { return V(a.x + b.x, a.y + b.y); }
static inline V2 sub(V2 a, V2 b) { return V(a.x - b.x, a.y - b.y); }
static inline V2 mul(V2 a, num k) { return V(a.x * k, a.y * k); }
static inline num dot(V2 a, V2 b) { return a.x * b.x + a.y * b.y; }
static inline num cross(V2 a, V2 b) { return a.x * b.y - a.y * b.x; }
static inline num absn(num x) { return x < 0 ? -x : x; }
static inline num minn(num a, num b) { return a < b ? a : b; }
static inline num maxn(num a, num b) { return a > b ? a : b; }
static inline int hits(const Box *a, const Box *b) { return a->l <= b->r && b->l <= a->r && a->t <= b->b && b->t <= a->b; }
static inline Box both(Box a, const Box *b) { if (b->l < a.l) a.l = b->l; if (b->t < a.t) a.t = b->t; if (b->r > a.r) a.r = b->r; if (b->b > a.b) a.b = b->b; return a; }
static int room(void *pp, int *cap, int n, size_t sz) {         /* 1 = there is room for n */
    if (n <= *cap) return 1; int c = *cap ? *cap * 2 : 16; while (c < n) c *= 2;
    void *q = realloc(*(void **)pp, c * sz); if (!q) return 0; *(void **)pp = q; *cap = c; return 1;
}

/* ---------- bodies ---------- */
V2 b_turn(const Body *b, V2 v) { return V(b->co * v.x - b->s * v.y, b->s * v.x + b->co * v.y); }
V2 b_back(const Body *b, V2 v) { return V(b->co * v.x + b->s * v.y, b->co * v.y - b->s * v.x); }
V2 b_world(const Body *b, V2 v) { return add(b->p, b_turn(b, v)); }
V2 b_local(const Body *b, V2 v) { return b_back(b, sub(v, b->p)); }
static void turn(Body *b) { num d = b->a * R2D; b->s = vm_sind(d); b->co = vm_cosd(d); }
static void shape(Shape *s) {
    const Body *b = s->b; num k = s->rad; Box x = { INF, INF, -INF, -INF };
    for (int i = 0; i < s->n; i++) {
        V2 p = s->wv[i] = b_world(b, s->v[i]); if (s->n > 1) s->wn[i] = b_turn(b, s->nr[i]);
        if (p.x < x.l) x.l = p.x; if (p.x > x.r) x.r = p.x; if (p.y < x.t) x.t = p.y; if (p.y > x.b) x.b = p.y;
    }
    s->box = (Box){ x.l - k, x.t - k, x.r + k, x.b + k };
}
void b_shapes(Body *b) { for (int i = 0; i < b->nfx; i++) if (b->fx[i]) for (int k = 0; k < b->fx[i]->nsh; k++) shape(&b->fx[i]->sh[k]); }
Body *b_new(int type, V2 p, num a) { Body *b = calloc(1, sizeof *b); if (b) { b->type = type; b->p = b->c = p; b->a = a; turn(b); } return b; }
static void fix_free(Fix *f) { if (f) { free(f->sh); free(f); } }
void b_free(Body *b) { if (!b) return; for (int i = 0; i < b->nfx; i++) fix_free(b->fx[i]); free(b->fx); free(b); }
void b_wake(Body *b) { if (b->type != B_STATIC) { b->asleep = 0; b->still = 0; } }
void b_mass(Body *b) {                      /* from the fixtures: area * density, centre and resistance to turning; also the sizes */
    num m = 0, I = 0; V2 c = { 0, 0 }; b->ext = 0; b->in = INF;
    for (int i = 0; i < b->nfx; i++) if (b->fx[i]) for (int k = 0; k < b->fx[i]->nsh; k++) {
        Shape *s = &b->fx[i]->sh[k]; num d = b->fx[i]->density, A = 0, J = 0; V2 q = { 0, 0 };
        if (s->n == 1) { q = s->v[0]; A = K(3.14159265358979) * s->rad * s->rad; J = A * (s->rad * s->rad * K(0.5) + dot(q, q)); b->in = minn(b->in, s->rad); }
        else if (s->n > 2) {
            V2 o = s->v[0]; for (int j = 1; j + 1 < s->n; j++) { V2 u = sub(s->v[j], o), w = sub(s->v[j+1], o); num x = cross(u, w), T = x * K(0.5); A += T; q = add(q, mul(add(u, w), T / 3)); J += x * (dot(u, u) + dot(u, w) + dot(w, w)) / 12; }
            if (A > 0) q = mul(q, 1 / A);
            num in = INF; for (int j = 0; j < s->n; j++) in = minn(in, dot(s->nr[j], sub(s->v[j], add(o, q)))); b->in = minn(b->in, in);
            J += A * (dot(add(q, o), add(q, o)) - dot(q, q)); q = add(q, o);        /* so far around the first point */
        } else b->in = minn(b->in, SLOP);
        m += d * A; I += d * J; c = add(c, mul(q, d * A));
        for (int j = 0; j < s->n; j++) b->ext = maxn(b->ext, SQ(dot(s->v[j], s->v[j])) + s->rad);
    }
    if (!b->ownmass) {
        b->m = m; b->I = I; b->lc = m > 0 ? mul(c, 1 / m) : V(0, 0);
        if (b->type == B_DYNAMIC && !(m > K(1e-12))) { b->m = 1; b->I = 0; }
    }
    num own = b->I - b->m * dot(b->lc, b->lc); V2 was = b->c;                       /* around the centre of mass */
    b->im = b->type == B_DYNAMIC && b->m > 0 ? 1 / b->m : 0; b->iI = b->type == B_DYNAMIC && !b->fixed && own > K(1e-12) ? 1 / own : 0;
    if (b->type != B_DYNAMIC) b->lc = V(0, 0);
    b->ext += SQ(dot(b->lc, b->lc)); b->c = b_world(b, b->lc); V2 d = sub(b->c, was); b->v = add(b->v, V(-b->w * d.y, b->w * d.x)); if (b->fixed) b->w = 0;
}
static int hull(const V2 *p, int n, V2 *out) {                  /* smallest convex outline, at most MAXV points; its inside is to the left of every face as the numbers go */
    if (n > 64) n = 64; V2 q[64], h[130]; int k = 0;
    for (int i = 0; i < n; i++) { int j = i; for (; j && (q[j-1].x > p[i].x || (q[j-1].x == p[i].x && q[j-1].y > p[i].y)); j--) q[j] = q[j-1]; q[j] = p[i]; }
#define TURN(a, b, c) (cross(sub(b, a), sub(c, a)) <= K(1e-9))
    for (int i = 0; i < n; i++) { while (k >= 2 && TURN(h[k-2], h[k-1], q[i])) k--; h[k++] = q[i]; }
    for (int i = n - 2, t = k + 1; i >= 0; i--) { while (k >= t && TURN(h[k-2], h[k-1], q[i])) k--; h[k++] = q[i]; }
    k--; if (k < 3) return 0;
    while (k > MAXV) { int w = 0; num least = INF; for (int i = 0; i < k; i++) { V2 a = h[(i + k - 1) % k], c = h[(i + 1) % k]; num t = cross(sub(h[i], a), sub(c, a)); if (t < least) { least = t; w = i; } } memmove(h + w, h + w + 1, (k - w - 1) * sizeof *h); k--; }
    memcpy(out, h, k * sizeof *h); return k;
}
static int faces(Shape *s) { for (int i = 0; i < s->n; i++) { V2 e = sub(s->v[(i + 1) % s->n], s->v[i]); num l = SQ(dot(e, e)); if (!(l > K(1e-6))) return 0; s->nr[i] = V(e.y / l, -e.x / l); } return 1; }
int b_put(Body *b, Fix *f) {
    int i = 0; while (i < b->nfx && b->fx[i]) i++;
    if (i == b->nfx) { Fix **q = realloc(b->fx, (i + 1) * sizeof *q); if (!q) { fix_free(f); return -2; } b->fx = q; b->nfx++; }
    b->fx[i] = f; for (int k = 0; k < f->nsh; k++) { f->sh[k].f = f; f->sh[k].b = b; shape(&f->sh[k]); f->sh[k].fat = (Box){ INF, INF, -INF, -INF }; } b_mass(b); return i;
}
Fix *fix_copy(const Fix *f) {
    Fix *g = malloc(sizeof *g); if (!g) return 0; *g = *f; g->sh = malloc(f->nsh * sizeof(Shape)); if (!g->sh) { free(g); return 0; }
    memcpy(g->sh, f->sh, f->nsh * sizeof(Shape)); return g;
}
int b_fix(Body *b, const V2 *pt, int n, num rad, int closed, int chain, V2 off, const Fix *like) {
    int ns = !chain ? 1 : closed ? n : n - 1; if (n < 1 || ns < 1) return -1;
    Fix *f = malloc(sizeof *f); if (!f) return -2; *f = *like; f->sh = calloc(ns, sizeof(Shape)); f->nsh = 0; if (!f->sh) { free(f); return -2; }
    if (chain) for (int i = 0; i < ns; i++) { Shape *s = &f->sh[f->nsh]; s->n = 2; s->v[0] = add(pt[i], off); s->v[1] = add(pt[(i + 1) % n], off); f->nsh += faces(s); }
    else if (n == 1) { f->sh->n = 1; f->sh->v[0] = add(pt[0], off); f->sh->rad = rad; f->nsh = rad > K(1e-4); }
    else { Shape *s = f->sh; s->n = hull(pt, n, s->v); for (int i = 0; i < s->n; i++) s->v[i] = add(s->v[i], off); f->nsh = s->n > 2 && faces(s); }
    if (!f->nsh) { fix_free(f); return -1; } return b_put(b, f);
}
static void uncontact(World *w, int i) {                        /* what rested on it wakes up */
    Contact *c = &w->c[i]; if (c->touch) { if (c->a->b->asleep) b_wake(c->a->b); if (c->b->b->asleep) b_wake(c->b->b); } w->c[i] = w->c[--w->nc];
}
static void lone(World *w, const Body *b, const Fix *f) { for (int i = w->nc - 1; i >= 0; i--) { Contact *c = &w->c[i]; if (f ? c->a->f == f || c->b->f == f : c->a->b == b || c->b->b == b) uncontact(w, i); } }
static void changed(World *w, const Body *b) { w->dirty |= b->type == B_STATIC && !b->mover ? 2 : 1; }
void b_unfix(World *w, Body *b, int i) { if (i < 0 || i >= b->nfx || !b->fx[i]) return; lone(w, b, b->fx[i]); fix_free(b->fx[i]); b->fx[i] = 0; b_mass(b); b_wake(b); w->dirty |= 3; }
static void unfat(Body *b) { for (int i = 0; i < b->nfx; i++) if (b->fx[i]) for (int k = 0; k < b->fx[i]->nsh; k++) b->fx[i]->sh[k].fat = (Box){ INF, INF, -INF, -INF }; }
void b_place(World *w, Body *b, V2 p, num a) {
    b->p = p; if (a != b->a) { b->a = a; turn(b); } b->c = b_world(b, b->lc); b_shapes(b);
    if (b->type == B_STATIC && !b->mover) { b->mover = 1; w->dirty |= 3; }      /* it may well move again: treat it as one that does */
    unfat(b); w->dirty |= 1; b_wake(b); for (int i = 0; i < w->nc; i++) { Contact *c = &w->c[i]; if (c->a->b == b) b_wake(c->b->b); else if (c->b->b == b) b_wake(c->a->b); }
}
void b_type(World *w, Body *b, int type) { if (b->type == type) return; b->type = type; b->asleep = 0; b->still = 0; if (type == B_STATIC) { b->v = V(0, 0); b->w = 0; } lone(w, b, 0); unfat(b); b_mass(b); w->dirty |= 3; }
void b_force(Body *b, V2 f, V2 at) { if (b->type != B_DYNAMIC) return; b_wake(b); b->f = add(b->f, f); b->t += cross(sub(at, b->c), f); }
void b_impulse(Body *b, V2 j, V2 at) { if (b->type != B_DYNAMIC) return; b_wake(b); b->v = add(b->v, mul(j, b->im)); b->w += b->iI * cross(sub(at, b->c), j); }
void b_scale(Body *b, num k) {
    for (int i = 0; i < b->nfx; i++) if (b->fx[i]) for (int q = 0; q < b->fx[i]->nsh; q++) { Shape *s = &b->fx[i]->sh[q]; s->rad *= k; for (int j = 0; j < s->n; j++) s->v[j] = mul(s->v[j], k); }
    b->p = mul(b->p, k); b->v = mul(b->v, k); b->lc = mul(b->lc, k); b->c = b_world(b, b->lc); b_mass(b); b_shapes(b); unfat(b);
}

/* ---------- the world ---------- */
World *w_new(num scale) { World *w = calloc(1, sizeof *w); if (w) { w->scale = scale; w->g = V(0, 10); w->rate = 60; w->iter = 10; w->h = K(1.0 / 60); } return w; }
void w_free(World *w) {
    if (!w) return; for (int i = 0; i < w->nb; i++) b_free(w->b[i]); for (int i = 0; i < w->nj; i++) free(w->j[i]);
    free(w->b); free(w->c); free(w->j); free(w->mv); free(w->st); free(w->nd); free(w);
}
int w_add(World *w, Body *b) { if (w->nb >= 65000 || !room(&w->b, &w->capb, w->nb + 1, sizeof *w->b)) return 0; b->idx = w->nb; w->b[w->nb++] = b; if (b->o) b->o->body = (uint16_t)w->nb; unfat(b); changed(w, b); return 1; }
void w_unjoin(World *w, Joint *j) {
    int i = 0; while (i < w->nj && w->j[i] != j) i++; if (i == w->nj) return;
    memmove(w->j + i, w->j + i + 1, (w->nj - i - 1) * sizeof *w->j); w->nj--; for (int k = 0; k < j->nb; k++) { b_wake(j->b[k]); unfat(j->b[k]); }
    w->dirty |= 1; for (i = w->nj - 1; i >= 0; i--) if (i < w->nj && (w->j[i]->j1 == j || w->j[i]->j2 == j)) w_unjoin(w, w->j[i]);
    free(j);
}
void w_take(World *w, Body *b) {
    lone(w, b, 0); for (int i = w->nj - 1; i >= 0; i--) if (i < w->nj) for (int k = 0; k < w->j[i]->nb; k++) if (w->j[i]->b[k] == b) { w_unjoin(w, w->j[i]); break; }
    changed(w, b); Body *e = w->b[--w->nb]; w->b[b->idx] = e; e->idx = b->idx; if (e->o) e->o->body = (uint16_t)(e->idx + 1); if (b->o) b->o->body = 0;
}
void w_scale(World *w, num scale) {
    num k = scale / w->scale; w->scale = scale; for (int i = 0; i < w->nb; i++) b_scale(w->b[i], k);
    for (int i = 0; i < w->nj; i++) { Joint *j = w->j[i]; j->la = mul(j->la, k); j->lb = mul(j->lb, k); j->ga = mul(j->ga, k); j->gb = mul(j->gb, k); j->len *= k; if (j->type == J_PRISMATIC) { j->lo *= k; j->hi *= k; } }
    w->dirty = 3;
}

/* ---------- where shapes are near each other ---------- */
static int tree(World *w, int at, int from, int n, int depth) {
    Box b = { INF, INF, -INF, -INF }; num x0 = INF, x1 = -INF, y0 = INF, y1 = -INF;
    for (int i = from; i < from + n; i++) { const Box *q = &w->st[i]->box; b = both(b, q); num x = q->l + q->r, y = q->t + q->b; x0 = minn(x0, x); x1 = maxn(x1, x); y0 = minn(y0, y); y1 = maxn(y1, y); }
    w->nd[at] = (Node){ b, from, n }; if (n <= 3) return 1;
    int side = x1 - x0 > y1 - y0, k = from; num mid = (side ? x0 + x1 : y0 + y1) * K(0.5);
    for (int i = from; i < from + n; i++) { Shape *s = w->st[i]; if ((side ? s->box.l + s->box.r : s->box.t + s->box.b) < mid) { w->st[i] = w->st[k]; w->st[k++] = s; } }
    if (k == from || k == from + n || depth > 24) k = from + n / 2;
    int c = w->nnd; w->nnd += 2; w->nd[at].a = c; w->nd[at].n = 0; return tree(w, c, from, k - from, depth + 1) && tree(w, c + 1, k, from + n - k, depth + 1);
}
static int lists(World *w) {
    int nm = 0, ns = 0, still = w->dirty & 2;
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; int fixed = b->type == B_STATIC && !b->mover; if (b->off || (fixed && !still)) continue; for (int f = 0; f < b->nfx; f++) if (b->fx[f]) { if (fixed) ns += b->fx[f]->nsh; else nm += b->fx[f]->nsh; } }
    if (!room(&w->mv, &w->capmv, nm, sizeof *w->mv) || (still && (!room(&w->st, &w->capst, ns, sizeof *w->st) || !room(&w->nd, &w->capnd, 2 * ns + 1, sizeof *w->nd)))) return 0;
    w->nmv = 0; if (still) w->nst = 0;
    for (int i = 0; i < w->nb; i++) {
        Body *b = w->b[i]; int fixed = b->type == B_STATIC && !b->mover; if (b->off || (fixed && !still)) continue;
        for (int f = 0; f < b->nfx; f++) if (b->fx[f]) for (int k = 0; k < b->fx[f]->nsh; k++) { Shape *s = &b->fx[f]->sh[k]; if (fixed) { s->fat = s->box; w->st[w->nst++] = s; } else { if (still) s->fat = (Box){ INF, INF, -INF, -INF }; w->mv[w->nmv++] = s; } }
    }
    if (still) { w->nnd = 0; if (w->nst) { w->nnd = 1; tree(w, 0, 0, w->nst, 0); } }
    w->dirty = 0; return 1;
}
static int joined(const World *w, const Body *a, const Body *b) { for (int i = 0; i < w->nj; i++) { const Joint *j = w->j[i]; if (!j->collide && ((j->b[0] == a && j->b[1] == b) || (j->b[0] == b && j->b[1] == a))) return 1; } return 0; }
static int pair(World *w, Shape *a, Shape *b) {                 /* 0 = out of memory */
    if (b->stamp == w->stamp || a->b == b->b || (a->b->type != B_DYNAMIC && b->b->type != B_DYNAMIC) || !hits(&a->fat, &b->fat)) return 1;
    if ((w->nj && joined(w, a->b, b->b)) || !w->may(w->ctx, a, b)) return 1;
    if (!room(&w->c, &w->capc, w->nc + 1, sizeof *w->c)) return 0;
    if (a->n == 1 && b->n > 1) { Shape *t = a; a = b; b = t; }
    Contact *c = &w->c[w->nc++]; memset(c, 0, sizeof *c); c->a = a; c->b = b; c->axis = -1; c->mu = SQ(maxn(a->f->friction * b->f->friction, 0)); c->e = maxn(a->f->bounce, b->f->bounce); return 1;
}
static int around(World *w, Shape *s) {                         /* new contacts of a shape that left its margin */
    w->stamp++; s->stamp = w->stamp; for (int i = 0; i < w->nc; i++) { if (w->c[i].a == s) w->c[i].b->stamp = w->stamp; else if (w->c[i].b == s) w->c[i].a->stamp = w->stamp; }
    for (int i = 0; i < w->nmv; i++) if (hits(&s->fat, &w->mv[i]->fat) && !pair(w, s, w->mv[i])) return 0;
    if (!w->nst || s->b->type != B_DYNAMIC) return 1; int st[64], n = 0; st[n++] = 0;
    while (n) { const Node *d = &w->nd[st[--n]]; if (!hits(&d->b, &s->fat)) continue; if (d->n) { for (int i = d->a; i < d->a + d->n; i++) if (!pair(w, s, w->st[i])) return 0; } else { st[n++] = d->a; st[n++] = d->a + 1; } }
    return 1;
}

/* ---------- where two shapes touch: fills c->n, c->np and the points; m: how far apart they may still be ---------- */
static void point(Contact *c, V2 at, num s, int id) {
    Point *p = &c->p[c->np++]; p->at = at; p->s = s; p->id = id;
}
static num apart(const Shape *a, const Shape *b, int i) { V2 n = a->wn[i]; num k = INF; for (int j = 0; j < b->n; j++) k = minn(k, dot(n, b->wv[j])); return k - dot(n, a->wv[i]); }
static num widest(const Shape *a, const Shape *b, num m, int *face) { num best = -INF; for (int i = 0; i < a->n; i++) { num s = apart(a, b, i); if (s > best) { best = s; *face = i; if (s > m) break; } } return best; }
static void touch(Contact *c, num m) {
    const Shape *a = c->a, *b = c->b; c->np = 0;
    if (a->n == 1) {                                            /* two circles */
        V2 d = sub(b->wv[0], a->wv[0]); num q = dot(d, d), r = a->rad + b->rad; if (q > (r + m) * (r + m)) return;
        num l = SQ(q); c->n = l > K(1e-6) ? mul(d, 1 / l) : V(0, -1); num s = l - r; point(c, add(a->wv[0], mul(c->n, a->rad + s * K(0.5))), s, 1); return;
    }
    if (b->n == 1) {                                            /* polygon and circle */
        V2 p = b->wv[0]; int f = 0; num best = -INF; for (int i = 0; i < a->n; i++) { num s = dot(a->wn[i], sub(p, a->wv[i])); if (s > best) { best = s; f = i; if (s > b->rad + m) return; } }
        V2 v1 = a->wv[f], v2 = a->wv[(f + 1) % a->n]; c->n = a->wn[f];
        if (best > 0) { V2 e = sub(v2, v1), q; int cor = 1; if (dot(sub(p, v1), e) < 0) q = v1; else if (dot(sub(p, v2), e) > 0) q = v2; else cor = 0;
            if (cor) { V2 d = sub(p, q); num l = SQ(dot(d, d)); if (l > b->rad + m) return; if (l > K(1e-6)) { c->n = mul(d, 1 / l); best = l; } } }
        num s = best - b->rad; point(c, sub(p, mul(c->n, b->rad + s * K(0.5))), s, 1); return;
    }
    if (c->axis >= 0) { int i = c->axis & 15; if ((c->axis & 16 ? apart(b, a, i) : apart(a, b, i)) > m) return; }        /* the face that kept them apart last time */
    int fa = 0, fb = 0; num sa = widest(a, b, m, &fa); if (sa > m) { c->axis = fa; return; } num sb = widest(b, a, m, &fb); if (sb > m) { c->axis = fb | 16; return; }
    c->axis = -1; int flip = sb > sa + K(0.1) * SLOP; if (a->n == 2 && b->n > 2 && sa > K(-0.05)) flip = 0; else if (b->n == 2 && a->n > 2 && sb > K(-0.05)) flip = 1;    /* an edge pushes along its own side, so that bodies slide from one to the next */
    const Shape *r = flip ? b : a, *o = flip ? a : b; int f = flip ? fb : fa, g = 0; V2 n = r->wn[f]; num least = INF;
    for (int i = 0; i < o->n; i++) { num d = dot(n, o->wn[i]); if (d < least) { least = d; g = i; } }
    V2 v1 = r->wv[f], v2 = r->wv[(f + 1) % r->n], q[2] = { o->wv[g], o->wv[(g + 1) % o->n] }, t = V(-n.y, n.x); num lo = dot(t, v1), hi = dot(t, v2), base = dot(n, v1), d0 = dot(t, q[0]), d1 = dot(t, q[1]);
    if (maxn(d0, d1) < lo || minn(d0, d1) > hi) return;         /* cut the other face to the length of this one */
    V2 e = sub(q[1], q[0]); num len = d1 - d0; V2 z[2] = { q[0], q[1] }; int cut[2] = { 0, 0 };
    if (absn(len) > K(1e-9)) { num at[2] = { d0, d1 }; for (int i = 0; i < 2; i++) if (at[i] < lo) { z[i] = add(q[0], mul(e, (lo - d0) / len)); cut[i] = 1; } else if (at[i] > hi) { z[i] = add(q[0], mul(e, (hi - d0) / len)); cut[i] = 2; } }
    c->n = flip ? mul(n, -1) : n;
    for (int i = 0; i < 2; i++) { num s = dot(n, z[i]) - base; if (s <= m) point(c, sub(z[i], mul(n, s * K(0.5))), s, 1 + (flip << 8 | f << 5 | g << 2 | i) * 4 + cut[i]); }
}
int s_overlap(Shape *a, Shape *b) { Contact c = { .a = a, .b = b, .axis = -1 }; if (a->n == 1 && b->n > 1) { c.a = b; c.b = a; } if (!hits(&a->box, &b->box)) return 0; touch(&c, 0); return c.np > 0; }
int s_ray(const Shape *s, V2 p, V2 d, num *t, V2 *n) {          /* first hit at p + d * t, t in 0..1 */
    if (s->n == 1) { V2 m = sub(p, s->wv[0]); num a = dot(d, d), b = dot(m, d), c = dot(m, m) - s->rad * s->rad, q = b * b - a * c; if (c < 0 || a <= 0 || q < 0) return 0; *t = (-b - SQ(q)) / a; if (*t < 0 || *t > 1) return 0; V2 h = add(m, mul(d, *t)); *n = mul(h, 1 / s->rad); return 1; }
    if (s->n == 2) { V2 k = s->wn[0]; num a = dot(k, d); if (a == 0) return 0; *t = dot(k, sub(s->wv[0], p)) / a; if (*t < 0 || *t > 1) return 0; V2 h = add(p, mul(d, *t)), e = sub(s->wv[1], s->wv[0]); num u = dot(sub(h, s->wv[0]), e); if (u < 0 || u > dot(e, e)) return 0; *n = a > 0 ? mul(k, -1) : k; return 1; }
    num in = 0, out = 1; int f = -1; for (int i = 0; i < s->n; i++) { num a = dot(s->wn[i], sub(s->wv[i], p)), b = dot(s->wn[i], d); if (b == 0) { if (a < 0) return 0; } else { num k = a / b; if (b < 0) { if (k > in) { in = k; f = i; } } else if (k < out) out = k; if (out < in) return 0; } }
    if (f < 0) return 0; *t = in; *n = s->wn[f]; return 1;
}

/* ---------- joints: rows of numbers that must stay at 0 (or above) ---------- */
num j_angle(const Joint *j) { return j->b[1]->a - j->b[0]->a - j->ref; }
num j_slide(const Joint *j) { return dot(b_turn(j->b[0], j->ax), sub(b_world(j->b[1], j->lb), b_world(j->b[0], j->la))); }
static void row(Joint *j, Row *r, int kind, num C, num h, num lo, num hi) {     /* n and a are set */
    num k = 0; for (int i = 0; i < j->nb; i++) k += j->b[i]->im * dot(r->n[i], r->n[i]) + j->b[i]->iI * r->a[i] * r->a[i];
    if (r->kind != kind) r->P = 0; if (!(k > 0)) { r->kind = R_OFF; r->P = 0; return; }
    r->kind = kind; r->C = C; r->gamma = 0; r->lo = lo; r->hi = hi;
    if (kind == R_SOFT) { num m = 1 / k, w = K(6.283185307179586) * j->freq, s = m * w * w, d = 2 * m * j->damp * w, g = h * (d + h * s); r->gamma = g > 0 ? 1 / g : 0; r->b0 = r->b1 = C * h * s * r->gamma; }
    else if (kind == R_SPEED) r->b0 = r->b1 = -C;
    else r->b0 = kind == R_MIN && C > 0 ? C / h : maxn(minn(C * PUSH / h, 8), -8);
    r->em = 1 / (k + r->gamma);
}
static void straight(Row *r, V2 n, V2 ra, V2 rb) { r->n[0] = mul(n, -1); r->n[1] = n; r->a[0] = -cross(ra, n); r->a[1] = cross(rb, n); }
static void turning(Row *r, num k) { r->n[0] = r->n[1] = V(0, 0); r->a[0] = -k; r->a[1] = k; }
static void coupling(const Joint *g, const Joint *j, Row *r, int at, num k) {       /* how fast the angle or the travel of j grows */
    (void)g; Row q; if (j->type == J_REVOLUTE) turning(&q, k); else { Body *a = j->b[0], *b = j->b[1]; V2 ra = sub(b_world(a, j->la), a->c), rb = sub(b_world(b, j->lb), b->c), d = sub(add(b->c, rb), add(a->c, ra)), ax = mul(b_turn(a, j->ax), k); straight(&q, ax, add(ra, d), rb); }
    for (int i = 0; i < 2; i++) { r->n[at+i] = q.n[i]; r->a[at+i] = q.a[i]; }
}
static num coord(const Joint *j) { return j->type == J_REVOLUTE ? j_angle(j) : j_slide(j); }
static void prepare(Joint *j, num h) {
    Row *r = j->r;
    if (j->type == J_GEAR) { coupling(j, j->j1, r, 0, 1); coupling(j, j->j2, r, 2, j->ratio); row(j, r, R_EQ, coord(j->j1) + j->ratio * coord(j->j2) - j->len, h, -INF, INF); return; }
    Body *a = j->b[0], *b = j->b[1]; V2 ra = sub(b_world(a, j->la), a->c), rb = sub(b_world(b, j->lb), b->c), pa = add(a->c, ra), pb = add(b->c, rb), d = sub(pb, pa), X = V(1, 0), Y = V(0, 1);
#define PINNED straight(&r[0], X, ra, rb); row(j, &r[0], R_EQ, d.x, h, -INF, INF); straight(&r[1], Y, ra, rb); row(j, &r[1], R_EQ, d.y, h, -INF, INF);
#define OFF(i) (r[i].kind = R_OFF, r[i].P = 0)
#define ENDS(x, set) if (j->limit) { set(1); row(j, &r[2], R_MIN, (x) - j->lo, h, 0, INF); r += 1; set(-1); row(j, &r[2], R_MIN, j->hi - (x), h, 0, INF); r -= 1; } else { OFF(2); OFF(3); }
#define SPIN(k) turning(&r[2], k)
#define ALONG(k) straight(&r[2], mul(ax, k), add(ra, d), rb)
    switch (j->type) {
    case J_DISTANCE: case J_ROPE: {
        num l = SQ(dot(d, d)); V2 u = l > K(1e-6) ? mul(d, 1 / l) : V(0, 1); if (j->type == J_ROPE) { straight(r, mul(u, -1), ra, rb); row(j, r, R_MIN, j->len - l, h, 0, INF); } else { straight(r, u, ra, rb); row(j, r, j->freq > 0 ? R_SOFT : R_EQ, l - j->len, h, -INF, INF); } break; }
    case J_REVOLUTE: PINNED ENDS(j_angle(j), SPIN) if (j->motor) { turning(&r[4], 1); row(j, &r[4], R_SPEED, j->speed, h, -j->maxm * h, j->maxm * h); } else OFF(4); break;
    case J_WELD: PINNED turning(&r[2], 1); row(j, &r[2], j->freq > 0 ? R_SOFT : R_EQ, j_angle(j), h, -INF, INF); break;
    case J_PRISMATIC: case J_WHEEL: {
        V2 ax = b_turn(a, j->ax), up = V(-ax.y, ax.x); straight(&r[0], up, add(ra, d), rb); row(j, &r[0], R_EQ, dot(up, d), h, -INF, INF);
        if (j->type == J_PRISMATIC) { turning(&r[1], 1); row(j, &r[1], R_EQ, j_angle(j), h, -INF, INF); ENDS(dot(ax, d), ALONG) if (j->motor) { straight(&r[4], ax, add(ra, d), rb); row(j, &r[4], R_SPEED, j->speed, h, -j->maxf * h, j->maxf * h); } else OFF(4); }
        else { if (j->freq > 0) { straight(&r[1], ax, add(ra, d), rb); row(j, &r[1], R_SOFT, dot(ax, d), h, -INF, INF); } else OFF(1); if (j->motor) { turning(&r[4], 1); row(j, &r[4], R_SPEED, j->speed, h, -j->maxm * h, j->maxm * h); } else OFF(4); }
        break; }
    case J_PULLEY: {
        V2 ua = sub(pa, j->ga), ub = sub(pb, j->gb); num la = SQ(dot(ua, ua)), lb = SQ(dot(ub, ub)); ua = la > K(1e-6) ? mul(ua, 1 / la) : V(0, 0); ub = lb > K(1e-6) ? mul(ub, 1 / lb) : V(0, 0);
        r->n[0] = ua; r->n[1] = mul(ub, j->ratio); r->a[0] = cross(ra, ua); r->a[1] = cross(rb, r->n[1]); row(j, r, R_EQ, la + j->ratio * lb - j->len, h, -INF, INF); break; }
    case J_FRICTION: straight(&r[0], X, ra, rb); row(j, &r[0], R_SPEED, 0, h, -j->maxf * h, j->maxf * h); straight(&r[1], Y, ra, rb); row(j, &r[1], R_SPEED, 0, h, -j->maxf * h, j->maxf * h); turning(&r[2], 1); row(j, &r[2], R_SPEED, 0, h, -j->maxm * h, j->maxm * h); break;
    }
}
static inline void give(Joint *j, Row *r, num P) { for (int i = 0; i < j->nb; i++) { Body *b = j->b[i]; b->v = add(b->v, mul(r->n[i], P * b->im)); b->w += r->a[i] * P * b->iI; } }
static inline num rate(Joint *j, Row *r) { num v = 0; for (int i = 0; i < j->nb; i++) v += dot(r->n[i], j->b[i]->v) + r->a[i] * j->b[i]->w; return v; }
static void joint(Joint *j, int second) {
    for (int i = 4; i >= 0; i--) { Row *r = &j->r[i]; if (r->kind == R_OFF) continue; num P = r->P - r->em * (rate(j, r) + (second ? r->b1 : r->b0) + r->gamma * r->P); P = maxn(minn(P, r->hi), r->lo); num d = P - r->P; r->P = P; give(j, r, d); }
}
int w_join(World *w, Joint *j) {                                /* the bodies, anchors and numbers are set; the rest follows from how they stand now */
    if (!room(&w->j, &w->capj, w->nj + 1, sizeof *w->j)) return 0; w->j[w->nj++] = j;
    if (j->type == J_GEAR) j->len = coord(j->j1) + j->ratio * coord(j->j2);
    if (!j->collide && j->nb == 2) for (int i = w->nc - 1; i >= 0; i--) { Contact *c = &w->c[i]; if ((c->a->b == j->b[0] && c->b->b == j->b[1]) || (c->a->b == j->b[1] && c->b->b == j->b[0])) uncontact(w, i); }
    for (int i = 0; i < j->nb; i++) b_wake(j->b[i]); return 1;
}

/* ---------- one step ---------- */
static Body *top(World *w, Body *b) { while (w->b[b->root] != b) { b->root = w->b[b->root]->root; b = w->b[b->root]; } return b; }
static void unite(World *w, Body *a, Body *b) { if (a->type != B_DYNAMIC || b->type != B_DYNAMIC || a->off || b->off) return; a = top(w, a); b = top(w, b); if (a != b) b->root = a->idx; }
static inline void push(Body *a, Body *b, const Point *p, V2 j) { a->v.x -= j.x * a->im; a->v.y -= j.y * a->im; a->w -= a->iI * cross(p->ra, j); b->v.x += j.x * b->im; b->v.y += j.y * b->im; b->w += b->iI * cross(p->rb, j); }
static inline V2 speed(const Body *a, const Body *b, const Point *p) { return V(b->v.x - b->w * p->rb.y - a->v.x + a->w * p->ra.y, b->v.y + b->w * p->rb.x - a->v.y - a->w * p->ra.x); }
/* Contacts work like stiff springs with much damping while they push, which keeps piles calm */
typedef struct { num ih, rate, mass, keep; } Soft;
static void solve(Contact *c, const Soft *z, int second) {
    Body *a = c->a->b, *b = c->b->b; V2 n = c->n, t = V(-n.y, n.x);
    if (c->mu > 0) for (int i = 0; i < c->np; i++) { Point *p = &c->p[i]; num most = c->mu * p->pn, P = p->pt - p->tm * dot(speed(a, b, p), t); P = maxn(minn(P, most), -most); num d = P - p->pt; p->pt = P; push(a, b, p, mul(t, d)); }
    for (int i = 0; i < c->np; i++) {
        Point *p = &c->p[i]; num bias = 0, mass = 1, keep = 0;
        if (p->s > 0) bias = p->s * z->ih; else if (!second) { bias = maxn(minn(p->s + SLOP, 0) * z->rate, -4); mass = z->mass; keep = z->keep; }
        num P = maxn(p->pn - p->nm * mass * (dot(speed(a, b, p), n) + bias) - keep * p->pn, 0), d = P - p->pn; p->pn = P; if (P > p->most) p->most = P; push(a, b, p, mul(n, d));
    }
}
static void sweep(World *w, const Soft *z, int second, int n) {         /* there and back again: pushes travel faster through a pile */
    if (n & 1) { for (int i = w->nc - 1; i >= 0; i--) if (w->c[i].live) solve(&w->c[i], z, second); } else for (int i = 0; i < w->nc; i++) if (w->c[i].live) solve(&w->c[i], z, second);
}
static int awake(const Body *b) { return b->type == B_DYNAMIC && !b->asleep && !b->off; }
static void advance(Body *b, num h) {
    if (b->v.x == 0 && b->v.y == 0 && b->w == 0) return;
    b->c = add(b->c, mul(b->v, h)); if (b->w != 0) { b->a += h * b->w; turn(b); } b->p = sub(b->c, b_turn(b, b->lc));
}
int w_step(World *w, num h) {
    int steps = (w->iter * 4 + 5) / 10; if (steps < 1) steps = 1; num hs = h / (num)steps, ihs = 1 / hs; w->h = hs;
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; int off = b->inactive || (b->o && b->o->dead); if (off != b->off) { b->off = (uint8_t)off; w->dirty |= 3; if (off) lone(w, b, 0); else { unfat(b); b_wake(b); } } }
    if (w->dirty && !lists(w)) return -1;
    for (int i = 0; i < w->nb; i++) {
        Body *b = w->b[i]; b->root = i; b->busy = 0; if (b->type == B_STATIC || b->off || b->asleep) continue; b->v0 = b->v; b->w0 = b->w;
        if (b->type == B_DYNAMIC) { num k = 1 / (1 + h * b->ld); b->v.x = (b->v.x + h * (w->g.x + b->im * b->f.x)) * k; b->v.y = (b->v.y + h * (w->g.y + b->im * b->f.y)) * k; b->w = (b->w + h * b->iI * b->t) / (1 + h * b->ad); }
        num q = dot(b->v, b->v) * h * h; if (!(q < K(1e12))) b->v = V(0, 0); else if (q > MAXMOVE * MAXMOVE) b->v = mul(b->v, MAXMOVE / SQ(q)); if (!(absn(b->w) < K(1e9))) b->w = 0; else if (absn(b->w) * h > MAXTURN) b->w = b->w > 0 ? MAXTURN / h : -MAXTURN / h;
    }
    for (int i = 0; i < w->nmv; i++) {                          /* shapes that left their margin look around */
        Shape *s = w->mv[i]; const Body *b = s->b; if (b->asleep && s->fat.l < INF) continue; Box x = s->box; num go = h * (SQ(dot(b->v, b->v)) + absn(b->w) * b->ext) + NEAR_;
        if (x.l - go < s->fat.l || x.t - go < s->fat.t || x.r + go > s->fat.r || x.b + go > s->fat.b) {
            num dx = b->v.x * h * 4, dy = b->v.y * h * 4; go += FATTER; s->fat = (Box){ x.l - go + minn(dx, 0), x.t - go + minn(dy, 0), x.r + go + maxn(dx, 0), x.b + go + maxn(dy, 0) }; if (!around(w, s)) return -1;
        }
    }
    for (int i = w->nc - 1; i >= 0; i--) {
        Contact *c = &w->c[i]; Body *a = c->a->b, *b = c->b->b; c->live = 0; if (!awake(a) && !awake(b) && !(a->type == B_KINEMATIC && (dot(a->v, a->v) > 0 || a->w != 0)) && !(b->type == B_KINEMATIC && (dot(b->v, b->v) > 0 || b->w != 0)) ) continue;
        if (!hits(&c->a->fat, &c->b->fat)) { uncontact(w, i); continue; }
        int sensor = c->a->f->sensor || c->b->f->sensor; num m = sensor ? 0 : NEAR_, far = 0;
        if (!sensor) { V2 d = sub(a->v, b->v); far = h * (SQ(dot(d, d)) + absn(a->w) * a->ext + absn(b->w) * b->ext); num in = minn(a->type == B_DYNAMIC ? a->in : INF, b->type == B_DYNAMIC ? b->in : INF); if (far > in * K(0.25)) m += far; }       /* fast enough to jump over something: look ahead */
        Box q = c->a->box; q.l -= m; q.t -= m; q.r += m; q.b += m; Point old[2] = { c->p[0], c->p[1] }; int no = c->np, was = c->touch;
        if (hits(&q, &c->b->box)) touch(c, m); else c->np = 0;
        c->live = 1; if (sensor) { c->touch = c->np > 0; c->live = 0; if (c->touch && !was) w->hit(w->ctx, c, 1); continue; }
        c->touch = c->np > 0; if (was && !c->touch) { b_wake(a); b_wake(b); }
        for (int k = 0; k < c->np; k++) { Point *p = &c->p[k]; p->pn = p->pt = 0; for (int o = 0; o < no; o++) if (old[o].id == p->id) { p->pn = old[o].pn; p->pt = old[o].pt; } }
    }
    for (int i = 0; i < w->nc; i++) if (w->c[i].touch && !w->c[i].a->f->sensor && !w->c[i].b->f->sensor) {
        Contact *c = &w->c[i]; Body *a = c->a->b, *b = c->b->b; unite(w, a, b); if (c->live) { if (a->type == B_KINEMATIC && b->asleep) b_wake(b); if (b->type == B_KINEMATIC && a->asleep) b_wake(a); }
    }
    for (int i = 0; i < w->nj; i++) for (int k = 1; k < w->j[i]->nb; k++) { unite(w, w->j[i]->b[0], w->j[i]->b[k]); if (k == 2) unite(w, w->j[i]->b[1], w->j[i]->b[2]); if (k == 3) { unite(w, w->j[i]->b[1], w->j[i]->b[3]); unite(w, w->j[i]->b[2], w->j[i]->b[3]); } }
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; if (awake(b)) top(w, b)->ownmass |= 2; }       /* one awake body wakes its whole group */
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; if (b->type == B_DYNAMIC && b->asleep && !b->off && top(w, b)->ownmass & 2) { b->asleep = 0; b->still = 0; } }
    for (int i = 0; i < w->nb; i++) w->b[i]->ownmass &= 1;
#define LIVE(c) ((c)->np && !(c)->a->f->sensor && !(c)->b->f->sensor && (awake((c)->a->b) || awake((c)->b->b)))
    for (int i = 0; i < w->nj; i++) { Joint *j = w->j[i]; int on = 0; for (int k = 0; k < j->nb; k++) { on |= awake(j->b[k]); if (j->b[k]->off) { on = 0; break; } } if ((j->on = on)) for (int k = 0; k < j->nb; k++) j->b[k]->busy = 1; }
    for (int i = 0; i < w->nc; i++) {
        Contact *c = &w->c[i]; if (!(c->live = LIVE(c))) continue; Body *a = c->a->b, *b = c->b->b; V2 t = V(-c->n.y, c->n.x);
        for (int k = 0; k < c->np; k++) { Point *p = &c->p[k]; p->ra = sub(p->at, a->c); p->rb = sub(p->at, b->c); p->most = 0; num m = a->im + b->im, x = cross(p->ra, c->n), y = cross(p->rb, c->n), q = m + a->iI * x * x + b->iI * y * y; p->nm = q > 0 ? 1 / q : 0; x = cross(p->ra, t); y = cross(p->rb, t); q = m + a->iI * x * x + b->iI * y * y; p->tm = q > 0 ? 1 / q : 0; p->v0 = dot(speed(a, b, p), c->n); }
        a->busy = b->busy = 1;
    }
    Soft z; { num om = K(6.283185307179586) * minn(30, K(0.25) * ihs), q = 2 * 10 + hs * om, k = hs * om * q; z = (Soft){ ihs, om / q, k / (1 + k), 1 / (1 + k) }; }
    for (int i = 0; i < w->nb; i++) {                           /* free bodies are done at once, the others start again from their old speed */
        Body *b = w->b[i]; if (b->type == B_STATIC || b->off || b->asleep) continue; if (!b->busy) { advance(b, h); continue; } if (b->type == B_DYNAMIC) { b->v = b->v0; b->w = b->w0; }
    }
    for (int n = 0; n < steps; n++) {
        for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; if (!b->busy || !awake(b)) continue; num k = 1 / (1 + hs * b->ld); b->v.x = (b->v.x + hs * (w->g.x + b->im * b->f.x)) * k; b->v.y = (b->v.y + hs * (w->g.y + b->im * b->f.y)) * k; b->w = (b->w + hs * b->iI * b->t) / (1 + hs * b->ad); }
        for (int i = 0; i < w->nj; i++) if (w->j[i]->on) { Joint *j = w->j[i]; prepare(j, hs); for (int k = 0; k < 5; k++) if (j->r[k].kind) give(j, &j->r[k], j->r[k].P); }       /* start from the last answer */
        for (int i = 0; i < w->nc; i++) if (w->c[i].live) { Contact *c = &w->c[i]; for (int k = 0; k < c->np; k++) { Point *p = &c->p[k]; push(c->a->b, c->b->b, p, V(c->n.x * p->pn - c->n.y * p->pt, c->n.y * p->pn + c->n.x * p->pt)); } }
        for (int i = 0; i < w->nj; i++) if (w->j[i]->on) joint(w->j[i], 0); sweep(w, &z, 0, n);
        for (int i = 0; i < w->nj; i++) if (w->j[i]->on) for (int k = 0; k < 5; k++) { Row *r = &w->j[i]->r[k]; if (r->kind == R_EQ) r->b1 = 0; else if (r->kind == R_MIN) { num C = r->C + hs * rate(w->j[i], r); r->b1 = C > 0 ? C * ihs : 0; } }
        for (int i = 0; i < w->nc; i++) if (w->c[i].live) { Contact *c = &w->c[i]; for (int k = 0; k < c->np; k++) c->p[k].s += hs * dot(speed(c->a->b, c->b->b, &c->p[k]), c->n); }
        for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; if (b->busy && b->type != B_STATIC && !b->off && !b->asleep) advance(b, hs); }
        for (int i = 0; i < w->nj; i++) if (w->j[i]->on) joint(w->j[i], 1); sweep(w, &z, 1, n);
    }
    for (int i = 0; i < w->nc; i++) {
        Contact *c = &w->c[i]; if (!c->live) continue; Body *a = c->a->b, *b = c->b->b; int real = 0;
        for (int k = 0; k < c->np; k++) { Point *p = &c->p[k]; real |= p->most > 0 || p->s <= 0; if (c->e > 0 && p->v0 < -1 && p->most > 0) { num P = maxn(p->pn - p->nm * (dot(speed(a, b, p), c->n) + c->e * p->v0), 0), d = P - p->pn; p->pn = P; push(a, b, p, mul(c->n, d)); } }
        if (real) w->hit(w->ctx, c, 0);
    }
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; if (b->type == B_KINEMATIC && !b->off) b_shapes(b); if (!awake(b)) continue; b_shapes(b); if (dot(b->v, b->v) > K(1e-4) || absn(b->w) > K(0.035)) b->still = 0; else b->still += h; Body *r = top(w, b); if (b->still < K(0.5)) r->ownmass |= 2; }
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; if (awake(b) && !(top(w, b)->ownmass & 2)) { b->asleep = 1; b->v = V(0, 0); b->w = 0; } }
    for (int i = 0; i < w->nb; i++) w->b[i]->ownmass &= 1;
    return 0;
}
