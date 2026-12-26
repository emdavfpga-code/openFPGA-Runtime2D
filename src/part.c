/* Particles: systems, types, emitters and the simple effects. Behaviour from the GameMaker manual; the 14 shapes and the effects are our own.
 * Particle systems made in the editor (PSYS, PSEM chunks) are not read. */
#include "gfx_int.h"
#define MAXP 20000                              /* particles in the whole game; more are not made */
#define MAXN 4096                               /* systems, and emitters in one system */
#define MAXT 10000                              /* types */
#define RAD ((float)DEG)
enum { S_PIXEL, S_DISK, S_SQUARE, S_LINE, S_STAR, S_CIRCLE, S_RING, S_SPHERE, S_FLARE, S_SPARK, S_EXPLOSION, S_CLOUD, S_SMOKE, S_SNOW, S_N };
typedef struct { float lo, hi, inc, wig; } Rng;
/* polar: particles of this type keep speed and direction in p, q; the others keep the velocity, which needs no sine */
typedef struct {
    uint8_t used, own, shape, anim, stretch, rnd, rel, blend, same, polar, grow, ck, ak; int sprite, sub;
    Rng sx, sy, sp, dir, ang; float xs, ys, gx, gy, al[3]; int l0, l1, stepn, stept, deathn, deatht; uint32_t c[3]; float cr[6];
} Type;
/* c[0]: the top byte says how many colours follow each other */
typedef struct { float x, y, p, q, ang, sx, sy; int age, life; uint32_t seed, c[3]; uint16_t type, em; } Part;
typedef struct { float x0, x1, y0, y1, d0, d1, i0, i1, wait; int type, num; uint8_t used, off, shape, dist, rel, fired, dsec, isec; } Emit;
typedef struct { Part *p; int n, cap; Emit *e; int ne, noff; float x, y, ang, alpha; uint32_t col; int depth, layer; uint8_t managed, persist, still, hidden, newfirst, global, fx; char name[64]; } Sys;
typedef struct { Type *t; int nt; Sys **s; int ns, total; Page *pal; uint8_t *shape[S_N], box[S_N][4]; short fx[12][3][2]; } Parts;

/* ---------- numbers ---------- */
static float num(Vm *vm, Val v) { gm_real r = v_num(vm, v); return r > (gm_real)1e8 ? 1e8f : r < (gm_real)-1e8 ? -1e8f : r == r ? (float)r : 0; }
static int whole(Vm *vm, Val v) { gm_real r = v_num(vm, v); return r > 2000000000 ? 2000000000 : r < -2000000000 ? -2000000000 : r == r ? (int)r : 0; }
#define FA(i) num(vm, a[i])
#define IA(i) whole(vm, a[i])
#define NUM(x) return v_real((gm_real)(x))
static uint32_t rbits(Vm *vm) { vm->rng ^= vm->rng << 13; vm->rng ^= vm->rng >> 7; vm->rng ^= vm->rng << 17; return (uint32_t)(vm->rng >> 32); }
static float rnd(Vm *vm) { return (float)(rbits(vm) >> 8) / 16777216.0f; }                  /* 0 to just under 1 */
static float between(Vm *vm, float a, float b) { return a == b ? a : a + (b - a) * rnd(vm); }
static float wiggle(const Part *p, uint32_t ch) { uint32_t h = (p->seed ^ ch * 0x85EBCA6Bu) + (uint32_t)p->age * 0x9E3779B1u; h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 13; h *= 0x297A2D39u; h ^= h >> 16; return (float)(int32_t)h / 2147483648.0f; }   /* -1 to 1, the same all through one step */
static uint32_t mixc(uint32_t a, uint32_t b, float t) { int k = (int)(t * 256); uint32_t r = 0; for (int s = 0; s < 24; s += 8) { int x = a >> s & 255, y = b >> s & 255; r |= (uint32_t)(x + (y - x) * k / 256) << s; } return r; }
static uint32_t mulc(uint32_t a, uint32_t b) { return b == 0xFFFFFF ? a : (a & 255) * (b & 255) / 255 | ((a >> 8 & 255) * (b >> 8 & 255) / 255) << 8 | ((a >> 16 & 255) * (b >> 16 & 255) / 255) << 16; }
static int byte(float v) { return v > 0 ? v < 255 ? (int)v : 255 : 0; }
static uint32_t hsv(float h, float s, float v) {
    h = byte(h) * (6 / 256.0f); s = byte(s) / 255.0f; v = (float)byte(v); int i = (int)h; float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f)), r = i == 0 || i == 5 ? v : i == 1 ? q : i == 4 ? t : p, g = i == 1 || i == 2 ? v : i == 3 ? q : i == 0 ? t : p, b = i == 3 || i == 4 ? v : i == 5 ? q : i == 2 ? t : p;
    return (uint32_t)(r + 0.5f) | (uint32_t)(g + 0.5f) << 8 | (uint32_t)(b + 0.5f) << 16;
}

/* ---------- the shapes: 64 x 64 pictures of how solid each place is, made when first used ---------- */
static float unit(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static float lattice(int x, int y) { uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u; h = (h ^ h >> 13) * 1274126177u; return (float)((h ^ h >> 16) & 1023) / 1023; }
static float noise(float x, float y) { int i = (int)x, j = (int)y; float u = x - i, v = y - j; u = u * u * (3 - 2 * u); v = v * v * (3 - 2 * v); float a = lattice(i, j), b = lattice(i, j+1); a += (lattice(i+1, j) - a) * u; b += (lattice(i+1, j+1) - b) * u; return a + (b - a) * v; }
static float solidity(int s, float x, float y) {   /* x, y: from the middle, in pixels */
    float r = sqrtf(x*x + y*y), d = r / 32, a = atan2f(y, x), soft = unit(1 - d);
    switch (s) {
    case S_DISK: return unit(31 - r);
    case S_LINE: return fabsf(y) < 4;
    case S_STAR: { float k = fmodf(a + 6.2831853f * 1.05f, 6.2831853f / 5) - 0.62831853f; return unit(31 - r * cosf(k) - 2.6f * fabsf(r * sinf(k))); }     /* five points, one up */
    case S_CIRCLE: return unit(31 - r) * unit(r - 28);
    case S_RING: return unit(31 - r) * (0.05f + 0.95f * powf(unit(r / 31), 5));
    case S_SPHERE: return unit((1 - d) * 1.6f);
    case S_FLARE: return unit(powf(soft, 4) * 2 + soft * soft * 0.35f * (unit(1 - fabsf(x) / 2.5f) + unit(1 - fabsf(y) / 2.5f)));
    case S_SPARK: { float k = fabsf(cosf(a * 4)), m = fabsf(cosf(a * 2)); return unit(powf(soft, 6) * 2 + soft * soft * (powf(k, 24) * 0.5f + powf(m, 60) * 0.8f)); }
    case S_EXPLOSION: { float q = powf(powf(fabsf(x) / 32, 4) + powf(fabsf(y) / 32, 4), 0.25f); return unit((1 - q) * 2.5f) * unit(noise((x + 40) / 5, (y + 40) / 5) * 0.9f + noise((x + 90) / 11, (y + 40) / 11) * 0.5f - 0.2f); }
    case S_CLOUD: { float q = sqrtf(x*x + y*y * 3) / 32; return unit((1 - q) * 1.5f) * unit(noise((x + 60) / 9, (y + 200) / 6) * 0.9f - 0.1f) * 0.6f; }
    case S_SMOKE: return unit(soft * 1.6f) * (0.35f + 0.5f * noise((x + 70) / 13, (y + 70) / 13));
    case S_SNOW: { float k = fmodf(a + 6.2831853f + 0.52359878f, 1.04719755f) - 0.52359878f, X = r * cosf(k), Y = fabsf(r * sinf(k)), v = unit(1.8f - Y) * unit(31 - X); for (int i = 12; i <= 24; i += 6) { float t = (X - i) * 0.5f + Y * 0.866f, n = fabsf((X - i) * 0.866f - Y * 0.5f); if (t > 0 && t < 13 - i * 0.35f) v = fmaxf(v, unit(1.6f - n)); } return v; }
    }
    return 1;
}
static int shape(Parts *P, int s) {
    if (P->shape[s]) return 1; uint8_t *b = malloc(64 * 64); if (!b) return 0; int l = 64, t = 64, r = 0, d = 0;
    if (!P->pal) { P->pal = calloc(1, sizeof(Page)); if (!P->pal) { free(b); return 0; } P->pal->im.npal = 32; for (uint32_t i = 0; i < 32; i++) { P->pal->im.pal[i] = i * 255 / 31 << 24 | 0xFFFFFF; P->pal->tab[i] = i ? i * 255 / 31 << 16 | 0xFFFF : 0; } }
    for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) { int v = (int)(unit(solidity(s, x - 31.5f, y - 31.5f)) * 31 + 0.5f); b[y*64+x] = (uint8_t)v; if (v) { if (x < l) l = x; if (x >= r) r = x + 1; if (y < t) t = y; if (y >= d) d = y + 1; } }
    P->box[s][0] = (uint8_t)l; P->box[s][1] = (uint8_t)t; P->box[s][2] = (uint8_t)(r - l); P->box[s][3] = (uint8_t)(d - t); P->shape[s] = b; return 1;
}

/* ---------- finding and making things ---------- */
static Sys *newsys(Parts *P, int *id) {
    int i = 0; while (i < P->ns && P->s[i]) i++; if (i >= MAXN) return 0;
    if (i == P->ns) { Sys **s = realloc(P->s, (size_t)(i + 1) * sizeof *s); if (!s) return 0; P->s = s; s[i] = 0; P->ns++; }
    Sys *s = calloc(1, sizeof *s); if (!s) return 0; P->s[i] = s; s->managed = s->persist = 1; s->alpha = 1; s->col = 0xFFFFFF; *id = i; return s;
}
static Parts *parts(Vm *vm) {                   /* systems 0 and 1 belong to effect_create_below and effect_create_above */
    Parts *P = vm->part; if (P) return P; P = calloc(1, sizeof *P); if (!P) vm_err(vm, "out of memory"); int i, old = vm->g->major < 2;
    for (int k = 0; k < 2; k++) { Sys *s = newsys(P, &i); if (!s) vm_err(vm, "out of memory"); s->depth = k ? old ? -100000 : -15000 : old ? 100000 : 50; }
    memset(P->fx, -1, sizeof P->fx); return vm->part = P;
}
static Sys *sys(Vm *vm, Val v) { Parts *P = parts(vm); int i = whole(vm, v); return i >= 0 && i < P->ns ? P->s[i] : 0; }
static Emit *emit(Vm *vm, Val v, Val w) { Sys *s = sys(vm, v); int i = whole(vm, w); return s && i >= 0 && i < s->ne && s->e[i].used ? &s->e[i] : 0; }
static Type *type(Vm *vm, Val v) { Parts *P = parts(vm); int i = whole(vm, v); return i >= 0 && i < P->nt && P->t[i].used && !P->t[i].own ? &P->t[i] : 0; }
static void plain(Type *t) { memset(t, 0, sizeof *t); t->used = t->same = t->ck = t->ak = 1; t->sprite = -1; t->sx.lo = t->sx.hi = t->sy.lo = t->sy.hi = t->xs = t->ys = t->al[0] = 1; t->sp.lo = t->sp.hi = 1; t->l0 = t->l1 = 100; t->c[0] = 0xFFFFFF; t->stept = t->deatht = -1; }
static int newtype(Parts *P) {
    int i = 0; while (i < P->nt && P->t[i].used) i++; if (i >= MAXT) return -1;
    if (i == P->nt) { Type *t = realloc(P->t, (size_t)(i + 16) * sizeof *t); if (!t) return -1; memset(t + i, 0, 16 * sizeof *t); P->t = t; P->nt = i + 16; }
    plain(&P->t[i]); return i;
}
static void empty(Parts *P, Sys *s) { P->total -= s->n; free(s->p); s->p = 0; s->n = s->cap = 0; }
static void noemit(Sys *s) { free(s->e); s->e = 0; s->ne = s->noff = 0; }
static void remove_sys(Parts *P, int i) { Sys *s = P->s[i]; empty(P, s); if (i < 2) return; noemit(s); free(s); P->s[i] = 0; }
/* after a change of speed, direction or orientation: do its particles now need another way of keeping their movement? */
static void retype(Parts *P, Type *t) {
    int was = t->polar, id = (int)(t - P->t); t->polar = t->sp.inc || t->sp.wig || t->dir.inc || t->dir.wig || t->rel; t->grow = t->sx.inc || t->sy.inc; if (was == t->polar) return;
    for (int i = 0; i < P->ns; i++) if (P->s[i]) for (Part *p = P->s[i]->p, *e = p + P->s[i]->n; p < e; p++) if (p->type == id) { float a = p->p, b = p->q; if (was) { p->p = a * cosf(b * RAD); p->q = -a * sinf(b * RAD); } else { p->p = sqrtf(a*a + b*b); p->q = a || b ? atan2f(-b, a) / RAD : 0; } }
}

/* ---------- making particles ---------- */
static int howmany(Vm *vm, int n) { return n >= 0 ? n : rnd(vm) * -(float)n < 1; }          /* -5: one time in five */
static Part *spawn(Vm *vm, Sys *s, int id, float x, float y, int em, int64_t col) {
    Parts *P = vm->part; if (id < 0 || id >= P->nt || !P->t[id].used || P->total >= MAXP) return 0;
    if (s->n == s->cap) { int k = s->cap ? s->cap * 2 : 16; if (k > MAXP) k = MAXP; Part *q = realloc(s->p, (size_t)k * sizeof *q); if (!q) return 0; s->p = q; s->cap = k; }
    Type *t = &P->t[id]; Part *p = &s->p[s->n++]; P->total++; p->x = x; p->y = y; p->type = (uint16_t)id; p->em = (uint16_t)em; p->age = 0; p->seed = rbits(vm);
    p->life = t->l0 >= t->l1 ? t->l0 : t->l0 + (int)(rnd(vm) * ((float)t->l1 - (float)t->l0 + 1)); if (p->life < 1) p->life = 1;
    float sp = between(vm, t->sp.lo, t->sp.hi), d = between(vm, t->dir.lo, t->dir.hi); if (sp < 0) sp = 0;
    if (t->polar) { p->p = sp; p->q = d; } else if (sp > 0) { p->p = sp * cosf(d * RAD); p->q = -sp * sinf(d * RAD); } else p->p = p->q = 0;
    p->ang = between(vm, t->ang.lo, t->ang.hi); p->sx = between(vm, t->sx.lo, t->sx.hi); p->sy = t->same ? p->sx : between(vm, t->sy.lo, t->sy.hi);
    if (col >= 0) { p->c[0] = ((uint32_t)col & 0xFFFFFF) | 1u << 24; return p; }
    if (t->ck <= 3) { p->c[0] = t->c[0] | (uint32_t)t->ck << 24; p->c[1] = t->c[1]; p->c[2] = t->c[2]; return p; }
    if (t->ck == 4) { p->c[0] = mixc(t->c[0], t->c[1], rnd(vm)) | 1u << 24; return p; }
    float f[3]; for (int i = 0; i < 3; i++) f[i] = between(vm, t->cr[2*i], t->cr[2*i+1]);
    p->c[0] = (t->ck == 5 ? (uint32_t)(byte(f[0]) | byte(f[1]) << 8 | byte(f[2]) << 16) : hsv(f[0], f[1], f[2])) | 1u << 24; return p;
}
/* the place, size and turn of the whole system; particles in "global space" take it over once, when they are made */
static void moved(Sys *s, float *x, float *y) { if (s->ang) { float c = cosf(s->ang * RAD), n = sinf(s->ang * RAD), X = *x; *x = c * X + n * *y; *y = c * *y - n * X; } *x += s->x; *y += s->y; }
static void place(Vm *vm, Sys *s, int id, float x, float y, int em, int64_t col) {
    if (s->global) moved(s, &x, &y); Part *p = spawn(vm, s, id, x, y, em, col); if (!p || !s->global || !s->ang) return;
    Type *t = &((Parts *)vm->part)->t[id]; if (t->polar) p->q += s->ang; else { float c = cosf(s->ang * RAD), n = sinf(s->ang * RAD), X = p->p; p->p = c * X + n * p->q; p->q = c * p->q - n * X; } if (!t->rel) p->ang += s->ang;
}
static int fit(Parts *P, int n) { return n > MAXP - P->total ? MAXP - P->total : n; }
static float spread(Vm *vm, int dist) {         /* -1 to 1 */
    if (!dist) return rnd(vm) * 2 - 1; float g = (rnd(vm) + rnd(vm) + rnd(vm)) * (2 / 3.0f) - 1; return dist == 1 ? g : g < 0 ? -1 - g : 1 - g;
}
static void burst(Vm *vm, Sys *s, int ei, int id, float want) {
    Parts *P = vm->part; Emit *e = &s->e[ei]; if (e->off || id < 0 || id >= P->nt || !P->t[id].used) return;
    float mx = (e->x0 + e->x1) / 2, my = (e->y0 + e->y1) / 2, hx = (e->x1 - e->x0) / 2, hy = (e->y1 - e->y0) / 2; int n;
    if (e->rel && want > 0) {                   /* percent of the area to cover */
        Type *t = &P->t[id]; float w = t->shape || t->sprite >= 0 ? 64 : 1, h = w; if (t->sprite >= 0 && t->sprite < vm->g->nspr) { w = (float)vm->g->spr[t->sprite].w; h = (float)vm->g->spr[t->sprite].h; }
        w = fmaxf(0.01f, fabsf(w * t->xs * (t->sx.lo + t->sx.hi) / 2)); h = fmaxf(0.01f, fabsf(h * t->ys * (t->sy.lo + t->sy.hi) / 2)); float A = fabsf(4 * hx * hy) * (e->shape == 1 ? 0.7854f : e->shape == 2 ? 0.5f : 1) / (w * h); if (e->shape == 3) A = 2 * sqrtf(hx*hx + hy*hy) / w;
        A *= want / 100; n = A < MAXP ? (int)A : MAXP; if (n < MAXP && rnd(vm) < A - n) n++;
    } else n = howmany(vm, (int)want);
    for (n = fit(P, n); n > 0; n--) {
        float u = 0, v = 0;
        if (e->shape == 1) { float r = e->dist ? fabsf(spread(vm, e->dist)) : sqrtf(rnd(vm)), k = rnd(vm) * 6.2831853f; u = r * cosf(k); v = r * sinf(k); }
        else if (e->shape == 3) u = v = spread(vm, e->dist);
        else if (hx || hy) { u = spread(vm, e->dist); v = spread(vm, e->dist); if (e->shape == 2) { float k = (u + v) / 2; v = (u - v) / 2; u = k; } }
        place(vm, s, id, mx + hx * u, my + hy * v, ei + 1, -1);
    }
}

/* ---------- one step ---------- */
static float timer(Vm *vm, float a, float b, int sec) { float t = between(vm, a, b); if (sec) { float f = num(vm, vm->gv[G_room_speed]); t *= f < 1 ? 60 : f; } return t; }
static void sys_step(Vm *vm, Sys *s) {
    Parts *P = vm->part; int n = s->n, k = 0, dead;
    for (int i = 0; i < n; i++) {
        Part *p = &s->p[i]; if (s->noff && p->em && p->em <= s->ne && s->e[p->em-1].used && s->e[p->em-1].off) { if (k != i) s->p[k] = *p; k++; continue; }
        Type *t = &P->t[p->type]; dead = ++p->age >= p->life;
        if (dead ? t->deathn : t->stepn) { float x = p->x, y = p->y; int id = dead ? t->deatht : t->stept, m = fit(P, howmany(vm, dead ? t->deathn : t->stepn)); while (m-- > 0 && spawn(vm, s, id, x, y, p->em, -1)) p = &s->p[i]; }      /* the new ones go to the end and first move in the next step */
        if (dead) continue;
        if (!t->polar) { p->p += t->gx; p->q += t->gy; p->x += p->p; p->y += p->q; }
        else {
            float sp = p->p + t->sp.inc, d = p->q + t->dir.inc; if (sp < 0) sp = 0; if (d > 360 || d < -360) d = fmodf(d, 360);
            if (t->gx || t->gy) { float x = t->gx, y = t->gy; if (sp > 0) { x += sp * cosf(d * RAD); y -= sp * sinf(d * RAD); } sp = sqrtf(x*x + y*y); d = x || y ? atan2f(-y, x) / RAD : 0; }
            p->p = sp; p->q = d; if (t->sp.wig) sp += t->sp.wig * wiggle(p, 1); if (t->dir.wig) d += t->dir.wig * wiggle(p, 2);
            if (sp) { p->x += sp * cosf(d * RAD); p->y -= sp * sinf(d * RAD); }
        }
        if (t->ang.inc) { p->ang += t->ang.inc; if (p->ang > 360 || p->ang < -360) p->ang = fmodf(p->ang, 360); }
        if (t->grow) { p->sx += t->sx.inc; p->sy += t->sy.inc; if (p->sx < 0) p->sx = 0; if (p->sy < 0) p->sy = 0; }
        if (k != i) s->p[k] = *p; k++;
    }
    if (k < n) { memmove(s->p + k, s->p + n, (size_t)(s->n - n) * sizeof(Part)); s->n -= n - k; P->total -= n - k; if (!s->n && s->cap > 64) empty(P, s); }
    for (int i = 0; i < s->ne; i++) {
        Emit *e = &s->e[i]; if (!e->used || e->off || !e->num) continue; if ((e->wait -= 1) > 0) continue;
        burst(vm, s, i, e->type, (float)e->num); e->fired = 1; e->wait = timer(vm, e->i0, e->i1, e->isec);
    }
}
void part_frame(Vm *vm) {
    Parts *P = vm->part; if (!P) return;
    for (int i = 0; i < P->ns; i++) { Sys *s = P->s[i]; if (!s) continue; if (!s->still) sys_step(vm, s); if (s->fx && !s->n) remove_sys(P, i); }
}

/* ---------- drawing ---------- */
static void sys_draw(Vm *vm, Sys *s, float ox, float oy) {
    Gfx *G = GX; Parts *P = vm->part; if (!G->tgt || !s->n) return; Gm *g = vm->g; int mode = G->mode; Xf *f = &G->xf; float turn = s->global ? 0 : s->ang, C = 1, N = 0, fps = num(vm, vm->gv[G_room_speed]); if (fps < 1) fps = 60;
    if (turn) { C = cosf(turn * RAD); N = sinf(turn * RAD); } if (!s->global) { ox += s->x; oy += s->y; }
    for (int i = 0; i < s->n; i++) {
        Part *p = &s->p[s->newfirst ? s->n - 1 - i : i]; Type *t = &P->t[p->type]; if (s->noff && p->em && p->em <= s->ne && s->e[p->em-1].used && s->e[p->em-1].off) continue;
        float at = (float)p->age / (float)p->life, al = t->al[0], xs = p->sx, ys = p->sy, x = p->x, y = p->y, rot = p->ang; if (at > 1) at = 1;
        if (t->ak == 2) al += (t->al[1] - al) * at; else if (t->ak == 3) al = at < 0.5f ? al + (t->al[1] - al) * at * 2 : t->al[1] + (t->al[2] - t->al[1]) * (at * 2 - 1); al *= s->alpha; if (!(al > 0.002f)) continue;
        if (t->sx.wig) xs += t->sx.wig * wiggle(p, 3); if (t->sy.wig) ys += t->sy.wig * wiggle(p, t->same ? 3 : 4); xs *= t->xs; ys *= t->ys;
        if (!(fabsf(xs) > 0.001f) || !(fabsf(ys) > 0.001f) || !(fabsf(xs) < 1e4f) || !(fabsf(ys) < 1e4f)) continue;
        if (turn) { float X = x; x = C * X + N * y; y = C * y - N * X; } x += ox; y += oy; float X = x * f->sx + f->dx, Y = y * f->sy + f->dy; if (!(X > -1e5f && X < 1e5f && Y > -1e5f && Y < 1e5f)) continue;
        uint32_t ck = p->c[0] >> 24, col = p->c[0] & 0xFFFFFF; if (ck == 2) col = mixc(col, p->c[1], at); else if (ck == 3) col = at < 0.5f ? mixc(col, p->c[1], at * 2) : mixc(p->c[1], p->c[2], at * 2 - 1); col = mulc(col, s->col);
        if (t->ang.wig) rot += t->ang.wig * wiggle(p, 5); if (t->rel) rot += p->q; rot += turn; G->mode = t->blend ? MODE_ADD : mode;
        if (t->sprite >= 0) {
            if (t->sprite >= g->nspr || !g->spr[t->sprite].nframes) continue; Sprite *S = &g->spr[t->sprite]; float fr = (float)(t->rnd ? (int)((p->seed >> 8) % (uint32_t)S->nframes) : t->sub);
            if (t->anim) { fr += t->stretch ? at * (float)S->nframes : (float)p->age * (g->major >= 2 ? S->speed_unit ? S->speed : S->speed / fps : 1); fr = fmodf(fr, (float)S->nframes); if (fr < 0) fr += (float)S->nframes; }
            vm->ndraw++; gx_sprite(G, t->sprite, fr, x, y, xs, ys, rot, col, al); continue;
        }
        float r = (t->shape ? 46 : 1) * fmaxf(fabsf(xs), fabsf(ys)) + 1, rx = r * fabsf(f->sx), ry = r * fabsf(f->sy); if (X + rx < 0 || X - rx > G->tgt->w || Y + ry < 0 || Y - ry > G->tgt->h) continue; vm->ndraw++;
        if (!t->shape && !rot) { x += 0.5f; y += 0.5f; xs /= 2; ys /= 2; gx_rect(G, x - xs, y - ys, x + xs, y + ys, G->fog ? G->fogcol : col, al); continue; }
        int k = t->shape ? t->shape : S_SQUARE; if (!shape(P, k)) continue; uint8_t *b = P->box[k]; if (!t->shape) { x += 0.5f; y += 0.5f; xs /= 64; ys /= 64; if (!(fabsf(xs) > 1e-4f) || !(fabsf(ys) > 1e-4f)) continue; }
        float cs = 1, sn = 0; if (rot) { cs = cosf(rot * RAD); sn = sinf(rot * RAD); } float px = (b[0] - 32) * xs, py = (b[1] - 32) * ys; Src src = { 64, 64, P->shape[k], P->pal->tab, 0, 0, 0, 0, P->pal->im.pal, P->pal->im.npal, 0, 0, 0, 0 };
        gx_quad(G, &src, b[0], b[1], b[2], b[3], cs * xs * f->sx, sn * ys * f->sx, -sn * xs * f->sy, cs * ys * f->sy, (x + cs * px + sn * py) * f->sx + f->dx, (y - sn * px + cs * py) * f->sy + f->dy, col, al);
    }
    G->mode = mode;
}
static Layer *lay(Gfx *G, int id) { for (int i = 0; i < G->nlayer; i++) if (G->layer[i].id == id && !G->layer[i].dead) return &G->layer[i]; return 0; }
int part_count(Vm *vm) { Parts *P = vm->part; return P ? P->ns : 0; }
int part_shown(Vm *vm, int i, float *depth) { Parts *P = vm->part; if (!P || i >= P->ns || !P->s[i]) return 0; Sys *s = P->s[i]; if (!s->n || s->hidden) return 0; Layer *l = s->managed ? 0 : lay(GX, s->layer); if (!s->managed && (!l || !l->visible)) return 0; *depth = (float)(l ? l->depth : s->depth); return 1; }
void part_draw(Vm *vm, int i) { float d; if (!part_shown(vm, i, &d)) return; Sys *s = ((Parts *)vm->part)->s[i]; Layer *l = s->managed ? 0 : lay(GX, s->layer); sys_draw(vm, s, l ? l->x : 0, l ? l->y : 0); }
void part_room(Vm *vm, int start) {             /* 0: the old room's layers are still there; 1: the new room's layers are */
    Parts *P = vm->part; Gfx *G = GX; if (!P) return;
    for (int i = 0; i < P->ns; i++) {
        Sys *s = P->s[i]; if (!s || s->managed) continue; Layer *l;
        if (!start) { if (!s->persist) { remove_sys(P, i); continue; } l = lay(G, s->layer); if (l) { memcpy(s->name, l->name, sizeof s->name); s->depth = l->depth; } else s->name[0] = 0; continue; }
        if (!s->name[0]) { s->layer = -1; continue; } l = 0; for (int k = 0; k < G->nlayer && !l; k++) if (!G->layer[k].dead && !strcmp(G->layer[k].name, s->name)) l = &G->layer[k];
        if (!l) l = layer_new(G, s->name, LY_ASSET, s->depth); s->layer = l->id;
    }
}

/* ---------- systems ---------- */
#define SYS Sys *s = c ? sys(vm, a[0]) : 0
FN(s_create) { UNUSED; int i; Sys *s = newsys(parts(vm), &i); NUM(s ? i : -1); }
FN(s_createl) { NEED(1); int i; Sys *s = newsys(parts(vm), &i); if (!s) NUM(-1); s->managed = 0; s->layer = layer_lookup(vm, a[0]); s->persist = c > 1 && v_true(a[1]); NUM(i); }
FN(s_exists) { NEED(1); SYS; return v_bool(s != 0); }
FN(s_destroy) { NEED(1); SYS; if (s) remove_sys(parts(vm), IA(0)); return V_U; }
FN(s_clear) { NEED(1); SYS; if (!s) return V_U; int i = IA(0), old = vm->g->major < 2; empty(parts(vm), s); noemit(s); s->x = s->y = s->ang = 0; s->alpha = 1; s->col = 0xFFFFFF; s->still = s->hidden = s->newfirst = s->global = 0; if (s->managed) s->depth = i > 1 ? 0 : i ? old ? -100000 : -15000 : old ? 100000 : 50; return V_U; }
FN(s_empty) { NEED(1); SYS; if (s) empty(parts(vm), s); return V_U; } FN(s_count) { NEED(1); SYS; NUM(s ? s->n : 0); }
FN(s_depth) { NEED(2); SYS; if (s) { s->depth = IA(1); s->managed = 1; } return V_U; }
FN(s_layer) { NEED(2); SYS; if (s) { s->layer = layer_lookup(vm, a[1]); s->managed = 0; } return V_U; } FN(s_getlayer) { NEED(1); SYS; NUM(s && !s->managed ? s->layer : 0); }
FN(s_pos) { NEED(3); SYS; if (s) { s->x = FA(1); s->y = FA(2); } return V_U; } FN(s_angle) { NEED(2); SYS; if (s) s->ang = FA(1); return V_U; }
FN(s_col) { NEED(3); SYS; if (s) { s->col = (uint32_t)IA(1) & 0xFFFFFF; s->alpha = fmaxf(0, fminf(1, FA(2))); } return V_U; }
#define FLAG(n, f, x) FN(n) { NEED(2); SYS; if (s) s->f = x v_true(a[1]) != 0; return V_U; }
FLAG(s_auto, still, !) FLAG(s_autodraw, hidden, !) FLAG(s_order, newfirst, !) FLAG(s_global, global, !!)
FN(s_update) { NEED(1); SYS; if (s) sys_step(vm, s); return V_U; }
FN(s_draw) { NEED(1); SYS; Layer *l = s && !s->managed ? lay(GX, s->layer) : 0; if (s) sys_draw(vm, s, l ? l->x : 0, l ? l->y : 0); return V_U; }
static void many(Vm *vm, Sys *s, float x, float y, int id, int64_t col, int n) { if (!s || id < 0) return; Parts *P = vm->part; if (id >= P->nt || !P->t[id].used || P->t[id].own) return; for (n = fit(P, howmany(vm, n)); n > 0; n--) place(vm, s, id, x, y, 0, col); }
FN(s_make) { NEED(5); SYS; many(vm, s, FA(1), FA(2), IA(3), -1, IA(4)); return V_U; }
FN(s_makecol) { NEED(6); SYS; many(vm, s, FA(1), FA(2), IA(3), IA(4) & 0xFFFFFF, IA(5)); return V_U; }
FN(none) { UNUSED; return V_U; }

/* ---------- types ---------- */
FN(t_create) { UNUSED; NUM(newtype(parts(vm))); } FN(t_exists) { NEED(1); return v_bool(type(vm, a[0]) != 0); }
#define TY(n) NEED(n); Type *t = type(vm, a[0]); if (!t) return V_U
static void drop(Parts *P, int id) { for (int i = 0; i < P->ns; i++) { Sys *s = P->s[i]; if (!s) continue; int k = 0; for (int j = 0; j < s->n; j++) if (s->p[j].type != id) { if (k != j) s->p[k] = s->p[j]; k++; } P->total -= s->n - k; s->n = k; } }
FN(t_destroy) { TY(1); Parts *P = vm->part; t->used = 0; drop(P, (int)(t - P->t)); return V_U; }        /* its particles go too */
FN(t_clear) { TY(1); Type d; plain(&d); d.polar = t->polar; *t = d; retype(vm->part, t); return V_U; }
FN(t_shape) { TY(2); int k = IA(1); t->shape = (uint8_t)(k > 0 && k < S_N ? k : 0); t->sprite = -1; return V_U; }
FN(t_sprite) { TY(5); t->sprite = IA(1); t->anim = v_true(a[2]) != 0; t->stretch = v_true(a[3]) != 0; t->rnd = v_true(a[4]) != 0; return V_U; }
FN(t_sub) { TY(2); int k = IA(1); t->sub = k > -100000 && k < 100000 ? k : 0; return V_U; }
static Rng four(Vm *vm, Val *a) { return (Rng){ FA(1), FA(2), FA(3), FA(4) }; }
FN(t_size) { TY(5); t->sx = t->sy = four(vm, a); t->same = 1; retype(vm->part, t); return V_U; }
FN(t_sizex) { TY(5); t->sx = four(vm, a); t->same = 0; retype(vm->part, t); return V_U; } FN(t_sizey) { TY(5); t->sy = four(vm, a); t->same = 0; retype(vm->part, t); return V_U; }
FN(t_scale) { TY(3); t->xs = FA(1); t->ys = FA(2); return V_U; } FN(t_life) { TY(3); t->l0 = IA(1); t->l1 = IA(2); if (t->l0 > t->l1) { int k = t->l0; t->l0 = t->l1; t->l1 = k; } if (t->l0 < 1) t->l0 = 1; if (t->l1 < 1) t->l1 = 1; return V_U; }
FN(t_step) { TY(3); t->stepn = IA(1); t->stept = IA(2); return V_U; } FN(t_death) { TY(3); t->deathn = IA(1); t->deatht = IA(2); return V_U; }
FN(t_speed) { TY(5); t->sp = four(vm, a); retype(vm->part, t); return V_U; } FN(t_dir) { TY(5); t->dir = four(vm, a); retype(vm->part, t); return V_U; }
FN(t_grav) { TY(3); float g = FA(1), d = FA(2); t->gx = g * (float)vm_cosd((gm_real)d); t->gy = -g * (float)vm_sind((gm_real)d); return V_U; }
FN(t_ori) { TY(5); t->ang = four(vm, a); t->rel = c > 5 && v_true(a[5]); retype(vm->part, t); return V_U; }
static Val cols(Vm *vm, int c, Val *a, int n, int kind) { TY(n + 1); t->ck = (uint8_t)kind; for (int i = 0; i < n; i++) t->c[i] = (uint32_t)IA(i + 1) & 0xFFFFFF; return V_U; }
FN(t_c1) { return cols(vm, c, a, 1, 1); } FN(t_c2) { return cols(vm, c, a, 2, 2); } FN(t_c3) { return cols(vm, c, a, 3, 3); } FN(t_cmix) { return cols(vm, c, a, 2, 4); }
static Val six(Vm *vm, int c, Val *a, int kind) { TY(7); t->ck = (uint8_t)kind; for (int i = 0; i < 6; i++) t->cr[i] = FA(i + 1); return V_U; }
FN(t_rgb) { return six(vm, c, a, 5); } FN(t_hsv) { return six(vm, c, a, 6); }
static Val alph(Vm *vm, int c, Val *a, int n) { TY(n + 1); t->ak = (uint8_t)n; for (int i = 0; i < n; i++) t->al[i] = fmaxf(0, fminf(1, FA(i + 1))); return V_U; }
FN(t_a1) { return alph(vm, c, a, 1); } FN(t_a2) { return alph(vm, c, a, 2); } FN(t_a3) { return alph(vm, c, a, 3); }
FN(t_blend) { TY(2); t->blend = v_true(a[1]) != 0; return V_U; }

/* ---------- emitters ---------- */
#define EM(n) NEED(n); Emit *e = emit(vm, a[0], a[1]); if (!e) return V_U
static void fresh(Emit *e) { *e = (Emit){ .used = 1, .type = -1 }; }
static void offs(Sys *s) { s->noff = 0; for (int i = 0; i < s->ne; i++) s->noff += s->e[i].used && s->e[i].off; }
FN(e_create) {                                  /* the lowest free number of this system, as the manual says */
    NEED(1); SYS; if (!s) NUM(-1); int i = 0; while (i < s->ne && s->e[i].used) i++; if (i >= MAXN) NUM(-1);
    if (i == s->ne) { Emit *e = realloc(s->e, (size_t)(i + 1) * sizeof *e); if (!e) NUM(-1); s->e = e; s->ne++; } fresh(&s->e[i]); for (int k = 0; k < s->n; k++) if (s->p[k].em == i + 1) s->p[k].em = 0; NUM(i);
}
FN(e_exists) { NEED(2); return v_bool(emit(vm, a[0], a[1]) != 0); }
FN(e_destroy) { if (c < 2) return V_U; EM(2); e->used = 0; offs(sys(vm, a[0])); return V_U; } FN(e_all) { NEED(1); SYS; if (s) { noemit(s); for (int k = 0; k < s->n; k++) s->p[k].em = 0; } return V_U; }
FN(e_clear) { EM(2); fresh(e); offs(sys(vm, a[0])); return V_U; }
FN(e_region) { EM(8); e->x0 = FA(2); e->x1 = FA(3); e->y0 = FA(4); e->y1 = FA(5); int k = IA(6), d = IA(7); e->shape = (uint8_t)(k > 0 && k < 4 ? k : 0); e->dist = (uint8_t)(d > 0 && d < 3 ? d : 0); return V_U; }
FN(e_burst) { EM(4); Sys *s = sys(vm, a[0]); int id = IA(2); if (type(vm, a[2])) burst(vm, s, (int)(e - s->e), id, FA(3)); return V_U; }
static void delay(Vm *vm, Emit *e) { e->wait = timer(vm, e->d0, e->d1, e->dsec); if (e->wait > 0) e->wait += 1; }
FN(e_stream) { EM(4); int n = IA(3), was = e->num; e->type = type(vm, a[2]) ? IA(2) : -1; e->num = n; if (!n) e->fired = 0; else if (!was) delay(vm, e); return V_U; }
FN(e_enable) { EM(3); e->off = !v_true(a[2]); offs(sys(vm, a[0])); return V_U; } FN(e_rel) { EM(3); e->rel = v_true(a[2]) != 0; return V_U; }
FN(e_delay) { EM(5); e->d0 = FA(2); e->d1 = FA(3); e->dsec = IA(4) == 0; if (e->num && !e->fired) delay(vm, e); return V_U; } FN(e_interval) { EM(5); e->i0 = FA(2); e->i1 = FA(3); e->isec = IA(4) == 0; return V_U; }

/* ---------- simple effects: looks are our own guess ---------- */
static const struct { uint8_t shape, n[3], l0, l1, add, turn; float s0, s1, si, v0, v1, vi, d0, d1, grav, a0, a1, a2, ys, area; } FX[12][2] = {      /* sizes and speeds of the medium effect; explosion, ring, ellipse, ... in the order of the ef_ constants */
    { { S_EXPLOSION, {8,12,16}, 12, 24, 0, 1, .2f, .4f, .02f, 1, 3, -.08f, 0, 360, 0, .8f, .5f, 0, 1, 3 }, { S_SPHERE, {1,1,1}, 12, 12, 0, 0, .3f, .3f, .1f, 0, 0, 0, 0, 0, 0, .6f, .3f, 0, 1, 0 } },
    { { S_CIRCLE, {1,1,1}, 20, 20, 0, 0, 0, 0, .06f, 0, 0, 0, 0, 0, 0, 1, .5f, 0, 1, 0 } }, { { S_CIRCLE, {1,1,1}, 20, 20, 0, 0, 0, 0, .06f, 0, 0, 0, 0, 0, 0, 1, .5f, 0, .5f, 0 } },
    { { S_FLARE, {40,75,120}, 25, 45, 0, 0, .12f, .2f, 0, .5f, 5, -.04f, 0, 360, .06f, 1, .8f, 0, 1, 0 } },
    { { S_SMOKE, {5,8,12}, 25, 40, 0, 1, .3f, .5f, .005f, .2f, .6f, 0, 0, 360, 0, .4f, .25f, 0, 1, 10 } }, { { S_SMOKE, {5,8,12}, 25, 40, 0, 1, .3f, .5f, .005f, 2, 4, 0, 80, 100, 0, .4f, .25f, 0, 1, 8 } },
    { { S_STAR, {1,1,1}, 20, 20, 0, 0, .1f, .1f, .04f, 0, 0, 0, 0, 0, 0, 1, .7f, 0, 1, 0 } }, { { S_SPARK, {1,1,1}, 20, 20, 0, 1, .2f, .2f, .05f, 0, 0, 0, 0, 0, 0, 1, .7f, 0, 1, 0 } }, { { S_FLARE, {1,1,1}, 20, 20, 0, 1, .3f, .3f, .08f, 0, 0, 0, 0, 0, 0, 1, .8f, 0, 1, 0 } },
    { { S_CLOUD, {2,4,7}, 80, 120, 0, 0, .8f, 1.6f, 0, 0, .2f, 0, 0, 360, 0, 0, .6f, 0, 1, 40 } },
    { { S_LINE, {2,5,9}, 1, 1, 0, 0, .25f, .4f, 0, 9, 13, 0, 260, 260, 0, .5f, .5f, .5f, .4f, 0 } }, { { S_SNOW, {1,3,7}, 1, 1, 0, 1, .1f, .25f, 0, 1.5f, 3, 0, 240, 300, 0, .8f, .8f, .8f, 1, 0 } } };
static void effect(Vm *vm, int si, int kind, float x, float y, int size, uint32_t col) {
    Parts *P = parts(vm); if (kind < 0 || kind > 11 || si < 0) return; size = size < 0 ? 0 : size > 2 ? 2 : size; Sys *s = P->s[si]; float k = size ? size : 0.5f, w = num(vm, vm->gv[G_room_width]), h = num(vm, vm->gv[G_room_height]); if (kind > 9) k = 1;
    for (int i = 0; i < 2; i++) {
        int n = FX[kind][i].n[size]; if (!n) break; if (P->fx[kind][size][i] < 0) {
            int id = newtype(P); if (id < 0) return; P->fx[kind][size][i] = (short)id; Type *t = &P->t[id]; t->own = 1; t->shape = FX[kind][i].shape; t->blend = FX[kind][i].add; t->ys = FX[kind][i].ys; t->l0 = FX[kind][i].l0; t->l1 = FX[kind][i].l1;
            t->sx = t->sy = (Rng){ FX[kind][i].s0 * k, FX[kind][i].s1 * k, FX[kind][i].si * k, 0 }; t->sp = (Rng){ FX[kind][i].v0 * k, FX[kind][i].v1 * k, FX[kind][i].vi * k, 0 }; t->dir = (Rng){ FX[kind][i].d0, FX[kind][i].d1, 0, kind == 11 ? 20 : 0 }; t->ang.hi = FX[kind][i].turn ? 360 : 0; t->gy = FX[kind][i].grav;
            t->rel = kind == 10; t->ak = 3; t->al[0] = FX[kind][i].a0; t->al[1] = FX[kind][i].a1; t->al[2] = FX[kind][i].a2; retype(P, t);
        }
        for (n = fit(P, n); n > 0; n--) {
            float r = FX[kind][i].area * k, X = x + (r ? between(vm, -r, r) : 0), Y = y + (r ? between(vm, -r, r) : 0); if (kind > 9) { X = rnd(vm) * w * 1.2f; Y = -20; }     /* rain and snow: from the top of the room to the bottom */
            Part *p = spawn(vm, s, P->fx[kind][size][i], X, Y, 0, col & 0xFFFFFF); if (p && kind > 9) p->life = 1 + (int)fminf((h + 40) / fmaxf(p->p * 0.85f, 1), 5000);
        }
    }
}
static int fxsys(Vm *vm, int layer, int depth) {   /* one hidden system for each layer or depth in use; it goes away when empty */
    Parts *P = parts(vm); for (int i = 2; i < P->ns; i++) { Sys *s = P->s[i]; if (s && s->fx && (layer ? !s->managed && s->layer == layer : s->managed && s->depth == depth)) return i; }
    int i; Sys *s = newsys(P, &i); if (!s) return -1; s->fx = 1; s->depth = depth; if (layer) { s->managed = s->persist = 0; s->layer = layer; } return i;
}
FN(f_below) { NEED(5); effect(vm, 0, IA(0), FA(1), FA(2), IA(3), (uint32_t)IA(4)); return V_U; } FN(f_above) { NEED(5); effect(vm, 1, IA(0), FA(1), FA(2), IA(3), (uint32_t)IA(4)); return V_U; }
FN(f_depth) { NEED(6); effect(vm, fxsys(vm, 0, IA(0)), IA(1), FA(2), FA(3), IA(4), (uint32_t)IA(5)); return V_U; }
FN(f_layer) { NEED(6); int l = layer_lookup(vm, a[0]); if (l > 0) effect(vm, fxsys(vm, l, 0), IA(1), FA(2), FA(3), IA(4), (uint32_t)IA(5)); return V_U; }
FN(f_clear) { UNUSED; Parts *P = parts(vm); for (int i = 0; i < P->ns; i++) if (P->s[i] && (i < 2 || P->s[i]->fx)) remove_sys(P, i); return V_U; }

const Builtin bi_part[] = {
    {"part_system_create",s_create},{"part_system_create_layer",s_createl},{"part_system_exists",s_exists},{"part_system_destroy",s_destroy},{"part_system_clear",s_clear},{"part_system_depth",s_depth},{"part_system_layer",s_layer},{"part_system_get_layer",s_getlayer},{"part_system_position",s_pos},{"part_system_angle",s_angle},{"part_system_colour",s_col},{"part_system_color",s_col},{"part_system_global_space",s_global},
    {"part_system_automatic_update",s_auto},{"part_system_automatic_draw",s_autodraw},{"part_system_draw_order",s_order},{"part_system_update",s_update},{"part_system_drawit",s_draw},{"part_particles_create",s_make},{"part_particles_create_colour",s_makecol},{"part_particles_create_color",s_makecol},{"part_particles_clear",s_empty},{"part_particles_count",s_count},{"part_particles_burst",none},
    {"part_type_create",t_create},{"part_type_destroy",t_destroy},{"part_type_exists",t_exists},{"part_type_clear",t_clear},{"part_type_shape",t_shape},{"part_type_sprite",t_sprite},{"part_type_subimage",t_sub},{"part_type_size",t_size},{"part_type_size_x",t_sizex},{"part_type_size_y",t_sizey},{"part_type_scale",t_scale},{"part_type_life",t_life},{"part_type_step",t_step},{"part_type_death",t_death},{"part_type_speed",t_speed},{"part_type_direction",t_dir},{"part_type_gravity",t_grav},{"part_type_orientation",t_ori},
    {"part_type_colour1",t_c1},{"part_type_colour2",t_c2},{"part_type_colour3",t_c3},{"part_type_colour_mix",t_cmix},{"part_type_colour_rgb",t_rgb},{"part_type_colour_hsv",t_hsv},{"part_type_color1",t_c1},{"part_type_color2",t_c2},{"part_type_color3",t_c3},{"part_type_color_mix",t_cmix},{"part_type_color_rgb",t_rgb},{"part_type_color_hsv",t_hsv},{"part_type_alpha1",t_a1},{"part_type_alpha2",t_a2},{"part_type_alpha3",t_a3},{"part_type_blend",t_blend},
    {"part_emitter_create",e_create},{"part_emitter_destroy",e_destroy},{"part_emitter_destroy_all",e_all},{"part_emitter_exists",e_exists},{"part_emitter_clear",e_clear},{"part_emitter_region",e_region},{"part_emitter_burst",e_burst},{"part_emitter_stream",e_stream},{"part_emitter_enable",e_enable},{"part_emitter_relative",e_rel},{"part_emitter_delay",e_delay},{"part_emitter_interval",e_interval},
    {"effect_create_below",f_below},{"effect_create_above",f_above},{"effect_create_depth",f_depth},{"effect_create_layer",f_layer},{"effect_clear",f_clear}, {0,0} };
