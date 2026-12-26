/* Pixels and graphics resources: texture pages, sprites, fonts, surfaces, shapes. Software drawing into RGB565. */
#include "gfx_int.h"
#include <stdio.h>
#include "font5x7.h"
#define D8_HOT __attribute__((noinline))
#define skip_output(g) gx_skipped(g)
#ifndef GFX_CACHE
#define GFX_CACHE (24u << 20)                   /* bytes of decoded texture pages kept */
#endif

size_t gfx_cache = GFX_CACHE;

/* ---------- pixels ---------- */
static inline uint16_t mix565(uint16_t d, uint16_t s, uint32_t a) {      /* a: 0..255, used in 32 steps */
    a = (a + 4) >> 3; uint32_t D = (d | (uint32_t)d << 16) & 0x07E0F81F, S = (s | (uint32_t)s << 16) & 0x07E0F81F;
    D = (D + ((S - D) * a >> 5)) & 0x07E0F81F; return (uint16_t)(D | D >> 16);
}
static uint16_t special(uint16_t d, uint32_t p, int mode) {
    int a = p >> 16, r = p >> 11 & 31, g = p >> 5 & 63, b = p & 31, dr = d >> 11, dg = d >> 5 & 63, db = d & 31;
    if (mode == MODE_ADD) { dr += r * a / 255; dg += g * a / 255; db += b * a / 255; if (dr > 31) dr = 31; if (dg > 63) dg = 63; if (db > 31) db = 31; }
    else if (mode == MODE_SUB) { dr = dr * (31 - r) / 31; dg = dg * (63 - g) / 63; db = db * (31 - b) / 31; }
    else { dr = dr * r / 31; dg = dg * g / 63; db = db * b / 31; }
    return (uint16_t)(dr << 11 | dg << 5 | db);
}
static inline void put(uint16_t *d, uint8_t *al, uint32_t p, int mode) {
    uint32_t a = p >> 16; if (!a) return;
    if (mode) { *d = special(*d, p, mode); if (al && mode == MODE_ADD && a > *al) *al = (uint8_t)a; return; }
    if (a == 255) { *d = (uint16_t)p; if (al) *al = 255; return; }
    if (!al) { *d = mix565(*d, (uint16_t)p, a); return; }
    uint32_t o = a + *al * (255 - a) / 255; *d = *al ? mix565(*d, (uint16_t)p, a * 255 / o) : (uint16_t)p; *al = (uint8_t)o;
}
/* Fast unmodified RGB565 rows. Keep the original blend for partial alpha. */
static inline void row_plain(uint16_t *D,uint8_t *A,const uint16_t *R,const uint8_t *alpha,int n){
    if(!alpha){memcpy(D,R,(size_t)n*2);if(A)memset(A,255,n);return;}
    int i=0;
    while(i<n && ((uintptr_t)(alpha+i)&3)){
        uint8_t a=alpha[i];if(a)put(D+i,A?A+i:0,((uint32_t)a<<16)|R[i],0);i++;
    }
    while(i+4<=n){
        uint32_t a;memcpy(&a,alpha+i,4);
        if(!a){i+=4;continue;}
        if(a==0xffffffffu){
            D[i]=R[i];D[i+1]=R[i+1];D[i+2]=R[i+2];D[i+3]=R[i+3];
            if(A)memset(A+i,255,4);
        }else{
            for(int k=i;k<i+4;k++)if(alpha[k])put(D+k,A?A+k:0,((uint32_t)alpha[k]<<16)|R[k],0);
        }
        i+=4;
    }
    for(;i<n;i++)if(alpha[i])put(D+i,A?A+i:0,((uint32_t)alpha[i]<<16)|R[i],0);
}
static uint32_t tinted(uint32_t c, uint32_t col, uint32_t alpha, int fog, uint32_t fogcol) {        /* RGBA in, table colour out */
    uint32_t a = (c >> 24) * alpha / 255; if (!a) return 0;
    if (fog) return a << 16 | to565(fogcol);
    if (col != 0xFFFFFF) c = (c & 255) * (col & 255) / 255 | ((c >> 8 & 255) * (col >> 8 & 255) / 255) << 8 | ((c >> 16 & 255) * (col >> 16 & 255) / 255) << 16;
    return a << 16 | to565(c);
}
static uint32_t tint565(uint32_t p, uint32_t col, uint32_t alpha, int fog, uint32_t fogcol) {
    uint32_t a = (p >> 16) * alpha / 255; if (!a) return 0;
    if (fog) return a << 16 | to565(fogcol);
    if (col != 0xFFFFFF) p = ((p >> 11 & 31) * (col & 255) / 255) << 11 | ((p >> 5 & 63) * (col >> 8 & 255) / 255) << 5 | (p & 31) * (col >> 16 & 255) / 255;
    return a << 16 | (p & 0xFFFF);
}
static inline int iceil(float v) { int i = (int)v; return i + ((float)i < v); }        /* for values that fit in an int */
/* one row of a palette picture, step 1 or -1; most pixels are either solid or clear */
static inline void row8(uint16_t *D, const uint8_t *R, int step, int n, const uint32_t *tab) {
#define DOT(i) { uint32_t p = tab[R[(i) * step]]; if (__builtin_expect(p >= 0xFF0000, 1)) D[i] = (uint16_t)p; else if (p >> 16) D[i] = mix565(D[i], (uint16_t)p, p >> 16); }
    for (; n >= 8; n -= 8, D += 8, R += 8 * step) { DOT(0) DOT(1) DOT(2) DOT(3) DOT(4) DOT(5) DOT(6) DOT(7) }
    for (; n > 0; n--, D++, R += step) DOT(0)
}
/* D8: the same for long rows from left to right. Four equal pixels in a row of four usually come again, so the last answer is kept */
static D8_HOT void row8_long(uint16_t *D, const uint8_t *R, int n, const uint32_t *tab) {
    typedef uint32_t __attribute__((may_alias)) Pair;
    while ((uintptr_t)R & 3) { row8(D, R, 1, 1, tab); D++; R++; n--; }
    if (n < 4) { row8(D, R, 1, n, tab); return; }
    uint32_t last = ~*(const Pair *)R, lo = 0, hi = 0; int kind = 0;          /* kind: 1 all solid, 2 all clear, 0 mixed */
    for (; n >= 4; n -= 4, D += 4, R += 4) {
        uint32_t q = *(const Pair *)R;
        if (q != last) {
            uint32_t a = tab[q & 255], b = tab[q >> 8 & 255], c = tab[q >> 16 & 255], d = tab[q >> 24]; last = q;
            if (a >= 0xFF0000 && b >= 0xFF0000 && c >= 0xFF0000 && d >= 0xFF0000) { kind = 1; lo = (a & 0xFFFF) | b << 16; hi = (c & 0xFFFF) | d << 16; } else kind = (a | b | c | d) >> 16 ? 0 : 2;
        }
        if (kind == 1) { if ((uintptr_t)D & 2) { D[0] = (uint16_t)lo; *(Pair *)(D + 1) = lo >> 16 | hi << 16; D[3] = (uint16_t)(hi >> 16); } else { *(Pair *)D = lo; *(Pair *)(D + 2) = hi; } }
        else if (!kind) { row8(D, R, 1, 4, tab); continue; }
        /* long runs of the same four pixels: nothing to look up again */
        if (kind == 2) {
            const Pair *p = (const Pair *)(R + 4); const uint8_t *was = R; int m = n - 4;
            while (m >= 16 && !((p[0] ^ q) | (p[1] ^ q) | (p[2] ^ q) | (p[3] ^ q))) { p += 4; m -= 16; }
            while (m >= 4 && *p == q) { p++; m -= 4; }
            R = (const uint8_t *)p - 4; D += R - was; n = m + 4;
        }
        else if (!((uintptr_t)D & 2)) while (n >= 12 && *(const Pair *)(R + 4) == q && *(const Pair *)(R + 8) == q) { n -= 8; D += 8; R += 8; Pair *o = (Pair *)D; o[-2] = lo; o[-1] = hi; o[0] = lo; o[1] = hi; }
    }
    if (n > 0) row8(D, R, 1, n, tab);
}
static void fill16(uint16_t *D, uint16_t c, size_t n) {
    typedef uint32_t __attribute__((may_alias)) Pair; uint32_t cc = c | (uint32_t)c << 16; if (n && (uintptr_t)D & 2) { *D++ = c; n--; }
    for (; n >= 16; n -= 16, D += 16) { Pair *q = (Pair *)D; q[0] = cc; q[1] = cc; q[2] = cc; q[3] = cc; q[4] = cc; q[5] = cc; q[6] = cc; q[7] = cc; }
    while (n--) *D++ = c;
}
static void row_put(uint16_t *D, uint8_t *A, uint32_t p, int n, int mode) {              /* n pixels of one colour */
    if (!A && !mode) {
        if (p >= 0xFF0000) { if (n > 0) fill16(D, (uint16_t)p, (size_t)n); return; }
        uint32_t a = ((p >> 16) + 4) >> 3, k = (p & 0xFFFF) | (p & 0xFFFF) << 16; k = (k & 0x07E0F81F) * a; a = 32 - a;    /* same sum as mix565 */
#define ONE_ { uint32_t d = (*D | (uint32_t)*D << 16) & 0x07E0F81F; d = (d * a + k) >> 5 & 0x07E0F81F; *D = (uint16_t)(d | d >> 16); D++; n--; }
        if (n > 0 && (uintptr_t)D & 2) ONE_
        if (n > 1) {            /* two pixels at once: red and blue of one with green of the other. Neighbours are often the same, so the last answer is kept */
            typedef uint32_t __attribute__((may_alias)) Pair; uint32_t k2 = (p & 0xFFFF) | (p & 0xFFFF) << 16, w = *(Pair *)D, r = 0, last = ~w; k2 = (k2 >> 5 & 0x07C0F83F) * (32 - a);
            for (; n > 1; n -= 2, D += 2) { w = *(Pair *)D; if (w != last) { last = w; r = (((w & 0x07E0F81F) * a + k) >> 5 & 0x07E0F81F) | (((w >> 5 & 0x07C0F83F) * a + k2) & 0xF81F07E0); } *(Pair *)D = r; }
        }
        if (n > 0) ONE_
#undef ONE_
        return;
    }
    for (int i = 0; i < n; i++) put(D + i, A ? A + i : 0, p, mode);
}
/* D8: a shader that depends only on the colour, over an opaque surface at normal size. Neighbours mostly repeat, so the answers for the
 * last pairs of pixels are kept and compared 32 bits at a time. Pairs that are not solid take the ordinary blend. */
static unsigned d8_gen = 1;                     /* a new number for every shader pass: answers of an older one are not used */
static int under = -1;                          /* the colour a delayed clear would have put below, -1 = none */
static D8_HOT void d8_recolour(Gfx *G, const Src *s, uint16_t *D, int x, int y, int n, int32_t u, int32_t v) {
    typedef uint32_t __attribute__((may_alias)) Pair; const uint16_t *R = s->px + (size_t)(v >> 16) * ROW(s) + (u >> 16);
    uint32_t c = R[0], p, last, res; int i = 0; shd_run(G, s, x, y, u, v, 65536, 0, 1, &p);
    static struct { uint32_t gen, in, out, solid; } memo[64];
#define ASK(k) if (R[k] != c) { c = R[k]; shd_run(G, s, x + (int)(k), y, u + (int)(k) * 65536, v, 65536, 0, 1, &p); }
#define PUT1(k, q) { if (under >= 0) D[k] = (uint16_t)under; put(D + (k), 0, q, 0); }
    if (((uintptr_t)D ^ (uintptr_t)R) & 2) { for (; i < n; i++) { ASK(i) PUT1(i, p) } return; }
    if ((uintptr_t)D & 2) { PUT1(0, p) i = 1; }
    last = res = 0; int have = 0;
    for (; i + 2 <= n; i += 2) {
        uint32_t q = *(const Pair *)(R + i);
        if (__builtin_expect(q == last && have, 1)) { *(Pair *)(D + i) = res; continue; }
        uint32_t h = (q * 0x9E3779B1u) >> 26;
        if (__builtin_expect(memo[h].in != q || memo[h].gen != d8_gen, 0)) { ASK(i) uint32_t a = p; ASK(i + 1) memo[h].gen = d8_gen; memo[h].in = q; memo[h].out = (a & 0xFFFF) | p << 16; memo[h].solid = a >= 0xFF0000 && p >= 0xFF0000; }
        if (memo[h].solid) { last = q; res = memo[h].out; have = 1; *(Pair *)(D + i) = res; }
        else { ASK(i) PUT1(i, p) ASK(i + 1) PUT1(i + 1, p) }
    }
    if (i < n) { ASK(i) PUT1(i, p) }
#undef PUT1
#undef ASK
}
/* D8: a stretched row of a surface with alpha on an opaque target, four pixels at a time */
static D8_HOT void d8_stretch(uint16_t *D, const uint16_t *R, const uint8_t *M, int n, uint32_t u, uint32_t du) {
#define ONE(i, k, a) if (a == 255) D[i] = R[k]; else if (a) D[i] = mix565(D[i], R[k], a);
    for (; n >= 4; n -= 4, D += 4) {
        uint32_t k0 = u >> 16, k1 = (u + du) >> 16; u += 2 * du; uint32_t k2 = u >> 16, k3 = (u + du) >> 16; u += 2 * du;
        uint32_t a0 = M[k0], a1 = M[k1], a2 = M[k2], a3 = M[k3];
        if (!(a0 | a1 | a2 | a3)) continue;
        if ((a0 & a1 & a2 & a3) == 255) { uint32_t p0 = R[k0], p1 = R[k1], p2 = R[k2], p3 = R[k3]; D[0] = (uint16_t)p0; D[1] = (uint16_t)p1; D[2] = (uint16_t)p2; D[3] = (uint16_t)p3; continue; }
        ONE(0, k0, a0) ONE(1, k1, a1) ONE(2, k2, a2) ONE(3, k3, a3)
    }
    for (int i = 0; i < n; i++, u += du) { uint32_t k = u >> 16, a = M[k]; ONE(i, k, a) }
#undef ONE
}
/* the same for a shader that has to run: n pixels from (x, y); u, v: place in the source in 1/65536 pixels, s = 0: a shape */
typedef uint32_t __attribute__((may_alias)) Word32;
/* a large area with a shader that costs much: one result for a block of k x k pixels, counted from the place of the picture (shd_quad decides) */
enum { BLOCKS = 1024 };
static uint32_t block[BLOCKS], blockof[BLOCKS];
static void shade_blocks(Gfx *G, const Src *s, uint16_t *D, uint8_t *A, int x, int y, int n, int32_t u, int32_t v, int32_t du, int32_t dv) {
    int sh = G->coarse, k = 1 << sh, X = x + G->blkx, first = X >> sh, last = (X + n - 1) >> sh; uint32_t want = G->blkid << 12 | (uint32_t)((y + G->blky) >> sh & 0xFFF);
    for (int b = first; b <= last; ) {
        int m = 0, at = b == first ? 0 : (b << sh) - X; if (blockof[b] == want) { b++; continue; }
        while (m < 16 && b + m <= last && blockof[b + m] != want) {
            if (G->blank && s->al) { int o = at + m * k - (b == first && m ? X & (k - 1) : 0); if (!s->al[(size_t)((v + dv * o) >> 16) * ROW(s) + (size_t)((u + du * o) >> 16)]) break; } m++; if (b == first && (X & (k - 1))) break;
        }
        if (!m) { block[b] = 0; blockof[b++] = want; continue; }
        G->step = k; shd_run(G, s, x + at, y, u + du * at, v + dv * at, du * k, dv * k, m, block + b); G->step = 1; while (m--) blockof[b++] = want;
    }
    for (int i = 0; i < n; ) { int b = (X + i) >> sh, e = ((b + 1) << sh) - X; uint32_t p = block[b]; if (e > n) e = n; if (!p && !G->mode) { i = e; continue; } if (!G->mode && p >> 16 == 255) {
        if (e - i == 2 && !((uintptr_t)(D + i) & 2)) { *(Word32 *)(void *)(D + i) = (p & 0xFFFF) | p << 16; if (A) { A[i] = 255; A[i + 1] = 255; } i = e; continue; }
        for (; i < e; i++) { D[i] = (uint16_t)p; if (A) A[i] = 255; } continue; } for (; i < e; i++) put(D + i, A ? A + i : 0, p, G->mode); }
}
static void shade(Gfx *G, const Src *s, uint16_t *D, uint8_t *A, int x, int y, int n, int32_t u, int32_t v, int32_t du, int32_t dv) {
    if (G->coarse && s && n > 0 && x + G->blkx >= 0 && (x + n + G->blkx) >> G->coarse < BLOCKS && y + G->blky >= 0) { shade_blocks(G, s, D, A, x, y, n, u, v, du, dv); return; }
    if (G->run == 2 && s && s->px && !s->al && !s->rgba && !A && !G->mode && du == 65536 && !dv && n > 0) { d8_recolour(G, s, D, x, y, n, u, v); return; }
    uint32_t o[16]; int jump = G->blank && s && s->px && s->al && !s->rgba && !s->idx && !G->mode && du == 65536 && !dv; const uint8_t *al = jump ? s->al + (size_t)(v >> 16) * ROW(s) + (u >> 16) : 0;
    for (int m; n > 0; n -= m, x += m, D += m) {
        if (jump) {                                                     /* the shader leaves transparent places alone: go to the next pixel that is not */
            int k = 0; while (k < n && ((uintptr_t)(al + k) & 3)) { if (al[k]) break; k++; }
            if (k < n && !al[k]) { while (k + 4 <= n && !*(const Word32 *)(al + k)) k += 4; while (k < n && !al[k]) k++; }
            if (k) { x += k; D += k; if (A) A += k; al += k; n -= k; if (!n) return; u += k * 65536; }
            int e = 1; while (e < n && e < 16 && al[e]) e++; m = e; al += m;
        } else m = n < 16 ? n : 16;
        shd_run(G, s, x, y, u, v, du, dv, m, o); for (int i = 0; i < m; i++) put(D + i, A ? A + i : 0, o[i], G->mode); if (A) A += m; if (n > m) { u += du * m; v += dv * m; } }
}
/* D8: the screen is cleared just before the finished picture is copied over all of it. The clear waits until something is drawn; a copy that covers
 * everything makes it unnecessary. Only for G->back, which scripts cannot read. */
static int late;
static struct { const Gfx *G; const uint16_t *D; uint32_t c0, c1; } same;      /* G->back holds the application surface in these two colours, nothing was drawn since */
void d8_clear_now(Gfx *G) { if (!late || G->tgt != &G->back) return; late = 0; Surf *t = &G->back; if (t->px) for (int y = 0; y < t->h; y++) fill16(t->px + y * ROW(t), 0, (size_t)t->w); }
void d8_clear_late(Gfx *G) { gx_fold(); late = 0; same.G = 0; if (skip_output(G)) return; if (G->tgt == &G->back && !G->back.al) late = 1; else gx_clear(G, 0, 255); }
/* ---------- see-through layers on one colour, drawn together ---------- */
/* Some scenes fill the surface with one colour and lay the same solid picture over it many times, a little see-through, stretched and turned over so
 * that four of them meet in the middle. The fill and the layers are only noted down (fold_quad, fold_fill) until something else touches a surface.
 * Then every row is worked out in one go, in the form mix565 calculates with. Rows with the same layers are copied. The left half is the right one the
 * other way round where both take the same pixels from the picture; columns in which they do not (rounding) are worked out one by one. The result is
 * what drawing one after the other gives, bit for bit. */
#define FM 0x07E0F81Fu
enum { FOLD_OPS = 64, FOLD_MAPS = 16, FOLD_W = 640, FOLD_H = 480, FOLD_EXC = 24 };
int fold_on;
typedef struct { int x, n; int32_t u, du; int nrun[2]; uint16_t run[FOLD_W + 2][2]; } FoldCols;      /* target columns x up to x + n, u: place in the picture. run: picture column, how many target columns; first those of the left half, then the right */
typedef struct { int y0, y1; float id, f, vh; int32_t V0, Vm; int16_t v[FOLD_H]; } FoldRows;      /* v: the row of the picture for each target row, -1 = none */
typedef struct { const uint16_t *R; uint32_t K; int k, cm; } FoldEl;      /* one layer in one row; R 0: a fill, K: its colour times k */
static struct { Surf *t; uint16_t *px; int w, h, st, n, nc, nr; uint32_t base; struct { const uint16_t *src; int st, k; uint32_t K; uint8_t cm, rm; } op[FOLD_OPS]; FoldCols c[FOLD_MAPS]; FoldRows r[FOLD_MAPS]; int nexc; uint16_t exc[FOLD_EXC]; uint8_t mir[FOLD_MAPS][FOLD_MAPS]; } fold;
static inline uint32_t wide565(uint32_t c) { return (c | c << 16) & FM; }
static int fold_fits(Gfx *G, Surf *t) { return !t->al && !t->bit && !(t->w & 1) && t->w <= FOLD_W && t->h <= FOLD_H && (t == &G->back || (t >= G->surf && t < G->surf + G->nsurf)); }
static void fold_start(Surf *t, uint16_t c) { fold.t = t; fold.px = t->px; fold.w = t->w; fold.h = t->h; fold.st = (int)ROW(t); fold.base = wide565(c); fold.n = fold.nc = fold.nr = fold.nexc = 0; fold_on = 1; }
/* all of the surface in one colour; 1 = noted down */
static int fold_fill(Gfx *G, Surf *t, uint32_t p) {
    if (fold_on == 2) gx_fold_();
    if (p >= 0xFF0000) { if (!fold_fits(G, t)) return 0; if (fold_on && fold.t != t) gx_fold_(); fold_start(t, (uint16_t)p); return 1; }
    if (!fold_on || fold.t != t || fold.px != t->px || fold.n == FOLD_OPS) return 0;
    int k = (int)((p >> 16) + 4) >> 3; fold.op[fold.n].src = 0; fold.op[fold.n].k = k; fold.op[fold.n].K = wide565(p & 0xFFFF) * (uint32_t)k; fold.n++; return 1;
}
/* a solid picture, not turned, 0 < k < 32 of 32 steps see-through; 1 = noted down */
static int fold_quad(Surf *t, const Src *s, int x, int n, int32_t u, int32_t du, int y0, int y1, float id, float f, float vh, int32_t V0, int32_t Vm, int k) {
    if (fold.t != t || fold.px != t->px || fold.n == FOLD_OPS || s->px == t->px) return 0;
    int c = 0, r = 0; while (c < fold.nc && !(fold.c[c].x == x && fold.c[c].n == n && fold.c[c].u == u && fold.c[c].du == du)) c++; if (c == FOLD_MAPS) return 0;
    while (r < fold.nr && !(fold.r[r].y0 == y0 && fold.r[r].y1 == y1 && fold.r[r].id == id && fold.r[r].f == f && fold.r[r].vh == vh && fold.r[r].V0 == V0 && fold.r[r].Vm == Vm)) r++; if (r == FOLD_MAPS) return 0;
    if (c == fold.nc) {
        FoldCols *C = &fold.c[fold.nc++]; C->x = x; C->n = n; C->u = u; C->du = du; int m = 0, at = -1, half = fold.w / 2, i = 0; int32_t q = u;
        for (int z = 0; z < 2; z++) { int e = z ? n : half - x < 0 ? 0 : half - x > n ? n : half - x, was = m; at = -1; for (; i < e; i++, q += du) if (q >> 16 != at) { at = q >> 16; C->run[m][0] = (uint16_t)at; C->run[m++][1] = 1; } else C->run[m - 1][1]++; C->nrun[z] = m - was; }
    }
    if (r == fold.nr) {
        FoldRows *q = &fold.r[fold.nr++]; q->y0 = y0; q->y1 = y1; q->id = id; q->f = f; q->vh = vh; q->V0 = V0; q->Vm = Vm; memset(q->v, 0xFF, sizeof q->v); float Y = (float)y0 + 0.5f;
        for (int y = y0; y < y1; y++, Y += 1) { float bv = id * (Y - f); q->v[y] = -1; if (bv < 0 || bv >= vh) continue; int32_t v = (int32_t)(bv * 65536); if (v < 0 || v >= Vm) continue; q->v[y] = (int16_t)((v + V0) >> 16); }
    }
    fold.op[fold.n].src = s->px; fold.op[fold.n].st = (int)ROW(s); fold.op[fold.n].k = k; fold.op[fold.n].cm = (uint8_t)c; fold.op[fold.n].rm = (uint8_t)r; fold.n++; return 1;
}
/* the operations by half: 0 left, 1 right. v: as in FoldRows, 0 = a fill */
typedef struct { const uint16_t *src; const int16_t *v; uint32_t K; int st, k, cm; } FoldOp;
static FoldOp fold_op[2][FOLD_OPS]; static int fold_nop[2];
static void fold_split(int i) {          /* from operation i on */
    fold_nop[0] = fold_nop[1] = 0;
    for (; i < fold.n; i++) for (int z = 0; z < 2; z++) {
        if (!fold.op[i].src) { fold_op[z][fold_nop[z]++] = (FoldOp){ 0, 0, fold.op[i].K, 0, fold.op[i].k, 0 }; continue; }
        if (fold.c[fold.op[i].cm].nrun[z]) fold_op[z][fold_nop[z]++] = (FoldOp){ fold.op[i].src, fold.r[fold.op[i].rm].v, 0, fold.op[i].st, fold.op[i].k, fold.op[i].cm };
    }
}
/* what lies in row y for both halves */
static void fold_list(int y, FoldEl l[2][FOLD_OPS], int m[2]) {
    for (int z = 0; z < 2; z++) { FoldEl *e = l[z];
        for (const FoldOp *o = fold_op[z], *end = o + fold_nop[z]; o < end; o++) { const uint16_t *R = 0; if (o->v) { int v = o->v[y]; if (v < 0) continue; R = o->src + v * o->st; } e->R = R; e->K = o->K; e->k = o->k; e->cm = o->cm; e++; }
        m[z] = (int)(e - l[z]); }
}
static int fold_same(FoldEl a[2][FOLD_OPS], const int *m, FoldEl b[2][FOLD_OPS], const int *n) {
    for (int z = 0; z < 2; z++) { if (m[z] != n[z]) return 0; for (int i = 0; i < m[z]; i++) if (a[z][i].R != b[z][i].R || a[z][i].k != b[z][i].k || a[z][i].cm != b[z][i].cm || a[z][i].K != b[z][i].K) return 0; }
    return 1;
}
static inline int fold_at(const FoldCols *c, int x) { return x >= c->x && x < c->x + c->n ? (int)((c->u + c->du * (x - c->x)) >> 16) : -1; }
/* 1: columns of a on the left take what those of b do on the right, seen in a mirror, but for the ones in fold.exc */
static int fold_mirror(int a, int b) {
    if (fold.mir[a][b]) return fold.mir[a][b] == 1; fold.mir[a][b] = 2;
    for (int x = 0; x < fold.w / 2; x++) if (fold_at(&fold.c[a], x) != fold_at(&fold.c[b], fold.w - 1 - x)) { int i = 0; while (i < fold.nexc && fold.exc[i] != x) i++; if (i < fold.nexc) continue; if (i == FOLD_EXC) return 0; fold.exc[fold.nexc++] = (uint16_t)x; }
    fold.mir[a][b] = 1; return 1;
}
/* The usual case: a few layers that all reach over the whole half. The colours of each are spread out over the columns once (rows of a stretched picture
 * come again), then four pixels at a time go through all layers. 0 = not that case */
enum { SPREAD = 10 };
static uint32_t spread[2][SPREAD][FOLD_W / 2 + 4]; static FoldEl spread_of[2][SPREAD];
static D8_HOT int fold_quick(uint32_t *E, const FoldEl *l, int m, int z, uint32_t B) {
    int w = fold.w / 2, x0 = z ? w : 0; uint32_t o[SPREAD]; if (m < 1 || m > SPREAD || w & 3) return 0;
    for (int i = 0; i < m; i++) if (l[i].R) { const FoldCols *c = &fold.c[l[i].cm]; if (c->x > x0 || c->x + c->n < x0 + w) return 0; }
    for (int i = 0; i < m; i++) {
        FoldEl *q = &spread_of[z][i]; uint32_t k = (uint32_t)l[i].k, *s = spread[z][i]; o[i] = 32 - k; if (q->k == l[i].k && q->R == l[i].R && q->cm == l[i].cm && q->K == l[i].K) continue; *q = l[i];
        if (!l[i].R) { uint32_t K = l[i].K; for (int x = 0; x < w; x++) s[x] = K; continue; }
        const FoldCols *c = &fold.c[l[i].cm]; const uint16_t (*r)[2] = c->run + (z ? c->nrun[0] : 0), (*e)[2] = r + c->nrun[z]; const uint16_t *R = l[i].R;
        for (; r < e; r++) { uint32_t S = R[(*r)[0]]; int n = (*r)[1]; S = wide565(S) * k; s[0] = S; s[1] = S; s[2] = S; s[3] = S; for (int x = 4; __builtin_expect(x < n, 0); x++) s[x] = S; s += n; }
    }
    E += x0;
    for (int x = 0; x < w; x += 4, E += 4) {
        uint32_t a = B, b = B, c = B, d = B; const uint32_t *s = spread[z][0] + x, *k = o, *e = o + m;
        do { uint32_t q = *k++; a = (a * q + s[0]) >> 5 & FM; b = (b * q + s[1]) >> 5 & FM; c = (c * q + s[2]) >> 5 & FM; d = (d * q + s[3]) >> 5 & FM; s += FOLD_W / 2 + 4; } while (k < e);
        E[0] = a; E[1] = b; E[2] = c; E[3] = d;
    }
    return 1;
}
static void fold_half(uint32_t *E, const FoldEl *l, int m, int z, uint32_t B) {
    if (fold_quick(E, l, m, z, B)) return;
    int w = fold.w / 2, x0 = z ? w : 0; for (int i = 0; i < w; i++) E[x0 + i] = B;
    for (; m > 0; m--, l++) {
        uint32_t k = (uint32_t)l->k, o = 32 - k;
        if (!l->R) { uint32_t K = l->K; for (uint32_t *p = E + x0, *e = p + w; p < e; p++) *p = (*p * o + K) >> 5 & FM; continue; }
        const FoldCols *c = &fold.c[l->cm]; uint32_t *p = E + (c->x > x0 ? c->x : x0); const uint16_t (*r)[2] = c->run + (z ? c->nrun[0] : 0), (*e)[2] = r + c->nrun[z]; const uint16_t *R = l->R;
        for (; r < e; r++) { uint32_t S = R[(*r)[0]]; int n = (*r)[1]; S = wide565(S) * k; do { *p = (*p * o + S) >> 5 & FM; p++; } while (--n); }
    }
}
/* See-through rectangles right after one another, often one inside the other (a soft shadow): noted down like the layers above (fold_on 2), then drawn row by
 * row, so that each pixel is read and written once. The sums are those of row_put, in the same order. */
enum { RECTS = 8 };
static struct { uint16_t *px; int st, n; struct { int l, a, r, b; uint32_t p; } q[RECTS]; } rects;
static D8_HOT void row_puts(uint16_t *D, const uint32_t (*o)[3], int m, int n) {       /* o: 32 - k, colour * k, the same for the other fields */
    typedef uint32_t __attribute__((may_alias)) Pair;
    #define ONE_ { uint32_t d = (*D | (uint32_t)*D << 16) & FM; for (int i = 0; i < m; i++) d = (d * o[i][0] + o[i][1]) >> 5 & FM; *D = (uint16_t)(d | d >> 16); D++; n--; }
    if (n > 0 && (uintptr_t)D & 2) ONE_
    if (n > 1) { uint32_t last = ~*(Pair *)D, res = 0;
        for (; n > 1; n -= 2, D += 2) { uint32_t w = *(Pair *)D; if (w != last) { last = w; uint32_t x = w & FM, y = w >> 5 & 0x07C0F83F; for (int i = 0; i < m; i++) { x = (x * o[i][0] + o[i][1]) >> 5 & FM; y = (y * o[i][0] + o[i][2]) >> 5 & 0x07C0F83F; } res = x | y << 5; } *(Pair *)D = res; } }
    if (n > 0) ONE_
    #undef ONE_
}
static void rects_draw(void) {
    int n = rects.n, y0 = rects.q[0].a, y1 = rects.q[0].b; uint32_t o[RECTS][3], u[RECTS][3]; rects.n = 0;
    for (int i = 0; i < n; i++) { if (rects.q[i].a < y0) y0 = rects.q[i].a; if (rects.q[i].b > y1) y1 = rects.q[i].b; uint32_t p = rects.q[i].p, k = ((p >> 16) + 4) >> 3, c = (p & 0xFFFF) | p << 16; o[i][0] = 32 - k; o[i][1] = (c & FM) * k; o[i][2] = (c >> 5 & 0x07C0F83F) * k; }
    if (n == 1) { for (int y = y0; y < y1; y++) row_put(rects.px + (size_t)y * rects.st + rects.q[0].l, 0, rects.q[0].p, rects.q[0].r - rects.q[0].l, 0); return; }
    for (int y = y0; y < y1; y++) { uint16_t *D = rects.px + (size_t)y * rects.st;
        for (int x = -1, e; ; x = e) { e = 1 << 30; int m = 0; for (int i = 0; i < n; i++) { if (y < rects.q[i].a || y >= rects.q[i].b) continue; int l = rects.q[i].l, r = rects.q[i].r; if (l > x) { if (l < e) e = l; } else if (r > x) { if (r < e) e = r; memcpy(u[m++], o[i], sizeof *u); } }
            if (e == 1 << 30) break; if (m) row_puts(D + x, (const uint32_t (*)[3])u, m, e - x); } }
}
void gx_fold_(void) {
    if (fold_on == 2) { fold_on = 0; rects_draw(); return; } if (!fold_on) return; fold_on = 0; int w = fold.w, h = fold.h, first = 0; uint32_t B = fold.base; static FoldEl l[2][2][FOLD_OPS]; int m[2][2] = { { 0 } }, cur = 0; static uint32_t E[FOLD_W];
    for (; first < fold.n && !fold.op[first].src; first++) B = (B * (uint32_t)(32 - fold.op[first].k) + fold.op[first].K) >> 5 & FM;
    if (first == fold.n) { for (int y = 0; y < h; y++) fill16(fold.px + (size_t)y * fold.st, (uint16_t)(B | B >> 16), (size_t)w); return; }
    memset(fold.mir, 0, sizeof fold.mir); fold_split(first); for (int i = 0; i < SPREAD; i++) spread_of[0][i].k = spread_of[1][i].k = -1;
    for (int y = 0; y < h; y++) {
        uint16_t *D = fold.px + (size_t)y * fold.st; cur ^= 1; fold_list(y, l[cur], m[cur]);
        if (y && fold_same(l[cur], m[cur], l[!cur], m[!cur])) { memcpy(D, D - fold.st, (size_t)w * 2); continue; }
        if (y > h - 1 - y) { static FoldEl o[2][FOLD_OPS]; int q[2]; fold_list(h - 1 - y, o, q); if (fold_same(l[cur], m[cur], o, q)) { memcpy(D, fold.px + (size_t)(h - 1 - y) * fold.st, (size_t)w * 2); continue; } }
        const FoldEl *a = l[cur][0], *b = l[cur][1]; int na = m[cur][0], nb = m[cur][1], i = 0;
        if (na == nb) while (i < na && a[i].R == b[i].R && a[i].k == b[i].k && a[i].K == b[i].K && (!a[i].R || fold_mirror(a[i].cm, b[i].cm))) i++;
        fold_half(E, b, nb, 1, B); uint16_t *d = D + w / 2, *g = d; const uint32_t *p = E + w / 2, *e = E + w;
        if (na == nb && i == na) {
            typedef uint32_t __attribute__((may_alias)) Pair;
            if (!((uintptr_t)d & 2)) for (; p + 1 < e; p += 2) { uint32_t u = p[0], v = p[1]; u = (u | u >> 16) & 0xFFFF; v = (v | v >> 16) & 0xFFFF; *(Pair *)d = u | v << 16; d += 2; g -= 2; *(Pair *)g = v | u << 16; }
            for (; p < e; p++) { uint32_t c = *p; c |= c >> 16; *d++ = (uint16_t)c; *--g = (uint16_t)c; }
            for (int j = 0; j < fold.nexc; j++) {
                int x = fold.exc[j]; uint32_t c = B;
                for (int z = 0; z < na; z++) { uint32_t k = (uint32_t)a[z].k, S = a[z].K; if (a[z].R) { int q = fold_at(&fold.c[a[z].cm], x); if (q < 0) continue; S = wide565(a[z].R[q]) * k; } c = (c * (32 - k) + S) >> 5 & FM; }
                D[x] = (uint16_t)(c | c >> 16);
            }
        } else { fold_half(E, a, na, 0, B); for (; p < e; p++) *d++ = (uint16_t)(*p | *p >> 16); d = D; for (p = E, e = E + w / 2; p < e; p++) *d++ = (uint16_t)(*p | *p >> 16); }
    }
}
/* ---------- one bit per pixel ---------- */
/* A game that draws only pure black and pure white (each pixel solid or clear) gets its application surface in bits: 32 pixels per word, so that a
 * frame fits in the CPU's memory cache. gx_clear with black or white starts it; the first thing that needs more turns the picture into RGB565
 * (gx_plain_) and the surface stays that way for some frames. */
typedef uint32_t __attribute__((may_alias)) Two;       /* two pixels of RGB565 */
static void expand(uint16_t *D, size_t st, const uint32_t *B, int bst, int w, int h, uint32_t c0, uint32_t c1) {
    uint32_t two[4], k0 = c0 | c0 << 16, k1 = c1 | c1 << 16; for (int i = 0; i < 4; i++) two[i] = (i & 1 ? c1 : c0) | (i & 2 ? c1 : c0) << 16;
    uint32_t nib[16][2]; for (int i = 0; i < 16; i++) { nib[i][0] = two[i & 3]; nib[i][1] = two[i >> 2]; }
    if (((uintptr_t)D | st * 2) & 2) { for (int y = 0; y < h; y++, D += st, B += bst) for (int x = 0; x < w; x++) D[x] = (uint16_t)(B[x >> 5] >> (x & 31) & 1 ? c1 : c0); return; }
    for (int y = 0; y < h; y++, D += st, B += bst) {
        Two *q = (Two *)D; int n = w; const uint32_t *b = B;
        for (; n >= 32; n -= 32, q += 16) {
            uint32_t v = *b++;
            if (!v || v == 0xFFFFFFFFu) { uint32_t k = v ? k1 : k0; q[0] = k; q[1] = k; q[2] = k; q[3] = k; q[4] = k; q[5] = k; q[6] = k; q[7] = k; q[8] = k; q[9] = k; q[10] = k; q[11] = k; q[12] = k; q[13] = k; q[14] = k; q[15] = k; continue; }
#define NIB(i) { const uint32_t *t = nib[v >> 4 * (i) & 15]; uint32_t l = t[0], r = t[1]; q[2 * (i)] = l; q[2 * (i) + 1] = r; }
            NIB(0) NIB(1) NIB(2) NIB(3) NIB(4) NIB(5) NIB(6) NIB(7)
#undef NIB
        }
        if (n > 0) { uint32_t v = *b; for (; n >= 4; n -= 4, v >>= 4, q += 2) { q[0] = nib[v & 15][0]; q[1] = nib[v & 15][1]; } uint16_t *o = (uint16_t *)q; for (; n > 0; n--, v >>= 1) *o++ = (uint16_t)(v & 1 ? c1 : c0); }
    }
}
/* the same for w pixels from column x0 on */
static void expand_from(uint16_t *D, size_t st, const uint32_t *B, int bst, int x0, int w, int h, uint32_t c0, uint32_t c1) {
    static uint32_t row[64]; int s = x0 & 31, n = (w + 31) >> 5; if (n > 64) { for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) D[y * st + x] = (uint16_t)(B[(size_t)y * bst + ((x + x0) >> 5)] >> ((x + x0) & 31) & 1 ? c1 : c0); return; }
    for (int y = 0; y < h; y++, D += st, B += bst) { const uint32_t *b = B + (x0 >> 5), *end = B + bst; for (int i = 0; i < n; i++) { uint32_t v = b[i] >> s; if (s && b + i + 1 < end) v |= b[i + 1] << (32 - s); row[i] = v; } expand(D, st, row, n, w, 1, c0, c1); }
}
/* Screen memory comes in a few buffers that keep what was put there. For each of them the bits of the last picture in two colours are kept, so that only
 * the words that differ are written again. ok: nothing else was drawn there since (gx_track_end). */
static struct Shadow { uint16_t *px; int w, h; size_t st; uint32_t c0, c1, *row; int ok; } shadow[3], *shnow; static int shturn;
static void expand_screen(const Surf *t, const uint32_t *B, int bst, int x0, uint32_t c0, uint32_t c1, int clean) {         /* clean: nothing was drawn on t in this frame */
    int w = t->w, h = t->h, s = x0 & 31, n = (w + 31) >> 5; uint16_t *D = t->px; size_t st = ROW(t); struct Shadow *k = 0; if (!t->st || n > 64 || ((uintptr_t)D | st * 2) & 2) { expand_from(D, st, B, bst, x0, w, h, c0, c1); return; }
    for (int i = 0; i < 3; i++) if (shadow[i].px == D) k = &shadow[i]; if (!k) { k = &shadow[shturn]; shturn = (shturn + 1) % 3; k->ok = 0; k->px = D; }
    if (k->w != w || k->h != h || !k->row) { free(k->row); k->row = malloc((size_t)n * h * 4); k->w = w; k->h = h; k->ok = 0; if (!k->row) { k->px = 0; expand_from(D, st, B, bst, x0, w, h, c0, c1); return; } }
    int all = !clean || !k->ok || k->st != st || k->c0 != c0 || k->c1 != c1; k->st = st; k->c0 = c0; k->c1 = c1; k->ok = 0; shnow = k;
    uint32_t two[4], nib[16][2]; for (int i = 0; i < 4; i++) two[i] = (i & 1 ? c1 : c0) | (i & 2 ? c1 : c0) << 16; for (int i = 0; i < 16; i++) { nib[i][0] = two[i & 3]; nib[i][1] = two[i >> 2]; }
    uint32_t *K = k->row;
    for (int y = 0; y < h; y++, D += st, B += bst, K += n) {
        const uint32_t *b = B + (x0 >> 5), *end = B + bst;
        for (int i = 0; i < n; i++) {
            uint32_t v = b[i] >> s; if (s && b + i + 1 < end) v |= b[i + 1] << (32 - s); if (!all && v == K[i]) continue; K[i] = v;
            Two *q = (Two *)(D + i * 32); int m = w - i * 32; if (m >= 32) { for (int j = 0; j < 8; j++, v >>= 4, q += 2) { const uint32_t *e = nib[v & 15]; uint32_t l = e[0], r = e[1]; q[0] = l; q[1] = r; } continue; }
            uint16_t *o = (uint16_t *)q; for (; m > 0; m--, v >>= 1) *o++ = (uint16_t)(v & 1 ? c1 : c0);
        }
    }
}
/* D12: the third colour (grey text over a black and white picture) */
static void ex_put(uint16_t *D, size_t st, const uint32_t *E, int bst, int x0, int w, int h, uint16_t c) {
    for (int y = 0; y < h; y++, D += st, E += bst) for (int i = x0 >> 5; i < bst; i++) for (uint32_t v = E[i]; v; v &= v - 1) { int x = i * 32 + __builtin_ctz(v) - x0; if (x >= 0 && x < w) D[x] = c; }
}
static inline uint32_t *ex_row(Surf *t, int y) { return t->ex + (size_t)y * t->bst; }
unsigned gx_slow;                               /* for the log: pictures that had to leave the form with one bit per pixel */
void gx_plain_(Surf *s) { gx_fold(); if (!s->bit) return; gx_slow++; s->bit = 0; s->wait = s->tries; s->tries = s->tries ? s->tries < 4 ? s->tries * 2 : 8 : 1; s->good = 0; if (!s->al) s->flat = 0; expand(s->px, ROW(s), s->bits, s->bst, s->w, s->h, 0, 0xFFFF); if (s->exn) { ex_put(s->px, ROW(s), s->ex, s->bst, 0, s->w, s->h, s->exc); s->exn = 0; } }
void gx_resized(Surf *s) { gx_fold(); free(s->bits); s->bits = 0; s->bit = s->wait = s->flat = 0; s->ex = 0; s->exn = 0; }
Surf *gx_bitsrc(Gfx *G, const Src *s) { if (!s->bits) return 0; Surf *f = &G->surf[0]; if (f->bit && f->bits == s->bits) return f; if (G->vout) { f = &G->surf[G->vout]; if (f->bit && f->bits == s->bits) return f; } return 0; }
/* starts a new picture of one colour; 1 = done */
static int bit_clear(Gfx *G, Surf *t, uint16_t c) {
    if (t->bit && t->good < 4 && ++t->good == 4) t->tries = 0;      /* one drawing in colour, as when a room begins, is no reason to wait; a game in colour soon waits 8 pictures between two attempts */
    t->bit = 0; t->exn = 0; if ((t != &G->surf[0] && !(G->vout && t == &G->surf[G->vout])) || t->al || t->st || (c && c != 0xFFFF)) return 0;
    if (t->wait) { t->wait--; return 0; }
    if (!t->bits) { t->bst = (t->w + 31) >> 5; t->bits = malloc((size_t)t->bst * t->h * 8); if (!t->bits) return 0; t->ex = t->bits + (size_t)t->bst * t->h; }
    memset(t->bits, c ? 0xFF : 0, (size_t)t->bst * t->h * 4); t->bit = 1; t->flat = 0; return 1;
}
static inline int pure(uint32_t p) { return p == 0xFF0000 ? 1 : p == 0xFFFFFF ? 2 : 0; }       /* a solid table colour: 1 black, 2 white */
static void bit_span(Surf *t, int y, int x0, int x1, int white) {         /* pixels x0 up to x1, inside the surface */
    if (x0 >= x1) return; if (t->exn) { uint32_t *E = ex_row(t, y); for (int x = x0; x < x1; x++) E[x >> 5] &= ~(1u << (x & 31)); } uint32_t *D = t->bits + (size_t)y * t->bst; int i = x0 >> 5, j = (x1 - 1) >> 5; uint32_t a = 0xFFFFFFFFu << (x0 & 31), b = 0xFFFFFFFFu >> (31 - ((x1 - 1) & 31));
    if (i == j) { a &= b; D[i] = white ? D[i] | a : D[i] & ~a; return; }
    D[i] = white ? D[i] | a : D[i] & ~a; for (i++; i < j; i++) D[i] = white ? 0xFFFFFFFFu : 0; D[j] = white ? D[j] | b : D[j] & ~b;
}
/* a surface with alpha on a picture in bits, not stretched: 0 = it has more colours than solid black, white and, if third, one other (what was drawn so far is right) */
static int bit_layer(Surf *t, const Src *s, int X, int Y, int third) {
    int x0 = 0, y0 = 0, x1 = s->w, y1 = s->h; if (s->box) { x0 = s->box[0]; y0 = s->box[1]; x1 = s->box[2]; y1 = s->box[3]; }
    if (x0 + X < 0) x0 = -X; if (y0 + Y < 0) y0 = -Y; if (x1 + X > t->w) x1 = t->w - X; if (y1 + Y > t->h) y1 = t->h - Y; if (x0 >= x1) return 1;
    for (int y = y0; y < y1; y++) {
        const uint16_t *P = s->px + (size_t)y * ROW(s); const uint8_t *A = s->al + (size_t)y * ROW(s); uint32_t *D = t->bits + (size_t)(y + Y) * t->bst + ((x0 + X) >> 5), *E = t->ex + (D - t->bits), m = 0, v = 0, g = 0; int x = x0, j = (x0 + X) & 31;
#define FLUSH if (m) { *D = (*D & ~m) | v; if (t->exn) *E = (*E & ~m) | g; }
#define STEP(k) { x += k; j += k; if (j >= 32) { j -= 32; FLUSH D++; E++; m = v = g = 0; } }
        while (x < x1) {
            if (!((uintptr_t)(A + x) & 3) && x + 4 <= x1) {               /* four at a time where all are clear, or all solid black and white */
                uint32_t four = *(const Two *)(A + x); if (!four) { STEP(4) continue; }
                if (four == 0xFFFFFFFFu && j <= 28 && !((uintptr_t)(P + x) & 3)) {
                    uint32_t p = *(const Two *)(P + x), q = *(const Two *)(P + x + 2), p1 = p & 0x10001, q1 = q & 0x10001;
                    if (p == (p1 << 16) - p1 && q == (q1 << 16) - q1) { m |= 15u << j; v |= ((p1 | p1 >> 15 | q1 << 2 | q1 >> 13) & 15) << j; STEP(4) continue; }
                }
            }
            uint32_t a = A[x]; if (a) {
                uint32_t p = P[x], b = 1u << j; if (a != 255) return 0;
                if (p && p != 0xFFFF) { if (!third) return 0; if (!t->exn) { memset(t->ex, 0, (size_t)t->bst * t->h * 4); t->exn = 1; t->exc = (uint16_t)p; } else if (t->exc != p) return 0; g |= b; }
                m |= b; if (p) v |= b;
            }
            STEP(1)
        }
        FLUSH
#undef STEP
#undef FLUSH
    }
    return 1;
}
static inline void bit_dot(Surf *t, int x, int y, int white) { uint32_t *D = t->bits + (size_t)y * t->bst + (x >> 5), m = 1u << (x & 31); *D = white ? *D | m : *D & ~m; if (t->exn) ex_row(t, y)[x >> 5] &= ~m; }
/* Pictures in this form: for each row and each 32 pixels one word that tells which are solid and one that tells which are white. They are made when
 * first drawn and forgotten when a texture page goes. map: two bits per palette colour, 0 clear, 1 black, 2 white. */
typedef struct { const uint8_t *at; int w, h, st, flip; uint32_t map; uint32_t *b; size_t z; } Plane;       /* flip: 1 mirrored; 4 a quarter turn, +1 rows, +2 columns from the far end */
#define NPLANE 512
#define PLANES (512u << 10)                     /* most bytes kept */
static Plane *plane; static size_t planes;
static unsigned stamp_gen = 1;               /* another number whenever a plane is freed */
static void planes_drop(void) { stamp_gen++; if (planes) { for (int i = 0; i < NPLANE; i++) { free(plane[i].b); plane[i].b = 0; } planes = 0; } }
/* Large pictures that are mostly clear, such as a grid of thin lines: where their visible pixels are, row by row, so that the rest is not looked at in
 * every frame. Made when a picture is drawn for the third time; like the planes above, all are dropped when pictures are loaded or freed. */
#define NSPAN 16
#define SPANS (256 << 10)
typedef struct { const uint8_t *at; const uint32_t *tab; int w, h, st, seen; uint32_t *row; uint16_t *b; size_t z; } Span;      /* b: pairs first pixel, count; row y has the pairs row[y] to row[y+1] */
static Span span[NSPAN]; static size_t spans; static int span_put;
static void spans_drop(void) { for (int i = 0; i < NSPAN; i++) { free(span[i].row); free(span[i].b); span[i] = (Span){0}; } spans = 0; }
/* Small pictures, above all letters: a copy of their own with the rows one after the other, since on a wide page every row is a slow read, and which pixels
 * of each row are visible. Dropped together with the above. */
#define NSMALL 128
typedef struct { const uint8_t *at; const uint32_t *tab; int w, h, st; uint16_t see[32]; uint8_t p[512]; } Small;
static Small *small_; static int smalls;
static void small_drop(void) { if (smalls) for (int i = 0; i < NSMALL; i++) small_[i].at = 0; smalls = 0; }
static const Small *small_of(const uint8_t *at, const uint32_t *tab, int w, int h, int st) {
    if (w > 16 || h > 32 || w < 1 || h < 1 || (!small_ && !(small_ = calloc(NSMALL, sizeof *small_)))) return 0;
    Small *s = &small_[(((uint32_t)(uintptr_t)at ^ (uint32_t)w << 24) * 0x9E3779B1u) >> 25]; if (s->at == at && s->tab == tab && s->w == w && s->h == h && s->st == st) return s;
    s->at = at; s->tab = tab; s->w = w; s->h = h; s->st = st; smalls = 1; uint8_t *p = s->p;
    for (int y = 0; y < h; y++, p += w) { const uint8_t *R = at + (size_t)y * st; uint32_t m = 0; for (int x = 0; x < w; x++) { p[x] = R[x]; if (tab[R[x]] >> 16) m |= 1u << x; } s->see[y] = (uint16_t)m; }
    return s;
}
static size_t span_scan(const Span *s, uint16_t *b, uint32_t *row, size_t *seen) {
    size_t n = 0, vis = 0;
    for (int y = 0; y < s->h; y++) {
        const uint8_t *R = s->at + (size_t)y * s->st; if (row) row[y] = (uint32_t)n; int x = 0;
        while (x < s->w) {
            while (x < s->w && !(s->tab[R[x]] >> 16)) x++; if (x >= s->w) break;
            int from = x, to = x + 1; for (x++; x < s->w && x - to < 3; x++) if (s->tab[R[x]] >> 16) to = x + 1;      /* a gap of one or two clear pixels is not worth a new pair */
            if (b) { b[2 * n] = (uint16_t)from; b[2 * n + 1] = (uint16_t)(to - from); } n++; vis += (size_t)(to - from); x = to;
        }
    }
    if (row) row[s->h] = (uint32_t)n; if (seen) *seen = vis; return n;
}
static const Span *span_of(const uint8_t *at, const uint32_t *tab, int w, int h, int st) {
    if (w < 64 || w > 4096 || h > 4096 || w * h < 4096) return 0; Span *s = 0; for (int i = 0; i < NSPAN && !s; i++) if (span[i].at == at && span[i].w == w && span[i].h == h && span[i].tab == tab && span[i].st == st) s = &span[i];
    if (!s) { s = &span[span_put]; span_put = (span_put + 1) % NSPAN; free(s->row); free(s->b); spans -= s->z; *s = (Span){ at, tab, w, h, st, 1, 0, 0, 0 }; return 0; }
    if (s->b) return s; if (s->seen < 0 || ++s->seen < 3) return 0;
    s->seen = -1; size_t vis, n = span_scan(s, 0, 0, &vis), z = n * 4 + ((size_t)h + 1) * 4; if (vis * 3 + n * 8 > (size_t)w * h || spans + z > SPANS) return 0;       /* too much of it is visible */
    s->row = malloc(((size_t)h + 1) * 4); s->b = malloc(n * 4 + 4); if (!s->row || !s->b) { free(s->row); free(s->b); s->row = 0; s->b = 0; return 0; }
    span_scan(s, s->b, s->row, 0); s->z = z; spans += z; return s;
}
unsigned gx_tilegen; static void stretch_drop(void);
void gx_forget(Vm *vm) { gx_tilegen++; stamp_gen++; planes_drop(); stretch_drop(); spans_drop(); small_drop(); same.G = 0; Gfx *G = GX; if (G && G->fit) memset(G->fit, 0, (size_t)G->nfit * sizeof *G->fit); }
static const uint32_t *plane_of(const uint8_t *at, int w, int h, int st, int flip, uint32_t map) {
    if (!plane && !(plane = calloc(NPLANE, sizeof *plane))) return 0;
    uint32_t k = (((uint32_t)(uintptr_t)at ^ map << 7 ^ (uint32_t)flip ^ (uint32_t)w << 20 ^ (uint32_t)h << 25) * 0x9E3779B1u) >> 23; Plane *p, *put = 0;
    for (int i = 0; i < 4; i++) { p = &plane[(k + i) & (NPLANE - 1)]; if (!p->b) { put = p; break; } if (p->at == at && p->map == map && p->w == w && p->h == h && p->st == st && p->flip == flip) return p->b; }
    int ow = flip & 4 ? h : w, oh = flip & 4 ? w : h, n = (ow + 31) >> 5; size_t z = (size_t)n * oh * 8; if (z > PLANES / 4) return 0; if (planes + z > PLANES) { planes_drop(); put = 0; } if (!put) put = &plane[k];
    uint32_t *b = calloc(1, z); if (!b) return 0; if (put->b) { stamp_gen++; planes -= put->z; free(put->b); }
    *put = (Plane){ at, w, h, st, flip, map, b, z }; planes += z;
    if (flip & 4) {
        for (int y = 0; y < oh; y++, b += 2 * n) for (int x = 0; x < ow; x++) { int i = at[(size_t)(flip & 2 ? h - 1 - x : x) * st + (flip & 1 ? w - 1 - y : y)]; uint32_t c = i < 16 ? map >> 2 * i & 3 : 0; if (c) { b[2 * (x >> 5)] |= 1u << (x & 31); if (c == 2) b[2 * (x >> 5) + 1] |= 1u << (x & 31); } }
        return put->b;
    }
    for (int y = 0; y < h; y++, at += st, b += 2 * n) for (int x = 0; x < w; x++) { int i = at[flip ? w - 1 - x : x]; uint32_t c = i < 16 ? map >> 2 * i & 3 : 0; if (c) { b[2 * (x >> 5)] |= 1u << (x & 31); if (c == 2) b[2 * (x >> 5) + 1] |= 1u << (x & 31); } }
    return put->b;
}
static inline void bit_row(uint32_t *D, int bst, const uint32_t *P, int n, int X) {          /* n words of a picture; its first pixel goes to X, which may be outside */
    int s = X & 31, i = X >> 5;
    for (; n > 0; n--, i++, P += 2) {
        uint32_t m = P[0], v = P[1]; if (!m) continue;
        if ((unsigned)i < (unsigned)bst) D[i] = (D[i] & ~(m << s)) | v << s;
        if (s && (unsigned)(i + 1) < (unsigned)bst) { m >>= 32 - s; D[i + 1] = (D[i + 1] & ~m) | v >> (32 - s); }
    }
}
static inline void ex_cut(uint32_t *E, int bst, const uint32_t *P, int n, int X) {            /* the same place no longer has the third colour */
    int s = X & 31, i = X >> 5; for (; n > 0; n--, i++, P += 2) { uint32_t m = P[0]; if (!m) continue; if ((unsigned)i < (unsigned)bst) E[i] &= ~(m << s); if (s && (unsigned)(i + 1) < (unsigned)bst) E[i + 1] &= ~(m >> (32 - s)); }
}
/* rows of a picture one below the other; most are at most 32 pixels wide */
static void bit_rows(Surf *t, int y, int ye, const uint32_t *P, int k, int X) {
    int s = X & 31, i = X >> 5, bst = t->bst; uint32_t *D = t->bits + (size_t)y * bst, *E = t->exn ? ex_row(t, y) : 0; const uint32_t *Q = P;
    if (k == 1 && i >= 0 && i < bst && (!s || i + 1 < bst)) {
        D += i; if (!s) for (int r = y; r < ye; r++, P += 2, D += bst) D[0] = (D[0] & ~P[0]) | P[1];
        else for (int r = y, z = 32 - s; r < ye; r++, P += 2, D += bst) { uint32_t m = P[0], v = P[1], h; if (!m) continue; D[0] = (D[0] & ~(m << s)) | v << s; h = m >> z; if (h) D[1] = (D[1] & ~h) | v >> z; }
    } else for (int r = y; r < ye; r++, P += 2 * k, D += bst) bit_row(D, bst, P, k, X);
    if (E) for (int r = y; r < ye; r++, Q += 2 * k, E += bst) ex_cut(E, bst, Q, k, X);
}
/* Stretched pictures that come again in the same way, such as parts of the display around the game: the finished words of each row. b: for each row k words
 * of mask and k words of white; have: which rows are done. The first time only the key is kept */
#define NSTRETCH 8
static struct Stretch { const uint8_t *at; int sw, n, sh, k, h; int32_t u, du; uint32_t map, *b; uint8_t *have; } stretch[NSTRETCH]; static int stretch_put;
static void stretch_drop(void) { for (int i = 0; i < NSTRETCH; i++) { free(stretch[i].b); stretch[i] = (struct Stretch){0}; } }
static struct Stretch *stretch_of(const uint8_t *at, int sw, int h, int32_t u, int32_t du, int n, int sh, int k, uint32_t map) {
    if (h > 256 || h * k > 2048) return 0;
    for (int i = 0; i < NSTRETCH; i++) { struct Stretch *p = &stretch[i]; if (p->at == at && p->u == u && p->du == du && p->n == n && p->sh == sh && p->h == h && p->map == map && p->sw == sw) { if (!p->b) { p->b = calloc(1, (size_t)h * k * 8 + (size_t)h); if (p->b) p->have = (uint8_t *)(p->b + (size_t)h * k * 2); } return p->b ? p : 0; } }
    struct Stretch *p = &stretch[stretch_put]; stretch_put = (stretch_put + 1) % NSTRETCH; free(p->b); *p = (struct Stretch){ at, sw, n, sh, k, h, u, du, map, 0, 0 }; return 0;
}
/* the palette as two bits per colour; 0 = has other colours */
static int bit_map(const uint32_t *tab, int n, uint32_t *map) {
    if (n < 1 || n > 16) return 0; uint32_t m = 0; for (int i = 0; i < n; i++) if (tab[i] >> 16) { int c = pure(tab[i]); if (!c) return 0; m |= (uint32_t)c << 2 * i; } *map = m; return 1;
}
/* The application surface in screen memory: each of the buffers keeps its old picture, so clearing it means only what was drawn on since its last clear.
 * That is remembered for 64 bands of rows. ok: the bands are right and the rest has the colour col. While now points to a buffer, flat of the surface says
 * the same (flat is 0 after anything that does not report where it drew). */
static struct Track { uint16_t *px; int w, h, st, step, ok; unsigned plate; uint16_t col, x0[64], x1[64]; } track[4], *now; static int trturn;
void gx_track(Gfx *G) { gx_fold();          /* call after the surface was put elsewhere: what is drawn from now on belongs to that buffer */
    Surf *s = &G->surf[0]; if (now && s->px != now->px) { now->ok = s->flat; now = 0; if (!s->al) s->flat = 0; } if (now || G->own != s || s->al) return;
    for (int i = 0; i < 4; i++) if (track[i].px == s->px) { struct Track *k = now = &track[i]; s->flat = k->ok && k->w == s->w && k->h == s->h && k->st == s->st; s->fal = 255; s->fcol = k->col; k->ok = 0; }
}
void gx_track_end(Gfx *G) { gx_fold(); if (!shnow && !gfx_skip && G->back.st) for (int i = 0; i < 3; i++) if (shadow[i].px == G->back.px) shadow[i].ok = 0; if (shnow) { shnow->ok = same.G == G && same.D == shnow->px; shnow = 0; } }         /* the picture is finished */
static void track_drop(Gfx *G) { for (int i = 0; i < 4; i++) track[i].ok = 0; for (int i = 0; i < 3; i++) shadow[i].ok = 0; shnow = 0; if (now) { now = 0; if (!G->surf[0].al) G->surf[0].flat = 0; } }
static void bands_new(struct Track *k) { memset(k->x0, 0xFF, sizeof k->x0); memset(k->x1, 0, sizeof k->x1); }
static int clear_known(Gfx *G, Surf *t, uint16_t c) {
    if (t != &G->surf[0] || G->own != t || t->al || !t->st || t->w > 65535 || t->h < 1) return 0; struct Track *k = 0; if (now && now->px != t->px) return 0;
    for (int i = 0; i < 4; i++) if (track[i].px == t->px) k = &track[i]; if (!k) { k = &track[trturn]; trturn = (trturn + 1) % 4; k->px = t->px; k->ok = 0; }
    int part = (now == k ? t->flat : k->ok) && k->w == t->w && k->h == t->h && k->st == t->st && k->col == c && !k->plate; k->w = t->w; k->h = t->h; k->st = t->st; k->col = c; k->plate = 0; k->step = (t->h + 63) >> 6; k->ok = 0;
    for (int y = 0; y < t->h; y++) { int a = 0, b = t->w; if (part) { a = k->x0[y / k->step]; b = k->x1[y / k->step]; if (a >= b) { y += k->step - 1; continue; } } fill16(t->px + (size_t)y * t->st + a, c, (size_t)(b - a)); }
    bands_new(k); now = k; t->flat = 1; t->fcol = c; t->fal = 255; return 1;
}
/* a surface with alpha remembers what was drawn on since it was cleared */
static void grow(Surf *t, int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > t->w) x1 = t->w; if (y1 > t->h) y1 = t->h; if (x0 >= x1 || y0 >= y1) return;
    if (!t->al) { if (!now || now->px != t->px) { t->flat = 0; return; } for (int i = y0 / now->step, e = (y1 - 1) / now->step; i <= e; i++) { if (x0 < now->x0[i]) now->x0[i] = (uint16_t)x0; if (x1 > now->x1[i]) now->x1[i] = (uint16_t)x1; } return; }
    int *b = t->box; if (b[0] >= b[2]) { b[0] = x0; b[1] = y0; b[2] = x1; b[3] = y1; return; } if (x0 < b[0]) b[0] = x0; if (y0 < b[1]) b[1] = y0; if (x1 > b[2]) b[2] = x1; if (y1 > b[3]) b[3] = y1;
}

void gx_mark(Surf *t, int x0, int y0, int x1, int y1) { if (t->flat) grow(t, x0, y0, x1, y1); }
/* rows that begin at (ox, oy) in a picture of the size of t, going on at its left and upper edge after the right and lower one */
static void copy16(uint16_t *D, const uint16_t *R, size_t n) {
    if (n && (uintptr_t)D & 2) { *D++ = *R++; n--; } if (!((uintptr_t)R & 2)) { memcpy(D, R, n * 2); return; } if (n < 4) { while (n--) *D++ = *R++; return; }
    const Two *r = (const Two *)(R - 1); Two *d = (Two *)D; uint32_t v = *r++ >> 16; size_t m = 0;
    for (; m + 9 <= n; m += 8, r += 4, d += 4) { uint32_t a = r[0], b = r[1], c = r[2], e = r[3]; d[0] = v | a << 16; d[1] = a >> 16 | b << 16; d[2] = b >> 16 | c << 16; d[3] = c >> 16 | e << 16; v = e >> 16; }
    for (; m < n; m++) D[m] = R[m];
}
/* id: another number for every other plate or place. A buffer of screen memory that had the same one below its last picture needs only what was drawn over */
void gx_from_plate(Gfx *G, Surf *t, const uint16_t *p, int ox, int oy, unsigned id) { gx_fold();
    same.G = 0; t->bit = 0; t->exn = 0; if (t->bits) t->wait = 8; struct Track *k = 0; int part = 0;
    if (t == &G->surf[0] && G->own == t && !t->al && t->st && t->w <= 65535 && t->h > 0 && (!now || now->px == t->px)) {
        for (int i = 0; i < 4; i++) if (track[i].px == t->px) k = &track[i]; if (!k) { k = &track[trturn]; trturn = (trturn + 1) % 4; k->px = t->px; k->ok = 0; }
        part = (now == k ? t->flat : k->ok) && k->w == t->w && k->h == t->h && k->st == t->st && k->plate == id; k->w = t->w; k->h = t->h; k->st = t->st; k->plate = id; k->step = (t->h + 63) >> 6; k->ok = 0;
    }
    for (int y = 0; y < t->h; y++) {
        int a = 0, b = t->w, e = t->w - ox; if (part) { a = k->x0[y / k->step]; b = k->x1[y / k->step]; if (a >= b) { y += k->step - 1; continue; } }
        const uint16_t *R = p + (size_t)(oy + y < t->h ? oy + y : oy + y - t->h) * t->w; uint16_t *D = t->px + (size_t)y * ROW(t);
        if (a < e) copy16(D + a, R + ox + a, (size_t)((b < e ? b : e) - a)); if (b > e) { if (a < e) a = e; copy16(D + a, R + (a - e), (size_t)(b - a)); }
    }
    if (k) { bands_new(k); now = k; t->flat = 1; t->fal = 255; } else t->flat = 0;
}
/* n pixels, each of the source twice; half: the first one is the second of its pair */
static void row_twice(uint16_t *D, const uint8_t *R, int n, int half, const uint32_t *tab) {
#define ONE { uint32_t p = tab[*R++]; if (p >= 0xFF0000) *D = (uint16_t)p; else if (p >> 16) *D = mix565(*D, (uint16_t)p, p >> 16); D++; n--; }
    if (half && n > 0) ONE
    int odd = ((uintptr_t)D & 2) != 0;
    for (; n >= 2; n -= 2, D += 2) {
        if (n >= 8 && !((uintptr_t)R & 3)) {                            /* four times the same transparent colour: large parts of tiles are empty */
            const uint32_t __attribute__((may_alias)) *w = (const void *)R; uint32_t k = *w; if (k == (k & 255) * 0x01010101u && !(tab[k & 255] >> 16)) { do { w++; n -= 8; D += 8; } while (n >= 8 && *w == k); R = (const uint8_t *)w; if (n < 2) break; }
        }
        uint32_t p = tab[*R++]; if (p >= 0xFF0000) { if (odd) D[0] = D[1] = (uint16_t)p; else *(Two *)D = (p & 0xFFFF) * 0x10001u; }
        else if (p >> 16) { D[0] = mix565(D[0], (uint16_t)p, p >> 16); D[1] = mix565(D[1], (uint16_t)p, p >> 16); }
    }
    if (n > 0) ONE
#undef ONE
}
/* n pixels of one row of the target from (x, y); u, v: place in the source in 1/65536 pixels. All of them are inside */
/* a solid picture, everywhere equally transparent, on a solid one: mix565 written out for a whole row, k: the 32 steps. A large part of such layers is often black on black */
static void row_fade(uint16_t *D, const uint16_t *R, int n, uint32_t u, uint32_t du, uint32_t k) {
    if (!k) return; const uint32_t M = 0x07E0F81F, o = 32 - k; uint32_t at = ~0u, S = 0;
    for (int i = 0; i < n; i++, u += du) {
        uint32_t q = u >> 16; if (q != at) { at = q; S = R[q]; S = ((S | S << 16) & M) * k; }
        uint32_t d = D[i]; if (!(d | S)) continue; d = (d | d << 16) & M; d = (d * o + S) >> 5 & M; D[i] = (uint16_t)(d | d >> 16);
    }
}
/* the same with a colour: tint565 for each value of red, green and blue, times k, at its place in the sum */
static void row_fade_col(uint16_t *D, const uint16_t *R, int n, uint32_t u, uint32_t du, uint32_t k, uint32_t col) {
    static uint32_t tr[32], tg[64], tb[32], hc = ~0u, hk; if (!k) return;
    if (hc != col || hk != k) { hc = col; hk = k; for (uint32_t i = 0; i < 64; i++) { if (i < 32) { tr[i] = (i * (col & 255) / 255 << 11) * k; tb[i] = i * (col >> 16 & 255) / 255 * k; } tg[i] = (i * (col >> 8 & 255) / 255 << 21) * k; } }
    const uint32_t M = 0x07E0F81F, o = 32 - k; uint32_t at = ~0u, S = 0;
    for (int i = 0; i < n; i++, u += du) {
        uint32_t q = u >> 16; if (q != at) { at = q; q = R[q]; S = tr[q >> 11] + tg[q >> 5 & 63] + tb[q & 31]; }
        uint32_t d = D[i]; if (!(d | S)) continue; d = (d | d << 16) & M; d = (d * o + S) >> 5 & M; D[i] = (uint16_t)(d | d >> 16);
    }
}
/* a blended row in which neighbours are often the same: what was there, what comes and so the result */
static void row_same(Gfx *G, const Src *s, size_t row, const uint32_t *tab, uint16_t *D, uint8_t *A, int n, int32_t u, int32_t du, uint32_t col, uint32_t al, int plain, int mode) {
    const uint8_t *I = s->idx ? s->idx + row : 0, *M = s->al ? s->al + row : 0; const uint16_t *R = I ? 0 : s->px + row; uint32_t raw = ~0u, p = 0, was = 0, od = 0, oa = 0; int have = 0;
    for (int i = 0; i < n; i++, u += du) {
        int k = u >> 16; uint32_t q = I ? tab[I[k]] : (uint32_t)(M ? M[k] : 255) << 16 | R[k];
        if (q != raw) { raw = q; p = I || plain ? q : tint565(q, col, al, G->fog, G->fogcol); have = 0; }
        if (!(p >> 16)) continue; uint32_t d = D[i] | (A ? (uint32_t)A[i] << 16 : 0); if (have && d == was) { D[i] = (uint16_t)od; if (A) A[i] = (uint8_t)oa; continue; }
        put(D + i, A ? A + i : 0, p, mode); was = d; od = D[i]; oa = A ? A[i] : 0; have = 1;
    }
}
static void line_put(Gfx *G, const Src *s, Surf *t, const uint32_t *tab, uint32_t map, int x, int y, int n, int32_t u, int32_t v, int32_t du, int32_t dv, uint32_t col, uint32_t al, int plain) {
        if (t->bit) { uint32_t *D = t->bits + (size_t)y * t->bst; for (; n > 0; n--, x++, u += du, v += dv) { int i = s->idx[(size_t)(v >> 16) * s->w + (u >> 16)]; uint32_t c = i < 16 ? map >> 2 * i & 3 : 0, m = 1u << (x & 31); if (c == 2) D[x >> 5] |= m; else if (c) D[x >> 5] &= ~m; if (c && t->exn) ex_row(t, y)[x >> 5] &= ~m; } return; }
        int mode = G->mode; uint16_t *D = t->px + y * ROW(t) + x; uint8_t *A = t->al ? t->al + y * ROW(t) + x : 0;
        if (G->run) { shade(G, s, D, A, x, y, n, u, v, du, dv); return; }
        if (!dv) {
            size_t row = (size_t)(v >> 16) * ROW(s);
            if (s->idx) {
                const uint8_t *R = s->idx + row;
                if (!A && !mode) {
                    if (du == 65536) { if (n >= 16) row8_long(D, R + (u >> 16), n, tab); else row8(D, R + (u >> 16), 1, n, tab); }
                    else if (u >> 16 == (int)((u + (int64_t)du * (n - 1)) >> 16)) { uint32_t p = tab[R[u >> 16]]; if (p >> 16) row_put(D, 0, p, n, 0); }          /* one pixel of the source all the way, as in boxes made of a single pixel */
                    else if (du == 32768) row_twice(D, R + (u >> 16), n, u >> 15 & 1, tab);
                    else for (int i = 0; i < n; i++, u += du) { uint32_t p = tab[R[u >> 16]]; if (p >= 0xFF0000) D[i] = (uint16_t)p; else if (p >> 16) D[i] = mix565(D[i], (uint16_t)p, p >> 16); }
                } else row_same(G, s, row, tab, D, A, n, u, du, col, al, plain, mode);
                return;
            }
            if(s->px && !s->rgba && plain && !mode && (s->al || A)){
                const uint16_t *R=s->px+row;
                const uint8_t *mask=s->al?s->al+row:0;
                if(du==65536){int x0=u>>16; row_plain(D,A,R+x0,mask?mask+x0:0,n);}
                else if(mask && !A) d8_stretch(D,R,mask,n,(uint32_t)u,(uint32_t)du);
                else if(!mask && !A){
                    if(du==32768){                                      /* twice as wide: each pixel two times */
                        const uint16_t *q=R+(u>>16); int i=0; if((u>>15&1)&&n>0) D[i++]=*q++;
                        if(!((uintptr_t)(D+i)&2)) for(;i+2<=n;i+=2){uint32_t p=*q++; *(uint32_t __attribute__((may_alias))*)(void*)(D+i)=p|p<<16;} else for(;i+2<=n;i+=2){uint16_t p=*q++;D[i]=p;D[i+1]=p;}
                        if(i<n) D[i]=*q;
                    } else for(int i=0;i<n;i++,u+=du) D[i]=R[u>>16];
                }
                else for(int i=0;i<n;i++,u+=du){
                    int k=u>>16;unsigned a=mask?mask[k]:255;
                    if(a==255){D[i]=R[k];if(A)A[i]=255;}
                    else if(a)put(D+i,A?A+i:0,(a<<16)|R[k],0);
                }
                return;
            }
            if (s->px && !s->al && plain && !A && !mode) { const uint16_t *R = s->px + row; if (du == 65536) memcpy(D, R + (u >> 16), n * 2); else for (int i = 0; i < n; i++, u += du) D[i] = R[u >> 16]; return; }
            if (s->px && !s->al && !s->rgba && !A && !mode && !G->fog && al < 255) { if (col == 0xFFFFFF) row_fade(D, s->px + row, n, (uint32_t)u, (uint32_t)du, (al + 4) >> 3); else row_fade_col(D, s->px + row, n, (uint32_t)u, (uint32_t)du, (al + 4) >> 3, col); return; }
            if (s->px && !s->rgba && !(s->al && du == 65536)) { row_same(G, s, row, tab, D, A, n, u, du, col, al, plain, mode); return; }
            if (s->px && s->al && !s->rgba && du == 65536) {            /* a layer that is mostly empty, blended in some way: nothing happens where it is transparent */
                const uint16_t *R = s->px + row + (u >> 16); const uint8_t *m = s->al + row + (u >> 16);
                for (int i = 0; i < n; i++) {
                    if (!m[i]) { if (!((uintptr_t)(m + i) & 3)) while (i + 8 <= n && !*(const uint32_t __attribute__((may_alias)) *)(const void *)(m + i + 4) && !*(const uint32_t __attribute__((may_alias)) *)(const void *)(m + i)) i += 4; continue; }
                    uint32_t p = (uint32_t)m[i] << 16 | R[i]; if (!plain) p = tint565(p, col, al, G->fog, G->fogcol); put(D + i, A ? A + i : 0, p, mode);
                }
                return;
            }
        }
        for (int i = 0; i < n; i++, u += du, v += dv) {
            size_t q = (size_t)(v >> 16) * ROW(s) + (u >> 16);
            uint32_t p = s->idx ? tab[s->idx[q]] : s->rgba ? tinted(s->rgba[q], col, al, G->fog, G->fogcol) : tint565((uint32_t)(s->al ? s->al[q] : 255) << 16 | s->px[q], col, al, G->fog, G->fogcol);
            put(D + i, A ? A + i : 0, p, mode);
        }
}
/* A picture that was drawn on a surface in bits before, whole, not stretched or turned, white on black: its finished words, found by its entry in the file.
 * uses: after some drawings the long way is taken once, so that the picture file sees that the picture is still needed */
static struct Stamp { uint32_t tp; unsigned gen; const uint32_t *P; int w, h, k, uses; float tx, ty; int flip; } stamp[256], stamp_now;
static struct Stamp *stamp_at(uint32_t tp, int flip) { return &stamp[((tp >> 2) * 0x9E3779B1u >> 24) ^ (unsigned)flip]; }
static inline int stampable(const Gfx *G, const Surf *t, float xs, float ys, float rot, uint32_t col, float alpha) {
    return t && t->bit && t != &G->back && !G->shd && !G->run && !G->mode && !G->fog && rot == 0 && ys == 1 && (xs == 1 || xs == -1) && (col & 0xFFFFFF) == 0xFFFFFF && alpha >= 1 && G->xf.sx == 1 && G->xf.sy == 1;
}
int gx_stamp(Gfx *G, int i, float fr, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha) {        /* 1 = done */
    Surf *t = G->tgt; if (!stampable(G, t, xs, ys, rot, col, alpha)) return 0; uint32_t tp = gx_frame(G, i, fr); if (!tp) return 0;
    struct Stamp *s = stamp_at(tp, xs < 0); if (s->tp != tp || s->gen != stamp_gen || s->flip != (xs < 0) || ++s->uses > 40) return 0;
    float px = (s->tx - (float)G->g->spr[i].ox) * xs, py = s->ty - (float)G->g->spr[i].oy, e = (x + px) + G->xf.dx, f = (y + py) + G->xf.dy; if (!(e > -20000 && e < 20000 && f > -20000 && f < 20000)) return 0;
    int X = xs > 0 ? iceil(e - 0.5f) : iceil(e - (float)s->w - 0.5f), Y = iceil(f - 0.5f), y0 = Y < 0 ? 0 : Y, ye = Y + s->h > t->h ? t->h : Y + s->h; same.G = 0; under = -1;
    if (X + s->w <= 0 || X >= t->w || y0 >= ye) return 1; bit_rows(t, y0, ye, s->P + (size_t)(y0 - Y) * 2 * s->k, s->k, X); return 1;
}
/* draw source pixels [u0, u0+uw) x [v0, v0+vh); (u, v) relative to that corner lands at (a u + b v + e, c u + d v + f) on the target */
void gx_quad(Gfx *G, const Src *s, float u0, float v0, float uw, float vh, float a, float b, float c, float d, float e, float f, uint32_t col, float alpha) { if(skip_output(G))return;
    Surf *t = G->tgt; if (!t || !t->px) return;
    const int layer = b == 0 && c == 0 && alpha < 1 && s->px && !s->al && !s->idx && !s->rgba && !s->bits && !t->al && !G->run && !G->shd && !G->fog && !G->mode && (col & 0xFFFFFF) == 0xFFFFFF; if (!layer) gx_fold();
    if (G->shd && !G->inshd && shd_quad(G, s, u0, v0, uw, vh, a, b, c, d, e, f, col, alpha)) return;
    if (G->run) d8_gen++;
    Surf *bits = gx_bitsrc(G, s);
    if (bits && a == 1 && d == 1 && b == 0 && c == 0 && u0 == 0 && v0 == 0 && uw == s->w && vh == s->h && e == (int)e && f == (int)f && !G->mode && !t->al) {
        int X = (int)e, Y = (int)f, white = !G->run && !G->fog && alpha >= 1 && (col & 0xFFFFFF) == 0xFFFFFF;
        if (t == &G->back && G->cropx && X == -G->cropx && !Y && s->w == G->fullw && s->h == t->h && !t->bit && (G->run == 2 || white)) {      /* the middle part of it to the screen, in two colours */
            uint32_t k[2] = { 0xFF0000, 0xFFFFFF }; if (G->run) shd_two(G, k);
            uint32_t ek = bits->exc | 0xFF0000u; if (bits->exn && G->run) ek = shd_one(G, bits->exc);
            if (k[0] >= 0xFF0000 && k[1] >= 0xFF0000 && ek >= 0xFF0000) {
                if (bits->exn) { late = 0; same.G = 0; t->flat = 0; expand_from(t->px, ROW(t), s->bits, s->bst, G->cropx, t->w, t->h, k[0] & 0xFFFF, k[1] & 0xFFFF); ex_put(t->px, ROW(t), bits->ex, bits->bst, G->cropx, t->w, t->h, (uint16_t)ek); return; }
                int clean = late; late = 0; if (same.G == G && same.D == t->px && same.c0 == k[0] && same.c1 == k[1]) return; same.G = G; same.D = t->px; same.c0 = k[0]; same.c1 = k[1];
                t->flat = 0; expand_screen(t, s->bits, s->bst, G->cropx, k[0] & 0xFFFF, k[1] & 0xFFFF, clean); return;
            }
        }
        if (white && !bits->exn && t != &G->back && X >= 0 && Y >= 0 && X + s->w <= t->w && Y + s->h <= t->h) {       /* one surface on another, all of it inside */
            same.G = 0; t->flat = 0;
            if (!t->bit) { expand(t->px + (size_t)Y * ROW(t) + X, ROW(t), s->bits, s->bst, s->w, s->h, 0, 0xFFFF); return; }
            { int sh = X & 31, j0 = X >> 5, j1 = (X + s->w - 1) >> 5, nr = (s->w + 31) >> 5; uint32_t first = 0xFFFFFFFFu << sh, last = 0xFFFFFFFFu >> (31 - ((X + s->w - 1) & 31)); const uint32_t *R = s->bits; uint32_t *D = t->bits + (size_t)Y * t->bst + j0; int q = j1 - j0;
              for (int y = 0; y < s->h; y++, R += s->bst, D += t->bst) {
                  if (!q) { uint32_t m = first & last; D[0] = (D[0] & ~m) | (R[0] << sh & m); }          /* q <= nr, so the words between the ends are all there */
                  else if (sh) {
                      uint32_t r = R[0], c = r >> (32 - sh); D[0] = (D[0] & ~first) | r << sh; int i = 1; for (; i < q; i++) { r = R[i]; D[i] = r << sh | c; c = r >> (32 - sh); }
                      r = c | (q < nr ? R[q] << sh : 0); D[q] = (D[q] & ~last) | (r & last);
                  } else { for (int i = 0; i < q; i++) D[i] = R[i]; D[q] = (D[q] & ~last) | (R[q] & last); }
                  if (t->exn) { uint32_t *E = t->ex + (D - t->bits); if (!q) E[0] &= ~(first & last); else { E[0] &= ~first; for (int i = 1; i < q; i++) E[i] = 0; E[q] &= ~last; } }
              } return; }
        }
    }
    if (bits && !bits->exn && !t->al && !t->bit && !G->mode && a == 1 && d == 1 && b == 0 && c == 0 && e == 0 && f == 0 && u0 == 0 && v0 == 0 && uw == t->w && vh == t->h && s->w == t->w && s->h == t->h && (G->run == 2 || (!G->run && !G->fog && alpha >= 1 && (col & 0xFFFFFF) == 0xFFFFFF))) {
        uint32_t k[2] = { 0xFF0000, 0xFFFFFF }; if (G->run) shd_two(G, k);
        if (k[0] >= 0xFF0000 && k[1] >= 0xFF0000) {                       /* a copy of all of it in two colours */
            int clean = late; if (t == &G->back) { late = 0; if (same.G == G && same.D == t->px && same.c0 == k[0] && same.c1 == k[1]) return; same.G = G; same.D = t->px; same.c0 = k[0]; same.c1 = k[1]; } else same.G = 0;
            t->flat = 0; if (t == &G->back) expand_screen(t, s->bits, s->bst, 0, k[0] & 0xFFFF, k[1] & 0xFFFF, clean); else expand(t->px, ROW(t), s->bits, s->bst, t->w, t->h, k[0] & 0xFFFF, k[1] & 0xFFFF); return;
        }
    }
    if (bits) gx_plain(bits);
    same.G = 0;
    if (late && t == &G->back) {
        int all = a == 1 && d == 1 && b == 0 && c == 0 && e <= 0 && f <= 0 && e == (int)e && f == (int)f && u0 >= 0 && v0 >= 0 && u0 == (int)u0 && v0 == (int)v0 && uw == (int)uw && vh == (int)vh && e + uw >= t->w && f + vh >= t->h && u0 + uw <= s->w && v0 + vh <= s->h && s->px && !s->al && !s->rgba && !s->idx && !G->mode;
        if (all && G->run == 2) { late = 0; under = 0; } else if (all && !G->run && !G->fog && alpha >= 1 && (col & 0xFFFFFF) == 0xFFFFFF) late = 0; else d8_clear_now(G);
    } else under = -1;
    if (!G->run) under = -1;
    float det = a * d - b * c; if (!(fabsf(det) > 1e-9f) || !(alpha > 0) || !(uw > 0) || !(vh > 0)) return;
    if (u0 < 0) { e -= a * u0; f -= c * u0; uw += u0; u0 = 0; } if (v0 < 0) { e -= b * v0; f -= d * v0; vh += v0; v0 = 0; }
    if (u0 + uw > s->w) uw = s->w - u0; if (v0 + vh > s->h) vh = s->h - v0; if (!(uw > 0) || !(vh > 0)) return;
    if (alpha > 1) alpha = 1; uint32_t al = (uint32_t)(alpha * 255 + 0.5f); if (!al) return; col &= 0xFFFFFF; int mode = G->mode, plain = col == 0xFFFFFF && al == 255 && !G->fog;
    if (s->box && !G->run && s->box[0] >= s->box[2]) return;          /* nothing on it */
    const uint32_t *tab = s->tab; uint32_t map = 0;
    if (s->idx && !plain) {
        if (G->ctab != tab || G->ccol != col || G->cacol != (al | (uint32_t)G->fog << 8)) { for (int i = 0; i < s->npal; i++) G->tint[i] = tinted(s->pal[i], col, al, G->fog, G->fogcol); G->ctab = tab; G->ccol = col; G->cacol = al | (uint32_t)G->fog << 8; }
        tab = G->tint;
    }
    if (t->bit && !G->run && plain && !mode && s->px && s->al && !s->rgba && !s->idx && !s->bits && a == 1 && d == 1 && b == 0 && c == 0 && u0 == 0 && v0 == 0 && uw == s->w && vh == s->h && e == (int)e && f == (int)f && e > -8192 && e < 8192 && f > -8192 && f < 8192 && bit_layer(t, s, (int)e, (int)f, t == &G->surf[0])) { t->flat = 0; return; }
    if (layer && t->bit && !t->exn && uw * vh * fabsf(det) > 4000) {      /* a layer on a picture that is still all black or all white */
        size_t i = 0, z = (size_t)t->bst * t->h; uint32_t v = t->bits[0]; if (v + 1 < 2) while (i < z && t->bits[i] == v) i++; if (i == z) { gx_plain(t); if (fold_fits(G, t)) fold_start(t, v ? 0xFFFF : 0); }
    }
    if (t->bit && (G->run || mode || !s->idx || !bit_map(tab, s->npal, &map))) gx_plain(t);
    if (b == 0 && c == 0 && d == 1 && (a == 1 || a == -1) && s->idx && !t->al && !mode && !G->run && u0 == (int)u0 && v0 == (int)v0 && uw == (int)uw && vh == (int)vh && e > -20000 && e < 20000 && f > -20000 && f < 20000) {
        int w = (int)uw, h = (int)vh, step = (int)a, X = step > 0 ? iceil(e - 0.5f) : iceil(e - uw - 0.5f), Y = iceil(f - 0.5f), x = X < 0 ? 0 : X, y = Y < 0 ? 0 : Y, xe = X + w > t->w ? t->w : X + w, ye = Y + h > t->h ? t->h : Y + h; if (x >= xe) return;
        if (t->bit) {
            if (y >= ye) return; const uint32_t *P = plane_of(s->idx + (size_t)(int)v0 * s->w + (int)u0, w, h, s->w, step < 0, map); int k = (w + 31) >> 5;
            if (P) { stamp_now.P = P; stamp_now.w = w; stamp_now.h = h; stamp_now.k = k; bit_rows(t, y, ye, P + (size_t)(y - Y) * 2 * k, k, X); return; }
        }
        if (!t->bit) {
        if (t->flat) grow(t, x, y, xe, ye);
        const Small *L = step > 0 && w <= 16 && y < ye ? small_of(s->idx + (size_t)(int)v0 * s->w + (int)u0, s->tab, w, h, s->w) : 0;
        if (L) {
            const int c0 = x - X; const uint32_t in = 0xFFFFu >> (16 - (xe - x)); const uint8_t *R = L->p + (size_t)(y - Y) * w + c0; uint16_t *D = t->px + y * ROW(t) + x;
            for (const uint16_t *m = L->see + (y - Y); y < ye; y++, R += w, D += ROW(t)) {
                uint32_t b = *m++ >> c0 & in; const uint8_t *r = R; uint16_t *d = D;
                for (; b; b >>= 1, r++, d++) if (b & 1) { uint32_t p = tab[*r]; if (__builtin_expect(p >= 0xFF0000, 1)) *d = (uint16_t)p; else if (p >> 16) *d = mix565(*d, (uint16_t)p, p >> 16); }
            }
            return;
        }
        const uint8_t *R = s->idx + (size_t)((int)v0 + y - Y) * s->w + (int)u0 + (step > 0 ? x - X : w - 1 - (x - X)); uint16_t *D = t->px + y * ROW(t) + x;
        const Span *S = step > 0 && plain && y < ye ? span_of(s->idx + (size_t)(int)v0 * s->w + (int)u0, tab, w, h, s->w) : 0;
        if (S) {
            const int c0 = x - X, c1 = xe - X; R -= c0; D -= c0;
            for (; y < ye; y++, R += s->w, D += ROW(t)) for (const uint16_t *q = S->b + 2 * (size_t)S->row[y - Y], *qe = S->b + 2 * (size_t)S->row[y - Y + 1]; q < qe; q += 2) {
                int i = q[0], i1 = i + q[1]; if (i < c0) i = c0; if (i1 > c1) i1 = c1; if (i1 - i >= 16) row8_long(D + i, R + i, i1 - i, tab); else for (; i < i1; i++) { uint32_t p = tab[R[i]]; if (__builtin_expect(p >= 0xFF0000, 1)) D[i] = (uint16_t)p; else if (p >> 16) D[i] = mix565(D[i], (uint16_t)p, p >> 16); }
            }
            return;
        }
        if (step > 0 && xe - x >= 16) for (; y < ye; y++, R += s->w, D += ROW(t)) row8_long(D, R, xe - x, tab); else if (step > 0) for (; y < ye; y++, R += s->w, D += ROW(t)) row8(D, R, 1, xe - x, tab); else for (; y < ye; y++, R += s->w, D += ROW(t)) row8(D, R, -1, xe - x, tab);
        return; }
    }
    /* D12: a quarter turn on a picture in bits. The middles of the pixels have to be well inside those of the source, so that the general way below would find the same ones */
    if (t->bit && !t->al && a < 1e-6f && a > -1e-6f && d < 1e-6f && d > -1e-6f && fabsf(fabsf(b) - 1) < 1e-6f && fabsf(fabsf(c) - 1) < 1e-6f && u0 == (int)u0 && v0 == (int)v0 && uw == (int)uw && vh == (int)vh && e > -8000 && e < 8000 && f > -8000 && f < 8000) {
        float fe = e - 0.5f - floorf(e - 0.5f), ff = f - 0.5f - floorf(f - 0.5f); const uint32_t *P; int w = (int)uw, h = (int)vh, turn = 4 | (c < 0) | (b < 0) << 1;
        if (fe > 0.05f && fe < 0.95f && ff > 0.05f && ff < 0.95f && (P = plane_of(s->idx + (size_t)(int)v0 * s->w + (int)u0, w, h, s->w, turn, map))) {
            int z = (h + 31) >> 5, X = iceil(e - 0.5f) - (b < 0 ? h : 0), Y = iceil(f - 0.5f) - (c < 0 ? w : 0), y = Y < 0 ? 0 : Y, ye = Y + w > t->h ? t->h : Y + w;
            if (y < ye) bit_rows(t, y, ye, P + (size_t)(y - Y) * 2 * z, z, X);
            return;
        }
    }
    float ia = d / det, ib = -b / det, ic = -c / det, id = a / det, ylo = f, yhi = f, k;
#define EDGE(q) k = q; if (k < ylo) ylo = k; if (k > yhi) yhi = k;
    EDGE(f + c * uw) EDGE(f + d * vh) EDGE(f + c * uw + d * vh)
    if (!(yhi > 0) || !(ylo < t->h)) return;
    int y0 = ylo < 0 ? 0 : iceil(ylo - 0.5f), y1 = yhi > t->h ? t->h : iceil(yhi - 0.5f);
    int32_t du = (int32_t)(ia * 65536), dv = (int32_t)(ic * 65536), U0 = (int32_t)(u0 * 65536), V0 = (int32_t)(v0 * 65536);
    float iia = ia ? 1 / ia : 0, iic = ic ? 1 / ic : 0; int32_t Um = (int32_t)(uw * 65536), Vm_ = (int32_t)(vh * 65536);
    if (t->flat) { float l = e, r = e, q; for (int i = 1; i < 4; i++) { q = e + (i & 1 ? a * uw : 0) + (i & 2 ? b * vh : 0); if (q < l) l = q; if (q > r) r = q; } grow(t, l < 1 ? 0 : l > t->w ? t->w : (int)l - 1, y0, r > t->w - 2 ? t->w : r < 0 ? 0 : (int)r + 2, y1); }
    const int *box = G->run ? 0 : s->box;
    if (b == 0 && c == 0) {                 /* not turned: every row begins at the same place and has the same length */
        float bu = ia * (0.5f - e), lo = 0, hi = (float)t->w; if (fabsf(ia) < 1e-6f) { if (bu < 0 || bu >= uw) return; } else { float p = -bu * iia, q = (uw - bu) * iia; if (p > q) { k = p; p = q; q = k; } if (p > lo) lo = p; if (q < hi) hi = q; }
        if (!(lo < hi)) return;
        int x = iceil(lo), n = iceil(hi) - x; if (n <= 0) return; int32_t u = (int32_t)((bu + ia * x) * 65536);
        while (n > 0 && (u < 0 || u >= Um)) { u += du; x++; n--; }
        while (n > 0) { int64_t eu = u + (int64_t)du * (n-1); if (eu >= 0 && eu < Um) break; n--; }
        u += U0;
        if (box) { while (n > 0 && ((u >> 16) < box[0] || (u >> 16) >= box[2])) { u += du; x++; n--; } while (n > 0) { int q = (int)((u + (int64_t)du * (n-1)) >> 16); if (q >= box[0] && q < box[2]) break; n--; } }
        if (n <= 0) return;
        if (fold_on == 2) gx_fold_(); if (fold_on) { int k32 = (int)(al + 4) >> 3; if (layer && !box && al < 255 && !k32 && fold.t == t) return; if (layer && !box && al < 255 && k32 && fold_quad(t, s, x, n, u, du, y0, y1, id, f, vh, V0, Vm_, k32)) return; gx_fold_(); }
        float Y = (float)y0 + 0.5f;                   /* the middle of row y; exact, a target has at most 8192 */
        if (t->bit && u0 == (int)u0 && v0 == (int)v0 && uw == (int)uw && vh == (int)vh && (du == 65536 || du == -65536)) {
            int w = (int)uw, g = (int)u0, at = du > 0 ? (u >> 16) - g : w - 1 - ((u >> 16) - g), z = (w + 31) >> 5; const uint32_t *P;
            if ((!at || !x) && (at + n == w || x + n == t->w) && (P = plane_of(s->idx + (size_t)(int)v0 * s->w + g, w, (int)vh, s->w, du < 0, map))) {
                float f4 = f * 256; if (id == 1 && f4 == (float)(int)f4 && f > -4096 && f < 4096) {          /* rows one after the other: the numbers below are exact, so whole steps give the same */
                    float bv = Y - f; int from = y0; if (bv < 0) { int q = iceil(-bv); from += q; bv += (float)q; } int r = (int)bv, to = from + ((int)vh - r); if (to > y1) to = y1;
                    if (from < to) bit_rows(t, from, to, P + (size_t)r * 2 * z, z, x - at); return;
                }
                for (int y = y0; y < y1; y++, Y += 1) { float bv = id * (Y - f); if (bv < 0 || bv >= vh) continue; int32_t v = (int32_t)(bv * 65536); if (v < 0 || v >= Vm_) continue; bit_row(t->bits + (size_t)y * t->bst, t->bst, P + (size_t)(v >> 16) * 2 * z, z, x - at); if (t->exn) ex_cut(ex_row(t, y), t->bst, P + (size_t)(v >> 16) * 2 * z, z, x - at); }
                return;
            }
        }
        if (t->bit && t->bst <= 32) {               /* stretched: a row of the source is worked out once and used for all rows that show it */
            uint32_t M_[32], V_[32], *M = M_, *V = V_; int i0 = x >> 5, i1 = (x + n - 1) >> 5, was = -1, vr = V0 >> 16, hr = (int)vh + 2; struct Stretch *K = stretch_of(s->idx + (size_t)vr * s->w, s->w, hr, u, du, n, x & 31, i1 - i0 + 1, map);
            for (int y = y0; y < y1; y++, Y += 1) {
                float bv = id * (Y - f); if (bv < 0 || bv >= vh) continue; int32_t v = (int32_t)(bv * 65536); if (v < 0 || v >= Vm_) continue; v = (v + V0) >> 16;
                if (v != was) {
                    was = v; int done = 0; if (K && v - vr < hr) { M = K->b + (size_t)(v - vr) * 2 * K->k - i0; V = M + K->k; done = K->have[v - vr]; K->have[v - vr] = 1; }
                    if (!done) {
                    const uint8_t *R = s->idx + (size_t)v * s->w; int32_t q = u; uint32_t m = 0, w = 0, bit = 1u << (x & 31); int j = i0;
                    for (int i = 0; i < n; i++, q += du) { int c = R[q >> 16]; c = c < 16 ? map >> 2 * c & 3 : 0; if (c) { m |= bit; if (c == 2) w |= bit; } bit <<= 1; if (!bit) { M[j] = m; V[j++] = w; m = w = 0; bit = 1; } }
                    if (j <= i1) { M[j] = m; V[j] = w; } }
                }
                uint32_t *D = t->bits + (size_t)y * t->bst; for (int j = i0; j <= i1; j++) D[j] = (D[j] & ~M[j]) | V[j]; if (t->exn) { uint32_t *E = ex_row(t, y); for (int j = i0; j <= i1; j++) E[j] &= ~M[j]; }
            }
            return;
        }
        for (int y = y0; y < y1; y++, Y += 1) {
            float bv = id * (Y - f); if (bv < 0 || bv >= vh) continue; int32_t v = (int32_t)(bv * 65536); if (v < 0 || v >= Vm_) continue; v += V0; if (box && ((v >> 16) < box[1] || (v >> 16) >= box[3])) continue;
            line_put(G, s, t, tab, map, x, y, n, u, v, du, 0, col, al, plain);
        }
        return;
    }
    for (int y = y0; y < y1; y++) {
        float py = y + 0.5f - f, bu = ia * (0.5f - e) + ib * py, bv = ic * (0.5f - e) + id * py, lo = 0, hi = (float)t->w;      /* u = bu + ia x, v = bv + ic x */
        if (fabsf(ia) < 1e-6f) { if (bu < 0 || bu >= uw) continue; } else { float p = -bu * iia, q = (uw - bu) * iia; if (p > q) { k = p; p = q; q = k; } if (p > lo) lo = p; if (q < hi) hi = q; }
        if (fabsf(ic) < 1e-6f) { if (bv < 0 || bv >= vh) continue; } else { float p = -bv * iic, q = (vh - bv) * iic; if (p > q) { k = p; p = q; q = k; } if (p > lo) lo = p; if (q < hi) hi = q; }
        if (!(lo < hi)) continue;
        int x = iceil(lo), n = iceil(hi) - x; if (n <= 0) continue; int32_t u = (int32_t)((bu + ia * x) * 65536), v = (int32_t)((bv + ic * x) * 65536);
        while (n > 0 && (u < 0 || v < 0 || u >= Um || v >= Vm_)) { u += du; v += dv; x++; n--; }
        while (n > 0) { int64_t eu = u + (int64_t)du * (n-1), ev = v + (int64_t)dv * (n-1); if (eu >= 0 && ev >= 0 && eu < Um && ev < Vm_) break; n--; }
        if (n <= 0) continue;
        line_put(G, s, t, tab, map, x, y, n, u + U0, v + V0, du, dv, col, al, plain);
    }
}

/* ---------- texture pages (3.3) ---------- */
/* A page with up to 256 colours is kept as one picture with a palette. Other pages are cut into the pictures that the game
 * takes from them, each with a palette of its own: about a quarter of the memory of 32-bit pixels, and nothing for empty space. */
typedef struct { uint32_t pal[256]; struct { uint32_t c; int k; } h[512]; int n, lastk; uint32_t last; } Mix;
typedef struct { Gfx *G; Page *P; int no, next, nlive, *live, lost; Mix **mix; } Cut;
static int bycell(const void *a, const void *b) { const Cell *x = a, *y = b; return x->y != y->y ? x->y - y->y : x->x != y->x ? x->x - y->x : x->h != y->h ? x->h - y->h : x->w - y->w; }
static int bytp(const void *a, const void *b) { const CellOf *x = a, *y = b; return (x->tp > y->tp) - (x->tp < y->tp); }
static void cell_free(Cell *c) { gx_fold(); free(c->idx); free(c->tab); free(c->px); free(c->al); c->idx = 0; c->tab = 0; c->px = 0; c->al = 0; }
static void cells_free(Page *p) { for (int i = 0; i < p->ncell; i++) cell_free(&p->cell[i]); free(p->cell); free(p->of); p->cell = 0; p->of = 0; p->ncell = p->nof = 0; }
static int rect_of(Gm *g, uint32_t tp, int no, int W, int H, Cell *c) {
    if (g->n < 22 || tp > g->n - 22 || (int16_t)rd16(g, tp + 20) != no) return 0; *c = (Cell){ .x = rd16(g, tp), .y = rd16(g, tp + 2), .w = rd16(g, tp + 4), .h = rd16(g, tp + 6) };
    if (c->x >= W || c->y >= H) return 0; if (c->w > W - c->x) c->w = W - c->x; if (c->h > H - c->y) c->h = H - c->y; return c->w && c->h;
}
static void cut_list(Cut *u, int W, int H) {        /* the pictures on this page */
    Gm *g = u->G->g; Page *P = u->P; const Chunk *c = gm_chunk(g, "TPAG"); uint32_t n = c && c->len >= 4 ? gm_u32(g, c->off) : 0, m = 0; Cell r; if (!n || n > c->len / 4) return;
    for (uint32_t i = 0; i < n; i++) m += (uint32_t)rect_of(g, gm_u32(g, c->off + 4 + 4*i), u->no, W, H, &r);
    P->cell = malloc((m + 1) * sizeof(Cell)); P->of = malloc((m + 1) * sizeof(CellOf)); u->live = malloc((m + 1) * sizeof(int)); u->mix = calloc(m + 1, sizeof *u->mix); if (!P->cell || !P->of || !u->live || !u->mix) { free(P->cell); free(P->of); P->cell = 0; P->of = 0; u->lost++; return; }
    uint32_t k = 0; for (uint32_t i = 0; i < n && k < m; i++) k += (uint32_t)rect_of(g, gm_u32(g, c->off + 4 + 4*i), u->no, W, H, &P->cell[k]); m = k;
    qsort(P->cell, m, sizeof(Cell), bycell); k = 0; uint64_t area = 0;
    for (uint32_t i = 0; i < m; i++) if (!k || bycell(&P->cell[k-1], &P->cell[i])) { area += (uint64_t)P->cell[i].w * P->cell[i].h; if (area > (uint64_t)W * H * 2) { u->lost++; break; } P->cell[k++] = P->cell[i]; }      /* only damaged files overlap that much */
    P->ncell = (int)k;
    for (uint32_t i = 0; i < n && P->nof < (int)m; i++) { uint32_t tp = gm_u32(g, c->off + 4 + 4*i); if (!rect_of(g, tp, u->no, W, H, &r)) continue; Cell *q = bsearch(&r, P->cell, k, sizeof(Cell), bycell); if (q) P->of[P->nof++] = (CellOf){ tp, (int)(q - P->cell) }; }
    qsort(P->of, (size_t)P->nof, sizeof(CellOf), bytp);
}
static void cell_done(Cut *u, Cell *c, Mix *m) {
    if (c->idx) { c->npal = m->n; c->tab = malloc((size_t)m->n * 8 + 8); if (!c->tab) { u->lost++; cell_free(c); } else for (int i = 0; i < m->n; i++) { c->tab[i] = tinted(m->pal[i], 0xFFFFFF, 255, 0, 0); c->tab[m->n + i] = m->pal[i]; } u->P->bytes += (size_t)c->w * c->h + (size_t)m->n * 8; }
    else if (c->px) { size_t n = (size_t)c->w * c->h, i = 0; while (i < n && c->al[i] == 255) i++; if (i == n) { free(c->al); c->al = 0; } u->P->bytes += n * (c->al ? 3 : 2); }
    u->P->bytes += sizeof(Cell) + 32; free(m);
}
static void cell_wide(Cut *u, Cell *c, Mix *m, size_t done) {     /* a 257th colour */
    size_t n = (size_t)c->w * c->h; c->px = malloc(n * 2); c->al = malloc(n); if (!c->px || !c->al) { u->lost++; cell_free(c); return; }
    for (size_t i = 0; i < done; i++) { uint32_t p = m->pal[c->idx[i]]; c->px[i] = to565(p); c->al[i] = (uint8_t)(p >> 24); } free(c->idx); c->idx = 0;
}
static void cut_row(void *ctx, const Image *im, int y, const uint32_t *px) {
    Cut *u = ctx; Page *P = u->P; if (!y) cut_list(u, im->w, im->h);
    while (u->next < P->ncell && P->cell[u->next].y <= y) {
        Cell *c = &P->cell[u->next]; Mix *m = calloc(1, sizeof *m); c->idx = m ? malloc((size_t)c->w * c->h) : 0;
        if (c->idx) { m->lastk = -1; u->mix[u->nlive] = m; u->live[u->nlive++] = u->next; } else { free(m); u->lost++; } u->next++;
    }
    for (int i = 0; i < u->nlive; i++) {
        Cell *c = &P->cell[u->live[i]]; Mix *m = u->mix[i]; const uint32_t *s = px + c->x; size_t at = (size_t)(y - c->y) * c->w; int x = 0;
        if (c->idx) for (uint8_t *o = c->idx + at; x < c->w; x++) {
            uint32_t p = s[x]; if (!(p >> 24)) p = 0;
            if (m->lastk < 0 || p != m->last) {
                uint32_t h = p * 0x9E3779B1u >> 23; while (m->h[h].k && m->h[h].c != p) h = (h + 1) & 511;
                if (!m->h[h].k) { if (m->n == 256) { cell_wide(u, c, m, at + x); break; } m->pal[m->n++] = p; m->h[h].c = p; m->h[h].k = m->n; }
                m->last = p; m->lastk = m->h[h].k - 1;
            }
            o[x] = (uint8_t)m->lastk;
        }
        if (c->px) for (; x < c->w; x++) { c->px[at + x] = to565(s[x]); c->al[at + x] = (uint8_t)(s[x] >> 24); }
        if (y == c->y + c->h - 1) { cell_done(u, c, m); u->nlive--; u->live[i] = u->live[u->nlive]; u->mix[i] = u->mix[u->nlive]; i--; }
    }
}
static void page_drop(Gfx *G, Page *o) { gx_fold(); img_free(&o->im); cells_free(o); G->cached -= o->bytes; o->bytes = 0; o->state = 0; G->ctab = 0; shd_forget(G->vm); }
static void make_room(Gfx *G, size_t want, const Page *keep) {
    if (G->pics) pics_room(G, want);
    while (G->cached + want > gfx_cache) { Page *o = 0; for (int k = 0; k < G->npage; k++) if (&G->page[k] != keep && G->page[k].state == 1 && !G->page[k].pic && (!G->pin || G->page[k].used < G->pin) && (!o || G->page[k].used < o->used)) o = &G->page[k]; if (!o) break; page_drop(G, o); }
}
void gx_makeroom(Gfx *G, size_t n) { make_room(G, n, 0); }
static uint32_t blob_at(Gfx *G, int i) {            /* where the picture of page i starts, 0 = not in this file */
    Gm *g = G->g; const Chunk *c = gm_chunk(g, "TXTR"); uint32_t e = gm_u32(g, c->off + 4 + 4*i); uint8_t m[4];
    for (int k = 4; k <= 28; k += 4) { uint32_t q = gm_u32(g, e + k); if (q >= c->off && q < c->off + c->len && q + 8 < g->total && gm_read(g, q, m, 4) && (!memcmp(m, "\x89PNG", 4) || !memcmp(m, "fioq", 4) || !memcmp(m, "2zoq", 4))) return q; }     /* the number of fields before the pointer depends on the version */
    return 0;
}
Page *gx_page(Gfx *G, int i) {
    if (i < 0 || i >= G->npage) return i <= -2 && -2 - i < G->nmade ? G->made[-2 - i] : 0;
    Page *p = &G->page[i]; p->used = ++G->clock; if (p->state) return p->state == 1 ? p : 0; if (G->pics && pics_page(G, p, i)) return p;
    Gm *g = G->g; const Chunk *c = gm_chunk(g, "TXTR"); p->state = 2; char err[100] = "the picture is in a separate file or an unknown format", m[200]; int bad = g->bad;
    if (!G->blob && (G->blob = calloc((size_t)G->npage, 4))) for (int k = 0; k < G->npage; k++) G->blob[k] = blob_at(G, k);
    uint32_t at = G->blob ? G->blob[i] : 0, end = c->off + c->len; uint8_t *own = 0; const uint8_t *d = 0; if (!bad) g->bad = 0;
    if (at && end <= g->n) d = gm_at(g, at);
    else if (at) { for (int k = 0; k < G->npage; k++) if (G->blob[k] > at && G->blob[k] < end) end = G->blob[k]; own = malloc(end - at); if (!own) make_room(G, gfx_cache, p), own = malloc(end - at); if (own && gm_read(g, at, own, end - at)) d = own; else snprintf(err, sizeof err, own ? "the game file could not be read" : "out of memory"); }
    if (d && end - at > 24) { size_t w = d[0] == 0x89 ? d[18] << 8 | d[19] : d[4] | d[5] << 8, h = d[0] == 0x89 ? d[22] << 8 | d[23] : d[6] | d[7] << 8; make_room(G, w * h < gfx_cache ? w * h : gfx_cache, p); }       /* make room first: the old pages and the new one may not fit together */
    p->bytes = 0; Cut u = { .G = G, .P = p, .no = i }; int rc = d ? img_decode_rows(d, end - at, &p->im, cut_row, &u, err, sizeof err) : -1; free(own); for (int k = 0; k < u.nlive; k++) free(u.mix[k]); free(u.mix); free(u.live);
    if (rc) { cells_free(p); snprintf(m, sizeof m, "texture page %d: %s", i, err); if (G->vm->print) G->vm->print(m); return 0; }
    if (u.lost && G->vm->print) { snprintf(m, sizeof m, "texture page %d: not enough memory for %d pictures", i, u.lost); G->vm->print(m); }
    p->state = 1; if (p->im.idx) p->bytes = (size_t)p->im.w * p->im.h; G->cached += p->bytes; G->ctab = 0;
    if (p->im.idx) for (int k = 0; k < 256; k++) p->tab[k] = k < p->im.npal ? tinted(p->im.pal[k], 0xFFFFFF, 255, 0, 0) : 0;
    make_room(G, 0, p); return p;
}
int gfx_preload(Vm *vm, void (*progress)(int, int)) {
    Gfx *G = GX; int n = 0; if (!G || G->pics) return 0;
    for (int i = 0; i < G->npage; i++) { size_t most = 0; for (int k = 0; k < i; k++) if (G->page[k].state == 1 && G->page[k].bytes > most) most = G->page[k].bytes; if (G->cached + most > gfx_cache) break; if (progress) progress(i, G->npage); if (gx_page(G, i)) n++; }
    return n;
}
uint32_t gx_frame(Gfx *G, int s, float fr) {
    if (s < 0 || s >= G->g->nspr) return 0;
    Sprite *S = &G->g->spr[s]; if (!S->nframes || (!S->frames && !S->own)) return 0;
    int i = (int)floorf(fr) % S->nframes; if (i < 0) i += S->nframes; if (!S->frames) return S->own->tp + 32 * (uint32_t)i; return gm_u32(G->g, S->frames + 4*i);
}
uint32_t gx_back(Gfx *G, int b) { if (b >= 0 && b < G->nbk && G->bk[b].over) return G->bk[b].tp; const Chunk *c = G->bgnd; if (!c) { c = G->bgnd = gm_chunk(G->g, "BGND"); } if (!c || c->len < 4 || b < 0 || (uint32_t)b >= gm_u32(G->g, c->off)) return 0; uint32_t e = gm_u32(G->g, c->off + 4 + 4*b); return e ? gm_u32(G->g, e + 16) : 0; }
const Cell *gx_cell(Gfx *G, const Page *P, uint32_t tp) { CellOf key = { tp, 0 }, *q = P->nof ? bsearch(&key, P->of, (size_t)P->nof, sizeof key, bytp) : 0; if (P->pic) return q ? pics_cell(G, P, q->cell) : 0; const Cell *k = q ? &P->cell[q->cell] : 0; return k && (k->idx || k->px) ? k : 0; }     /* 0 = not there */
/* part: left, top, width, height inside the original image; then (x, y) is where its corner goes and ox, oy are normally 0 */
void gx_tp(Gfx *G, uint32_t tp, float ox, float oy, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha, const float *part) { if(skip_output(G))return;
    Gm *g = G->g; const uint8_t *e; if (__builtin_expect(tp >= DYN, 0)) { if (g->ndyn < 22 || tp - DYN > g->ndyn - 22) return; e = g->dyn + (tp - DYN); } else { if (!tp || g->n < 22 || tp > g->n - 22) return; e = gm_at(g, tp); }
#define E16(k) (e[k] | e[(k)+1] << 8)
    float sx = E16(0), sy = E16(2), sw = E16(4), sh = E16(6), tx = E16(8), ty = E16(10), tw = E16(12), th = E16(14); if (!sw || !sh || !tw || !th) return;
    float ku = tw / sw, kv = th / sh;                                   /* image pixels per page pixel */
    if (part) {
        float l = part[0], t = part[1], r = l + part[2], b = t + part[3], L = fmaxf(l, tx), T = fmaxf(t, ty), R = fminf(r, tx + tw), B = fminf(b, ty + th); if (L >= R || T >= B) return;
        sx += (L - tx) / ku; sy += (T - ty) / kv; sw = (R - L) / ku; sh = (B - T) / kv; tx = L - l; ty = T - t;
    }
    float cs = 1, sn = 0; if (rot) { cs = (float)vm_cosd(rot); sn = (float)vm_sind(rot); }
    float px = (tx - ox) * xs, py = (ty - oy) * ys, X = x + cs * px + sn * py, Y = y - sn * px + cs * py; Xf *f = &G->xf;
    if (!rot) { float a = (X * f->sx + f->dx), b = (Y * f->sy + f->dy), w = fabsf(tw * xs * f->sx), h = fabsf(th * ys * f->sy); if (a - w > G->tgt->w || a + w < 0 || b - h > G->tgt->h || b + h < 0) return; }
    Page *P = gx_page(G, (int16_t)E16(20)); if (!P) return;
    Src s = { P->im.w, P->im.h, P->im.idx, P->tab, 0, 0, 0, 0, P->im.pal, P->im.npal, 0, 0, 0, 0 };
    if (!s.idx) {
        const Cell *k = gx_cell(G, P, tp); if (!k) return;
        s = (Src){ k->w, k->h, k->idx, k->tab, 0, k->px, k->al, 0, k->tab ? k->tab + k->npal : 0, k->npal, k->x, k->y, P->im.w, P->im.h }; sx -= (float)k->x; sy -= (float)k->y;
    }
    int mark = !part && ku == 1 && kv == 1 && stampable(G, G->tgt, xs, ys, rot, col, alpha); stamp_now.P = 0;
    gx_quad(G, &s, sx, sy, sw, sh, cs * xs * ku * f->sx, sn * ys * kv * f->sx, -sn * xs * ku * f->sy, cs * ys * kv * f->sy, X * f->sx + f->dx, Y * f->sy + f->dy, col, alpha);
    if (mark && stamp_now.P && stamp_now.w == (int)sw && stamp_now.h == (int)sh) { struct Stamp *q = stamp_at(tp, xs < 0); *q = stamp_now; q->tp = tp; q->gen = stamp_gen; q->uses = 0; q->tx = tx; q->ty = ty; q->flip = xs < 0; }
}
/* 1 = no frame of this sprite can touch the target there. Only when its pictures do not stick out of the sprite; fit holds the frame list for which
 * that was looked up, with STICK set when they do. */
#define STICK 0x80000000u
int gx_far(Gfx *G, float l, float u, float r, float d) {      /* the end of gx_outside, for a place in the room */
    const Xf *f = &G->xf; const Surf *t = G->tgt; if (!t) return 0; float q; l = l * f->sx + f->dx; r = r * f->sx + f->dx; u = u * f->sy + f->dy; d = d * f->sy + f->dy; if (l > r) { q = l; l = r; r = q; } if (u > d) { q = u; u = d; d = q; }
    return r < -2 || l > (float)(t->w + 2) || d < -2 || u > (float)(t->h + 2);
}
/* how far the frames of a sprite reach from its place; 0 = not known. A sprite that does not exist is drawn nowhere */
int gx_extent(Gfx *G, int i, float xs, float ys, float rot, float *l_, float *t_, float *r_, float *b_) {
    Gm *g = G->g; if (i < 0 || i >= g->nspr) return *l_ = *t_ = *r_ = *b_ = -1e30f, 1; const Sprite *S = &g->spr[i]; uint32_t at = S->frames, own = !at && S->own ? S->own->tp : 0; if (own) at = own; if (!at || i >= G->nfit || G->fit[i] != at) return 0;       /* gx_outside has looked at it before */
    float l = -(float)S->ox * xs, r = l + (float)S->w * xs, u = -(float)S->oy * ys, d = u + (float)S->h * ys, q; if (rot) { q = fabsf(l); if (fabsf(r) > q) q = fabsf(r); float z = fabsf(u); if (fabsf(d) > z) z = fabsf(d); q += z; l = u = -q; r = d = q; }
    *l_ = l; *t_ = u; *r_ = r; *b_ = d; return 1;
}
int gx_outside(Gfx *G, int i, float x, float y, float xs, float ys, float rot) {
    Gm *g = G->g; if (i < 0 || i >= g->nspr) return 1; const Sprite *S = &g->spr[i]; uint32_t at = S->frames, own = !at && S->own ? S->own->tp : 0; if (own) at = own; if (!at) return 0;
    if (i >= G->nfit) { uint32_t *q = realloc(G->fit, (size_t)g->nspr * sizeof *q); if (!q) return 0; memset(q + G->nfit, 0, (size_t)(g->nspr - G->nfit) * sizeof *q); G->fit = q; G->nfit = g->nspr; }
    if (__builtin_expect(G->fit[i] != at, 0)) {
        if (G->fit[i] == (at | STICK)) return 0; G->fit[i] = at;
        for (int k = 0; k < S->nframes; k++) { uint32_t t = own ? own + 32 * (uint32_t)k : gm_u32(g, at + 4 * (uint32_t)k); if (rd16(g, t + 8) + rd16(g, t + 12) > S->w || rd16(g, t + 10) + rd16(g, t + 14) > S->h) { G->fit[i] = at | STICK; return 0; } }
    }
    const Xf *f = &G->xf; const Surf *t = G->tgt; if (!t) return 0; float l = -(float)S->ox * xs, r = l + (float)S->w * xs, u = -(float)S->oy * ys, d = u + (float)S->h * ys, q;
    if (rot) { q = fabsf(l); if (fabsf(r) > q) q = fabsf(r); float z = fabsf(u); if (fabsf(d) > z) z = fabsf(d); q += z; l = u = -q; r = d = q; }
    l = (x + l) * f->sx + f->dx; r = (x + r) * f->sx + f->dx; u = (y + u) * f->sy + f->dy; d = (y + d) * f->sy + f->dy; if (l > r) { q = l; l = r; r = q; } if (u > d) { q = u; u = d; d = q; }
    return r < -2 || l > (float)(t->w + 2) || d < -2 || u > (float)(t->h + 2);
}
void gx_sprite(Gfx *G, int i, float fr, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha) { if (skip_output(G) || gx_stamp(G, i, fr, x, y, xs, ys, rot, col, alpha) || gx_outside(G, i, x, y, xs, ys, rot)) return; gx_sprite_in(G, i, fr, x, y, xs, ys, rot, col, alpha); }
void gx_sprite_in(Gfx *G, int i, float fr, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha) { uint32_t t = gx_frame(G, i, fr); if (t) gx_tp(G, t, (float)G->g->spr[i].ox, (float)G->g->spr[i].oy, x, y, xs, ys, rot, col, alpha, 0); }

/* ---------- surfaces ---------- */
enum { SURFS = 512 };
int gx_surf_new(Gfx *G, int w, int h, int alpha) { gx_fold();
    if (w < 1 || h < 1 || w > 16384 || h > 16384) vm_err(G->vm, "a surface of %d x %d is not possible", w, h);
    int i = 1; while (i < G->nsurf && G->surf[i].px) i++;
    if (i >= G->nsurf) { if (i >= SURFS) vm_err(G->vm, "too many surfaces"); G->nsurf = i + 1; }        /* the list never moves: a frame keeps pointers into it while scripts make surfaces */
    int k = 1; while (w / k > 8192 || h / k > 8192 || (size_t)(w / k) * (size_t)(h / k) > (size_t)4 << 20) k *= 2;        /* a huge one, or one that does not fit in memory, is kept in a lower resolution */
    for (int tidy = 0;; ) {
        int a = (w + k - 1) / k, b = (h + k - 1) / k; Surf *s = &G->surf[i]; *s = (Surf){ a, b, w, h, calloc((size_t)a * b, 2), alpha ? calloc((size_t)a * b, 1) : 0, 0 }; s->flat = alpha != 0; if (s->px && (!alpha || s->al)) return i;
        free(s->px); free(s->al); s->px = 0; s->al = 0; if (!tidy) { tidy = 1; make_room(G, gfx_cache, 0); } else if (k < 16 && (size_t)a * b > 4096) k *= 2; else vm_err(G->vm, "out of memory for a surface");
    }
}
static int surf_src(Gfx *G, int i, Src *s) { gx_fold(); if (i < 0 || i >= G->nsurf || !G->surf[i].px) return 0; Surf *f = &G->surf[i]; *s = (Src){ f->w, f->h, 0, 0, 0, f->px, f->al, f->st, 0, 0, 0, 0, 0, 0, f->flat && !f->fal ? f->box : 0, f->bit ? f->bits : 0, f->bst }; return 1; }
int gx_surf_src(Gfx *G, int i, Src *s) { if (!surf_src(G, i, s)) return 0; gx_plain(&G->surf[i]); s->bits = 0; s->box = 0; return 1; }
void gx_surf(Gfx *G, int i, float sx, float sy, float sw, float sh, float x, float y, float xs, float ys, float rot, uint32_t col, float alpha) { if(skip_output(G))return;
    Src s; if (!surf_src(G, i, &s) || &G->surf[i] == G->tgt || (!i && G->tgt == &G->sub)) return;
    Surf *S = &G->surf[i]; float ku = (float)S->lw / S->w, kv = (float)S->lh / S->h, cs = 1, sn = 0; if (rot) { cs = (float)vm_cosd(rot); sn = (float)vm_sind(rot); } Xf *f = &G->xf;
    gx_quad(G, &s, sx / ku, sy / kv, sw / ku, sh / kv, cs * xs * ku * f->sx, sn * ys * kv * f->sx, -sn * xs * ku * f->sy, cs * ys * kv * f->sy, x * f->sx + f->dx, y * f->sy + f->dy, col, alpha);
}
void gx_target(Gfx *G, int i) { gx_fold();
    if (i < 0 || i >= G->nsurf || !G->surf[i].px) vm_err(G->vm, "surface %d does not exist", i);
    if (G->nstack == 16) vm_err(G->vm, "too many surface targets");
    G->xfs[G->nstack] = G->xf; G->stack[G->nstack++] = G->tgt == &G->back ? -2 : G->tgt == &G->sub ? -3 : G->tgt ? (int)(G->tgt - G->surf) : -1; G->tgt = &G->surf[i]; G->xf = (Xf){ (float)G->tgt->w / G->tgt->lw, (float)G->tgt->h / G->tgt->lh, 0, 0 };
}
int gx_untarget(Gfx *G) { gx_fold(); if (!G->nstack) return 0; int i = G->stack[--G->nstack]; G->xf = G->xfs[G->nstack]; G->tgt = i == -2 ? &G->back : i == -3 ? &G->sub : i < 0 ? 0 : &G->surf[i]; return 1; }

/* ---------- shapes ---------- */
void gx_clear(Gfx *G, uint32_t col, int alpha) { if(skip_output(G))return; Surf *t = G->tgt; if (!t) return; gx_fold(); same.G = 0; if (t == &G->back) late = 0; if (bit_clear(G, t, to565(col))) return;
    if (t->al && !t->st) {              /* what was not drawn on since the last clear with this colour is right already */
        uint16_t k = to565(col); int *b = t->box, part = t->flat && t->fcol == k && t->fal == (uint8_t)alpha;
        if (!part) { b[0] = b[1] = 0; b[2] = t->w; b[3] = t->h; }
        if (b[0] == 0 && b[2] == t->w) { size_t at = (size_t)b[1] * t->w, n = (size_t)(b[3] - b[1]) * t->w; fill16(t->px + at, k, n); memset(t->al + at, alpha, n); }
        else if (b[0] < b[2]) for (int y = b[1]; y < b[3]; y++) { size_t at = (size_t)y * t->w + b[0]; fill16(t->px + at, k, (size_t)(b[2] - b[0])); memset(t->al + at, alpha, (size_t)(b[2] - b[0])); }
        t->flat = 1; t->fcol = k; t->fal = (uint8_t)alpha; b[0] = b[1] = b[2] = b[3] = 0; return;
    }
    if (clear_known(G, t, to565(col))) return;
    if (t->st) { for (int y = 0; y < t->h; y++) fill16(t->px + y * ROW(t), to565(col), (size_t)t->w); return; } size_t n = (size_t)t->w * t->h; fill16(t->px, to565(col), n); if (t->al) memset(t->al, alpha, n); }
static void hspan(Gfx *G, int y, float a, float b, uint32_t p) {        /* target pixels whose centre is in [a, b) */
    Surf *t = G->tgt; if (y < 0 || y >= t->h || !(b > 0) || !(a < t->w)) return; int x0 = a < 0 ? 0 : iceil(a - 0.5f), x1 = b > t->w ? t->w : iceil(b - 0.5f); if (t->bit) { bit_span(t, y, x0, x1, pure(p) == 2); return; } uint16_t *D = t->px + y * ROW(t); uint8_t *A = t->al ? t->al + y * ROW(t) : 0;
    if (G->run) { shade(G, 0, D + x0, A ? A + x0 : 0, x0, y, x1 - x0, 0, 0, 0, 0); return; }
    row_put(D + x0, A ? A + x0 : 0, p, x1 - x0, G->mode);
}
static uint32_t solid(Gfx *G, uint32_t col, float alpha) { return G->shd ? shd_solid(G, col, alpha) : !(alpha > 0) ? 0 : (uint32_t)(fminf(alpha, 1) * 255 + 0.5f) << 16 | to565(col); }
void gx_rect(Gfx *G, float x0, float y0, float x1, float y1, uint32_t col, float alpha) { if(skip_output(G))return; d8_clear_now(G);
    if (!G->tgt) return; Xf *f = &G->xf; float t; if (x0 > x1) { t = x0; x0 = x1; x1 = t; } if (y0 > y1) { t = y0; y0 = y1; y1 = t; }
    x0 = x0 * f->sx + f->dx; x1 = x1 * f->sx + f->dx; y0 = y0 * f->sy + f->dy; y1 = y1 * f->sy + f->dy; uint32_t p = solid(G, col, alpha); if (!p || !(y1 > 0) || !(y0 < G->tgt->h)) return;
    Surf *T = G->tgt; if (!(x1 > 0) || !(x0 < T->w)) return; int a = y0 < 0 ? 0 : iceil(y0 - 0.5f), b = y1 > T->h ? T->h : iceil(y1 - 0.5f), l = x0 < 0 ? 0 : iceil(x0 - 0.5f), r = x1 > T->w ? T->w : iceil(x1 - 0.5f); same.G = 0; if (T->flat) grow(T, l, a, r, b);
    if (T->bit) { if (G->run || G->mode || !pure(p)) gx_plain(T); else { for (int y = a; y < b; y++) bit_span(T, y, l, r, pure(p) == 2); return; } }
    if (a == 0 && l == 0 && b == T->h && r == T->w && !G->run && !G->mode && !T->al && fold_fill(G, T, p)) return;
    if (!G->run && !G->mode && !T->al && p < 0xFF0000 && r > l && b > a && (r - l) * (b - a) >= 512) {
        if (fold_on && (fold_on != 2 || rects.px != T->px || rects.st != (int)ROW(T) || rects.n == RECTS)) gx_fold_(); fold_on = 2; rects.px = T->px; rects.st = (int)ROW(T);
        rects.q[rects.n].l = l; rects.q[rects.n].a = a; rects.q[rects.n].r = r; rects.q[rects.n].b = b; rects.q[rects.n++].p = p; return; }
    gx_fold();
    for (int y = a; y < b; y++) { size_t q = y * ROW(T) + l; if (G->run) shade(G, 0, T->px + q, T->al ? T->al + q : 0, l, y, r - l, 0, 0, 0, 0); else row_put(T->px + q, T->al ? T->al + q : 0, p, r - l, G->mode); }
}
void gx_tri(Gfx *G, const float q[3][2], uint32_t col, float alpha) { if(skip_output(G))return; gx_fold(); d8_clear_now(G);
    if (!G->tgt) return; float p[3][2], lo = 1e9f, hi = -1e9f; for (int i = 0; i < 3; i++) { p[i][0] = q[i][0] * G->xf.sx + G->xf.dx; p[i][1] = q[i][1] * G->xf.sy + G->xf.dy; lo = fminf(lo, p[i][1]); hi = fmaxf(hi, p[i][1]); }
    uint32_t c = solid(G, col, alpha); same.G = 0; G->tgt->flat = 0; if (G->tgt->bit && (G->run || G->mode || !pure(c))) gx_plain(G->tgt); if (!c || !(hi > 0) || !(lo < G->tgt->h)) return; int a = lo < 0 ? 0 : (int)ceilf(lo - 0.5f), b = hi > G->tgt->h ? G->tgt->h : (int)ceilf(hi - 0.5f);
    for (int y = a; y < b; y++) { float Y = y + 0.5f, l = 1e9f, r = -1e9f; for (int i = 0; i < 3; i++) { float *s = p[i], *e = p[(i+1) % 3]; if ((s[1] <= Y) != (e[1] <= Y)) { float x = s[0] + (e[0] - s[0]) * (Y - s[1]) / (e[1] - s[1]); l = fminf(l, x); r = fmaxf(r, x); } } if (l < r) hspan(G, y, l, r, c); }
}
void gx_line(Gfx *G, float x0, float y0, float x1, float y1, float w, uint32_t col, float alpha) { if(skip_output(G))return; gx_fold(); d8_clear_now(G);
    if (!G->tgt) return;
    if (w > 1.01f) { float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx*dx + dy*dy); if (!(l > 0)) return; dx *= w / 2 / l; dy *= w / 2 / l; float a[3][2] = {{x0-dy,y0+dx},{x0+dy,y0-dx},{x1+dy,y1-dx}}, b[3][2] = {{x0-dy,y0+dx},{x1+dy,y1-dx},{x1-dy,y1+dx}}; gx_tri(G, a, col, alpha); gx_tri(G, b, col, alpha); return; }
    Xf *f = &G->xf; x0 = floorf(x0 * f->sx + f->dx); x1 = floorf(x1 * f->sx + f->dx); y0 = floorf(y0 * f->sy + f->dy); y1 = floorf(y1 * f->sy + f->dy); uint32_t p = solid(G, col, alpha); if (!p) return;
    Surf *t = G->tgt; same.G = 0; t->flat = 0; if (t->bit && (G->run || G->mode || !pure(p))) gx_plain(t); float dx = x1 - x0, dy = y1 - y0, n = fmaxf(fabsf(dx), fabsf(dy)), a = 0, b = n;                /* clip, then step one pixel at a time */
    if (!(n < 1e6f)) return; if (n > 0) for (int k = 0; k < 2; k++) { float s = k ? y0 : x0, d = (k ? dy : dx) / n, m = (float)(k ? t->h : t->w) - 1; if (d == 0) { if (s < 0 || s > m) return; } else { float u = -s / d, v = (m - s) / d; if (u > v) { float z = u; u = v; v = z; } a = fmaxf(a, u); b = fminf(b, v); } }
    if (!(a <= b)) return;      /* far outside: the numbers may not even fit an int */
    for (int i = (int)ceilf(a); i <= (int)b; i++) { int x = (int)(x0 + (n > 0 ? dx * i / n : 0) + 0.5f), y = (int)(y0 + (n > 0 ? dy * i / n : 0) + 0.5f); if (x >= 0 && y >= 0 && x < t->w && y < t->h) { if (t->bit) { bit_dot(t, x, y, pure(p) == 2); continue; } size_t q = y * ROW(t) + x; if (G->run) shade(G, 0, t->px + q, t->al ? t->al + q : 0, x, y, 1, 0, 0, 0, 0); else put(t->px + q, t->al ? t->al + q : 0, p, G->mode); } }
}

/* ---------- text ---------- */
static uint32_t utf8(const char **s) {
    const uint8_t *p = (const uint8_t *)*s; uint32_t c = *p++; int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0; if (n) c &= 0x3F >> n; while (n-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F); *s = (const char *)p; return c;
}
static const Glyph *glyph(Font *f, uint32_t c) { int a = 0, b = f->n - 1; while (a <= b) { int m = (a + b) / 2; if (f->g[m].ch == c) return &f->g[m]; if (f->g[m].ch < c) a = m + 1; else b = m - 1; } return 0; }
static Font *font(Gfx *G) { return G->fnt >= 0 && G->fnt < G->nfont ? &G->font[G->fnt] : 0; }
static float adv(Font *f, uint32_t c) { if (!f) return 6; const Glyph *g = glyph(f, c); return g ? g->shift : 0; }
static int brk(Gfx *G, uint32_t c) { return c == '\n' || c == '\r' || (c == '#' && G->g->major < 2); }
static const char *line(Gfx *G, const char *s, float wrap, float *w, const char **end) {        /* returns the start of the next line, 0 after the last */
    Font *f = font(G); float x = 0, sx = 0; const char *sp = 0;
    while (*s) {
        const char *p = s; uint32_t c = utf8(&s);
        if (c == '\\' && *s == '#' && G->g->major < 2) c = utf8(&s); else if (brk(G, c)) { *w = x; *end = p; if (c == '\r' && *s == '\n') s++; return s; }
        if (c == ' ') { sp = s; sx = x; } x += adv(f, c); if (wrap > 0 && x > wrap && sp && c != ' ') { *w = sx; *end = sp - 1; return sp; }
    }
    *w = x; *end = s; return 0;
}
static float lineh(Gfx *G) { Font *f = font(G); return f ? (float)f->height : 10; }
void gx_textsize(Gfx *G, const char *s, float sep, float wrap, float *w, float *h) { float m = 0; int n = 0; const char *e; if (sep < 0) sep = lineh(G); while (s) { float k; s = line(G, s, wrap, &k, &e); m = fmaxf(m, k); n++; } *w = m; *h = (n - 1) * sep + lineh(G); }
void gx_text(Gfx *G, float x, float y, const char *s, float sep, float wrap, float xs, float ys, float rot, uint32_t col, float alpha) { if(skip_output(G))return; d8_clear_now(G);
    if (!G->tgt) return; float w, h, cs = 1, sn = 0; if (rot) { cs = (float)vm_cosd(rot); sn = (float)vm_sind(rot); } if (sep < 0) sep = lineh(G); gx_textsize(G, s, sep, wrap, &w, &h);
    float ly = G->val == 1 ? floorf(-h / 2) : G->val == 2 ? -h : 0; Font *f = font(G); const char *e;
    while (s) {
        const char *p = s; float k; s = line(G, s, wrap, &k, &e); float lx = G->hal == 1 ? floorf(-k / 2) : G->hal == 2 ? -k : 0;
        while (p < e) {
            uint32_t c = utf8(&p); if (c == '\\' && *p == '#' && G->g->major < 2) c = utf8(&p);
#define AT(px, py) x + (cs * (px) * xs + sn * (py) * ys), y + (-sn * (px) * xs + cs * (py) * ys)
            if (!f && !rot && xs == 1 && ys == 1 && G->xf.sx == 1 && G->xf.sy == 1 && x > -1e4f && x < 1e4f && y > -1e4f && y < 1e4f) {      /* the built-in letters at normal size */
                if (c > 32 && c < 127) { Surf *t = G->tgt; same.G = 0; t->flat = 0; gx_plain(t); int X = iceil(x + lx + G->xf.dx - 0.5f), Y = iceil(y + ly + G->xf.dy - 0.5f); uint32_t q = solid(G, col, alpha); if (q) for (int i = 0; i < 5; i++) if (X + i >= 0 && X + i < t->w) for (int j = 0, b = FONT5X7[c-32][i]; b; j++, b >>= 1) if (b & 1 && Y + j >= 0 && Y + j < t->h) { size_t o = (Y + j) * ROW(t) + X + i; if (G->run) shade(G, 0, t->px + o, t->al ? t->al + o : 0, X + i, Y + j, 1, 0, 0, 0, 0); else put(t->px + o, t->al ? t->al + o : 0, q, G->mode); } }
                lx += 6; continue;
            }
            if (!f) { if (c > 32 && c < 127) for (int i = 0; i < 5; i++) for (int j = 0; j < 7; j++) if (FONT5X7[c-32][i] >> j & 1) { float a[2] = { AT(lx + i, ly + j) }; gx_rect(G, a[0], a[1], a[0] + fabsf(xs), a[1] + fabsf(ys), col, alpha); } lx += 6; continue; }
            const Glyph *g = glyph(f, c); if (!g) continue;
            if (f->sprite >= 0) { float a[2] = { AT(lx + g->off, ly) }; gx_tp(G, gx_frame(G, f->sprite, (float)g->frame), 0, 0, a[0], a[1], xs, ys, rot, col, alpha, 0); }
            else if (g->w && g->h) { float a[2] = { AT(lx + g->off, ly) }, r[4] = { g->x, g->y, g->w, g->h }; gx_tp(G, g->tp, 0, 0, a[0], a[1], xs, ys, rot, col, alpha, r); }
            lx += g->shift;
        }
        ly += sep;
    }
}
static int bych(const void *a, const void *b) { uint32_t x = ((const Glyph *)a)->ch, y = ((const Glyph *)b)->ch; return x < y ? -1 : x > y; }
static void load_fonts(Gfx *G) {         /* fields between the scale and the glyph list depend on the version, so look for the list */
    Gm *g = G->g; const Chunk *c = gm_chunk(g, "FONT"); if (!c || c->len < 4) return; uint32_t n = gm_u32(g, c->off); if (n > c->len / 4) return; G->font = calloc(n + 1, sizeof(Font)); G->nfont = (int)n;
    for (uint32_t i = 0; i < n; i++) {
        Font *f = &G->font[i]; uint32_t p = gm_u32(g, c->off + 4 + 4*i), q, m = 0; f->sprite = -1; f->name = ""; if (!p) continue; f->name = gm_strptr(g, gm_u32(g, p)); uint32_t tp = gm_u32(g, p + 28);
        for (q = p + 40; q <= p + 68; q += 4) { m = gm_u32(g, q); if (m && m < 70000) { uint32_t a = gm_u32(g, q + 4), z = q + 4 + 4*m; if (a >= z && a < z + 16 && z < g->n) break; } m = 0; }
        f->g = calloc(m + 1, sizeof(Glyph)); f->n = (int)m;
        for (uint32_t k = 0; k < m; k++) { uint32_t a = gm_u32(g, q + 4 + 4*k); f->g[k] = (Glyph){ (uint32_t)rd16(g, a), tp, (int16_t)rd16(g, a+2), (int16_t)rd16(g, a+4), (int16_t)rd16(g, a+6), (int16_t)rd16(g, a+8), (int16_t)rd16(g, a+10), (int16_t)rd16(g, a+12), 0 }; if (f->g[k].h > f->height) f->height = f->g[k].h; }
        qsort(f->g, m, sizeof(Glyph), bych);
    }
}

int gfx_init(Vm *vm) {
    Gfx *G = calloc(1, sizeof *G); if (!G) return -1;
    vm->gfx = G; memset(track, 0, sizeof track); now = 0; for (int i = 0; i < 3; i++) shadow[i].ok = 0; G->vm = vm; G->g = vm->g; G->alpha = 1; G->fnt = -1; G->col = 0; G->app_auto = 1; const Chunk *c = gm_chunk(vm->g, "TXTR"); G->npage = c && c->len >= 4 ? (int)gm_u32(vm->g, c->off) : 0; if (c && (uint32_t)G->npage > c->len / 4) G->npage = 0;
    G->page = calloc(G->npage + 1, sizeof(Page)); G->surf = calloc(SURFS, sizeof(Surf)); G->nsurf = 1; load_fonts(G); layer_init(vm); return 0;
}
const uint16_t *gfx_screen(Vm *vm, int *w, int *h, int *stride) { Gfx *G = GX; Surf *s = G->app_auto ? &G->surf[0] : &G->back; gx_plain(s); *w = s->w; *h = s->h; *stride = (int)ROW(s); return s->px; }
int gfx_skip;                                       /* set by the host: the picture of the coming frame will not be shown */
void gfx_window(Vm *vm, int w) { Gfx *G = GX; if (G) G->window = w; }      /* the host shows only the middle w columns of a wider picture */
int gfx_direct_ok(Vm *vm) { return GX != 0; }
void gfx_direct(Vm *vm, uint16_t *px, int w, int h, int stride) { gx_fold(); Gfx *G = GX; if (G) { if (!px) track_drop(G); G->ext = px; G->extw = w; G->exth = h; G->extst = stride; } }
