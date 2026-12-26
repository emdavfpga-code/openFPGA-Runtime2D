/* Shaders without a GPU: a compiler for the GLSL ES text in the file and the code that runs the result (docs/shader-notes.md).
 * Compiling walks the text once and writes down every single-number operation in order. Loops are unrolled, functions copied in,
 * and both sides of an if are computed and chosen from, so the result is a straight list without jumps.
 * Each operation then runs for up to 16 pixels in a row, so finding out which operation comes next costs little per pixel. */
#include "gfx_int.h"
#include <stdio.h>
#include <stdarg.h>
#define MAXSRC (256u << 10)                     /* bytes of text of one shader */
#define MAXMEM (12u << 20)                      /* bytes used while compiling, all given back at the end */
#define MAXTOK 100000
#define MAXWORK 1500000                         /* tokens looked at, counting repeats */
#define MAXNODE 60000
#define MAXINS 6000                             /* operations per pixel */
#define MAXREG 1024
#define MAXUNI 2048                             /* numbers in all uniforms of a shader */
#define MAXVAL 16384
#define NEST 48                                 /* a level can take 3 KB of the C stack */
#define CALLS 16
#define ROUNDS 1024                             /* loop with a known count */
#define SOFT 64                                 /* loop that ends at a different time for each pixel */
#define LANES 16
#define NSTAGE 8
#define NGEN 32                                 /* varying numbers that the vertex shader computes */

/* ---------- running ---------- */
enum { O_K, O_IN, O_UNI, O_UIDX, O_TEX, O_MOV, O_ADD, O_SUB, O_MUL, O_DIV, O_MIN, O_MAX, O_MAD, O_SEL, O_LT, O_LE, O_EQ, O_NE, O_NOT, O_NEG, O_ABS, O_SIGN, O_FLOOR, O_FRACT, O_TRUNC, O_SQRT,
    O_B0, O_B1, O_B2, O_B3, O_SIN, O_COS, O_TAN, O_ASIN, O_ACOS, O_ATAN, O_ATAN2, O_POW, O_EXP, O_LOG, O_EXP2, O_LOG2, O_COUNT };
static const uint8_t NARG[O_COUNT] = { 0, 0, 0, 1, 2, 1, 2, 2, 2, 2, 2, 2, 3, 3, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 1, 1 };
enum { IN_X, IN_Y, IN_Z, IN_R, IN_G, IN_B, IN_A, IN_U, IN_V, IN_FX, IN_FY, IN_TEXEL, IN_GEN, NIN = IN_GEN + NGEN };       /* inputs of a program */
typedef struct { uint16_t op, d, a, b, c; } Ins;                        /* d, a, b, c: places in R, or plain numbers for some operations */
typedef struct { int w, h; size_t st; const uint8_t *idx; const uint32_t *pal, *rgba; const uint16_t *px; const uint8_t *al; int ox, oy, cw, ch; } Tx;      /* only cw x ch pixels from (ox, oy) are there */
typedef struct {
    Ins *in, *act; int npre, nmain, nact, nreg, hassel, pos; float *R, *k;     /* the first npre operations give the same for every pixel */
    uint16_t at[NIN], *keep, *out; int nkeep, nout; uint8_t *kept;             /* at: place of each input, NONE = not used */
} Prog;
#define NONE 0xFFFF
typedef uint32_t __attribute__((may_alias)) Bits;                       /* a texel travels as 0xAABBGGRR inside a float */
static float B2F[256];

static inline float flo(float v) { if (!(fabsf(v) < 8388608.0f)) return v; float f = (float)(int)v; return f - (float)(f > v); }
/* the C library does these with 64-bit numbers, which the Pocket has to work out in software. Good to about six digits, which is what a graphics chip gives */
#define PI_1 3.140625f                          /* pi in three parts, so that x - k pi stays exact */
#define PI_2 9.67502593994140625e-4f
#define PI_3 1.509957990978376432e-7f
static inline float wave_(float r, float k) { float q = r * r, h = k * 0.5f, s = r * (1 + q * (-0.16666667f + q * (8.3333333e-3f + q * (-1.9841270e-4f + q * (2.7557319e-6f + q * -2.5052108e-8f))))); return h == flo(h) ? s : -s; }
static float sin_(float x) { if (!(fabsf(x) < 30000)) return sinf(x); float k = flo(x * 0.31830989f + 0.5f); return wave_(((x - k * PI_1) - k * PI_2) - k * PI_3, k); }
static float cos_(float x) { if (!(fabsf(x) < 30000)) return cosf(x); float k = flo(x * 0.31830989f), h = k + 0.5f; return -wave_(((x - h * PI_1) - h * PI_2) - h * PI_3, k); }
static float exp2_(float x) {
    if (!(x < 128)) return x != x ? x : INFINITY; if (x < -126) return 0; float k = flo(x + 0.5f), f = (x - k) * 0.69314718f; union { uint32_t u; float f; } p = { (uint32_t)((int)k + 127) << 23 };
    float r = 1 + f * (1 + f * (0.5f + f * (0.16666667f + f * (0.041666667f + f * (8.3333333e-3f + f * 1.3888889e-3f))))); return k == 128 ? INFINITY : r * p.f;
}
static float log2_(float x) {
    if (!(x > 0)) return x == 0 ? -INFINITY : NAN; if (!(x < INFINITY)) return x; union { float f; uint32_t u; } p = { x }; float e = 0; if (p.u < 0x800000) { p.f *= 8388608; e = -23; } e += (float)(int)(p.u >> 23) - 127; p.u = (p.u & 0x7FFFFF) | 0x3F800000; if (p.f > 1.4142135f) { p.f *= 0.5f; e += 1; }
    float z = (p.f - 1) / (p.f + 1), q = z * z; return e + z * (2.8853901f + q * (0.96179669f + q * (0.57707802f + q * (0.41219859f + q * 0.32059890f))));
}
static float pow_(float x, float y) { return y == 0 ? 1 : exp2_(y * log2_(x)); }
static inline int place(float v, int n) { return !(v > 0) ? 0 : v >= (float)n ? n - 1 : (int)v; }
static inline uint32_t wide(uint32_t p) { uint32_t r = p >> 11, g = p >> 5 & 63, b = p & 31; return (r << 3 | r >> 2) | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2) << 16; }
static inline uint32_t texel(const Tx *t, size_t q) { return t->idx ? t->pal[t->idx[q]] : t->rgba ? t->rgba[q] : t->px ? wide(t->px[q]) | (uint32_t)(t->al ? t->al[q] : 255) << 24 : 0xFF000000u; }
static void exec(const Ins *I, int cnt, float *R, int n, const float *U, const float *K, const Tx *T) {
#define ALL(e) { for (int i = 0; i < n; i += 4) { float *D = d + i; const float *A = a + i, *B = b + i, *C = c + i; (void)A; (void)B; (void)C; { enum { j = 0 }; e; } { enum { j = 1 }; e; } { enum { j = 2 }; e; } { enum { j = 3 }; e; } } break; }
#define EACH(e) { for (int i = 0; i < n; i++) { float x = a[i], y = b[i]; (void)y; d[i] = e; } break; }
    for (const Ins *E = I + cnt; I < E; I++) {
        float *d = R + I->d; const float *a = R + I->a, *b = R + I->b, *c = R + I->c;
        switch (I->op) {
        case O_K: { float v = K[I->a]; a = b = c = d; ALL(D[j] = v) }
        case O_UNI: { float v = U[I->a]; a = b = c = d; ALL(D[j] = v) }
        case O_UIDX: for (int i = 0; i < n; i++) d[i] = U[I->b + place(a[i], I->c + 1)]; break;
        case O_TEX: { const Tx *t = T + I->c; Bits *D = (Bits *)d; if (t->w < 1) { for (int i = 0; i < n; i++) D[i] = 0xFF000000u; break; } float w = (float)t->w, h = (float)t->h; for (int i = 0; i < n; i++) { int x = place(a[i] * w, t->w) - t->ox, y = place(b[i] * h, t->h) - t->oy; D[i] = (unsigned)x < (unsigned)t->cw && (unsigned)y < (unsigned)t->ch ? texel(t, (size_t)y * t->st + (size_t)x) : 0; } break; }
        case O_MOV: ALL(D[j] = A[j])
        case O_ADD: ALL(D[j] = A[j] + B[j])
        case O_SUB: ALL(D[j] = A[j] - B[j])
        case O_MUL: ALL(D[j] = A[j] * B[j])
        case O_DIV: EACH(x / y)
        case O_MIN: ALL(float x = A[j]; float y = B[j]; D[j] = y < x ? y : x)
        case O_MAX: ALL(float x = A[j]; float y = B[j]; D[j] = x < y ? y : x)
        case O_MAD: ALL(D[j] = A[j] * B[j] + C[j])
        case O_SEL: ALL(D[j] = A[j] != 0 ? B[j] : C[j])
        case O_LT: ALL(D[j] = (float)(A[j] < B[j]))
        case O_LE: ALL(D[j] = (float)(A[j] <= B[j]))
        case O_EQ: ALL(D[j] = (float)(A[j] == B[j]))
        case O_NE: ALL(D[j] = (float)(A[j] != B[j]))
        case O_NOT: ALL(D[j] = 1 - A[j])
        case O_NEG: ALL(D[j] = -A[j])
        case O_ABS: ALL(D[j] = fabsf(A[j]))
        case O_SIGN: ALL(D[j] = (float)((A[j] > 0) - (A[j] < 0)))
        case O_FLOOR: ALL(D[j] = flo(A[j]))
        case O_FRACT: ALL(D[j] = A[j] - flo(A[j]))
        case O_TRUNC: EACH(x < 0 ? -flo(-x) : flo(x))
        case O_SQRT: EACH(sqrtf(x))
#define BYTE(s) { const Bits *S = (const Bits *)a; for (int i = 0; i < n; i++) d[i] = B2F[S[i] >> s & 255]; break; }
        case O_B0: BYTE(0) case O_B1: BYTE(8) case O_B2: BYTE(16) case O_B3: BYTE(24)
        case O_SIN: EACH(sin_(x)) case O_COS: EACH(cos_(x)) case O_TAN: EACH(sin_(x) / cos_(x)) case O_ASIN: EACH(asinf(x)) case O_ACOS: EACH(acosf(x)) case O_ATAN: EACH(atanf(x)) case O_ATAN2: EACH(atan2f(x, y))
        case O_POW: EACH(pow_(x, y)) case O_EXP: EACH(exp2_(x * 1.4426950f)) case O_LOG: EACH(log2_(x) * 0.69314718f) case O_EXP2: EACH(exp2_(x)) case O_LOG2: EACH(log2_(x))
        }
    }
}

/* ---------- what is kept of a shader ---------- */
typedef struct { char name[64]; int at, n, rows, bl, smp; } Uni;        /* at: first number in U; bl: bool; smp: texture stage, -1 = not a texture */
typedef struct {
    char name[64]; uint32_t ent; int state;                             /* 0 not compiled yet, 1 ready, 2 broken */
    Uni *un; int nun; float *U; int nU; uint32_t hash[2]; int dirty, mat, fogon, fogcol;
    Prog vs, fs; int ngen, usecol, usegen, stages, checked, warned, vsuni; uint8_t gflat[NGEN];
    uint32_t key[8]; int blank, keyok;                                         /* what the unchanging part was last computed for */
} Shader;
typedef struct { uint32_t key[8], tab[256], used; } Table;       /* a palette after the shader */
#define NTABLE 16
#define NCOL 1024
typedef struct {
    Shader *s; int n, cur, tex[NSTAGE]; Table *tab; uint32_t clock; Tx tx[NSTAGE]; int nocache;
    float c0[NIN], cx[NIN], cy[NIN]; uint8_t in[NIN]; int nin; uint32_t *ckey, *cval; uint8_t cfull[NCOL]; uint32_t cwho[8]; unsigned when; float spent;    /* colours already done, for pictures without a palette */
} St;
#define SH(G) ((St *)(G)->vm->shd)

/* ---------- compiler: words ---------- */
#define WORDS(X) X(void) X(float) X(int) X(bool) X(vec2) X(vec3) X(vec4) X(ivec2) X(ivec3) X(ivec4) X(bvec2) X(bvec3) X(bvec4) X(mat2) X(mat3) X(mat4) X(sampler2D) \
  X(const) X(uniform) X(varying) X(attribute) X(invariant) X(lowp) X(mediump) X(highp) X(precision) X(in) X(out) X(inout) X(if) X(else) X(for) X(while) X(do) X(return) X(break) X(continue) X(discard) X(struct) X(true) X(false) \
  X(radians) X(degrees) X(sin) X(cos) X(tan) X(asin) X(acos) X(atan) X(pow) X(exp) X(log) X(exp2) X(log2) X(sqrt) X(inversesqrt) X(abs) X(sign) X(floor) X(ceil) X(fract) X(mod) X(min) X(max) X(clamp) X(mix) X(step) X(smoothstep) \
  X(length) X(distance) X(dot) X(cross) X(normalize) X(faceforward) X(reflect) X(refract) X(matrixCompMult) X(lessThan) X(lessThanEqual) X(greaterThan) X(greaterThanEqual) X(equal) X(notEqual) X(any) X(all) X(not) X(texture2D) X(texture2DLod) X(texture2DLodEXT) X(texture2DProj) \
  X(define) X(undef) X(ifdef) X(ifndef) X(elif) X(endif) X(defined) X(error) X(extension) X(pragma) X(version) X(line) X(main) X(gl_FragColor) X(gl_FragData) X(gl_FragCoord) X(gl_Position)
enum {
#define X(n) W_##n,
    WORDS(X) W_COUNT
#undef X
};
static const char *const WORD[] = {
#define X(n) #n,
    WORDS(X)
#undef X
};
enum { T_END, T_ID, T_NUM, T_INT, T_P, T_NL };                          /* T_NL: end of a line, only between the reader and the directives */
typedef struct { uint8_t k; int line; union { float f; int v; } u; } Tok;
typedef struct { Tok *t; int n, cap; } List;
typedef struct { const char *s; int len, next, mac; } Name;             /* mac: macro number + 1 */
typedef struct { Tok *t; int n, np, busy, p[8]; } Macro;                /* np: -1 = no brackets */
typedef struct { uint8_t b, r, c; int arr; } Ty;                        /* b: 'v' nothing, 'f' float, 'i' int, 'b' bool, 's' texture; r rows, c columns */
typedef struct { Ty t; int n[16], sym; int16_t map[16]; int dyn, dst, dn; } V;     /* n: one node per number. sym: variable it can be stored to, map: which of its numbers; dyn: node that adds dst numbers per step, 0..dn-1 */
typedef struct { int id, at, mask, ro; Ty t; } Sym;
typedef struct { int id, np, body; Ty ret, pt[10]; int pid[10]; uint8_t pq[10]; } Fn;
typedef struct { uint8_t op, dep; int a, b, c; float k; int next; } Node;
enum { DEP_FLAT = 1, DEP_TEXEL = 2, DEP_POS = 4 };                      /* what a value changes with, apart from uniforms */
typedef struct Block { struct Block *next; } Block;
typedef struct { int brk, cont; } Loop;
typedef struct { Ty t; int ret, val[16]; } Call;
typedef struct {
    Shader *S; Vm *vm; Block *mem; size_t used; jmp_buf jb; char err[160]; int vs;
    const char *text, *p; int line, nmade; Name *id; int nid, capid, head[512]; Macro *mac; int nmac, capmac; List tok; int pos; int work, nest, ncall, base;
    Node *nd; int nnd, capnd, *nhead; int *val, nval; Sym *sym; int nsym, capsym, nglob; Fn *fn; int nfn, capfn;
    int mask, kill, nret; Loop *loop; Call *call; int soft;
    struct { int id, n; int out[16]; } var[24]; int nvar;    /* varyings as the vertex shader leaves them */
} C;
static __attribute__((noreturn, format(printf, 2, 3))) void bad(C *c, const char *f, ...) { va_list a; va_start(a, f); vsnprintf(c->err, sizeof c->err, f, a); va_end(a); longjmp(c->jb, 1); }
static void *grab(C *c, size_t n) { if (n > MAXMEM || (c->used += n) > MAXMEM) bad(c, "the shader is too big"); Block *b = calloc(1, sizeof(Block) + 8 + n); if (!b) bad(c, "out of memory"); b->next = c->mem; c->mem = b; return (char *)b + ((sizeof(Block) + 7) & ~(size_t)7); }
static void *more(C *c, void *p, int *cap, int n, size_t sz) { if (n < *cap) return p; int k = *cap ? *cap * 2 : 32; void *q = grab(c, k * sz); if (n) memcpy(q, p, n * sz); *cap = k; return q; }
static void add(C *c, List *l, Tok t) { if (l->n >= MAXTOK || ++c->nmade > 8 * MAXTOK) bad(c, "the shader is too long"); l->t = more(c, l->t, &l->cap, l->n, sizeof(Tok)); l->t[l->n++] = t; }
static int name(C *c, const char *s, int len) {
    uint32_t h = 2166136261u; for (int i = 0; i < len; i++) h = (h ^ (uint8_t)s[i]) * 16777619u; int *p = &c->head[h & 511];
    for (int i = *p; i >= 0; i = c->id[i].next) if (c->id[i].len == len && !memcmp(c->id[i].s, s, len)) return i;
    c->id = more(c, c->id, &c->capid, c->nid, sizeof(Name)); c->id[c->nid] = (Name){ s, len, *p, 0 }; return *p = c->nid++;
}
static const char *txt(C *c, int id) { static char b[2][48]; static int k; k ^= 1; snprintf(b[k], sizeof b[k], "%.*s", c->id[id].len < 40 ? c->id[id].len : 40, c->id[id].s); return b[k]; }
static int alpha_(int x) { return (x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z') || x == '_'; }
static int digit(int x) { return x >= '0' && x <= '9'; }
#define P2(a, b) ((a) | (b) << 8)
static Tok lex(C *c) {
    const char *p = c->p; Tok t = { T_END, 0, { 0 } };
    for (;;) {
        if (*p == '\\' && (p[1] == '\n' || (p[1] == '\r' && p[2] == '\n'))) { p += p[1] == '\n' ? 2 : 3; c->line++; }
        else if (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\f' || *p == '\v') p++;
        else if (*p == '/' && p[1] == '/') while (*p && *p != '\n') p++;
        else if (*p == '/' && p[1] == '*') { for (p += 2; *p && (*p != '*' || p[1] != '/'); p++) if (*p == '\n') c->line++; if (*p) p += 2; }
        else break;
    }
    t.line = c->line; const char *s = p;
    if (!*p) { c->p = p; return t; }
    if (*p == '\n') { c->line++; c->p = p + 1; t.k = T_NL; return t; }
    if (alpha_(*p)) { while (alpha_(*p) || digit(*p)) p++; t.k = T_ID; t.u.v = name(c, s, (int)(p - s)); c->p = p; return t; }
    if (digit(*p) || (*p == '.' && digit(p[1]))) {
        int fl = 0; char b[40];
        if (*p == '0' && (p[1] == 'x' || p[1] == 'X')) { uint32_t v = 0; for (p += 2; digit(*p) || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'); p++) v = v << 4 | (uint32_t)(digit(*p) ? *p - '0' : (*p | 32) - 'a' + 10); t.k = T_INT; t.u.f = (float)(int32_t)v; c->p = p; return t; }
        while (digit(*p)) p++; if (*p == '.') { fl = 1; p++; while (digit(*p)) p++; }
        if ((*p == 'e' || *p == 'E') && (digit(p[1]) || ((p[1] == '+' || p[1] == '-') && digit(p[2])))) { fl = 1; p += 2; while (digit(*p)) p++; }
        int n = (int)(p - s); if (n > 39) n = 39; memcpy(b, s, n); b[n] = 0; if (*p == 'f' || *p == 'F') { fl = 1; p++; } t.k = fl ? T_NUM : T_INT; t.u.f = strtof(b, 0); c->p = p; if (alpha_(*p)) { bad(c, "line %d: a number followed by a letter", c->line); } return t;
    }
    t.k = T_P; t.u.v = *p++; static const char two[] = "<=>===!=&&||^^++--+=-=*=/="; for (int i = 0; two[i]; i += 2) if (two[i] == s[0] && two[i+1] == s[1]) { t.u.v = P2(s[0], s[1]); p++; break; }
    if (t.u.v < 256 && !strchr("+-*/%<>=!&|^~?:;,.()[]{}#", t.u.v)) bad(c, "line %d: a character that does not belong here (%d)", c->line, (uint8_t)*s);
    c->p = p; return t;
}

/* ---------- compiler: #define and #if ---------- */
#define ISP(t, x) ((t).k == T_P && (t).u.v == (x))
#define ISW(t, x) ((t).k == T_ID && (t).u.v == (x))
static void expand(C *c, const Tok *t, int n, List *out, int deep) {
    if (deep > 24) bad(c, "line %d: #defines inside #defines go too deep", n ? t->line : 0);
    for (int i = 0; i < n; i++) {
        int m = t[i].k == T_ID ? c->id[t[i].u.v].mac - 1 : -1; if (m < 0 || c->mac[m].busy) { add(c, out, t[i]); continue; }
        Macro M = c->mac[m]; List l = {0}; int line = t[i].line;
        if (M.np < 0) { c->mac[m].busy = 1; expand(c, M.t, M.n, &l, deep + 1); c->mac[m].busy = 0; }
        else {
            if (i + 1 >= n || !ISP(t[i+1], '(')) { add(c, out, t[i]); continue; }
            List arg[8] = {0}; int na = 0, lev = 0, from = i + 2, k = from;
            for (;; k++) { if (k >= n) bad(c, "line %d: ')' missing after %s", line, txt(c, t[i].u.v)); int shut = ISP(t[k], ')') && !lev; if (shut || (ISP(t[k], ',') && !lev)) { if (na < M.np) expand(c, t + from, k - from, &arg[na], deep + 1); na++; from = k + 1; if (shut) break; } else if (ISP(t[k], '(')) lev++; else if (ISP(t[k], ')')) lev--; }
            if (na != M.np && !(M.np == 0 && na == 1)) bad(c, "line %d: %s needs %d values", line, txt(c, t[i].u.v), M.np);
            List b = {0}; for (int j = 0; j < M.n; j++) { int q = -1; if (M.t[j].k == T_ID) for (int a = 0; a < M.np; a++) if (M.p[a] == M.t[j].u.v) q = a; if (q < 0) add(c, &b, M.t[j]); else for (int a = 0; a < arg[q].n; a++) add(c, &b, arg[q].t[a]); }
            c->mac[m].busy = 1; expand(c, b.t, b.n, &l, deep + 1); c->mac[m].busy = 0; i = k;
        }
        for (int j = 0; j < l.n; j++) { l.t[j].line = line; add(c, out, l.t[j]); }
    }
}
static void define(C *c, int id, const Tok *t, int n, int line) {       /* t: what follows the name; brackets count only when they touch it, see below */
    Macro m = { 0, 0, -1, 0, {0} }; int i = 0;
    if (n && ISP(t[0], '(') && t[0].line < 0) { m.np = 0; for (i = 1; i < n && !ISP(t[i], ')'); i++) if (t[i].k == T_ID) { if (m.np == 8) bad(c, "line %d: more than 8 values in a #define", line); m.p[m.np++] = t[i].u.v; } else if (!ISP(t[i], ',')) bad(c, "line %d: #define not understood", line); if (i++ >= n) bad(c, "line %d: ')' missing in a #define", line); }
    m.n = n - i; m.t = grab(c, (m.n + 1) * sizeof(Tok)); if (m.n) memcpy(m.t, t + i, m.n * sizeof(Tok)); for (int j = 0; j < m.n; j++) if (ISP(m.t[j], '#')) bad(c, "line %d: # inside a #define is not supported", line);
    c->mac = more(c, c->mac, &c->capmac, c->nmac, sizeof(Macro)); c->mac[c->nmac++] = m; c->id[id].mac = c->nmac;
}
typedef struct { const Tok *t; int n, i, deep; } Cond;
static int cond(C *c, Cond *q, int min, int line) {                     /* whole numbers in #if */
    int v = 0; if (++q->deep > NEST) bad(c, "line %d: #if goes too deep", line); if (q->i >= q->n) bad(c, "line %d: #if is not complete", line); Tok t = q->t[q->i++];
    if (ISP(t, '!')) v = !cond(c, q, 20, line); else if (ISP(t, '-')) v = (int)(0u - (uint32_t)cond(c, q, 20, line)); else if (ISP(t, '+')) v = cond(c, q, 20, line);
    else if (ISP(t, '(')) { v = cond(c, q, 0, line); if (q->i >= q->n || !ISP(q->t[q->i], ')')) bad(c, "line %d: ')' missing in #if", line); q->i++; }
    else if (t.k == T_INT || t.k == T_NUM) v = fabsf(t.u.f) < 2e9f ? (int)t.u.f : 0; else if (t.k != T_ID) bad(c, "line %d: #if not understood", line);
    while (q->i < q->n && q->t[q->i].k == T_P) {
        static const struct { int op, pr; } ops[] = { {P2('|','|'),1},{P2('&','&'),2},{P2('=','='),3},{P2('!','='),3},{'<',4},{'>',4},{P2('<','='),4},{P2('>','='),4},{'+',5},{'-',5},{'*',6},{'/',6},{'%',6} };
        int op = q->t[q->i].u.v, pr = -1; for (int i = 0; i < 13; i++) if (ops[i].op == op) pr = ops[i].pr; if (pr <= min) break; q->i++; int w = cond(c, q, pr, line);
        switch (op) { case P2('|','|'): v = v || w; break; case P2('&','&'): v = v && w; break; case P2('=','='): v = v == w; break; case P2('!','='): v = v != w; break; case '<': v = v < w; break; case '>': v = v > w; break; case P2('<','='): v = v <= w; break; case P2('>','='): v = v >= w; break;
            case '+': v = (int)((uint32_t)v + (uint32_t)w); break; case '-': v = (int)((uint32_t)v - (uint32_t)w); break; case '*': v = (int)((uint32_t)v * (uint32_t)w); break; default: if (!w || w == -1) v = op == '/' && w ? (int)(0u - (uint32_t)v) : 0; else v = op == '/' ? v / w : v % w; }
    }
    q->deep--; return v;
}
static void preprocess(C *c) {                                          /* text to c->tok */
    List raw = {0}; int first = 1, on[33] = {1}, done[33] = {1}, lev = 0; c->tok = (List){0};
    for (;;) {
        Tok t = lex(c); if (t.k == T_NL) { first = 1; continue; }
        if (t.k == T_END || (first && ISP(t, '#'))) { if (raw.n) expand(c, raw.t, raw.n, &c->tok, 0); raw.n = 0; if (t.k == T_END) break; }
        else { if (on[lev]) add(c, &raw, t); first = 0; continue; }
        List l = {0}; int line = t.line; Tok d = lex(c); if (d.k == T_NL) continue; if (d.k == T_END) break;
        int touch = 0; for (;;) { const char *at = c->p; int k = l.n; t = lex(c); if (t.k == T_NL || t.k == T_END) break; if (k == 1) touch = *at == '('; add(c, &l, t); }
        if (d.k != T_ID) continue; int w = d.u.v;
        int isif = w == W_ifdef || w == W_ifndef || w == W_if;
        if (isif) { if (lev == 32) bad(c, "line %d: #if goes too deep", line); lev++; on[lev] = 0; done[lev] = !on[lev-1]; if (done[lev]) continue; }      /* done: no further branch of this #if can be used */
        if (w == W_ifdef || w == W_ifndef) { if (!l.n || l.t[0].k != T_ID) bad(c, "line %d: a name is missing", line); on[lev] = done[lev] = (c->id[l.t[0].u.v].mac != 0) == (w == W_ifdef); continue; }
        if (w == W_elif || w == W_else || w == W_endif) {
            if (!lev) bad(c, "line %d: #%s without #if", line, txt(c, w)); if (w == W_endif) { lev--; continue; } if (done[lev]) { on[lev] = 0; continue; } if (w == W_else) { on[lev] = done[lev] = 1; continue; }
        }
        if (isif || w == W_elif) {
            List m = {0}, x = {0}; for (int i = 0; i < l.n; i++) if (ISW(l.t[i], W_defined)) { int br = i + 1 < l.n && ISP(l.t[i+1], '('); i += 1 + br; if (i >= l.n || l.t[i].k != T_ID) bad(c, "line %d: a name is missing", line); Tok o = { T_INT, line, { .f = (float)(c->id[l.t[i].u.v].mac != 0) } }; add(c, &m, o); i += br; } else add(c, &m, l.t[i]);
            expand(c, m.t, m.n, &x, 0); Cond q = { x.t, x.n, 0, 0 }; on[lev] = done[lev] = cond(c, &q, 0, line) != 0; continue;
        }
        if (!on[lev]) continue;
        if (w == W_define) { if (!l.n || l.t[0].k != T_ID) bad(c, "line %d: a name is missing", line); if (touch && l.n > 1) l.t[1].line = -1; define(c, l.t[0].u.v, l.t + 1, l.n - 1, line); }
        else if (w == W_undef) { if (l.n && l.t[0].k == T_ID) c->id[l.t[0].u.v].mac = 0; }
        else if (w == W_error) bad(c, "line %d: #error", line);
        else if (w != W_extension && w != W_pragma && w != W_version && w != W_line) bad(c, "line %d: #%s not understood", line, txt(c, w));
    }
    if (lev) bad(c, "#endif missing at the end");
    Tok e = { T_END, c->line, { 0 } }; add(c, &c->tok, e);
}

/* ---------- compiler: the list of operations ---------- */
#define ISK(n) (c->nd[n].op == O_K)
#define KV(n) (c->nd[n].k)
static int nd(C *c, int op, int a, int b, int e, float k);
static int num(C *c, float k) { return nd(c, O_K, 0, 0, 0, k); }
#define K0 0                                    /* nodes 0 and 1 are the numbers 0 and 1, also false and true */
#define K1 1
static int nd(C *c, int op, int a, int b, int e, float k) {
    int na = NARG[op], *arg[3] = { &a, &b, &e };
    if ((op == O_ADD || op == O_MUL || op == O_MIN || op == O_MAX || op == O_EQ || op == O_NE) && a > b) { int t = a; a = b; b = t; }
    if (na && op != O_TEX && op != O_UIDX) {
        int all = 1; for (int i = 0; i < na; i++) all &= ISK(*arg[i]);
        if (all) { float r[4 * LANES] = {0}; Ins x = { (uint16_t)op, 3 * LANES, 0, LANES, 2 * LANES }; for (int i = 0; i < na; i++) for (int j = 0; j < 4; j++) r[i * LANES + j] = KV(*arg[i]); exec(&x, 1, r, 1, 0, 0, 0); return num(c, r[3 * LANES]); }
    }
    switch (op) {
    case O_ADD: if (a == K0) return b; break;
    case O_SUB: if (b == K0) return a; break;
    case O_MUL: if (a == K0) return K0; if (a == K1) return b; if (b == K1) return a; if (b == K0) return K0; break;
    case O_DIV: if (b == K1) return a; if (ISK(b)) { union { float f; uint32_t u; } x = { KV(b) }; uint32_t ex = x.u >> 23 & 255; if (!(x.u & 0x7FFFFF) && ex > 1 && ex < 253) return nd(c, O_MUL, a, num(c, 1 / KV(b)), 0, 0); } break;
    case O_MIN: case O_MAX: if (a == b) return a; break;
    case O_SEL:
        if (c->nd[a].op == O_NOT) return nd(c, O_SEL, c->nd[a].a, e, b, 0); if (c->nd[b].op == O_SEL && c->nd[b].a == a) b = c->nd[b].b; if (c->nd[e].op == O_SEL && c->nd[e].a == a) e = c->nd[e].c;
        if (b == e) return b; if (ISK(a)) return KV(a) != 0 ? b : e; if (b == K1 && e == K0) return a; break;
    case O_NOT: if (c->nd[a].op == O_NOT) return c->nd[a].a; break;
    case O_POW: if (ISK(b)) { if (KV(b) == 1) return a; if (KV(b) == 2) return nd(c, O_MUL, a, a, 0, 0); if (KV(b) == 0.5f) return nd(c, O_SQRT, a, 0, 0, 0); } break;
    case O_FLOOR: case O_TRUNC: { int o = c->nd[a].op; if (o == O_FLOOR || o == O_TRUNC || (o >= O_LT && o <= O_NOT)) return a; break; }
    }
    union { float f; uint32_t u; } kk = { k }; uint32_t h = ((((uint32_t)op * 31 + (uint32_t)a) * 0x9E3779B1u ^ (uint32_t)b) * 0x9E3779B1u ^ (uint32_t)e ^ kk.u) * 0x9E3779B1u; int *p = &c->nhead[h >> 20];
    for (int i = *p; i >= 0; i = c->nd[i].next) { Node *q = &c->nd[i]; union { float f; uint32_t u; } qk = { q->k }; if (q->op == op && q->a == a && q->b == b && q->c == e && qk.u == kk.u) return i; }
    if (c->nnd >= MAXNODE) bad(c, "the shader does too much per pixel"); c->nd = more(c, c->nd, &c->capnd, c->nnd, sizeof(Node)); int dep = 0; for (int i = 0; i < na; i++) dep |= c->nd[*arg[i]].dep;
    if (op == O_IN) dep = (a >= IN_R && a <= IN_A) ? DEP_FLAT : a == IN_TEXEL ? DEP_TEXEL : a >= IN_GEN && c->S->gflat[a - IN_GEN] ? DEP_FLAT : DEP_POS;
    if ((op == O_UNI || op == O_UIDX) && c->S->mat >= 0) { int u = op == O_UNI ? a : b; if (u >= c->S->mat && u < c->S->mat + 80) dep |= DEP_POS; }
    c->nd[c->nnd] = (Node){ (uint8_t)op, (uint8_t)dep, a, b, e, k, *p }; return *p = c->nnd++;
}
static int N1(C *c, int op, int a) { return nd(c, op, a, 0, 0, 0); }
static int N2(C *c, int op, int a, int b) { return nd(c, op, a, b, 0, 0); }
static int sel(C *c, int m, int a, int b) { return nd(c, O_SEL, m, a, b, 0); }
static int and(C *c, int a, int b) { return a == b ? a : N2(c, O_MUL, a, b); }
static int or(C *c, int a, int b) { return a == b ? a : a == K1 || b == K1 ? K1 : a == K0 ? b : b == K0 ? a : N2(c, O_MAX, a, b); }
static int smooth(C *c, int a, int b, int x) { int q = N2(c, O_DIV, N2(c, O_SUB, x, a), N2(c, O_SUB, b, a)); q = N2(c, O_MIN, N2(c, O_MAX, q, K0), K1); return N2(c, O_MUL, N2(c, O_MUL, q, q), N2(c, O_SUB, num(c, 3), N2(c, O_MUL, num(c, 2), q))); }
static int mix_(C *c, int a, int b, int t) { return N2(c, O_ADD, N2(c, O_MUL, N2(c, O_SUB, b, a), t), a); }

/* ---------- compiler: expressions ---------- */
#define TK (c->tok.t[c->pos])
static __attribute__((noreturn, format(printf, 2, 3))) void oops(C *c, const char *f, ...) { char b[120]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); bad(c, "line %d: %s", TK.line, b); }
static const char *here(C *c) { static char b[56]; Tok t = TK; if (t.k == T_ID) snprintf(b, sizeof b, "'%s'", txt(c, t.u.v)); else if (t.k == T_P) snprintf(b, sizeof b, "'%c%c'", t.u.v & 255, t.u.v >> 8); else snprintf(b, sizeof b, "%s", t.k == T_END ? "the end of the text" : "a number"); return b; }
static Tok next(C *c) { Tok t = TK; if (t.k != T_END) c->pos++; if (++c->work > MAXWORK) oops(c, "the shader takes too much work to compile"); return t; }
static int is(C *c, int p) { if (!ISP(TK, p)) return 0; next(c); return 1; }
static void want(C *c, int p) { if (!is(c, p)) oops(c, "'%c' expected before %s", p, here(c)); }
static void deeper(C *c) { if (++c->nest > NEST) oops(c, "nested too deep"); }
static int tyword(int w, Ty *t) {
    static const Ty T[] = { {'v',0,0,0},{'f',1,1,0},{'i',1,1,0},{'b',1,1,0},{'f',2,1,0},{'f',3,1,0},{'f',4,1,0},{'i',2,1,0},{'i',3,1,0},{'i',4,1,0},{'b',2,1,0},{'b',3,1,0},{'b',4,1,0},{'f',2,2,0},{'f',3,3,0},{'f',4,4,0},{'s',1,1,0} };
    if (w < 0 || w > W_sampler2D) return 0; *t = T[w]; return 1;
}
static int istype(Tok t) { Ty y; return t.k == T_ID && tyword(t.u.v, &y); }
static int size(Ty t) { return t.r * t.c * (t.arr ? t.arr : 1); }
static V val(int b, int r, int cc) { V v; memset(&v, 0, sizeof v); v.t = (Ty){ (uint8_t)b, (uint8_t)r, (uint8_t)cc, 0 }; v.sym = -1; v.dyn = -1; return v; }
static V one(int b, int n) { V v = val(b, 1, 1); v.n[0] = n; return v; }
static int newsym(C *c, int id, Ty t, int ro) {
    int n = size(t); if (n > MAXVAL - c->nval) oops(c, "too many variables"); c->sym = more(c, c->sym, &c->capsym, c->nsym, sizeof(Sym)); c->sym[c->nsym] = (Sym){ id, c->nval, c->mask, ro, t };
    for (int i = 0; i < n; i++) c->val[c->nval++] = K0; return c->nsym++;
}
static int newuni(C *c, int id, Ty t) {                                 /* the same uniform may be in both parts */
    Shader *S = c->S; char nm[64]; snprintf(nm, sizeof nm, "%.*s", c->id[id].len < 63 ? c->id[id].len : 63, c->id[id].s); int n = size(t), i; for (i = 0; i < S->nun; i++) if (!strcmp(S->un[i].name, nm)) break;
    if (i < S->nun) { Uni *u = &S->un[i]; if (u->n != n || (u->smp >= 0) != (t.b == 's')) oops(c, "%s has two different types", nm); return i; }
    if (t.b != 's' && S->nU + n > MAXUNI) oops(c, "too many uniforms");
    Uni *q = realloc(S->un, (S->nun + 1) * sizeof(Uni)); if (!q) bad(c, "out of memory"); S->un = q; q = &S->un[S->nun]; memset(q, 0, sizeof *q); memcpy(q->name, nm, 64); q->n = n; q->rows = t.r * t.c; q->bl = t.b == 'b'; q->smp = -1; q->at = S->nU;
    if (t.b == 's') { if (t.arr) oops(c, "a list of textures is not supported"); q->n = 1; if (!strcmp(nm, "gm_BaseTexture")) q->smp = 0; else { int k = 1; for (int j = 0; j < S->nun; j++) if (S->un[j].smp >= k) k = S->un[j].smp + 1; if (k >= NSTAGE) oops(c, "more than %d textures", NSTAGE); q->smp = k; } }
    else { S->nU += n; if (!strcmp(nm, "gm_Matrices") && n == 80) S->mat = q->at; if (!strcmp(nm, "gm_PS_FogEnabled")) S->fogon = q->at; if (!strcmp(nm, "gm_FogColour") && n == 4) S->fogcol = q->at; }
    return S->nun++;
}
static int unisym(C *c, int id, Ty t) { int u = newuni(c, id, t), s = newsym(c, id, t, 1), at = c->sym[s].at; Uni q = c->S->un[u]; if (q.smp >= 0) c->val[at] = q.smp; else for (int i = 0; i < q.n; i++) c->val[at + i] = nd(c, O_UNI, q.at + i, 0, 0, 0); return s; }
static int find(C *c, int id) {
    for (int i = c->nsym - 1; i >= c->base; i--) if (c->sym[i].id == id) return i;
    int g = c->nglob < c->nsym ? c->nglob : c->nsym; for (int i = g - 1; i >= 0; i--) if (c->sym[i].id == id) return i; return -1;
}
/* GameMaker writes these in front of the text; without them they still work */
static const struct { const char *n; Ty t; } GIVEN[] = { {"gm_BaseTexture",{'s',1,1,0}},{"gm_Matrices",{'f',4,4,5}},{"gm_PS_FogEnabled",{'b',1,1,0}},{"gm_VS_FogEnabled",{'b',1,1,0}},{"gm_FogColour",{'f',4,1,0}},{"gm_FogStart",{'f',1,1,0}},{"gm_RcpFogRange",{'f',1,1,0}},{"gm_AlphaTestEnabled",{'b',1,1,0}},{"gm_AlphaRefValue",{'f',1,1,0}},{"gm_LightingEnabled",{'b',1,1,0}},{"gm_AmbientColour",{'f',4,1,0}},{"gm_Lights_Direction",{'f',4,1,8}},{"gm_Lights_PosRange",{'f',4,1,8}},{"gm_Lights_Colour",{'f',4,1,8}} };

static V expr(C *c); static V assign(C *c); static V ternary(C *c); static V unary(C *c); static void block(C *c);
/* code under a condition only matters for pixels where it holds: 1 = q is true for all of them, -1 = false */
static int known(C *c, int q) {
    int todo[32], n = 0; todo[n++] = c->mask;
    for (int steps = 0; n && steps < 64; steps++) { int m = todo[--n]; Node *x = &c->nd[m]; if (m == q) return 1; if (x->op == O_NOT && x->a == q) return -1; if (x->op == O_MUL && n < 31) { int lo = x->a, hi = x->b; todo[n++] = lo; todo[n++] = hi; } }
    return 0;
}
static int seen(C *c, int n) { if (c->mask != K1) for (int k; c->nd[n].op == O_SEL && (k = known(c, c->nd[n].a)) != 0; ) n = k > 0 ? c->nd[n].b : c->nd[n].c; if (c->mask != K1 && !ISK(n)) { int k = known(c, n); if (k) return k > 0 ? K1 : K0; } return n; }       /* a condition is itself the number 1 or 0 */
static void load(C *c, V *v) {                                          /* fill n from the variable */
    int s = v->sym, k = size(v->t); if (v->t.arr) return; Sym *y = &c->sym[s];
    if (v->dyn < 0) { for (int i = 0; i < k; i++) v->n[i] = seen(c, c->val[y->at + v->map[i]]); return; }
    for (int i = 0; i < k; i++) {
        int *q = c->val + y->at + v->map[i], uni = v->dn > 2; for (int j = 0; j < v->dn && uni; j++) uni = c->nd[q[j * v->dst]].op == O_UNI && c->nd[q[j * v->dst]].a == c->nd[q[0]].a + j * v->dst;
        if (uni) { v->n[i] = nd(c, O_UIDX, N2(c, O_MUL, v->dyn, num(c, (float)v->dst)), c->nd[q[0]].a, (v->dn - 1) * v->dst, 0); continue; }
        int r = q[(v->dn - 1) * v->dst]; for (int j = v->dn - 2; j >= 0; j--) { q = c->val + c->sym[s].at + v->map[i]; r = sel(c, N2(c, O_LE, v->dyn, num(c, (float)j)), q[j * v->dst], r); } v->n[i] = r;
    }
}
static void toint(C *c, V *v, int b) { if (v->t.b == b) return; for (int i = 0; i < size(v->t); i++) v->n[i] = b == 'i' ? N1(c, O_TRUNC, v->n[i]) : b == 'b' ? N2(c, O_NE, v->n[i], K0) : v->n[i]; v->t.b = (uint8_t)b; }
static void store(C *c, const V *l, V *x) {
    if (l->sym < 0) oops(c, "this cannot be assigned to"); Sym *y = &c->sym[l->sym]; if (y->ro) oops(c, "%s cannot be changed", txt(c, y->id)); if (l->t.arr || x->t.arr) oops(c, "whole lists cannot be assigned");
    if (l->t.r != x->t.r || l->t.c != x->t.c || x->t.b == 's' || x->t.b == 'v' || (l->t.b != x->t.b && !(l->t.b == 'f' && x->t.b == 'i'))) oops(c, "the two sides of = have different types");
    int m = c->mask == y->mask ? K1 : c->mask, at = y->at;
    for (int i = 0; i < size(l->t); i++) { if (l->dyn < 0) { int *q = &c->val[at + l->map[i]]; *q = sel(c, m, x->n[i], *q); } else for (int j = 0; j < l->dn; j++) { int k = and(c, m, N2(c, O_EQ, l->dyn, num(c, (float)j))), *q = &c->val[at + l->map[i] + j * l->dst]; *q = sel(c, k, x->n[i], *q); } }
}
static int wide_(V *v, int i) { return v->n[size(v->t) == 1 ? 0 : i]; }
static __attribute__((noinline)) V bin(C *c, int p, V a, V b) {
    if (a.t.arr || b.t.arr || !strchr("fib", a.t.b) || !strchr("fib", b.t.b)) oops(c, "these values cannot be combined"); int na = size(a.t), nb = size(b.t);
    if (p == P2('=','=') || p == P2('!','=')) { if (na != nb || a.t.r != b.t.r) oops(c, "values of different types are compared"); int r = K1; for (int i = 0; i < na; i++) r = and(c, r, N2(c, O_EQ, a.n[i], b.n[i])); return one('b', p == P2('=','=') ? r : N1(c, O_NOT, r)); }
    if (a.t.b == 'b' || b.t.b == 'b') oops(c, "true and false cannot be used in a sum"); int in = a.t.b == 'i' && b.t.b == 'i';
    if (p == '<' || p == '>' || p == P2('<','=') || p == P2('>','=')) { if (na != 1 || nb != 1) oops(c, "only single numbers can be compared with < and >"); int s = (p & 255) == '>'; return one('b', N2(c, p > 255 ? O_LE : O_LT, s ? b.n[0] : a.n[0], s ? a.n[0] : b.n[0])); }
    if (p == '*' && na > 1 && nb > 1 && (a.t.c > 1 || b.t.c > 1)) {     /* matrix products; numbers are stored column by column */
        int ar = a.t.r, ac = a.t.c, br = b.t.r, bc = b.t.c, row = ac == 1; if (row) { ac = ar; ar = 1; } if (ac != br) oops(c, "the sizes of a matrix product do not fit"); V v = val('f', row ? bc : ar, row ? 1 : bc);
        for (int j = 0; j < bc; j++) for (int i = 0; i < ar; i++) { int s = K0; for (int k = 0; k < ac; k++) s = N2(c, O_ADD, s, N2(c, O_MUL, a.n[row ? k : k * ar + i], b.n[j * br + k])); v.n[row ? j : j * ar + i] = s; } return v;
    }
    if (na > 1 && nb > 1 && (a.t.r != b.t.r || a.t.c != b.t.c)) oops(c, "values of different sizes are combined");
    V v = val(in ? 'i' : 'f', na >= nb ? a.t.r : b.t.r, na >= nb ? a.t.c : b.t.c); int op = p == '+' ? O_ADD : p == '-' ? O_SUB : p == '*' ? O_MUL : O_DIV;
    for (int i = 0; i < size(v.t); i++) { v.n[i] = N2(c, op, wide_(&a, i), wide_(&b, i)); if (in && op == O_DIV) v.n[i] = N1(c, O_TRUNC, v.n[i]); } return v;
}
static __attribute__((noinline)) V construct(C *c, Ty t) {
    V v = val(t.b, t.r, t.c); int n = 0, need = size(t), args = 0; want(c, '('); if (is(c, ')')) oops(c, "a value is missing");
    do {
        V x = assign(c); if (x.t.arr || !strchr("fib", x.t.b)) oops(c, "this value cannot be used here"); toint(c, &x, t.b); args++; int k = size(x.t);
        if (args == 1 && ISP(TK, ')')) {                                /* one value */
            if (k == 1) { for (int i = 0; i < need; i++) v.n[i] = t.c > 1 && i / t.r != i % t.r ? K0 : x.n[0]; n = need; break; }
            if (t.c > 1 && x.t.c > 1) { for (int i = 0; i < need; i++) { int col = i / t.r, row = i % t.r; v.n[i] = col < x.t.c && row < x.t.r ? x.n[col * x.t.r + row] : col == row ? K1 : K0; } n = need; break; }
        }
        if (n >= need) oops(c, "too many values"); for (int i = 0; i < k && n < need; i++) v.n[n++] = x.n[i];
    } while (is(c, ','));
    want(c, ')'); if (n < need) oops(c, "too few values"); return v;
}
static int dot_(C *c, const V *a, const V *b) { int s = K0; for (int i = 0; i < size(a->t); i++) s = N2(c, O_ADD, s, N2(c, O_MUL, a->n[i], b->n[i])); return s; }
static __attribute__((noinline)) V builtin(C *c, int w, V *a, int n) {
    static const struct { int w, op; } S1[] = { {W_sin,O_SIN},{W_cos,O_COS},{W_tan,O_TAN},{W_asin,O_ASIN},{W_acos,O_ACOS},{W_exp,O_EXP},{W_log,O_LOG},{W_exp2,O_EXP2},{W_log2,O_LOG2},{W_sqrt,O_SQRT},{W_abs,O_ABS},{W_sign,O_SIGN},{W_floor,O_FLOOR},{W_fract,O_FRACT},{W_not,O_NOT} };
    int need = w == W_clamp || w == W_mix || w == W_smoothstep || w == W_faceforward || w == W_refract ? 3 : w == W_pow || w == W_mod || w == W_min || w == W_max || w == W_step || w == W_distance || w == W_dot || w == W_cross || w == W_reflect || w == W_matrixCompMult || (w >= W_lessThan && w <= W_notEqual) || w >= W_texture2D ? 2 : 1;
    if (n != need && !(w == W_atan && n == 2) && !(w == W_texture2D && n == 3) && !((w == W_texture2DLod || w == W_texture2DLodEXT || w == W_texture2DProj) && n == 3)) oops(c, "%s needs %d values", WORD[w], need);
    if (w >= W_texture2D) {
        if (a[0].t.b != 's') oops(c, "%s needs a texture", WORD[w]); int k = size(a[1].t), proj = w == W_texture2DProj; if (a[1].t.b != 'f' || a[1].t.c != 1 || a[1].t.arr || (proj ? k < 3 : k != 2)) oops(c, "%s needs a position of two numbers", WORD[w]);
        int u = a[1].n[0], v = a[1].n[1], t; if (proj) { u = N2(c, O_DIV, u, a[1].n[k-1]); v = N2(c, O_DIV, v, a[1].n[k-1]); }
        if (!a[0].n[0] && !c->vs && c->nd[u].op == O_IN && c->nd[u].a == IN_U && c->nd[v].op == O_IN && c->nd[v].a == IN_V) t = nd(c, O_IN, IN_TEXEL, 0, 0, 0); else t = nd(c, O_TEX, u, v, a[0].n[0], 0);
        V r = val('f', 4, 1); for (int i = 0; i < 4; i++) r.n[i] = N1(c, O_B0 + i, t); return r;
    }
    int big = 0; for (int i = 0; i < n; i++) { if (a[i].t.arr || !strchr("fib", a[i].t.b)) oops(c, "%s cannot use this value", WORD[w]); if (size(a[i].t) > size(a[big].t)) big = i; } Ty t = a[big].t; int m = size(t);
    for (int i = 0; i < n; i++) { int k = size(a[i].t); if (k != m && k != 1) oops(c, "%s needs values of the same size", WORD[w]); } V r = val(t.b, t.r, t.c); if (w != W_abs && w != W_sign && w != W_min && w != W_max && w != W_clamp && w != W_mod) r.t.b = w == W_not ? 'b' : 'f';
    for (int i = 0; i < 15; i++) if (S1[i].w == w) { for (int j = 0; j < m; j++) r.n[j] = N1(c, S1[i].op, a[0].n[j]); return r; }
#define A(i) wide_(&a[i], j)
#define EV(e) { for (int j = 0; j < m; j++) r.n[j] = e; return r; }
    switch (w) {
    case W_radians: EV(N2(c, O_MUL, A(0), num(c, 0.017453292f))) case W_degrees: EV(N2(c, O_MUL, A(0), num(c, 57.29578f)))
    case W_atan: if (n == 2) EV(N2(c, O_ATAN2, A(0), A(1))) EV(N1(c, O_ATAN, A(0)))
    case W_pow: EV(N2(c, O_POW, A(0), A(1))) case W_inversesqrt: EV(N2(c, O_DIV, K1, N1(c, O_SQRT, A(0))))
    case W_ceil: EV(N1(c, O_NEG, N1(c, O_FLOOR, N1(c, O_NEG, A(0))))) case W_mod: EV(N2(c, O_SUB, A(0), N2(c, O_MUL, A(1), N1(c, O_FLOOR, N2(c, O_DIV, A(0), A(1))))))
    case W_min: EV(N2(c, O_MIN, A(0), A(1))) case W_max: EV(N2(c, O_MAX, A(0), A(1))) case W_clamp: EV(N2(c, O_MIN, N2(c, O_MAX, A(0), A(1)), A(2)))
    case W_mix: EV(mix_(c, A(0), A(1), A(2))) case W_step: EV(N2(c, O_LE, A(0), A(1)))
    case W_smoothstep: EV(smooth(c, A(0), A(1), A(2)))
    case W_matrixCompMult: EV(N2(c, O_MUL, A(0), A(1)))
    case W_length: return one('f', m == 1 ? N1(c, O_ABS, a[0].n[0]) : N1(c, O_SQRT, dot_(c, &a[0], &a[0])));
    case W_lessThan: r.t.b = 'b'; EV(N2(c, O_LT, A(0), A(1))) case W_lessThanEqual: r.t.b = 'b'; EV(N2(c, O_LE, A(0), A(1))) case W_greaterThan: r.t.b = 'b'; EV(N2(c, O_LT, A(1), A(0))) case W_greaterThanEqual: r.t.b = 'b'; EV(N2(c, O_LE, A(1), A(0)))
    case W_equal: r.t.b = 'b'; EV(N2(c, O_EQ, A(0), A(1))) case W_notEqual: r.t.b = 'b'; EV(N2(c, O_NE, A(0), A(1)))
    case W_any: { int q = K0; for (int j = 0; j < m; j++) q = or(c, q, a[0].n[j]); return one('b', q); } case W_all: { int q = K1; for (int j = 0; j < m; j++) q = and(c, q, a[0].n[j]); return one('b', q); }
    case W_normalize: { int l = N1(c, O_SQRT, dot_(c, &a[0], &a[0])); EV(N2(c, O_DIV, A(0), l)) }
    }
    if (w != W_refract) for (int i = 0; i < n; i++) if (size(a[i].t) != m) oops(c, "%s needs values of the same size", WORD[w]);
    switch (w) {
    case W_distance: { for (int j = 0; j < m; j++) r.n[j] = N2(c, O_SUB, A(0), A(1)); return one('f', m == 1 ? N1(c, O_ABS, r.n[0]) : N1(c, O_SQRT, dot_(c, &r, &r))); }
    case W_dot: return one('f', dot_(c, &a[0], &a[1]));
    case W_cross: if (m != 3) oops(c, "cross needs two vec3"); for (int j = 0; j < 3; j++) { int p = (j + 1) % 3, q = (j + 2) % 3; r.n[j] = N2(c, O_SUB, N2(c, O_MUL, a[0].n[p], a[1].n[q]), N2(c, O_MUL, a[0].n[q], a[1].n[p])); } return r;
    case W_faceforward: { int q = N2(c, O_LT, dot_(c, &a[2], &a[1]), K0); EV(sel(c, q, A(0), N1(c, O_NEG, A(0)))) }
    case W_reflect: { int q = N2(c, O_MUL, num(c, 2), dot_(c, &a[1], &a[0])); EV(N2(c, O_SUB, A(0), N2(c, O_MUL, q, A(1)))) }
    case W_refract: { if (size(a[2].t) != 1 || size(a[0].t) != size(a[1].t)) oops(c, "refract needs two directions and a number"); int e = a[2].n[0], q = dot_(c, &a[1], &a[0]), k = N2(c, O_SUB, K1, N2(c, O_MUL, N2(c, O_MUL, e, e), N2(c, O_SUB, K1, N2(c, O_MUL, q, q)))), neg = N2(c, O_LT, k, K0), z = N2(c, O_ADD, N2(c, O_MUL, e, q), N1(c, O_SQRT, N2(c, O_MAX, k, K0))); EV(sel(c, neg, K0, N2(c, O_SUB, N2(c, O_MUL, e, A(0)), N2(c, O_MUL, z, A(1))))) }
    }
    oops(c, "%s is not supported", WORD[w]);
}
static __attribute__((noinline)) V call(C *c, int id) {                                           /* the name and '(' have been read */
    V a[10]; int n = 0; if (!is(c, ')')) { do { if (n == 10) oops(c, "more than 10 values"); a[n++] = assign(c); } while (is(c, ',')); want(c, ')'); }
    Fn *f = 0; for (int k = 0; k < 2 && !f; k++) for (int i = 0; i < c->nfn && !f; i++) { Fn *g = &c->fn[i]; if (g->id != id || g->np != n || g->body < 0) continue; int ok = 1; for (int j = 0; j < n; j++) ok &= a[j].t.r == g->pt[j].r && a[j].t.c == g->pt[j].c && a[j].t.arr == g->pt[j].arr && (a[j].t.b == g->pt[j].b || (k && a[j].t.b == 'i' && g->pt[j].b == 'f')); if (ok) f = g; }
    if (!f) { if (id >= W_radians && id <= W_texture2DProj) return builtin(c, id, a, n); oops(c, "no function '%s' for these values", txt(c, id)); }
    if (++c->ncall > CALLS) oops(c, "functions call each other too deep"); deeper(c); Fn F = *f; int pos = c->pos, base = c->base, mask = c->mask, nval = c->nval, nsym = c->nsym, first = nsym; Loop *lp = c->loop; Call *up = c->call, me; memset(&me, 0, sizeof me); me.t = F.ret;
    for (int i = 0; i < n; i++) { int s = newsym(c, F.pid[i], F.pt[i], F.pt[i].b == 's'), at = c->sym[s].at; if (F.pq[i] == 2) continue; if (F.pt[i].arr) for (int j = 0; j < size(F.pt[i]); j++) c->val[at + j] = c->val[c->sym[a[i].sym].at + a[i].map[0] + j]; else for (int j = 0; j < size(F.pt[i]); j++) c->val[at + j] = a[i].n[j]; }
    c->base = first; c->loop = 0; c->call = &me; c->pos = F.body; block(c); c->mask = mask; c->base = base; c->loop = lp; c->call = up; c->pos = pos;
    V r = val(F.ret.b, F.ret.r, F.ret.c); memcpy(r.n, me.val, sizeof me.val);
    for (int i = 0; i < n; i++) if (F.pq[i] & 2) { if (F.pt[i].arr) oops(c, "a list cannot be given back"); V x = val(F.pt[i].b, F.pt[i].r, F.pt[i].c); for (int j = 0; j < size(x.t); j++) x.n[j] = c->val[c->sym[first + i].at + j]; if (a[i].sym >= first) oops(c, "this cannot be assigned to"); store(c, &a[i], &x); }
    c->nsym = nsym; c->nval = nval; c->ncall--; c->nest--; return r;
}
static __attribute__((noinline)) V primary(C *c) {
    Tok t = next(c); if (t.k == T_NUM) return one('f', num(c, t.u.f)); if (t.k == T_INT) return one('i', num(c, t.u.f)); if (ISP(t, '(')) { V v = expr(c); want(c, ')'); v.sym = -1; return v; }
    c->pos -= t.k != T_END; if (t.k != T_ID) oops(c, "a value is expected before %s", here(c)); int id = t.u.v; if (id == W_true || id == W_false) { next(c); return one('b', id == W_true); }
    Ty y; if (tyword(id, &y)) { if (y.b == 'v' || y.b == 's') oops(c, "%s cannot be used here", here(c)); next(c); return construct(c, y); }
    if (ISP(c->tok.t[c->pos + 1], '(')) { next(c); next(c); return call(c, id); }
    int s = find(c, id); if (s < 0) for (int i = 0; i < (int)(sizeof GIVEN / sizeof *GIVEN) && s < 0; i++) if ((int)strlen(GIVEN[i].n) == c->id[id].len && !memcmp(GIVEN[i].n, c->id[id].s, c->id[id].len)) s = unisym(c, id, GIVEN[i].t);
    if (s < 0) oops(c, "unknown name %s", here(c)); next(c);
    V v = val(c->sym[s].t.b, c->sym[s].t.r, c->sym[s].t.c); v.t.arr = c->sym[s].t.arr; v.sym = s; if (v.t.b == 's') { v.n[0] = c->val[c->sym[s].at]; v.sym = -1; return v; } if (!v.t.arr) for (int i = 0; i < size(v.t); i++) v.map[i] = (int16_t)i; load(c, &v); return v;
}
static V postfix(C *c) {
    V v = primary(c);
    for (;;) {
        if (is(c, '[')) {
            V x = expr(c); want(c, ']'); if (x.t.b != 'i' || size(x.t) != 1 || x.t.arr) oops(c, "the number in [ ] must be an int"); int cnt = v.t.arr ? v.t.arr : v.t.c > 1 ? v.t.c : v.t.r, st = v.t.arr ? v.t.r * v.t.c : v.t.c > 1 ? v.t.r : 1; if (cnt < 2 && !v.t.arr) oops(c, "[ ] after a single number");
            V r = val(v.t.b, v.t.arr ? v.t.r : v.t.c > 1 ? v.t.r : 1, v.t.arr ? v.t.c : 1); int m = size(r.t), i0 = x.n[0], k = 0, fix = ISK(i0); if (fix) { float f = KV(i0); if (!(f >= 0 && f < (float)cnt)) oops(c, "[%g] is outside a list of %d", (double)f, cnt); k = (int)f; }
            if (v.sym >= 0 && !(v.dyn >= 0 && !fix)) { r.sym = v.sym; r.dyn = v.dyn; r.dst = v.dst; r.dn = v.dn; for (int i = 0; i < m; i++) r.map[i] = (int16_t)(v.t.arr ? v.map[0] + k * st + i : v.map[k * st + i]); if (!fix) { if (!v.t.arr) for (int i = 1; i < cnt * st; i++) if (v.map[i] != v.map[0] + i) oops(c, "[ ] after mixed letters is not supported"); r.dyn = i0; r.dst = st; r.dn = cnt; } load(c, &r); }
            else { if (v.t.arr) oops(c, "this list cannot be used here"); for (int i = 0; i < m; i++) { int q = v.n[(fix ? k : cnt - 1) * st + i]; if (!fix) for (int j = cnt - 2; j >= 0; j--) q = sel(c, N2(c, O_LE, i0, num(c, (float)j)), v.n[j * st + i], q); r.n[i] = q; } }
            v = r;
        } else if (is(c, '.')) {
            Tok t = TK; if (t.k != T_ID) oops(c, "letters such as xyz are expected before %s", here(c)); Name *q = &c->id[t.u.v]; if (v.t.arr || v.t.c > 1 || v.t.r < 2 || q->len > 4) oops(c, "%s does not fit here", here(c)); V r = val(v.t.b, q->len, 1); int set = -1, dup = 0; r.sym = v.sym; r.dyn = v.dyn; r.dst = v.dst; r.dn = v.dn;
            for (int i = 0; i < q->len; i++) { static const char L[] = "xyzwrgbastpq"; const char *p = memchr(L, q->s[i], 12); int k = p ? (int)(p - L) : 99; if (k == 99 || k % 4 >= v.t.r || (set >= 0 && k / 4 != set)) oops(c, "%s does not fit here", here(c)); set = k / 4; r.n[i] = v.n[k % 4]; r.map[i] = v.map[k % 4]; for (int j = 0; j < i; j++) dup |= r.map[j] == r.map[i]; }
            if (dup) r.sym = -1; next(c); v = r;
        } else if (ISP(TK, P2('+','+')) || ISP(TK, P2('-','-'))) { int p = next(c).u.v & 255; V o = v; o.t.b = v.t.b; V x = bin(c, p, v, one(v.t.b, K1)); store(c, &v, &x); o.sym = -1; v = o; }
        else return v;
    }
}
static V unary(C *c) {
    if (TK.k != T_P || !strchr("+-!", TK.u.v & 255) || ISP(TK, P2('!','=')) || ISP(TK, P2('+','=')) || ISP(TK, P2('-','='))) return postfix(c);
    deeper(c); int p = next(c).u.v; V v = unary(c); c->nest--;
    if (p > 255) { V x = bin(c, p & 255, v, one(v.t.b, K1)); store(c, &v, &x); x.sym = -1; return x; }
    if (v.t.arr || v.t.b == 's' || v.t.b == 'v' || (p == '!') != (v.t.b == 'b') || (p == '!' && size(v.t) != 1)) oops(c, "'%c' does not fit this value", p); v.sym = -1; if (p != '+') for (int i = 0; i < size(v.t); i++) v.n[i] = N1(c, p == '-' ? O_NEG : O_NOT, v.n[i]); return v;
}
static int prec(Tok t) { if (t.k != T_P) return 0; switch (t.u.v) { case P2('|','|'): return 1; case P2('^','^'): return 2; case P2('&','&'): return 3; case P2('=','='): case P2('!','='): return 4; case '<': case '>': case P2('<','='): case P2('>','='): return 5; case '+': case '-': return 6; case '*': case '/': return 7; } return 0; }
static int truth(C *c, V *v) { if (v->t.b != 'b' || size(v->t) != 1 || v->t.arr) oops(c, "true or false is expected"); return v->n[0]; }
static V binary(C *c, int min) {
    V a = unary(c);
    for (int p; (p = prec(TK)) > min; ) {
        int op = next(c).u.v; if (p > 3) { V b = binary(c, p); a = bin(c, op, a, b); continue; }
        int x = truth(c, &a), m = c->mask; if (p != 2) c->mask = and(c, m, p == 3 ? x : N1(c, O_NOT, x)); V b = binary(c, p); c->mask = m; int y = truth(c, &b); a = one('b', p == 3 ? and(c, x, y) : p == 1 ? or(c, x, y) : N2(c, O_NE, x, y));
    }
    return a;
}
static V ternary(C *c) {
    V a = binary(c, 0); if (!is(c, '?')) return a; deeper(c); int q = truth(c, &a), m = c->mask; c->mask = and(c, m, q); V x = assign(c); want(c, ':'); c->mask = and(c, m, N1(c, O_NOT, q)); V y = assign(c); c->mask = m; c->nest--;
    if (x.t.arr || y.t.arr || x.t.r != y.t.r || x.t.c != y.t.c || x.t.b == 's' || x.t.b == 'v') oops(c, "the two values after ? have different types"); V r = val(x.t.b == y.t.b ? x.t.b : 'f', x.t.r, x.t.c); for (int i = 0; i < size(r.t); i++) r.n[i] = sel(c, q, x.n[i], y.n[i]); return r;
}
static V assign(C *c) {
    deeper(c); V a = ternary(c); int p = TK.k == T_P ? TK.u.v : 0;
    if (p == '=' || (p > 255 && p >> 8 == '=' && strchr("+-*/", p & 255))) { next(c); V b = assign(c); if (p > 255) { if (a.sym >= 0) load(c, &a); b = bin(c, p & 255, a, b); } store(c, &a, &b); b.sym = -1; b.t = a.t; a = b; }
    c->nest--; return a;
}
static V expr(C *c) { V v = assign(c); while (is(c, ',')) { v = assign(c); v.sym = -1; } return v; }

/* ---------- compiler: statements ---------- */
static void skip(C *c, int open, int shut) { int d = 0; do { Tok t = TK; if (t.k == T_END) oops(c, "'%c' missing", shut); d += ISP(t, open); d -= ISP(t, shut); next(c); } while (d > 0); }
static void skipstmt(C *c) {
    deeper(c); Tok t = TK;
    if (ISP(t, '{')) skip(c, '{', '}'); else if (ISW(t, W_if)) { next(c); if (!ISP(TK, '(')) want(c, '('); skip(c, '(', ')'); skipstmt(c); if (ISW(TK, W_else)) { next(c); skipstmt(c); } }
    else if (ISW(t, W_for) || ISW(t, W_while)) { next(c); if (!ISP(TK, '(')) want(c, '('); skip(c, '(', ')'); skipstmt(c); } else { while (!ISP(TK, ';')) { if (TK.k == T_END || ISP(TK, '}')) want(c, ';'); next(c); } next(c); } c->nest--;
}
static int qual(C *c) { int q = 0; for (;;) { Tok t = TK; if (t.k != T_ID) return q; int w = t.u.v; if (w == W_const) q |= 1; else if (w != W_lowp && w != W_mediump && w != W_highp) return q; next(c); } }
static int count(C *c) { V x = ternary(c); want(c, ']'); float f = x.t.b == 'i' && !x.t.arr && size(x.t) == 1 && ISK(x.n[0]) ? KV(x.n[0]) : 0; if (!(f >= 1 && f <= 1024)) oops(c, "the size of a list must be a fixed number from 1 to 1024"); return (int)f; }
static void declare(C *c, Ty t, int ro) {                               /* the type has been read */
    if (t.b == 'v' || t.b == 's') oops(c, "a variable of this type is not possible"); if (is(c, ';')) return;
    do {
        Tok n = TK; if (n.k != T_ID || n.u.v < W_COUNT) oops(c, "a name is expected before %s", here(c)); next(c); Ty y = t; if (is(c, '[')) y.arr = count(c);
        V x; int has = is(c, '='); if (has) x = assign(c); else if (ro) oops(c, "a value is missing for %s", txt(c, n.u.v));
        int s = newsym(c, n.u.v, y, 0); if (has) { V l = val(y.b, y.r, y.c); l.t.arr = y.arr; l.sym = s; if (!y.arr) for (int i = 0; i < size(y); i++) l.map[i] = (int16_t)i; store(c, &l, &x); } c->sym[s].ro = ro;
    } while (is(c, ','));
    want(c, ';');
}
static void stmt(C *c);
static void loop(C *c, int isfor) {
    int line = TK.line, nsym = c->nsym, nval = c->nval, saved = c->mask, ret0 = c->nret, inc = -1, soft = 0; Loop me = { K0, K0 }, *up = c->loop; want(c, '(');
    if (isfor) { if (!is(c, ';')) { int q = qual(c); Ty t; if (istype(TK)) { tyword(next(c).u.v, &t); declare(c, t, q); } else { expr(c); want(c, ';'); } } }
    int mine = c->nsym, test = c->pos, d = 0; if (isfor) { while (!ISP(TK, ';')) { if (TK.k == T_END) want(c, ';'); next(c); } next(c); inc = c->pos; }
    while (d || !ISP(TK, ')')) { if (TK.k == T_END) want(c, ')'); d += ISP(TK, '('); d -= ISP(TK, ')'); next(c); } int shut = c->pos; next(c); int body = c->pos; c->loop = &me;
    for (int k = 0; c->mask != K0; k++) {
        if (k == ROUNDS) oops(c, "a loop of more than %d rounds", ROUNDS);
        c->pos = test; int q = K1; if (!ISP(TK, isfor ? ';' : ')')) { V v = expr(c); q = truth(c, &v); } if (!ISP(TK, isfor ? ';' : ')')) want(c, isfor ? ';' : ')'); if (q == K0) break;
        if (!ISK(q) && ++soft > SOFT) { c->soft = line; break; }
        c->mask = and(c, c->mask, q); for (int i = nsym; i < mine; i++) c->sym[i].mask = c->mask; me.cont = K0; c->pos = body; stmt(c); c->mask = or(c, c->mask, me.cont);
        if (c->mask == K0) break; for (int i = nsym; i < mine; i++) c->sym[i].mask = c->mask;       /* pixels that have left the loop never look at its counter again */
        if (isfor && inc != shut) { c->pos = inc; expr(c); if (c->pos != shut) want(c, ')'); }
    }
    c->pos = body; skipstmt(c); c->mask = c->nret == ret0 ? saved : and(c, saved, N1(c, O_NOT, c->call->ret)); c->loop = up; c->nsym = nsym; c->nval = nval;
}
static void stmt(C *c) {
    if (c->mask == K0) { skipstmt(c); return; }
    deeper(c); Tok t = TK; Ty y;
    if (ISP(t, '{')) block(c);
    else if (is(c, ';')) ;
    else if (ISW(t, W_if)) {
        next(c); want(c, '('); V v = expr(c); want(c, ')'); int q = truth(c, &v), saved = c->mask;
        if (ISK(q)) { if (q == K1) stmt(c); else skipstmt(c); if (ISW(TK, W_else)) { next(c); if (q == K1) skipstmt(c); else stmt(c); } }
        else {
            int m0 = and(c, saved, q), e0 = and(c, saved, N1(c, O_NOT, q)); c->mask = m0; stmt(c); int m1 = c->mask, e1 = e0; if (ISW(TK, W_else)) { next(c); c->mask = e0; stmt(c); e1 = c->mask; }
            c->mask = m1 == m0 && e1 == e0 ? saved : or(c, m1, e1);
        }
    }
    else if (ISW(t, W_for) || ISW(t, W_while)) { next(c); loop(c, t.u.v == W_for); }
    else if (ISW(t, W_do)) oops(c, "do ... while is not supported"); else if (ISW(t, W_struct)) oops(c, "struct is not supported");
    else if (ISW(t, W_break) || ISW(t, W_continue)) { next(c); want(c, ';'); if (!c->loop) oops(c, "%s outside a loop", txt(c, t.u.v)); int *q = t.u.v == W_break ? &c->loop->brk : &c->loop->cont; *q = or(c, *q, c->mask); c->mask = K0; }
    else if (ISW(t, W_discard)) { next(c); want(c, ';'); if (c->vs) oops(c, "discard in a vertex shader"); c->kill = or(c, c->kill, c->mask); }
    else if (ISW(t, W_return)) {
        next(c); Call *f = c->call; if (!is(c, ';')) { V x = expr(c); want(c, ';'); if (x.t.r != f->t.r || x.t.c != f->t.c || x.t.arr || (x.t.b != f->t.b && !(x.t.b == 'i' && f->t.b == 'f'))) oops(c, "return gives a value of another type"); for (int i = 0; i < size(f->t); i++) f->val[i] = sel(c, c->mask, x.n[i], f->val[i]); } else if (f->t.b != 'v') oops(c, "return without a value");
        f->ret = or(c, f->ret, c->mask); c->mask = K0; c->nret++;
    }
    else if (ISW(t, W_precision)) { while (!is(c, ';')) { if (TK.k == T_END) want(c, ';'); next(c); } }
    else { int q = qual(c); if (istype(TK) && !ISP(c->tok.t[c->pos + 1], '(')) { tyword(next(c).u.v, &y); declare(c, y, q); } else { expr(c); want(c, ';'); } }
    c->nest--;
}
static void block(C *c) { int s = c->nsym, v = c->nval; want(c, '{'); while (!ISP(TK, '}')) { if (TK.k == T_END) want(c, '}'); stmt(c); } next(c); c->nsym = s; c->nval = v; }

static int same(C *c, int id, const char *s) { return (int)strlen(s) == c->id[id].len && !memcmp(c->id[id].s, s, c->id[id].len); }
static void varying(C *c, int id, Ty t) {
    if (t.b != 'f' || size(t) > 16 || t.arr) oops(c, "a varying of this type is not supported");
    if (c->vs) { if (c->nvar == 24) oops(c, "too many varyings"); int k = c->nvar++; c->var[k].id = id; c->var[k].n = size(t); newsym(c, id, t, 0); return; }
    int s = newsym(c, id, t, 1), at = c->sym[s].at; for (int k = 0; k < c->nvar; k++) if (c->var[k].id == id) { if (c->var[k].n != size(t)) oops(c, "varying %s has two different types", txt(c, id)); for (int i = 0; i < size(t); i++) c->val[at + i] = nd(c, O_IN, c->var[k].out[i], 0, 0, 0); return; }
    oops(c, "varying %s is not in the vertex shader", txt(c, id));
}
static void attribute(C *c, int id, Ty t) {
    int s = newsym(c, id, t, 1), at = c->sym[s].at, n = size(t), from = same(c, id, "in_Position") ? IN_X : same(c, id, "in_Colour") || same(c, id, "in_Color") ? IN_R : same(c, id, "in_TextureCoord") ? IN_U : -1, k = from == IN_X ? 3 : from == IN_R ? 4 : from == IN_U ? 2 : 0;
    for (int i = 0; i < n; i++) c->val[at + i] = i < k ? nd(c, O_IN, from + i, 0, 0, 0) : i == 3 ? K1 : K0;
}
static void program(C *c, const char *text) {                           /* runs main() once; the values of the outputs are then in the variables */
    c->text = c->p = text; c->line = 1; c->nest = c->ncall = 0; c->nsym = c->nval = c->nfn = c->base = 0; c->nglob = 1 << 30; c->mask = K1; c->kill = K0; c->loop = 0; c->call = 0; for (int i = 0; i < c->nid; i++) c->id[i].mac = 0;
    static const char *const M[] = { "MATRIX_VIEW", "MATRIX_PROJECTION", "MATRIX_WORLD", "MATRIX_WORLD_VIEW", "MATRIX_WORLD_VIEW_PROJECTION", "MATRICES_MAX", "MAX_VS_LIGHTS", "GL_ES", "_YY_GLSLES_" }; static const uint8_t mv[] = { 0, 1, 2, 3, 4, 5, 8, 1, 1 };
    for (int i = 0; i < 9; i++) { Tok t = { T_INT, 0, { .f = mv[i] } }; define(c, name(c, M[i], (int)strlen(M[i])), &t, 1, 0); }
    c->nnd = 0; for (int i = 0; i < 4096; i++) c->nhead[i] = -1; num(c, 0); num(c, 1); preprocess(c); c->pos = 0;
    Ty v4 = { 'f', 4, 1, 0 }; int s, start = -1; if (c->vs) newsym(c, W_gl_Position, v4, 0);
    else { newsym(c, W_gl_FragColor, v4, 0); Ty d = v4; d.arr = 4; newsym(c, W_gl_FragData, d, 0); s = newsym(c, W_gl_FragCoord, v4, 1); int at = c->sym[s].at; c->val[at] = nd(c, O_IN, IN_FX, 0, 0, 0); c->val[at+1] = nd(c, O_IN, IN_FY, 0, 0, 0); c->val[at+3] = K1; }
    while (TK.k != T_END) {
        if (is(c, ';')) continue; Tok t = TK; int kind = 0; if (ISW(t, W_precision)) { while (!is(c, ';')) { if (TK.k == T_END) want(c, ';'); next(c); } continue; } if (ISW(t, W_struct)) oops(c, "struct is not supported");
        for (;; next(c)) { t = TK; if (ISW(t, W_uniform) || ISW(t, W_varying) || ISW(t, W_attribute) || ISW(t, W_const)) kind = t.u.v; else if (!ISW(t, W_invariant) && !ISW(t, W_lowp) && !ISW(t, W_mediump) && !ISW(t, W_highp)) break; }
        Ty y; if (!istype(TK)) oops(c, "a type is expected before %s", here(c)); tyword(next(c).u.v, &y); Tok n = TK;
        if (kind == W_uniform || kind == W_varying || kind == W_attribute) {
            do { n = TK; if (n.k != T_ID || n.u.v < W_COUNT) oops(c, "a name is expected before %s", here(c)); next(c); Ty q = y; if (is(c, '[')) q.arr = count(c); if (q.b == 'v') oops(c, "void does not fit here");
                if (kind == W_uniform) unisym(c, n.u.v, q); else if (kind == W_varying) varying(c, n.u.v, q); else if (c->vs && q.b == 'f' && !q.arr) attribute(c, n.u.v, q); else oops(c, "this attribute is not supported"); } while (is(c, ','));
            want(c, ';'); continue;
        }
        if (n.k == T_ID && ISP(c->tok.t[c->pos + 1], '(')) {
            if (c->nfn >= 200) oops(c, "too many functions"); next(c); next(c); c->fn = more(c, c->fn, &c->capfn, c->nfn, sizeof(Fn)); Fn *f = &c->fn[c->nfn++]; memset(f, 0, sizeof *f); f->id = n.u.v; f->ret = y; f->body = -1;
            if (ISW(TK, W_void) && ISP(c->tok.t[c->pos + 1], ')')) next(c);
            if (!is(c, ')')) { do { if (f->np == 10) oops(c, "more than 10 values"); int k = f->np++; f->pq[k] = 1; for (;; next(c)) { Tok q = TK; if (ISW(q, W_in)) f->pq[k] = 1; else if (ISW(q, W_out)) f->pq[k] = 2; else if (ISW(q, W_inout)) f->pq[k] = 3; else if (!ISW(q, W_const) && !ISW(q, W_lowp) && !ISW(q, W_mediump) && !ISW(q, W_highp)) break; }
                if (!istype(TK) || ISW(TK, W_void)) oops(c, "a type is expected before %s", here(c)); tyword(next(c).u.v, &f->pt[k]); f->pid[k] = -1; if (TK.k == T_ID) f->pid[k] = next(c).u.v; if (is(c, '[')) f->pt[k].arr = count(c); } while (is(c, ',')); want(c, ')'); }
            if (is(c, ';')) continue; if (!ISP(TK, '{')) want(c, '{'); f->body = c->pos; if (f->id == W_main) start = c->pos; skip(c, '{', '}'); continue;
        }
        declare(c, y, kind == W_const);
    }
    if (start < 0) bad(c, "there is no main()"); c->nglob = c->base = c->nsym; Call me; memset(&me, 0, sizeof me); me.t = (Ty){ 'v', 0, 0, 0 }; c->call = &me; c->pos = start; block(c);
}

/* ---------- compiler: from the list to a program ---------- */
static void build(C *c, const int *root, int nroot, Prog *p) {
    int n = c->nnd; uint8_t *live = grab(c, n + 1); int *uses = grab(c, n * sizeof(int)), *last = grab(c, n * sizeof(int)), *reg = grab(c, n * sizeof(int)), *ord = grab(c, n * sizeof(int)), no = 0, npre = 0; Node *N = c->nd;
    for (int i = 0; i < nroot; i++) { live[root[i]] = 1; uses[root[i]] += 2; }
#define ARGS(i) int g_[3] = { N[i].a, N[i].b, N[i].c }; for (int q = 0; q < NARG[N[i].op]; q++)
    for (int i = n - 1; i >= 0; i--) if (live[i]) { ARGS(i) { live[g_[q]] = 1; uses[g_[q]]++; } }
#define MAINPART(i) (N[i].dep & (DEP_TEXEL | DEP_POS))
    for (int i = 0; i < n; i++) if (live[i] && N[i].op == O_ADD) for (int k = 0; k < 2; k++) { int m = k ? N[i].b : N[i].a, o = k ? N[i].a : N[i].b; if (N[m].op == O_MUL && uses[m] == 1 && !MAINPART(m) == !MAINPART(i)) { live[m] = 0; N[i].op = O_MAD; N[i].a = N[m].a; N[i].b = N[m].b; N[i].c = o; break; } }
    for (int k = 0; k < 4; k++) { if (k == 2) npre = no; for (int i = 0; i < n; i++) if (live[i] && (MAINPART(i) != 0) == (k > 1) && (N[i].op == O_IN) == !(k & 1)) ord[no++] = i; }     /* inputs first in both parts */
    for (int t = 0; t < no; t++) { int i = ord[t]; ARGS(i) last[g_[q]] = t >= npre && !MAINPART(g_[q]) ? no : t > last[g_[q]] ? t : last[g_[q]]; }
    for (int i = 0; i < nroot; i++) last[root[i]] = no;
    int nr = 0, nfree = 0, *spare = grab(c, (MAXREG + 1) * sizeof(int)), nk = 0, ni = 0; int nins = 0; for (int t = 0; t < no; t++) nins += N[ord[t]].op != O_IN; if (nins > MAXINS) bad(c, "the shader does too much per pixel (%d operations)", nins);
    p->in = calloc(2 * nins + 1, sizeof(Ins)); p->k = calloc(no + 1, sizeof(float)); p->keep = calloc(no + 1, sizeof(uint16_t)); p->out = calloc(nroot + 1, sizeof(uint16_t)); if (!p->in || !p->k || !p->keep || !p->out) bad(c, "out of memory"); for (int i = 0; i < NIN; i++) p->at[i] = NONE;
    uint8_t *gone = grab(c, n + 1);
    for (int t = 0; t < no; t++) {
        int i = ord[t]; Node *x = &N[i]; int g[3] = { x->a, x->b, x->c }, na = NARG[x->op]; Ins I = { x->op, 0, (uint16_t)x->a, (uint16_t)x->b, (uint16_t)x->c };
        for (int q = 0; q < na; q++) { uint16_t r = (uint16_t)(reg[g[q]] * LANES); if (q == 0) I.a = r; else if (q == 1) I.b = r; else I.c = r; }
        for (int q = 0; q < na; q++) if (last[g[q]] == t && !gone[g[q]]) { gone[g[q]] = 1; spare[nfree++] = reg[g[q]]; }
        int r = nfree ? spare[--nfree] : nr++; if (nr > MAXREG) bad(c, "the shader needs too many values at the same time"); reg[i] = r; I.d = (uint16_t)(r * LANES);
        if (t < npre && last[i] == no) p->keep[p->nkeep++] = I.d;
        if (x->op == O_IN) { p->at[x->a] = I.d; continue; }
        if (x->op == O_K) { p->k[nk] = x->k; I.a = (uint16_t)nk++; } else if (x->op == O_TEX) { c->S->stages |= 1 << x->c; }
        if (x->op == O_SEL && t >= npre && !MAINPART(x->a)) p->hassel = 1;
        if (t < npre) p->npre++; else p->nmain++;
        if ((x->op == O_UNI || x->op == O_UIDX) && t >= npre) p->pos = 1;
        p->in[ni++] = I;
    }
    for (int i = 0; i < nroot; i++) p->out[i] = (uint16_t)(reg[root[i]] * LANES); p->nout = nroot;
    for (int i = 0; i < NIN; i++) if (p->at[i] != NONE && i != IN_TEXEL && !(i >= IN_R && i <= IN_A) && !(i >= IN_GEN && c->S->gflat[i - IN_GEN])) p->pos = 1;
    p->nreg = nr; p->R = calloc((size_t)(nr + 1) * LANES, sizeof(float)); p->kept = calloc(nr + 1, 1); if (!p->R || !p->kept) bad(c, "out of memory"); for (int i = 0; i < p->nkeep; i++) p->kept[p->keep[i] / LANES] = 1; p->act = p->in + p->npre; p->nact = p->nmain;
}
static void freeprog(Prog *p) { free(p->in); free(p->k); free(p->keep); free(p->out); free(p->R); free(p->kept); memset(p, 0, sizeof *p); }
static void say(Vm *vm, const char *f, ...) { char b[400]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); if (vm->print) vm->print(b); }
static char *part(C *c, Gm *g, uint32_t at) {
    const char *s = gm_strptr(g, gm_u32(g, at)); if (g->bad) bad(c, "the text cannot be read"); size_t n = strlen(s); if (n > MAXSRC) bad(c, "the text is longer than %u KB", MAXSRC >> 10); if (!n) bad(c, "there is no GLSL ES text in the file"); char *t = grab(c, n + 1); memcpy(t, s, n); return t;
}
static __attribute__((noinline)) int parts(C *c, Gm *g) {               /* 0 = c->err says why not */
    Shader *S = c->S; if (setjmp(c->jb)) return 0;
    c->val = grab(c, MAXVAL * sizeof(int)); c->nhead = grab(c, 4096 * sizeof(int)); for (int i = 0; i < 512; i++) c->head[i] = -1; for (int i = 0; i < W_COUNT; i++) name(c, WORD[i], (int)strlen(WORD[i]));
    c->vs = 1; program(c, part(c, g, S->ent + 8)); int root[NGEN + 3], n = 0;       /* position, then what the fragment shader may ask for */
    for (int i = 0; i < 3; i++) root[n++] = c->val[c->sym[0].at + (i == 2 ? 3 : i)];
    for (int k = 0, s = 0; k < c->nvar; k++) { while (c->sym[s].id != c->var[k].id) s++; for (int i = 0; i < c->var[k].n; i++) { int x = c->val[c->sym[s].at + i]; if (c->nd[x].op == O_IN) { c->var[k].out[i] = c->nd[x].a; continue; } int j = 0; while (j < S->ngen && root[3 + j] != x) j++; if (j == S->ngen) { if (j == NGEN) bad(c, "the vertex shader computes more than %d numbers", NGEN); S->gflat[j] = !(c->nd[x].dep & DEP_POS); root[n++] = x; S->ngen++; } c->var[k].out[i] = IN_GEN + j; } }
    build(c, root, n, &S->vs); if (c->soft) say(c->vm, "shader %s: the loop in line %d of the vertex shader stops after %d rounds", S->name, c->soft, SOFT); c->soft = 0;
    c->vs = 0; program(c, part(c, g, S->ent + 12)); int *o = c->val + c->sym[0].at, *d = c->val + c->sym[1].at, use = 0; for (int i = 0; i < 4; i++) use |= d[i] != K0 && o[i] == K0; if (use) o = d;
    memcpy(root, o, 4 * sizeof(int)); root[3] = sel(c, c->kill, K0, root[3]); S->stages = 0; build(c, root, 4, &S->fs); if (c->soft) say(c->vm, "shader %s: the loop in line %d of the fragment shader stops after %d rounds", S->name, c->soft, SOFT);
    for (int i = IN_GEN; i < NIN; i++) if (S->fs.at[i] != NONE) S->usegen = 1;
    for (int i = IN_R; i < NIN; i++) if (S->fs.at[i] != NONE && (i <= IN_A || (i >= IN_GEN && S->gflat[i - IN_GEN]))) S->usecol = 1;
    for (int i = 0; i < S->vs.npre + S->vs.nmain; i++) { Ins *I = &S->vs.in[i]; int k = I->op == O_UNI ? I->a : I->op == O_UIDX ? I->b : -1; if (k >= 0 && (S->mat < 0 || k < S->mat || k >= S->mat + 80)) S->vsuni = 1; }
    S->U = calloc(S->nU + 1, sizeof(float)); if (!S->U) bad(c, "out of memory"); return 1;
}
static int ready(Vm *vm, Shader *S) {
    if (S->state) return S->state == 1;
    if (!B2F[255]) for (int i = 0; i < 256; i++) B2F[i] = (float)i / 255; Gm *g = vm->g; int was = g->bad; C *c = calloc(1, sizeof *c); S->state = 2; S->mat = S->fogon = S->fogcol = -1; S->dirty = 1; g->bad = 0;
    if (c) {
        c->S = S; c->vm = vm; if (parts(c, g)) S->state = 1;
        else {
            int line = 0, n = 0; const char *q = c->text; if (sscanf(c->err, "line %d:", &line) == 1 && q) { for (int i = 1; i < line && *q; q++) i += *q == '\n'; while (*q == ' ' || *q == '\t') q++; while (n < 60 && (uint8_t)q[n] >= 32) n++; }
            say(vm, "shader %s cannot be used, drawing goes on without it: %s shader, %s%s%.*s", S->name, c->vs ? "vertex" : "fragment", c->err, n ? ": " : "", n, n ? q : ""); freeprog(&S->vs); freeprog(&S->fs);
        }
        for (Block *b = c->mem, *x; b; b = x) { x = b->next; free(b); } free(c);
    }
    g->bad = was; return S->state == 1;
}

/* ---------- drawing ---------- */
static const uint32_t WHITE[1] = { 0xFFFFFFFFu };
#define SURF 0x40000000                         /* a texture number is the place of a page entry in the file, or this + a surface */
static int stage(Gfx *G, int h, Tx *t) {                                /* 1 = its picture can change at any time */
    *t = (Tx){0}; if (h < 0) return 0;
    if (h & SURF) { Src s; if (gx_surf_src(G, h & ~SURF, &s)) *t = (Tx){ s.w, s.h, ROW(&s), 0, 0, 0, s.px, s.al, 0, 0, s.w, s.h }; return 1; }
    Page *p = gx_page(G, (int16_t)rd16(G->g, (uint32_t)h + 20)); if (!p) return 0; if (p->im.idx) { *t = (Tx){ p->im.w, p->im.h, (size_t)p->im.w, p->im.idx, p->im.pal, 0, 0, 0, 0, 0, p->im.w, p->im.h }; return 0; }
    const Cell *k = gx_cell(G, p, (uint32_t)h); if (k) *t = (Tx){ p->im.w, p->im.h, (size_t)k->w, k->idx, k->tab ? k->tab + k->npal : 0, 0, k->px, k->al, k->x, k->y, k->w, k->h }; return 0;
}
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static void setu(Shader *S, int at, float v) { if (bits(S->U[at]) != bits(v)) { S->U[at] = v; S->dirty = 1; } }
static void key(St *T, Gfx *G, Shader *S, const void *base, uint32_t col, uint32_t *k) {
    if (S->fogon >= 0) setu(S, S->fogon, G->fog != 0); if (S->fogcol >= 0) { for (int i = 0; i < 3; i++) setu(S, S->fogcol + i, (float)(G->fogcol >> 8 * i & 255) / 255); setu(S, S->fogcol + 3, 1); }
    if (S->dirty) { uint32_t a = 2166136261u, b = 5381; for (int i = 0; i < S->nU; i++) { if (i == S->mat) { i += 79; continue; } uint32_t u = bits(S->U[i]); a = (a ^ u) * 16777619u; a ^= a >> 15; b = b * 33 + (u ^ u >> 17); } S->hash[0] = a; S->hash[1] = b; S->dirty = 0; if (S->vsuni) S->checked = 0; }
    uint64_t p = (uintptr_t)base; k[0] = S->hash[0]; k[1] = S->hash[1]; k[2] = S->usecol ? col : 0; k[3] = (uint32_t)p; k[4] = (uint32_t)(p >> 32); k[5] = 0; k[6] = (uint32_t)(S - T->s); k[7] = 0;
    T->nocache = 0; if (S->stages) { G->pin = G->clock; for (int i = 1; i < NSTAGE; i++) if (S->stages >> i & 1) { T->nocache |= stage(G, T->tex[i], &T->tx[i]); k[5] = k[5] * 0x9E3779B1u + (uint32_t)T->tex[i]; } G->pin = 0; if (S->stages & 1 && T->tx[0].px) T->nocache = 1; }
}
/* a..f as in gx_quad, tw and th: size of the texture in its pixels, 0 = none */
static void vertex(St *T, Gfx *G, Shader *S, float u0, float v0, float uw, float vh, float a, float b, float c, float d, float e, float f, float tw, float th, uint32_t col) {
    Surf *t = G->tgt; Xf *x = &G->xf; float ku = 2.0f / (float)t->w, kv = 2.0f / (float)t->h; Prog *p = &S->vs;
    if (S->mat >= 0) for (int m = 0; m < 5; m++) { float *M = S->U + S->mat + 16 * m; memset(M, 0, 64); M[0] = M[5] = M[10] = M[15] = 1; if (m == 1 || m == 4) { M[0] = x->sx * ku; M[5] = -x->sy * kv; M[12] = x->dx * ku - 1; M[13] = 1 - x->dy * kv; } }
    if (!S->usegen && S->checked) return;
    float px[3] = { e, e + a * uw, e + b * vh }, py[3] = { f, f + c * uw, f + d * vh };
    for (int half = 0; half < 2; half++) { for (int i = 0; i < 3; i++) {      /* places of the changing inputs may be in use until the unchanging part is done */
        float in[IN_FX] = { (px[i] - x->dx) / x->sx, (py[i] - x->dy) / x->sy, 0, B2F[col & 255], B2F[col >> 8 & 255], B2F[col >> 16 & 255], B2F[col >> 24], tw > 0 ? (u0 + (i == 1 ? uw : 0)) / tw : 0, th > 0 ? (v0 + (i == 2 ? vh : 0)) / th : 0 };
        for (int k = 0; k < IN_FX; k++) if (p->at[k] != NONE && (k < IN_R || k > IN_A) == half) p->R[p->at[k] + i] = in[k];
    } exec(half ? p->in + p->npre : p->in, half ? p->nmain : p->npre, p->R, 3, S->U, p->k, T->tx); }
    S->checked = 1; if (S->warned) return;
    for (int i = 0; i < 3; i++) { float w = p->R[p->out[2] + i], X = (p->R[p->out[0] + i] / w + 1) / ku, Y = (1 - p->R[p->out[1] + i] / w) / kv; if (!(fabsf(X - px[i]) < 0.6f + fabsf(px[i]) * 1e-3f) || !(fabsf(Y - py[i]) < 0.6f + fabsf(py[i]) * 1e-3f)) { S->warned = 1; say(G->vm, "shader %s: its vertex shader moves the corners; the usual positions are used instead", S->name); return; } }
}
/* a choice that depends only on uniforms: keep the side that is used and drop everything only the other side needs */
static void trim(Prog *p, uint8_t *live) {
    memset(live, 0, p->nreg); for (int i = 0; i < p->nout; i++) live[p->out[i] / LANES] = 1; Ins *in = p->in + p->npre, *w = p->in + p->npre + 2 * p->nmain; int pos = 0; p->nact = 0;
    for (int i = p->nmain - 1; i >= 0; i--) {
        Ins I = in[i]; if (!live[I.d / LANES]) continue; live[I.d / LANES] = 0; if (I.op == O_SEL && p->kept[I.a / LANES]) { I.op = O_MOV; I.a = p->R[I.a] != 0 ? I.b : I.c; }
        int na = NARG[I.op]; if (na > 0) live[I.a / LANES] = 1; if (na > 1) live[I.b / LANES] = 1; if (na > 2) live[I.c / LANES] = 1; if (I.op == O_UNI || I.op == O_UIDX) pos = 1; *--w = I; p->nact++;
    }
    p->act = w; for (int i = 0; i < NIN; i++) if (p->at[i] != NONE && i != IN_TEXEL && live[p->at[i] / LANES] && !p->kept[p->at[i] / LANES]) pos = 1; p->pos = pos;
}
/* 1 = where the picture is transparent the result is transparent too, whatever its colour and place. Follows the numbers that are known when the texel's alpha is 0 */
static int blank(Shader *S) {
    Prog *p = &S->fs; uint8_t ok[MAXREG + 1]; float v[MAXREG + 1]; int tx = p->at[IN_TEXEL] != NONE ? p->at[IN_TEXEL] / LANES : -1; if (tx < 0) return 0;
    for (int i = 0; i < p->nreg; i++) { ok[i] = p->kept[i]; v[i] = p->kept[i] ? p->R[i * LANES] : 0; }
    for (const Ins *I = p->act, *E = I + p->nact; I < E; I++) {
        int d = I->d / LANES, na = NARG[I->op], a = na > 0 ? I->a / LANES : 0, b = na > 1 ? I->b / LANES : 0, c = na > 2 ? I->c / LANES : 0, k = 0; float r = 0, x = v[a], y = v[b], z = v[c]; int A = na > 0 && ok[a], B = na > 1 && ok[b], C_ = na > 2 && ok[c];
        switch (I->op) {
        case O_K: k = 1; r = p->k[I->a]; break;
        case O_UNI: k = 1; r = S->U[I->a]; break;
        case O_B3: k = a == tx; break;
        case O_MOV: k = A; r = x; break; case O_NEG: k = A; r = -x; break; case O_NOT: k = A; r = 1 - x; break; case O_ABS: k = A; r = fabsf(x); break;
        case O_ADD: k = A && B; r = x + y; break; case O_SUB: k = A && B; r = x - y; break;
        case O_MUL: k = (A && B) || (A && x == 0) || (B && y == 0); r = A && B ? x * y : 0; break;
        case O_MAD: k = C_ && ((A && B) || (A && x == 0) || (B && y == 0)); r = (A && B ? x * y : 0) + z; break;
        case O_MIN: k = A && B; r = y < x ? y : x; break; case O_MAX: k = A && B; r = x < y ? y : x; break;
        case O_LT: k = A && B; r = x < y; break; case O_LE: k = A && B; r = x <= y; break; case O_EQ: k = A && B; r = x == y; break; case O_NE: k = A && B; r = x != y; break;
        case O_SEL: if (A) { k = x != 0 ? B : C_; r = x != 0 ? y : z; } else { k = B && C_ && y == z; r = y; } break;
        default: break;
        }
        ok[d] = (uint8_t)k; v[d] = r; if (d == tx) tx = -1;
    }
    int o = p->out[3] / LANES; return ok[o] && !(v[o] * 255 + 0.5f >= 1);
}
static void steady(St *T, Shader *S, const uint32_t *k, uint32_t col) {   /* everything that is the same for all pixels */
    Prog *p = &S->fs; if (S->keyok && !T->nocache && !memcmp(S->key, k, sizeof S->key)) return; memcpy(S->key, k, sizeof S->key); S->keyok = 1;
    for (int i = 0; i < 4; i++) if (p->at[IN_R + i] != NONE) p->R[p->at[IN_R + i]] = B2F[col >> 8 * i & 255];
    for (int i = 0; i < S->ngen; i++) if (S->gflat[i] && p->at[IN_GEN + i] != NONE) p->R[p->at[IN_GEN + i]] = S->vs.R[S->vs.out[3 + i]];
    exec(p->in, p->npre, p->R, 1, S->U, p->k, T->tx); for (int i = 0; i < p->nkeep; i++) { float *r = p->R + p->keep[i], v = *r; for (int j = 1; j < LANES; j++) r[j] = v; }
    if (p->hassel) { uint8_t live[MAXREG + 1]; trim(p, live); } S->blank = blank(S);
}
static inline uint32_t u8(float v) { return !(v > 0) ? 0 : v >= 1 ? 255 : (uint32_t)(int)(v * 255 + 0.5f); }
static void finish(Prog *p, uint32_t *out, int n) { const float *r = p->R + p->out[0], *g = p->R + p->out[1], *b = p->R + p->out[2], *a = p->R + p->out[3]; for (int i = 0; i < n; i++) { uint32_t A = u8(a[i]); out[i] = A ? A << 16 | (u8(r[i]) >> 3) << 11 | (u8(g[i]) >> 2) << 5 | u8(b[i]) >> 3 : 0; } }
static void colours(St *T, Shader *S, const uint32_t *c, uint32_t *out, int n) {      /* n <= LANES texels */
    Prog *p = &S->fs; if (p->at[IN_TEXEL] != NONE) memcpy(p->R + p->at[IN_TEXEL], c, n * 4); exec(p->act, p->nact, p->R, n, S->U, p->k, T->tx); finish(p, out, n);
}
void shd_run(Gfx *G, const Src *s, int x, int y, int32_t u, int32_t v, int32_t du, int32_t dv, int n, uint32_t *out) {      /* n <= LANES target pixels from (x, y) */
    St *T = SH(G); Shader *S = G->shd; Prog *p = &S->fs; uint32_t c[LANES]; const Tx *t = &T->tx[0];
    if (s) for (int i = 0; i < n; i++, u += du, v += dv) c[i] = texel(t, (size_t)(v >> 16) * t->st + (size_t)(u >> 16)); else for (int i = 0; i < n; i++) c[i] = 0xFFFFFFFFu;
    if (G->run == 2) {                                                  /* the colour decides: look it up, run only for new ones */
        uint32_t todo[LANES], res[LANES], pc = ~c[0], po = 0; uint8_t who[LANES]; int m = 0;
        for (int i = 0; i < n; i++) { if (c[i] == pc) { out[i] = po; continue; } uint32_t h = (c[i] * 0x9E3779B1u) >> 22; if (T->ckey[h] == c[i] && T->cfull[h]) { out[i] = po = T->cval[h]; pc = c[i]; } else { who[m] = (uint8_t)i; todo[m++] = c[i]; } }
        if (m) { colours(T, S, todo, res, m); for (int i = 0; i < m; i++) { uint32_t h = (todo[i] * 0x9E3779B1u) >> 22; out[who[i]] = T->cval[h] = res[i]; T->ckey[h] = todo[i]; T->cfull[h] = 1; } } return;
    }
    for (int k = 0; k < T->nin; k++) { int i = T->in[k]; float *r = p->R + p->at[i], b = T->c0[i] + T->cx[i] * (float)x + T->cy[i] * (float)y, q = T->cx[i] * (float)(G->step > 1 ? G->step : 1); for (int j = 0; j < n; j++) r[j] = b + q * (float)j; }
    colours(T, S, c, out, n);
}
uint32_t shd_one(Gfx *G, uint16_t p) { uint32_t c[LANES] = { wide(p) | 0xFF000000u }, o[LANES]; colours(SH(G), G->shd, c, o, 1); return o[0]; }
void shd_two(Gfx *G, uint32_t out[2]) { uint32_t c[LANES] = { wide(0) | 0xFF000000u, wide(0xFFFF) | 0xFF000000u }, o[LANES]; colours(SH(G), G->shd, c, o, 2); out[0] = o[0]; out[1] = o[1]; }
static void slopes(St *T, Gfx *G, Shader *S, float u0, float v0, float uw, float vh, float a, float b, float c, float d, float e, float f, float tw, float th) {        /* each input as c0 + cx x + cy y for target pixel (x, y) */
    float det = a * d - b * c, ia = d / det, ib = -b / det, ic = -c / det, id = a / det; Xf *x = &G->xf; Prog *p = &S->fs; T->nin = 0; int ox = 0, oy = 0; if (G->tgt == &G->sub) { size_t k = (size_t)(G->sub.px - G->surf[0].px), st = ROW(&G->surf[0]); ox = (int)(k % st); oy = (int)(k / st); }
    for (int i = 0; i < NIN; i++) {
        if (p->at[i] == NONE || i == IN_TEXEL || p->kept[p->at[i] / LANES]) continue; float c0 = 0, cx = 0, cy = 0; T->in[T->nin++] = (uint8_t)i;
#define PLANE(q0, qu, qv) { float qu_ = qu, qv_ = qv; cx = qu_ * ia + qv_ * ic; cy = qu_ * ib + qv_ * id; c0 = q0 - cx * e - cy * f; }
        if (i == IN_X) { cx = 1 / x->sx; c0 = -x->dx * cx; } else if (i == IN_Y) { cy = 1 / x->sy; c0 = -x->dy * cy; } else if (i == IN_FX) { cx = 1; c0 = (float)ox; } else if (i == IN_FY) { cy = 1; c0 = (float)oy; }
        else if (i == IN_U) { if (tw > 0) PLANE(u0 / tw, 1 / tw, 0) } else if (i == IN_V) { if (th > 0) PLANE(v0 / th, 0, 1 / th) }
        else if (i >= IN_GEN) { const float *q = S->vs.R + S->vs.out[3 + i - IN_GEN]; PLANE(q[0], (q[1] - q[0]) / uw, (q[2] - q[0]) / vh) }
        T->c0[i] = c0 + (cx + cy) * 0.5f; T->cx[i] = cx; T->cy[i] = cy;
    }
}
static uint32_t vcol(uint32_t col, float alpha) { return (col & 0xFFFFFF) | u8(alpha) << 24; }
int shd_quad(Gfx *G, const Src *s, float u0, float v0, float uw, float vh, float a, float b, float c, float d, float e, float f, uint32_t col, float alpha) {        /* 1 = drawn */
    St *T = SH(G); Shader *S = G->shd; G->run = 0; if (!ready(G->vm, S)) { G->shd = 0; return 0; } if (S->stages & 1) { Surf *q = gx_bitsrc(G, s); if (q) gx_plain(q); } float det = a * d - b * c; if (!(fabsf(det) > 1e-9f) || !(uw > 0) || !(vh > 0)) return 1;
    col = vcol(col, alpha); const uint32_t *pal = s->pal; int pw = s->pw ? s->pw : s->w, ph = s->pw ? s->ph : s->h; float U0 = u0 + (float)s->ox, V0 = v0 + (float)s->oy; T->tx[0] = (Tx){ pw, ph, ROW(s), s->idx, pal, s->rgba, s->px, s->al, s->ox, s->oy, s->w, s->h }; uint32_t k[8]; key(T, G, S, s->idx ? (const void *)s->tab : s->rgba ? (const void *)s->rgba : (const void *)s->px, col, k);
    int fog = G->fog, may = !S->fs.pos || S->fs.hassel; Table *t = 0; if (s->idx && may && !T->nocache) { for (int i = 0; i < NTABLE && !t; i++) if (T->tab[i].used && !memcmp(T->tab[i].key, k, sizeof k)) t = &T->tab[i]; }
    if (!t) {
        vertex(T, G, S, U0, V0, uw, vh, a, b, c, d, e, f, (float)pw, (float)ph, col); steady(T, S, k, col);
        if (S->fs.pos) { slopes(T, G, S, U0, V0, uw, vh, a, b, c, d, e, f, (float)pw, (float)ph); G->run = 1; }
        else if (s->idx) {
            t = &T->tab[0]; for (int i = 1; i < NTABLE; i++) if (T->tab[i].used < t->used) t = &T->tab[i]; int n = s->npal; memcpy(t->key, k, sizeof k); memset(t->tab, 0, sizeof t->tab); for (int i = 0; i < n; i += LANES) colours(T, S, pal + i, t->tab + i, n - i < LANES ? n - i : LANES);
        } else { G->run = 2; if (T->nocache || memcmp(T->cwho, k, sizeof k)) memset(T->cfull, 0, sizeof T->cfull); memcpy(T->cwho, k, sizeof k); }
    }
    Src q = *s; if (t) { t->used = T->nocache ? 0 : ++T->clock; q.tab = t->tab; G->shd = 0; }    /* with a table this is an ordinary picture */
    G->blank = !t && G->run && S->blank; G->fog = 0; G->coarse = 0;
    if (G->run == 2 && !b && !c && (a == 2 || a == 4) && d == a && e == floorf(e) && f == floorf(f) && u0 == floorf(u0) && v0 == floorf(v0)) {      /* only the colour counts and each one covers a block: the result is the same */
        G->coarse = a == 2 ? 1 : 2; int k = 1 << G->coarse; G->blkx = -(int)e & (k - 1); G->blky = -(int)f & (k - 1); G->blkid = (G->blkid + 1) & 0xFFFFF; if (!G->blkid) G->blkid = 1;
    } else if (G->run == 1 && !b && !c) {                                      /* what this takes, in thousands of steps; above a limit it is done in blocks of 2 x 2 pixels, a picture that takes far too much in 4 x 4 */
        float w = uw * fabsf(a), h = vh * fabsf(d); if (w > (float)G->tgt->w) w = (float)G->tgt->w; if (h > (float)G->tgt->h) h = (float)G->tgt->h; if (T->when != G->vm->frame_no) { T->when = G->vm->frame_no; T->spent = 0; }
        float work = w * h * (float)(S->fs.nact + 8) / 1000; T->spent += work; if (T->spent > 40000) G->coarse = 2; else if (work > 1500) G->coarse = 1;
        if (G->coarse) { int k = 1 << G->coarse; G->blkx = -((int)floorf((a < 0 ? e - w : e) + 0.5f)) & (k - 1); G->blky = -((int)floorf((d < 0 ? f - h : f) + 0.5f)) & (k - 1); G->blkid = (G->blkid + 1) & 0xFFFFF; if (!G->blkid) G->blkid = 1; }
    }
    G->inshd = 1; gx_quad(G, &q, u0, v0, uw, vh, a, b, c, d, e, f, 0xFFFFFF, 1); G->inshd = 0; G->coarse = 0; G->fog = fog; G->shd = S; G->run = 0; G->blank = 0; return 1;
}
/* shapes have no picture: a white one is used, with texture position 0. Returns the table colour, or sets run when it differs from pixel to pixel */
uint32_t shd_solid(Gfx *G, uint32_t col, float alpha) {
    St *T = SH(G); Shader *S = G->shd; G->run = 0; if (!ready(G->vm, S)) { G->shd = 0; return !(alpha > 0) ? 0 : u8(alpha) << 16 | to565(col); }
    col = vcol(col, alpha); T->tx[0] = (Tx){ 1, 1, 1, 0, 0, WHITE, 0, 0, 0, 0, 1, 1 }; uint32_t k[8], p; key(T, G, S, WHITE, col, k); float w = (float)G->tgt->w, h = (float)G->tgt->h; vertex(T, G, S, 0, 0, w, h, 1, 0, 0, 1, 0, 0, 0, 0, col); steady(T, S, k, col);
    if (S->fs.pos) { slopes(T, G, S, 0, 0, w, h, 1, 0, 0, 1, 0, 0, 0, 0); G->run = 1; return 1; } colours(T, S, WHITE, &p, 1); return p;
}

/* a page was thrown away: what was kept under the addresses of its pictures is no longer true */
void shd_forget(Vm *vm) { gx_forget(vm); St *T = vm->shd; if (!T) return; for (int i = 0; i < NTABLE; i++) { T->tab[i].used = 0; memset(T->tab[i].key, 0xFF, sizeof T->tab[i].key); } memset(T->cwho, 0xFF, sizeof T->cwho); for (int i = 0; i < T->n; i++) T->s[i].keyok = T->s[i].checked = 0; }

/* ---------- functions ---------- */
#define IA(i) ((int)v_int(vm, a[i]))
#define NUM(x) return v_real((gm_real)(x))
static St *st(Vm *vm) {
    if (vm->shd) return vm->shd; Gm *g = vm->g; St *T = calloc(1, sizeof *T); if (T) { T->tab = calloc(NTABLE, sizeof(Table)); T->ckey = calloc(NCOL, 4); T->cval = calloc(NCOL, 4); } if (!T || !T->tab || !T->ckey || !T->cval) vm_err(vm, "out of memory for shaders");
    T->cur = -1; for (int i = 0; i < NSTAGE; i++) T->tex[i] = -1; const Chunk *c = gm_chunk(g, "SHDR"); uint32_t n = c && c->len >= 4 ? gm_u32(g, c->off) : 0; if (c && n > (c->len - 4) / 4) n = 0; if (n > 4000) n = 4000; T->s = calloc(n + 1, sizeof(Shader)); if (!T->s) vm_err(vm, "out of memory for shaders"); T->n = (int)n; int was = g->bad;
    for (uint32_t i = 0; i < n; i++) { Shader *S = &T->s[i]; S->ent = gm_u32(g, c->off + 4 + 4*i); g->bad = 0; if (S->ent < c->off || S->ent > c->off + c->len - 16 || c->len < 16) { S->state = 2; S->ent = 0; continue; } snprintf(S->name, sizeof S->name, "%s", gm_strptr(g, gm_u32(g, S->ent))); }
    g->bad = was; vm->shd = T; return T;
}
static Shader *shader(Vm *vm, Val v) { St *T = st(vm); int i = v.t == V_UNDEF ? -1 : (int)v_int(vm, v); return i >= 0 && i < T->n ? &T->s[i] : 0; }
static void use(Vm *vm, Shader *S) { St *T = st(vm); T->cur = S ? (int)(S - T->s) : -1; Gfx *G = GX; if (G) { G->shd = S && S->state != 2 ? S : 0; G->run = 0; } }        /* compiled when something is drawn with it */
FN(sh_set) { NEED(1); use(vm, shader(vm, a[0])); return V_U; } FN(sh_reset) { UNUSED; use(vm, 0); return V_U; } FN(sh_cur) { UNUSED; NUM(st(vm)->cur); }
FN(sh_ok) { NEED(1); Shader *S = shader(vm, a[0]); return v_bool(S && ready(vm, S)); } FN(sh_yes) { UNUSED; return v_bool(1); }
FN(sh_name) { NEED(1); Shader *S = shader(vm, a[0]); const char *s = S ? S->name : "<undefined>"; return v_str(str_new(vm, s, strlen(s))); }
static int uni(Vm *vm, Val sh, Val nm, int smp) {                       /* shader * 1024 + place, or a texture stage */
    Shader *S = shader(vm, sh); if (!S || nm.t != V_STR || !ready(vm, S)) return -1; char b[64]; snprintf(b, sizeof b, "%s", nm.u.s->s); char *p = strchr(b, '['); if (p) *p = 0;
    for (int i = 0; i < S->nun && i < 1024; i++) if ((S->un[i].smp >= 0) == smp && !strcmp(S->un[i].name, b)) return smp ? S->un[i].smp : (int)(S - st(vm)->s) * 1024 + i; return -1;
}
FN(sh_uni) { NEED(2); NUM(uni(vm, a[0], a[1], 0)); } FN(sh_smp) { NEED(2); NUM(uni(vm, a[0], a[1], 1)); }
static Uni *handle(Vm *vm, Val v, Shader **S) { St *T = st(vm); int h = v.t == V_UNDEF ? -1 : (int)v_int(vm, v); if (h < 0 || h / 1024 >= T->n) return 0; *S = &T->s[h / 1024]; return (*S)->state == 1 && h % 1024 < (*S)->nun ? &(*S)->un[h % 1024] : 0; }
static void put(Shader *S, Uni *u, int i, float x, int whole) { if (i < u->n) setu(S, u->at + i, u->bl ? x != 0 : whole ? (x < 0 ? -flo(-x) : flo(x)) : x); }
static Val setn(Vm *vm, int c, Val *a, int whole) { Shader *S; NEED(2); Uni *u = handle(vm, a[0], &S); if (u) for (int i = 1; i < c; i++) put(S, u, i - 1, (float)v_num(vm, a[i]), whole); return V_U; }
static Val seta(Vm *vm, int c, Val *a, int whole) { Shader *S; NEED(2); if (a[1].t != V_ARR) return setn(vm, c, a, whole); Uni *u = handle(vm, a[0], &S); if (u) for (int i = 0; i < a[1].u.a->n && i < u->n; i++) put(S, u, i, (float)v_num(vm, a[1].u.a->v[i]), whole); return V_U; }
FN(sh_f) { return setn(vm, c, a, 0); } FN(sh_i) { return setn(vm, c, a, 1); } FN(sh_fa) { return seta(vm, c, a, 0); } FN(sh_ia) { return seta(vm, c, a, 1); }
FN(sh_mat) { NEED(1); Shader *S; Uni *u = handle(vm, a[0], &S); if (u) for (int i = 0; i < 16; i++) put(S, u, i, (float)(i % 5 == 0), 0); return V_U; }      /* the world matrix never changes here */
FN(sh_stage) { NEED(2); int i = IA(0); if (i > 0 && i < NSTAGE) st(vm)->tex[i] = a[1].t == V_UNDEF ? -1 : IA(1); return V_U; }
static uint32_t entry(Vm *vm, int c, Val *a) { return GX ? gx_frame(GX, IA(0), c > 1 ? (float)v_num(vm, a[1]) : 0) : 0; }
static Val tex(uint32_t t) { return v_i32(t && t < SURF ? (int32_t)t : -1); }       /* a whole number: too long for a 32-bit real */
FN(t_spr) { NEED(1); return tex(entry(vm, c, a)); } FN(t_back) { NEED(1); return tex(GX ? gx_back(GX, IA(0)) : 0); }
FN(t_surf) { NEED(1); Src s; int i = IA(0); return v_i32(GX && gx_surf_src(GX, i, &s) ? SURF | i : -1); }
static Val uvs(Vm *vm, uint32_t t, int all) {
    Gm *g = vm->g; float r[8] = { 0, 0, 1, 1, 0, 0, 1, 1 }; Page *p = t ? gx_page(GX, (int16_t)rd16(g, t + 20)) : 0;
    if (p) { float w = (float)p->im.w, h = (float)p->im.h, x = (float)rd16(g, t), y = (float)rd16(g, t+2); r[0] = x / w; r[1] = y / h; r[2] = (x + (float)rd16(g, t+4)) / w; r[3] = (y + (float)rd16(g, t+6)) / h; r[4] = (float)rd16(g, t+8); r[5] = (float)rd16(g, t+10); if (rd16(g, t+16) && rd16(g, t+18)) { r[6] = (float)rd16(g, t+12) / (float)rd16(g, t+16); r[7] = (float)rd16(g, t+14) / (float)rd16(g, t+18); } }
    Arr *q = arr_new(vm, all ? 8 : 4); for (int i = 0; i < (all ? 8 : 4); i++) q->v[i] = v_real(r[i]); return v_arr(q);
}
FN(t_spruv) { NEED(1); return uvs(vm, entry(vm, c, a), 1); } FN(t_backuv) { NEED(1); return uvs(vm, GX ? gx_back(GX, IA(0)) : 0, 1); }
FN(t_uv) { NEED(1); int h = IA(0); return uvs(vm, h > 0 && !(h & SURF) ? (uint32_t)h : 0, 0); }
static void field(Vm *vm, Obj *o, const char *n, Val v) { int k = name_id(vm, n); *map_put(&o->m, k) = v; }
FN(t_info) {
    NEED(1); int64_t s = v_int(vm, a[0]); Gm *g = vm->g; if (s < 0 || s >= g->nspr || g->spr[s].gone) return V_U; Sprite *q = &g->spr[s]; Obj *o = obj_new(vm); Val r = v_obj(o);
    field(vm, o, "width", v_real(q->w)); field(vm, o, "height", v_real(q->h)); field(vm, o, "xoffset", v_real(q->ox)); field(vm, o, "yoffset", v_real(q->oy)); field(vm, o, "num_subimages", v_real(q->nframes)); field(vm, o, "frame_speed", v_real(q->speed)); field(vm, o, "frame_type", v_real(q->speed_unit));
    field(vm, o, "bbox_left", v_real(q->l)); field(vm, o, "bbox_right", v_real(q->r)); field(vm, o, "bbox_top", v_real(q->t)); field(vm, o, "bbox_bottom", v_real(q->b)); field(vm, o, "name", v_str(str_new(vm, q->name, strlen(q->name)))); field(vm, o, "type", v_real(0));
    static const char *const nm[] = { "x", "y", "w", "h", "x_offset", "y_offset", "crop_width", "crop_height", "original_width", "original_height", "texture" };
    int n = q->nframes > 0 ? q->nframes : 0; Arr *f = arr_new(vm, n); field(vm, o, "frames", v_arr(f));
    for (int i = 0; i < n; i++) { uint32_t t = GX ? gx_frame(GX, (int)s, (float)i) : 0; Obj *e = obj_new(vm); f->v[i] = v_obj(e); for (int k = 0; k < 11; k++) field(vm, e, nm[k], v_real(t ? rd16(g, t + 2 * (uint32_t)k) : 0)); }
    return r;
}
static Tx whole(Vm *vm, Val v) { Tx t = {0}; int h = (int)v_int(vm, v); if (GX) stage(GX, h, &t); return t; }
FN(t_tw) { NEED(1); Tx t = whole(vm, a[0]); NUM(t.w ? 1 / (gm_real)t.w : 1); } FN(t_th) { NEED(1); Tx t = whole(vm, a[0]); NUM(t.h ? 1 / (gm_real)t.h : 1); }

const Builtin bi_shader[] = {
    {"shader_set",sh_set},{"shader_reset",sh_reset},{"shader_current",sh_cur},{"shader_is_compiled",sh_ok},{"shaders_are_supported",sh_yes},{"shader_get_name",sh_name},{"shader_get_uniform",sh_uni},{"shader_get_sampler_index",sh_smp},
    {"shader_set_uniform_f",sh_f},{"shader_set_uniform_i",sh_i},{"shader_set_uniform_f_array",sh_fa},{"shader_set_uniform_i_array",sh_ia},{"shader_set_uniform_matrix",sh_mat},{"shader_set_uniform_matrix_array",sh_fa},{"texture_set_stage",sh_stage},
    {"sprite_get_texture",t_spr},{"background_get_texture",t_back},{"tileset_get_texture",t_back},{"surface_get_texture",t_surf},{"sprite_get_info",t_info},{"sprite_get_uvs",t_spruv},{"background_get_uvs",t_backuv},{"tileset_get_uvs",t_backuv},{"texture_get_uvs",t_uv},{"texture_get_texel_width",t_tw},{"texture_get_texel_height",t_th},
    {0,0}
};
