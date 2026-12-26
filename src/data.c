/* ds_* structures, JSON, strings, arrays, structs, maths, colours, files, buffers and input.
 * Data structures hold values in the same form as variables (reals, shared arrays). Inside them Val.sz marks nested
 * structures: 16 = plain, SUB_LIST / SUB_MAP = the number is a list / map owned by this one (JSON). */
#include "vm_int.h"
#include "pak.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#ifdef GM_REAL32
#define MF(x) x##f                          /* single precision maths functions */
#define STRTOR strtof
#else
#define MF(x) x
#define STRTOR strtod
#endif
#define N(i) v_num(vm, a[i])
#define I(i) toint(vm, a[i])
#define T(i) (c > (i) && v_true(a[i]))
#define RET(x) return v_real((gm_real)(x))
#define RAD ((gm_real)DEG)
void col_gc(Vm *);                          /* collide.c: instances may be freed now */

/* ---------- state ---------- */
enum { MAP = 1, LIST, STACK, QUEUE, GRID, PRIO, KINDS };        /* the ds_type_* numbers */
enum { SUB_LIST = 1, SUB_MAP = 2, GONE = 255 };
typedef struct { Val k, v; uint32_t h; } Ent;                   /* k.t == GONE: deleted, kept until the next rebuild */
typedef struct { int n, cap, head; Val *v; gm_real *pr; Ent *e; int32_t *ix; int used, ixcap, w, h; } Ds;     /* items at v[head..head+n); maps: e[0..used) in insertion order, ix = hash index */
typedef struct { Ds **p; int n, cap, lo; } Tab;                 /* lo: no free number below this */
typedef struct { char *k, *v; } IniKey;
typedef struct { char *name; IniKey *k; int n, cap; } IniSec;
typedef struct { char *d; size_t n, cap; } Sb;
typedef struct { int mode; char name[256]; Sb b; size_t pos; } Txt;     /* mode: 0 free, 1 read, 2 write */
typedef struct { uint8_t *d; uint32_t n, pos, align, used; int type; } Buf;
typedef struct {
    Tab t[KINDS]; IniSec *sec; int nsec, capsec, ini, dirty; char ininame[256];
    Txt f[32]; Buf **b; int nb, nicap; uint8_t blocked[256]; float dead; int64_t seed;
} Dat;
static Dat *D(Vm *vm) { if (!vm->dat && !(vm->dat = calloc(1, sizeof(Dat)))) vm_err(vm, "out of memory"); return vm->dat; }
static void *mem(Vm *vm, void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) vm_err(vm, "out of memory"); return p; }
static int toint(Vm *vm, Val v) { if (v.t == V_I32) return v.u.i; int64_t n = v_int(vm, v); return n > INT32_MAX ? INT32_MAX : n < INT32_MIN ? INT32_MIN : (int)n; }
static int isnumv(Val v) { return v.t == V_REAL || v.t == V_I32 || v.t == V_I64 || v.t == V_BOOL; }
static Arr *acopy(Vm *vm, Arr *s) {
    Arr *r = arr_new(vm, s->n); if (s->n) memcpy(r->v, s->v, s->n * sizeof(Val));
    if (s->nrow) { r->row = calloc(s->nrow, sizeof(Arr *)); if (!r->row) vm_err(vm, "out of memory"); r->nrow = s->nrow; for (int i = 0; i < s->nrow; i++) if (s->row[i]) r->row[i] = acopy(vm, s->row[i]); }
    return r;
}
static Val keep(Vm *vm, Val v) {            /* the form in which a value is stored */
    if (v.t == V_I32) v = v_real((gm_real)v.u.i);
    else if (v.t == V_ARR) { if (vm->g->cow && v.u.a->owned) v.u.a = acopy(vm, v.u.a); v.u.a->owned = 1; }
    v.sz = 16; return v;
}
static Val out(Val v) { v.sz = 16; return v; }
static Method *F(Vm *vm, Val v) { if (v.t != V_FUNC) vm_err(vm, "a function is needed, but the value is %s", vm_typename(v)); return v.u.f; }
static Val call(Vm *vm, Method *m, int n, Val *a) { return vm_call(vm, m, vm->cur_self, vm->cur_other, n, a); }
static uint32_t rnd32(Vm *vm) { vm->rng ^= vm->rng << 13; vm->rng ^= vm->rng >> 7; vm->rng ^= vm->rng << 17; return (uint32_t)(vm->rng >> 32); }
static int rndn(Vm *vm, int n) { return (int)((uint64_t)rnd32(vm) * (uint32_t)n >> 32); }

/* ---------- strings under construction ---------- */
static void sb_room(Vm *vm, Sb *b, size_t n) { if (b->n + n + 1 > b->cap) { size_t k = b->cap ? b->cap * 2 : 64; while (k < b->n + n + 1) k *= 2; b->d = mem(vm, b->d, k); b->cap = k; } }
static void sb_add(Vm *vm, Sb *b, const char *s, size_t n) { if (n) { sb_room(vm, b, n); char *d = b->d + b->n; b->n += n; if (n <= 8) do *d++ = *s++; while (--n); else memcpy(d, s, n); } }
static void sb_c(Vm *vm, Sb *b, int ch) { sb_room(vm, b, 1); b->d[b->n++] = (char)ch; }
static void sb_s(Vm *vm, Sb *b, const char *s) { sb_add(vm, b, s, strlen(s)); }
static Val sb_done(Vm *vm, Sb *b) { Str *s = str_new(vm, b->d, b->n); free(b->d); b->d = 0; b->n = b->cap = 0; return v_str(s); }
static Val cstr(Vm *vm, const char *s) { return v_str(str_new(vm, s, strlen(s))); }

/* ---------- sorting: stable merge sort ---------- */
typedef struct { Val v; int i; } Key;
typedef struct { Vm *vm; Method *m; int desc; } Ord;
static int cmpv(Val a, Val b) {             /* numbers, then strings, then the rest */
    if (a.t == V_REAL && b.t == V_REAL) return a.u.r < b.u.r ? -1 : a.u.r > b.u.r;
    int x = isnumv(a) ? 0 : a.t == V_STR ? 1 : 2, y = isnumv(b) ? 0 : b.t == V_STR ? 1 : 2; if (x != y) return x - y;
    if (x == 1) return strcmp(a.u.s->s, b.u.s->s);
    if (x) return 0;
    if (a.t != V_REAL && b.t != V_REAL) { int64_t p = a.t == V_I64 ? a.u.l : a.u.i, q = b.t == V_I64 ? b.u.l : b.u.i; return p < q ? -1 : p > q; }
    gm_real p = a.t == V_REAL ? a.u.r : a.t == V_I64 ? (gm_real)a.u.l : a.u.i, q = b.t == V_REAL ? b.u.r : b.t == V_I64 ? (gm_real)b.u.l : b.u.i; return p < q ? -1 : p > q;
}
static int cmpk(Ord *o, Key *a, Key *b) {
    if (o->m) { Val x[2] = { a->v, b->v }; gm_real r = v_num(o->vm, call(o->vm, o->m, 2, x)); return r < 0 ? -1 : r > 0; }
    return o->desc ? cmpv(b->v, a->v) : cmpv(a->v, b->v);
}
static void msort(Ord *o, Key *v, Key *t, int n) {
    if (n <= 8) { for (int i = 1; i < n; i++) { Key k = v[i]; int j = i; while (j && cmpk(o, &v[j-1], &k) > 0) { v[j] = v[j-1]; j--; } v[j] = k; } return; }
    int h = n / 2; msort(o, v, t, h); msort(o, v + h, t, n - h); if (cmpk(o, &v[h-1], &v[h]) <= 0) return;
    memcpy(t, v, h * sizeof *t); int i = 0, j = h, k = 0; while (i < h && j < n) v[k++] = cmpk(o, &t[i], &v[j]) <= 0 ? t[i++] : v[j++];
    while (i < h) v[k++] = t[i++];
}
static Key *sorted(Vm *vm, Val *v, int n, int step, Method *m, int desc) {     /* caller frees */
    Key *k = mem(vm, 0, 2 * (size_t)n * sizeof *k); for (int i = 0; i < n; i++) k[i] = (Key){ v[(size_t)i * step], i };
    Ord o = { vm, m, desc }; msort(&o, k, k + n, n); return k;
}
static int same(Vm *vm, Val a, Val b) { return a.t == V_REAL && b.t == V_REAL && a.u.r == b.u.r ? 1 : v_cmp(vm, a, b, 3); }

/* ---------- data structures: common part ---------- */
static const char *const KN[] = { "", "ds_map", "ds_list", "ds_stack", "ds_queue", "ds_grid", "ds_priority" };
static Ds *ds_at(Vm *vm, int k, int64_t n) { Tab *t = &D(vm)->t[k]; return n >= 0 && n < t->n ? t->p[n] : 0; }
static Ds *ds(Vm *vm, int k, Val v) { int64_t n = v_int(vm, v); Ds *d = ds_at(vm, k, n); if (!d) vm_err(vm, "%s %lld does not exist", KN[k], (long long)n); return d; }
static int ds_make(Vm *vm, int k) {
    Tab *t = &D(vm)->t[k]; int i = t->lo; while (i < t->n && t->p[i]) i++;
    if (i == t->n) { if (t->n == t->cap) { int nc = t->cap ? t->cap * 2 : 16; t->p = mem(vm, t->p, nc * sizeof *t->p); t->cap = nc; } t->n++; }
    t->p[i] = 0; t->p[i] = mem(vm, 0, sizeof(Ds)); memset(t->p[i], 0, sizeof(Ds)); t->lo = i + 1; return i;
}
static void ds_free(Vm *vm, int k, int64_t n);
static void ds_wipe(Vm *vm, Ds *d) {        /* remove everything, with nested structures */
    Ds o = *d; int w = d->w, h = d->h; memset(d, 0, sizeof *d); d->w = w; d->h = h;
    if (o.e) for (int i = 0; i < o.used; i++) if (o.e[i].k.t != GONE && o.e[i].v.sz < 4) ds_free(vm, o.e[i].v.sz == SUB_LIST ? LIST : MAP, v_int(vm, o.e[i].v));
    if (!o.w) for (int i = 0; i < o.n && o.v; i++) if (o.v[o.head+i].sz < 4) ds_free(vm, o.v[o.head+i].sz == SUB_LIST ? LIST : MAP, v_int(vm, o.v[o.head+i]));
    free(o.v); free(o.pr); free(o.e); free(o.ix);
}
static void ds_free(Vm *vm, int k, int64_t n) { Ds *d = ds_at(vm, k, n); if (!d) return; Tab *t = &D(vm)->t[k]; t->p[n] = 0; if (n < t->lo) t->lo = (int)n; ds_wipe(vm, d); free(d); }
static void room(Vm *vm, Ds *d, int more) {                     /* space for more items after the last */
    if (more > 16000000 - d->n) vm_err(vm, "data structure too large");
    if (d->head + d->n + more <= d->cap) return;
    if (d->head && d->head >= d->n) { memmove(d->v, d->v + d->head, d->n * sizeof(Val)); if (d->pr) memmove(d->pr, d->pr + d->head, d->n * sizeof(gm_real)); d->head = 0; if (d->n + more <= d->cap) return; }
    int k = d->cap ? d->cap * 2 : 8; while (k < d->head + d->n + more) k *= 2;
    d->v = mem(vm, d->v, k * sizeof(Val)); if (d->pr) d->pr = mem(vm, d->pr, k * sizeof(gm_real)); d->cap = k;
}
static void append(Vm *vm, Ds *d, Val v) { room(vm, d, 1); d->v[d->head + d->n++] = v; }
static void take(Ds *d, int i) {            /* remove item i */
    if (!i) { d->head++; d->n--; if (!d->n) d->head = 0; return; }
    int p = d->head + i, m = d->n - i - 1; memmove(d->v + p, d->v + p + 1, m * sizeof(Val)); if (d->pr) memmove(d->pr + p, d->pr + p + 1, m * sizeof(gm_real)); d->n--;
}
static void ds_copy(Vm *vm, Ds *d, Ds *s) { /* nested structures stay with the source */
    if (d == s) return;
    ds_wipe(vm, d); int k = s->n; d->w = s->w; d->h = s->h;
    if (s->e) return;                       /* maps: see b_mcopy */
    if (!k) return;
    d->v = mem(vm, 0, k * sizeof(Val)); d->cap = d->n = k; memcpy(d->v, s->v + s->head, k * sizeof(Val)); for (int i = 0; i < k; i++) d->v[i].sz = 16;
    if (s->pr) { d->pr = mem(vm, 0, k * sizeof(gm_real)); memcpy(d->pr, s->pr + s->head, k * sizeof(gm_real)); }
}
#define COMMON(P, K) FN(P##create) { UNUSED; RET(ds_make(vm, K)); } FN(P##destroy) { NEED(1); ds(vm, K, a[0]); ds_free(vm, K, v_int(vm, a[0])); return V_U; } \
    FN(P##clear) { NEED(1); ds_wipe(vm, ds(vm, K, a[0])); return V_U; } FN(P##size) { NEED(1); RET(ds(vm, K, a[0])->n); } FN(P##empty) { NEED(1); return v_bool(!ds(vm, K, a[0])->n); }
#define COPY(P, K) FN(P##copy) { NEED(2); Ds *d = ds(vm, K, a[0]); ds_copy(vm, d, ds(vm, K, a[1])); return V_U; }
COMMON(l_, LIST) COMMON(m_, MAP) COMMON(s_, STACK) COMMON(q_, QUEUE) COMMON(p_, PRIO) COPY(l_, LIST) COPY(s_, STACK) COPY(q_, QUEUE) COPY(p_, PRIO) COPY(g_, GRID)
FN(ds_exists) { NEED(2); if (!isnumv(a[0])) return v_bool(0); int k = I(1); return v_bool(k > 0 && k < KINDS && ds_at(vm, k, v_int(vm, a[0]))); }
int data_list_add(Vm *vm, Val list, Val v) { append(vm, ds(vm, LIST, list), keep(vm, v)); return 1; }     /* used by collide.c */

/* for misc.c and grid.c */
int data_map(Vm *vm) { return ds_make(vm, MAP); }
void data_map_free(Vm *vm, int64_t map) { ds_free(vm, MAP, map); }
Val *data_grid(Vm *vm, Val id, int *w, int *h) { Ds *d = ds(vm, GRID, id); *w = d->w; *h = d->h; return d->v; }

void data_mark(Vm *vm) {
    misc_mark(vm); col_gc(vm); seq_mark(vm); Dat *d = vm->dat; if (!d) return;
    for (int k = 1; k < KINDS; k++) for (int i = 0; i < d->t[k].n; i++) {
        Ds *s = d->t[k].p[i]; if (!s) continue;
        for (int j = 0; j < s->n && s->v; j++) vm_markv(&s->v[s->head+j]);
        for (int j = 0; j < s->used; j++) if (s->e[j].k.t != GONE) { vm_markv(&s->e[j].k); vm_markv(&s->e[j].v); }
    }
}

/* ---------- lists ---------- */
FN(l_add) { NEED(1); Ds *d = ds(vm, LIST, a[0]); for (int i = 1; i < c; i++) append(vm, d, keep(vm, a[i])); return V_U; }
static Val lset(Vm *vm, Val *a, int post) {
    Ds *d = ds(vm, LIST, a[0]); int64_t i = v_int(vm, a[1]); if (i < 0) return V_U; if (i >= 16000000) vm_err(vm, "list position %lld is too large", (long long)i);
    if (i >= d->n) { room(vm, d, (int)i + 1 - d->n); while (d->n <= i) d->v[d->n++] = v_real(0); }
    Val o = d->v[i], v = keep(vm, a[2]); d->v[i] = v; return post ? out(o) : v;
}
FN(l_set) { NEED(3); lset(vm, a, 0); return V_U; } FN(l_pre) { NEED(3); return lset(vm, a, 0); } FN(l_post) { NEED(3); return lset(vm, a, 1); }
FN(l_repl) { NEED(3); Ds *d = ds(vm, LIST, a[0]); int64_t i = v_int(vm, a[1]); if (i >= 0 && i < d->n) d->v[i] = keep(vm, a[2]); return V_U; }
FN(l_get) { NEED(2); Ds *d = ds(vm, LIST, a[0]); int64_t i = v_int(vm, a[1]); return i >= 0 && i < d->n ? out(d->v[i]) : V_U; }
FN(l_index) { NEED(2); Ds *d = ds(vm, LIST, a[0]); for (int i = 0; i < d->n; i++) if (same(vm, d->v[i], a[1])) RET(i); RET(-1); }
FN(l_insert) { NEED(3); Ds *d = ds(vm, LIST, a[0]); int64_t i = v_int(vm, a[1]); if (i < 0 || i > d->n) return V_U; Val v = keep(vm, a[2]); room(vm, d, 1); memmove(d->v + i + 1, d->v + i, (d->n - i) * sizeof(Val)); d->v[i] = v; d->n++; return V_U; }
FN(l_delete) { NEED(2); Ds *d = ds(vm, LIST, a[0]); int64_t i = v_int(vm, a[1]); if (i >= 0 && i < d->n) { memmove(d->v + i, d->v + i + 1, (d->n - i - 1) * sizeof(Val)); d->n--; } return V_U; }
FN(l_sort) { NEED(1); Ds *d = ds(vm, LIST, a[0]); if (d->n < 2) return V_U; Key *k = sorted(vm, d->v, d->n, 1, 0, c > 1 && !v_true(a[1])); for (int i = 0; i < d->n; i++) d->v[i] = k[i].v; free(k); return V_U; }
static void shuffle(Vm *vm, Val *v, int n) { for (int i = n - 1; i > 0; i--) { int j = rndn(vm, i + 1); Val t = v[i]; v[i] = v[j]; v[j] = t; } }
FN(l_shuffle) { NEED(1); Ds *d = ds(vm, LIST, a[0]); shuffle(vm, d->v, d->n); return V_U; }
static Val lmark(Vm *vm, Val *a, int m) { Ds *d = ds(vm, LIST, a[0]); int64_t i = v_int(vm, a[1]); if (i >= 0 && i < d->n) d->v[i].sz = m; return V_U; }
FN(l_mlist) { NEED(2); return lmark(vm, a, SUB_LIST); } FN(l_mmap) { NEED(2); return lmark(vm, a, SUB_MAP); }
static Val lis(Vm *vm, Val *a, int m) { Ds *d = ds(vm, LIST, a[0]); int64_t i = v_int(vm, a[1]); return v_bool(i >= 0 && i < d->n && d->v[i].sz == m); }
FN(l_islist) { NEED(2); return lis(vm, a, SUB_LIST); } FN(l_ismap) { NEED(2); return lis(vm, a, SUB_MAP); }

/* ---------- maps ---------- */
static uint32_t hashb(const char *s, uint32_t n) { uint32_t h = 2166136261u; while (n--) h = (h ^ (uint8_t)*s++) * 16777619u; return h; }
static uint32_t hashk(Vm *vm, Val k) {
    if (k.t == V_STR) { Str *s = k.u.s; if (!s->hash) s->hash = hashb(s->s, s->len); return s->hash; }
    uint64_t b = 0; if (isnumv(k)) { gm_real r = v_num(vm, k) + 0; if (r == 0) r = 0; memcpy(&b, &r, sizeof r); } else if (k.t != V_UNDEF) b = (uintptr_t)k.u.o;
    b *= 0x9E3779B97F4A7C15u; return (uint32_t)(b >> 32);
}
static int eqk(Vm *vm, Val a, Val b) {
    if (a.t == V_STR) return b.t == V_STR && (a.u.s == b.u.s || (a.u.s->len == b.u.s->len && !memcmp(a.u.s->s, b.u.s->s, a.u.s->len)));
    if (a.t == V_I64 && b.t == V_I64) return a.u.l == b.u.l;
    if (isnumv(a)) return isnumv(b) && v_num(vm, a) == v_num(vm, b);
    return a.t == b.t && (a.t == V_UNDEF || a.u.o == b.u.o);
}
static int mfindh(Vm *vm, Ds *d, Val k, uint32_t h) { if (d->n) for (uint32_t p = h;; p++) { int i = d->ix[p & (d->ixcap-1)]; if (i < 0) break; if (d->e[i].h == h && d->e[i].k.t != GONE && eqk(vm, d->e[i].k, k)) return i; } return -1; }
static int mfind(Vm *vm, Ds *d, Val k) { return d->n ? mfindh(vm, d, k, hashk(vm, k)) : -1; }
static void mput(Vm *vm, Ds *d, Val k, Val v) {
    uint32_t h = hashk(vm, k); int i = mfindh(vm, d, k, h); if (i >= 0) { d->e[i].v = v; return; }
    if (d->used == d->cap) {                /* drop deleted entries, grow, and hash again */
        int nc = d->n * 2 < 8 ? 8 : d->n * 2, xc = 16; while (xc < nc * 2) xc *= 2;
        Ent *e = mem(vm, 0, nc * sizeof *e); int m = 0; for (int j = 0; j < d->used; j++) if (d->e[j].k.t != GONE) e[m++] = d->e[j];
        free(d->e); d->e = e; d->used = m; d->cap = nc; d->ix = mem(vm, d->ix, xc * sizeof *d->ix); d->ixcap = xc; memset(d->ix, -1, xc * sizeof *d->ix);
        for (int j = 0; j < m; j++) { uint32_t p = e[j].h; while (d->ix[p & (xc-1)] >= 0) p++; d->ix[p & (xc-1)] = j; }
    }
    uint32_t p = h; while (d->ix[p & (d->ixcap-1)] >= 0) p++;
    d->ix[p & (d->ixcap-1)] = d->used; d->e[d->used++] = (Ent){ k, v, h }; d->n++;
}
static Val mset(Vm *vm, int c, Val *a, int post, int sub) { NEED(3); Ds *d = ds(vm, MAP, a[0]); int i = post ? mfind(vm, d, a[1]) : -1; Val o = i >= 0 ? out(d->e[i].v) : V_U, v = keep(vm, a[2]); if (sub) v.sz = sub; mput(vm, d, keep(vm, a[1]), v); return post ? o : out(v); }
void data_map_put(Vm *vm, int map, const char *key, Val v) { Ds *d = ds_at(vm, MAP, map); if (d) mput(vm, d, cstr(vm, key), keep(vm, v)); }
FN(m_set) { mset(vm, c, a, 0, 0); return V_U; } FN(m_pre) { return mset(vm, c, a, 0, 0); } FN(m_post) { return mset(vm, c, a, 1, 0); }
FN(m_add) { NEED(3); if (mfind(vm, ds(vm, MAP, a[0]), a[1]) >= 0) return v_bool(0); mset(vm, c, a, 0, 0); return v_bool(1); }
FN(m_addl) { mset(vm, c, a, 0, SUB_LIST); return V_U; } FN(m_addm) { mset(vm, c, a, 0, SUB_MAP); return V_U; }
/* Long texts that the companion file keeps packed: "~LZ" number ":" short version. The settings name the scripts for which the short one is enough. */
static Val lazy(Vm *vm, Val v) {
    if (!vm->pak || v.t != V_STR || !v.u.s || v.u.s->len < 9 || memcmp(v.u.s->s, "~LZ", 3) || v.u.s->s[8] != ':') return out(v);
    const char *p = v.u.s->s; unsigned id = 0; for (int i = 3; i < 8; i++) { if (p[i] < '0' || p[i] > '9') return out(v); id = id * 10 + (unsigned)(p[i] - '0'); }
    if (v.u.s->len > 9 && vm->cur_code && pak_conf_has(vm->pak, "lazy-short", vm->cur_code)) return out(v_str(str_new(vm, p + 9, v.u.s->len - 9)));
    uint32_t n = 0; if (!pak_text(vm->pak, id, 0, &n)) vm_err(vm, "text %u is not in the companion file", id);
    Str *s = str_new(vm, 0, n); if (!pak_text(vm->pak, id, s->s, &n)) vm_err(vm, "text %u of the companion file is damaged", id);
    return out(v_str(s));
}
FN(m_get) { NEED(2); Ds *d = ds(vm, MAP, a[0]); int i = mfind(vm, d, a[1]); return i < 0 ? V_U : lazy(vm, d->e[i].v); }
FN(m_has) { NEED(2); return v_bool(mfind(vm, ds(vm, MAP, a[0]), a[1]) >= 0); }
FN(m_del) { NEED(2); Ds *d = ds(vm, MAP, a[0]); int i = mfind(vm, d, a[1]); if (i >= 0) { d->e[i].k.t = GONE; d->e[i].k.u.l = 0; d->n--; if (!d->n) ds_wipe(vm, d); } return V_U; }
static Val mwalk(Ds *d, int i, int s) { for (; i >= 0 && i < d->used; i += s) if (d->e[i].k.t != GONE) return out(d->e[i].k); return V_U; }
FN(m_first) { NEED(1); return mwalk(ds(vm, MAP, a[0]), 0, 1); }
FN(m_last) { NEED(1); Ds *d = ds(vm, MAP, a[0]); return mwalk(d, d->used - 1, -1); }
FN(m_next) { NEED(2); Ds *d = ds(vm, MAP, a[0]); int i = mfind(vm, d, a[1]); return i < 0 ? V_U : mwalk(d, i + 1, 1); }
FN(m_prev) { NEED(2); Ds *d = ds(vm, MAP, a[0]); int i = mfind(vm, d, a[1]); return i < 0 ? V_U : mwalk(d, i - 1, -1); }
FN(m_copy) { NEED(2); Ds *d = ds(vm, MAP, a[0]), *s = ds(vm, MAP, a[1]); if (d == s) return V_U; ds_wipe(vm, d); for (int i = 0; i < s->used; i++) if (s->e[i].k.t != GONE) mput(vm, d, s->e[i].k, out(s->e[i].v)); return V_U; }
static Val mlistv(Vm *vm, int c, Val *a, int vals) { NEED(1); Ds *d = ds(vm, MAP, a[0]); Arr *r = c > 1 && a[1].t == V_ARR ? a[1].u.a : arr_new(vm, 0); for (int i = 0; i < d->used; i++) if (d->e[i].k.t != GONE) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = out(vals ? d->e[i].v : d->e[i].k); } return v_arr(r); }
FN(m_keys) { return mlistv(vm, c, a, 0); } FN(m_vals) { return mlistv(vm, c, a, 1); }
static Val mis(Vm *vm, int c, Val *a, int m) { NEED(2); Ds *d = ds(vm, MAP, a[0]); int i = mfind(vm, d, a[1]); return v_bool(i >= 0 && d->e[i].v.sz == m); }
FN(m_islist) { return mis(vm, c, a, SUB_LIST); } FN(m_ismap) { return mis(vm, c, a, SUB_MAP); }

/* ---------- stacks, queues, priority queues (kept sorted; equal priorities leave in the order they came) ---------- */
FN(s_push) { NEED(1); Ds *d = ds(vm, STACK, a[0]); for (int i = 1; i < c; i++) append(vm, d, keep(vm, a[i])); return V_U; }
FN(s_pop) { NEED(1); Ds *d = ds(vm, STACK, a[0]); return d->n ? d->v[--d->n] : V_U; }
FN(s_top) { NEED(1); Ds *d = ds(vm, STACK, a[0]); return d->n ? d->v[d->n-1] : V_U; }
FN(q_add) { NEED(1); Ds *d = ds(vm, QUEUE, a[0]); for (int i = 1; i < c; i++) append(vm, d, keep(vm, a[i])); return V_U; }
FN(q_pop) { NEED(1); Ds *d = ds(vm, QUEUE, a[0]); if (!d->n) return V_U; Val v = d->v[d->head]; take(d, 0); return v; }
FN(q_head) { NEED(1); Ds *d = ds(vm, QUEUE, a[0]); return d->n ? d->v[d->head] : V_U; }
FN(q_tail) { NEED(1); Ds *d = ds(vm, QUEUE, a[0]); return d->n ? d->v[d->head+d->n-1] : V_U; }
static void padd(Vm *vm, Ds *d, Val v, gm_real p) {
    room(vm, d, 1); if (!d->pr) d->pr = mem(vm, 0, d->cap * sizeof(gm_real));
    Val *w = d->v + d->head; gm_real *q = d->pr + d->head; int l = 0, r = d->n; while (l < r) { int m = (l + r) / 2; if (q[m] <= p) l = m + 1; else r = m; }
    memmove(w + l + 1, w + l, (d->n - l) * sizeof(Val)); memmove(q + l + 1, q + l, (d->n - l) * sizeof(gm_real)); w[l] = v; q[l] = p; d->n++;
}
static int pfind(Vm *vm, Ds *d, Val v) { for (int i = 0; i < d->n; i++) if (same(vm, d->v[d->head+i], v)) return i; return -1; }
FN(p_add) { NEED(3); padd(vm, ds(vm, PRIO, a[0]), keep(vm, a[1]), N(2)); return V_U; }
FN(p_change) { NEED(3); Ds *d = ds(vm, PRIO, a[0]); int i = pfind(vm, d, a[1]); if (i >= 0) { Val v = d->v[d->head+i]; take(d, i); padd(vm, d, v, N(2)); } return V_U; }
FN(p_prio) { NEED(2); Ds *d = ds(vm, PRIO, a[0]); int i = pfind(vm, d, a[1]); return i < 0 ? V_U : v_real(d->pr[d->head+i]); }
FN(p_delv) { NEED(2); Ds *d = ds(vm, PRIO, a[0]); int i = pfind(vm, d, a[1]); if (i >= 0) take(d, i); return V_U; }
FN(p_min) { NEED(1); Ds *d = ds(vm, PRIO, a[0]); return d->n ? d->v[d->head] : V_U; }
FN(p_max) { NEED(1); Ds *d = ds(vm, PRIO, a[0]); return d->n ? d->v[d->head+d->n-1] : V_U; }
FN(p_dmin) { Val v = p_min(vm, c, a); Ds *d = ds(vm, PRIO, a[0]); if (d->n) take(d, 0); return v; }
FN(p_dmax) { Val v = p_max(vm, c, a); Ds *d = ds(vm, PRIO, a[0]); if (d->n) d->n--; return v; }

/* ---------- grids: v[x + y * w] ---------- */
static void gsize(Vm *vm, Ds *d, int w, int h) {
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    if ((int64_t)w * h > 16000000) vm_err(vm, "grid too large (%d x %d)", w, h);
    Val *v = mem(vm, 0, (size_t)w * h * sizeof(Val)); for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) v[x + (size_t)y * w] = x < d->w && y < d->h ? d->v[x + y * d->w] : v_real(0);
    free(d->v); d->v = v; d->w = w; d->h = h; d->n = d->cap = w * h;
}
static Val *cell(Ds *d, int64_t x, int64_t y) { return x >= 0 && y >= 0 && x < d->w && y < d->h ? &d->v[x + y * d->w] : 0; }
FN(g_create) { NEED(2); int w = I(0), h = I(1), n = ds_make(vm, GRID); gsize(vm, D(vm)->t[GRID].p[n], w, h); RET(n); }
FN(g_destroy) { NEED(1); ds(vm, GRID, a[0]); ds_free(vm, GRID, v_int(vm, a[0])); return V_U; }
FN(g_clear) { NEED(2); Ds *d = ds(vm, GRID, a[0]); Val v = keep(vm, a[1]); for (int i = 0; i < d->n; i++) d->v[i] = v; return V_U; }
FN(g_resize) { NEED(3); gsize(vm, ds(vm, GRID, a[0]), I(1), I(2)); return V_U; }
FN(g_width) { NEED(1); RET(ds(vm, GRID, a[0])->w); } FN(g_height) { NEED(1); RET(ds(vm, GRID, a[0])->h); }
FN(g_get) { NEED(3); Val *p = cell(ds(vm, GRID, a[0]), v_int(vm, a[1]), v_int(vm, a[2])); return p ? *p : V_U; }
static Val gset(Vm *vm, int c, Val *a, int post) { NEED(4); Val *p = cell(ds(vm, GRID, a[0]), v_int(vm, a[1]), v_int(vm, a[2])), v = keep(vm, a[3]); if (!p) return V_U; Val o = *p; *p = v; return post ? o : v; }
FN(g_set) { gset(vm, c, a, 0); return V_U; } FN(g_pre) { return gset(vm, c, a, 0); } FN(g_post) { return gset(vm, c, a, 1); }
static void apply(Vm *vm, Val *p, Val v, int op) {              /* 0 set, 1 add, 2 multiply */
    if (!op) *p = v; else if (p->t == V_REAL && v.t == V_REAL) p->u.r = op == 1 ? p->u.r + v.u.r : p->u.r * v.u.r;
    else if (op == 1 && p->t == V_STR && v.t == V_STR) *p = v_str(str_cat(vm, p->u.s, v.u.s)); else *p = v_real(op == 1 ? v_num(vm, *p) + v_num(vm, v) : v_num(vm, *p) * v_num(vm, v));
    p->sz = 16;
}
typedef struct { Ds *d; int x, y, x0, x1, y1, disk; gm_real cx, cy, r2; } It;       /* cells of a region or disk */
static It region(Vm *vm, Val *a, int disk) {
    It t = { .d = ds(vm, GRID, a[0]), .disk = disk }; int x0, y0;
    if (disk) { t.cx = N(1); t.cy = N(2); gm_real r = N(3); t.r2 = r * r; x0 = toint(vm, v_real(MF(ceil)(t.cx - r))); t.x1 = toint(vm, v_real(MF(floor)(t.cx + r))); y0 = toint(vm, v_real(MF(ceil)(t.cy - r))); t.y1 = toint(vm, v_real(MF(floor)(t.cy + r))); }
    else { x0 = I(1); y0 = I(2); t.x1 = I(3); t.y1 = I(4); if (x0 > t.x1) { int k = x0; x0 = t.x1; t.x1 = k; } if (y0 > t.y1) { int k = y0; y0 = t.y1; t.y1 = k; } }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (t.x1 >= t.d->w) t.x1 = t.d->w - 1;
    if (t.y1 >= t.d->h) t.y1 = t.d->h - 1;
    t.x0 = x0; t.x = x0 - 1; t.y = x0 > t.x1 ? t.y1 + 1 : y0; return t;
}
static Val *next(It *t) {
    for (;;) { if (t->y > t->y1) return 0; if (++t->x > t->x1) { t->x = t->x0 - 1; t->y++; continue; } if (t->disk) { gm_real x = t->x - t->cx, y = t->y - t->cy; if (x*x + y*y > t->r2) continue; } return &t->d->v[t->x + t->y * t->d->w]; }
}
static Val gop(Vm *vm, int c, Val *a, int op, int disk) { NEED(6 - disk); It t = region(vm, a, disk); Val v = keep(vm, a[5-disk]), *p; while ((p = next(&t))) apply(vm, p, v, op); return V_U; }
FN(g_setr) { return gop(vm, c, a, 0, 0); } FN(g_addr) { return gop(vm, c, a, 1, 0); } FN(g_mulr) { return gop(vm, c, a, 2, 0); } FN(g_setd) { return gop(vm, c, a, 0, 1); } FN(g_addd) { return gop(vm, c, a, 1, 1); } FN(g_muld) { return gop(vm, c, a, 2, 1); }
static Val gcell(Vm *vm, int c, Val *a, int op) { NEED(4); Val *p = cell(ds(vm, GRID, a[0]), v_int(vm, a[1]), v_int(vm, a[2])); if (p) apply(vm, p, keep(vm, a[3]), op); return V_U; }
FN(g_add) { return gcell(vm, c, a, 1); } FN(g_mul) { return gcell(vm, c, a, 2); }
static Val gstat(Vm *vm, int c, Val *a, int k, int disk) {      /* 0 sum, 1 max, 2 min, 3 mean */
    NEED(5 - disk); It t = region(vm, a, disk); gm_real s = 0; int n = 0; Val *p; while ((p = next(&t))) { if (!isnumv(*p)) continue; gm_real v = v_num(vm, *p); if (k == 1 || k == 2) { if (!n || (k == 1 ? v > s : v < s)) s = v; } else s += v; n++; }
    RET(k == 3 && n ? s / n : s);
}
FN(g_sum) { return gstat(vm, c, a, 0, 0); } FN(g_max) { return gstat(vm, c, a, 1, 0); } FN(g_min) { return gstat(vm, c, a, 2, 0); } FN(g_mean) { return gstat(vm, c, a, 3, 0); }
FN(g_dsum) { return gstat(vm, c, a, 0, 1); } FN(g_dmax) { return gstat(vm, c, a, 1, 1); } FN(g_dmin) { return gstat(vm, c, a, 2, 1); } FN(g_dmean) { return gstat(vm, c, a, 3, 1); }
static Val gfind(Vm *vm, int c, Val *a, int k, int disk) { NEED(6 - disk); It t = region(vm, a, disk); Val *p; while ((p = next(&t))) if (same(vm, *p, a[5-disk])) { if (!k) return v_bool(1); RET(k == 1 ? t.x : t.y); } if (!k) return v_bool(0); RET(-1); }
FN(g_vex) { return gfind(vm, c, a, 0, 0); } FN(g_vx) { return gfind(vm, c, a, 1, 0); } FN(g_vy) { return gfind(vm, c, a, 2, 0); } FN(g_dvex) { return gfind(vm, c, a, 0, 1); } FN(g_dvx) { return gfind(vm, c, a, 1, 1); } FN(g_dvy) { return gfind(vm, c, a, 2, 1); }
static Val gblit(Vm *vm, int c, Val *a, int op) {               /* dst, src, x1, y1, x2, y2, xpos, ypos */
    NEED(8); Ds *d = ds(vm, GRID, a[0]), *s = ds(vm, GRID, a[1]); Val r[5] = { a[1], a[2], a[3], a[4], a[5] }; int64_t ox = v_int(vm, a[6]), oy = v_int(vm, a[7]), x1 = v_int(vm, a[2]), y1 = v_int(vm, a[3]), x2 = v_int(vm, a[4]), y2 = v_int(vm, a[5]);
    if (x2 < x1) x1 = x2;
    if (y2 < y1) y1 = y2;
    It t = region(vm, r, 0); Val *tmp = 0, *p; if (d == s && s->n) { tmp = mem(vm, 0, s->n * sizeof(Val)); memcpy(tmp, s->v, s->n * sizeof(Val)); }
    while ((p = next(&t))) { Val *q = cell(d, ox + t.x - x1, oy + t.y - y1); if (q) apply(vm, q, tmp ? tmp[p - s->v] : *p, op); }
    free(tmp); return V_U;
}
FN(g_blit) { return gblit(vm, c, a, 0); } FN(g_blita) { return gblit(vm, c, a, 1); } FN(g_blitm) { return gblit(vm, c, a, 2); }
FN(g_sort) {
    NEED(3); Ds *d = ds(vm, GRID, a[0]); int64_t x = v_int(vm, a[1]); if (x < 0 || x >= d->w || d->h < 2) return V_U;
    Key *k = sorted(vm, d->v + x, d->h, d->w, 0, !v_true(a[2])); Val *v = mem(vm, 0, d->n * sizeof(Val)); for (int y = 0; y < d->h; y++) memcpy(v + (size_t)y * d->w, d->v + (size_t)k[y].i * d->w, d->w * sizeof(Val)); free(d->v); d->v = v; free(k); return V_U;
}
FN(g_shuffle) { NEED(1); Ds *d = ds(vm, GRID, a[0]); shuffle(vm, d->v, d->n); return V_U; }

/* ---------- ds_*_write and ds_*_read: hexadecimal text ---------- */
static void hx(Vm *vm, Sb *b, const void *p, size_t n) { const uint8_t *q = p; for (size_t i = 0; i < n; i++) { sb_c(vm, b, "0123456789ABCDEF"[q[i] >> 4]); sb_c(vm, b, "0123456789ABCDEF"[q[i] & 15]); } }
static void hx32(Vm *vm, Sb *b, int32_t v) { hx(vm, b, &v, 4); }
static void hxv(Vm *vm, Sb *b, Val v, int depth) {
    if (depth > 100) vm_err(vm, "a value is nested too deep to be written");
    if (v.t == V_STR) { hx32(vm, b, 1); hx32(vm, b, v.u.s->len); hx(vm, b, v.u.s->s, v.u.s->len); }
    else if (v.t == V_ARR) { hx32(vm, b, 2); hx32(vm, b, v.u.a->n); for (int i = 0; i < v.u.a->n; i++) hxv(vm, b, v.u.a->v[i], depth + 1); }
    else if (v.t == V_I64) { hx32(vm, b, 10); hx(vm, b, &v.u.l, 8); } else if (v.t == V_UNDEF) hx32(vm, b, 5);
    else { double d = isnumv(v) ? (double)v_num(vm, v) : 0; hx32(vm, b, v.t == V_BOOL ? 13 : 0); hx(vm, b, &d, 8); }
}
typedef struct { const char *p, *e; int bad; } Hx;
static int nib(int ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1; }
static void rx(Hx *h, void *o, size_t n) { uint8_t *q = o; memset(o, 0, n); for (size_t i = 0; i < n; i++) { if (h->e - h->p < 2 || nib(h->p[0]) < 0 || nib(h->p[1]) < 0) { h->bad = 1; return; } q[i] = nib(h->p[0]) << 4 | nib(h->p[1]); h->p += 2; } }
static int32_t rx32(Hx *h) { int32_t v; rx(h, &v, 4); return v; }
static Val rxv(Vm *vm, Hx *h, int depth) {
    int k = rx32(h); double d; if (h->bad || depth > 100) { h->bad = 1; return V_U; }
    if (k == 0 || k == 13) { rx(h, &d, 8); return k ? v_bool(d > 0.5) : v_real((gm_real)d); }
    if (k == 10) { int64_t l; rx(h, &l, 8); return v_i64(l); }
    if (k == 5) return V_U;
    int32_t n = rx32(h); if (h->bad || n < 0 || n > (h->e - h->p) / 2) { h->bad = 1; return V_U; }
    if (k == 1) { Str *s = str_new(vm, 0, n); rx(h, s->s, n); return v_str(s); }
    if (k == 2) { Arr *r = arr_new(vm, n); r->owned = 1; for (int i = 0; i < n && !h->bad; i++) { Val v = rxv(vm, h, depth + 1); r->v[i] = v; } return v_arr(r); }
    h->bad = 1; return V_U;
}
static const int HEAD[] = { 0, 403, 303, 103, 203, 603, 503 };
static Val dwrite(Vm *vm, int c, Val *a, int k) {
    NEED(1); Ds *d = ds(vm, k, a[0]); Sb b = {0}; hx32(vm, &b, HEAD[k]); if (k == GRID) { hx32(vm, &b, d->w); hx32(vm, &b, d->h); } else hx32(vm, &b, d->n);
    if (k == MAP) { for (int i = 0; i < d->used; i++) if (d->e[i].k.t != GONE) { hxv(vm, &b, d->e[i].k, 0); hxv(vm, &b, d->e[i].v, 0); } }
    else for (int i = 0; i < d->n; i++) { if (k == PRIO) hxv(vm, &b, v_real(d->pr[d->head+i]), 0); hxv(vm, &b, d->v[d->head+i], 0); }
    return sb_done(vm, &b);
}
static Val dread(Vm *vm, int c, Val *a, int k) {                /* text that does not fit leaves the structure as it was */
    NEED(2); Ds *d = ds(vm, k, a[0]); Str *s = v_string(vm, a[1]).u.s; Hx h = { s->s, s->s + s->len, 0 }; int v = rx32(&h), n = rx32(&h), w = 0, m;
    if (k == GRID) { w = n; m = rx32(&h); if (w < 0 || m < 0 || (int64_t)w * m > 16000000) return V_U; n = w * m; } else m = 0;
    if (h.bad || v < HEAD[k] - 2 || v > HEAD[k] || n < 0 || (uint32_t)n > s->len / 8) return V_U;
    Val *t = mem(vm, 0, (2 * (size_t)n + 1) * sizeof(Val)); int two = k == MAP || k == PRIO; for (int i = 0; i < n << two && !h.bad; i++) t[i] = rxv(vm, &h, 0);
    if (!h.bad) { ds_wipe(vm, d); if (k == GRID) { d->w = d->h = 0; gsize(vm, d, w, m); memcpy(d->v, t, n * sizeof(Val)); } else for (int i = 0; i < n; i++) if (k == MAP) mput(vm, d, t[2*i], t[2*i+1]); else if (k == PRIO) padd(vm, d, t[2*i+1], isnumv(t[2*i]) ? v_num(vm, t[2*i]) : 0); else append(vm, d, t[i]); }
    free(t); return V_U;
}
#define RW(P, K) FN(P##write) { return dwrite(vm, c, a, K); } FN(P##read) { return dread(vm, c, a, K); }
RW(l_, LIST) RW(m_, MAP) RW(s_, STACK) RW(q_, QUEUE) RW(g_, GRID) RW(p_, PRIO)

/* ---------- variable names at run time ---------- */
/* vm->ni moves when it grows. The old block is left alone: running code may still hold it, and needs only the names in the file. */
int name_id(Vm *vm, const char *s) {
    Gm *g = vm->g; int k = gm_intern(g, s); if (k < vm->nni) return k;
    size_t n = strlen(s) + 1; g->names[k] = memcpy(mem(vm, 0, n), s, n);        /* s is only borrowed */
    Dat *d = D(vm); if (k >= d->nicap) { d->nicap = k * 2 + 16; NameInfo *p = mem(vm, 0, d->nicap * sizeof(NameInfo)); memcpy(p, vm->ni, vm->nni * sizeof(NameInfo)); vm->ni = p; }
    static const char *const iv[] = {
#define X(n) #n,
        IBV(X)
#undef X
    }, *const gvn[] = {
#define X(n) #n,
        GBV(X)
#undef X
    };
    NameInfo x = { -1, -1, -1 }; for (int i = 0; i < vm->nbv; i++) if (!strcmp(s, iv[i])) x.ibv = i;
    for (int i = 0; i < G_COUNT; i++) if (!strcmp(s, gvn[i])) x.gbv = i;
    vm->ni[k] = x; vm->nni = k + 1; return k;
}
static int nameof(Vm *vm, Val v) { return name_id(vm, v_string(vm, v).u.s->s); }
static Obj *who(Vm *vm, Val v) { if (v.t == V_OBJ) return v.u.o; if (!isnumv(v)) return 0; int64_t n = v_int(vm, v); return n == -1 ? vm->cur_self : n == -2 ? vm->cur_other : n == -5 ? vm->global : inst_find(vm, n); }
static Val *vget(Vm *vm, Obj *o, int k) {   /* 0 = not set */
    NameInfo ni = vm->ni[k]; if (ni.gbv >= 0 && o == vm->global) return &vm->gv[ni.gbv];
    if (ni.ibv >= 0 && o->is_inst) {
        if (ni.ibv == I_alarm) ALARMED(o);
        int i = ni.ibv; double b[4]; if (i >= I_phy_active) o->bv[i] = phys_get(vm, o, i); else if (i >= I_bbox_left && i <= I_bbox_bottom) { inst_bbox(vm, o, b); o->bv[i] = v_real((gm_real)b[i == I_bbox_left ? 0 : i == I_bbox_top ? 1 : i == I_bbox_right ? 2 : 3]); }
        else if ((i >= I_sprite_width && i <= I_sprite_yoffset) || i == I_image_number) { int s = (int)R(o, I_sprite_index); Sprite *p = s >= 0 && s < vm->g->nspr ? &vm->g->spr[s] : 0; o->bv[i] = v_real(!p ? 0 : i == I_image_number ? p->nframes : i == I_sprite_width ? p->w * R(o, I_image_xscale) : i == I_sprite_height ? p->h * R(o, I_image_yscale) : i == I_sprite_xoffset ? p->ox * R(o, I_image_xscale) : p->oy * R(o, I_image_yscale)); }
        return &o->bv[i];
    }
    for (; o; o = o->ctor ? o->ctor->base->statics : 0) { Val *p = map_get(&o->m, k); if (p) return p; } return 0;
}
static void vset(Vm *vm, Obj *o, int k, Val v);
void vm_setvar(Vm *vm, Obj *o, int k, Val v) { vset(vm, o, k, v); }
static void vset(Vm *vm, Obj *o, int k, Val v) {
    NameInfo ni = vm->ni[k]; v = keep(vm, v);
    if (ni.gbv >= 0 && o == vm->global) { vm->gv[ni.gbv] = v; vm_stored(vm, 0, -1, ni.gbv); } else if (ni.ibv >= 0 && o->is_inst) { if (ni.ibv == I_alarm) ALARMED(o); o->bv[ni.ibv] = v; WROTE(o, ni.ibv); vm_stored(vm, o, ni.ibv, -1); } else *map_put(&o->m, k) = v;
}
static void vdel(Vm *vm, Obj *o, int k) {   /* the map has no delete: build it again without k */
    if (!map_get(&o->m, k)) return;
    VarMap m = {0}; for (int i = 0; i < o->m.cap; i++) if (o->m.k[i] >= 0 && o->m.k[i] != k) *map_put(&m, o->m.k[i]) = o->m.v[i]; free(o->m.k); free(o->m.v); o->m = m;
}
static Val names(Vm *vm, Obj *o) { Arr *r = arr_new(vm, o ? o->m.n : 0); int n = 0; if (o) for (int i = 0; i < o->m.cap && n < r->n; i++) if (o->m.k[i] >= 0) r->v[n++] = cstr(vm, vm->g->names[o->m.k[i]]); return v_arr(r); }
static Obj *need_obj(Vm *vm, Val v) { Obj *o = who(vm, v); if (!o) vm_err(vm, "no struct or instance to hold this variable (%s)", vm_typename(v)); return o; }
FN(v_get) { NEED(2); Obj *o = who(vm, a[0]); Val *p = o ? vget(vm, o, nameof(vm, a[1])) : 0; return p ? out(*p) : V_U; }
FN(v_set) { NEED(3); vset(vm, need_obj(vm, a[0]), nameof(vm, a[1]), a[2]); return V_U; }
FN(v_has) { NEED(2); Obj *o = who(vm, a[0]); return v_bool(o && vget(vm, o, nameof(vm, a[1]))); }
FN(v_del) { NEED(2); vdel(vm, need_obj(vm, a[0]), nameof(vm, a[1])); return V_U; }
FN(v_count) { NEED(1); Obj *o = who(vm, a[0]); RET(o ? o->m.n : -1); }
FN(v_names) { NEED(1); return names(vm, who(vm, a[0])); }
FN(v_gset) { NEED(2); vset(vm, vm->global, nameof(vm, a[0]), a[1]); return V_U; }
FN(v_hash) { NEED(1); return v_i32(nameof(vm, a[0])); }
static int hashid(Vm *vm, Val v) { int64_t n = v_int(vm, v); if (n < 0 || n >= vm->nni) vm_err(vm, "bad variable hash"); return (int)n; }
FN(v_hget) { NEED(2); Val *p = vget(vm, need_obj(vm, a[0]), hashid(vm, a[1])); return p ? out(*p) : V_U; }
FN(v_hset) { NEED(3); vset(vm, need_obj(vm, a[0]), hashid(vm, a[1]), a[2]); return V_U; }
FN(v_hhas) { NEED(2); return v_bool(vget(vm, need_obj(vm, a[0]), hashid(vm, a[1])) != 0); }
FN(v_each) { NEED(2); Obj *o = need_obj(vm, a[0]); Method *m = F(vm, a[1]); Arr *n = names(vm, o).u.a; for (int i = 0; i < n->n; i++) { Val *p = vget(vm, o, nameof(vm, n->v[i])); Val x[2] = { n->v[i], p ? *p : V_U }; call(vm, m, 2, x); } return V_U; }
static Val clone(Vm *vm, Val v, int depth) {
    if (depth <= 0) return v;
    if (v.t == V_ARR) { Arr *r = acopy(vm, v.u.a); r->owned = 1; for (int i = 0; i < r->n; i++) { Val x = clone(vm, r->v[i], depth - 1); r->v[i] = x; } return v_arr(r); }
    if (v.t == V_OBJ && !v.u.o->is_inst) { Obj *s = v.u.o, *o = obj_new(vm); o->ctor = s->ctor; for (int i = 0; i < s->m.cap; i++) if (s->m.k[i] >= 0) *map_put(&o->m, s->m.k[i]) = clone(vm, s->m.v[i], depth - 1); return v_obj(o); }
    return v;
}
FN(v_clone) { NEED(1); return clone(vm, a[0], c > 1 ? I(1) : 128); }
FN(b_instanceof) {
    NEED(1); if (a[0].t != V_OBJ) return V_U; Obj *o = a[0].u.o; if (o->is_inst) return cstr(vm, "instance"); if (!o->ctor) return cstr(vm, "struct");
    int k = o->ctor->base->code; const char *s = k >= 0 && k < vm->g->ncode ? vm->g->code[k].name : "struct"; if (!strncmp(s, "gml_Script_", 11)) s += 11; return cstr(vm, s);
}
FN(b_isinstof) { NEED(2); if (a[0].t != V_OBJ || a[1].t != V_FUNC) return v_bool(0); for (Obj *o = a[0].u.o; o && o->ctor; o = o->ctor->base->statics) if (o->ctor->base == a[1].u.f->base) return v_bool(1); return v_bool(0); }
FN(b_static) { NEED(1); Obj *s = a[0].t == V_FUNC ? a[0].u.f->base->statics : a[0].t == V_OBJ && a[0].u.o->ctor ? a[0].u.o->ctor->base->statics : 0; return s ? v_obj(s) : V_U; }
FN(b_mself) { NEED(1); Method *m = F(vm, a[0]); return m->self ? v_obj(m->self) : V_U; }
FN(b_mindex) { NEED(1); return (Val){ V_FUNC, 16, { .f = F(vm, a[0])->base } }; }
#define TY(n, e) FN(n) { UNUSED; NEED(1); return v_bool(e); }
TY(b_isi32, a[0].t == V_I32) TY(b_isi64, a[0].t == V_I64) TY(b_isnumeric, isnumv(a[0])) TY(b_iscall, a[0].t == V_FUNC) TY(b_isnan, isnumv(a[0]) ? isnan(N(0)) : 1) TY(b_isinf, isnumv(a[0]) && isinf(N(0))) TY(b_false, 0) TY(b_isptr, 0)

/* ---------- JSON ---------- */
static void jstr(Vm *vm, Sb *b, const char *s, size_t n) {
    sb_room(vm, b, n * 2 + 2); char *d = b->d + b->n; *d++ = '"'; size_t i = 0;
    for (; i < n; i++) { uint8_t k = (uint8_t)s[i]; if (k < 32) break; if (k == '"' || k == '\\') *d++ = '\\'; *d++ = (char)k; }        /* almost always all of it */
    b->n = (size_t)(d - b->d); size_t from = i;
    for (; i < n; i++) {
        uint8_t k = s[i]; if (k >= 32 && k != '"' && k != '\\') continue;
        sb_add(vm, b, s + from, i - from); from = i + 1; const char *q = k == '"' ? "\\\"" : k == '\\' ? "\\\\" : k == '\n' ? "\\n" : k == '\r' ? "\\r" : k == '\t' ? "\\t" : k == '\b' ? "\\b" : k == '\f' ? "\\f" : 0;
        if (q) sb_s(vm, b, q); else { char t[8]; snprintf(t, sizeof t, "\\u%04x", k); sb_s(vm, b, t); }
    }
    sb_add(vm, b, s + from, n - from); sb_c(vm, b, '"');
}
static char *whole_(char *e, int v) { unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v; do { unsigned q = u / 10; *--e = (char)('0' + (u - q * 10)); u = q; } while (u); if (v < 0) *--e = '-'; return e; }       /* the digits end before e */
static void jnum(Vm *vm, Sb *b, Val v) {
    if (v.t == V_I32 || (v.t == V_REAL && v.u.r > -1e9f && v.u.r < 1e9f && v.u.r == (gm_real)(int32_t)v.u.r)) { char w[16], *e = w + 14, *p = whole_(e, v.t == V_I32 ? v.u.i : (int)v.u.r); if (v.t == V_REAL) { *e++ = '.'; *e++ = '0'; } sb_add(vm, b, p, (size_t)(e - p)); return; }
    char t[48]; if (v.t == V_BOOL) { sb_s(vm, b, v.u.i ? "true" : "false"); return; }
    if (v.t == V_I64) snprintf(t, sizeof t, "%lld", (long long)v.u.l);
    else { gm_real r = v.u.r; if (isnan(r) || isinf(r)) { sb_s(vm, b, "null"); return; }
        { int lo = sizeof(gm_real) == 4 ? 7 : 15; snprintf(t, sizeof t, "%.*g", lo, (double)r); if (STRTOR(t, 0) != r) snprintf(t, sizeof t, "%.*g", lo + 2, (double)r); if (!strpbrk(t, ".e")) strcat(t, ".0"); } }
    sb_s(vm, b, t);
}
typedef struct { Vm *vm; Sb b; int pretty; Method *filter; } Jw;
static void nl(Jw *w, int depth) { if (w->pretty) { sb_c(w->vm, &w->b, '\n'); while (depth--) sb_s(w->vm, &w->b, "  "); } }
static void jval(Jw *w, Val v, int depth) { /* structs and arrays */
    Vm *vm = w->vm; if (depth > 200) vm_err(vm, "json_stringify: nested too deep, or a struct contains itself");
    if (v.t == V_ARR) { sb_c(vm, &w->b, '['); for (int i = 0; i < v.u.a->n; i++) { if (i) sb_c(vm, &w->b, ','); nl(w, depth + 1); Val x = v.u.a->v[i]; if (w->filter) { Val q[2] = { v_real(i), x }; x = call(vm, w->filter, 2, q); } jval(w, x, depth + 1); } if (v.u.a->n) nl(w, depth); sb_c(vm, &w->b, ']'); }
    else if (v.t == V_OBJ) {
        Obj *o = v.u.o; int n = 0; sb_c(vm, &w->b, '{');
        for (int i = 0; i < o->m.cap; i++) if (o->m.k[i] >= 0) {
            const char *s = vm->g->names[o->m.k[i]]; Val x = o->m.v[i]; if (w->filter) { Val q[2] = { cstr(vm, s), x }; x = call(vm, w->filter, 2, q); } if (x.t == V_FUNC) continue;
            if (n++) sb_c(vm, &w->b, ',');
            nl(w, depth + 1); jstr(vm, &w->b, s, strlen(s)); sb_s(vm, &w->b, w->pretty ? ": " : ":"); jval(w, x, depth + 1);
        }
        if (n) nl(w, depth);
        sb_c(vm, &w->b, '}');
    }
    else if (v.t == V_STR) jstr(vm, &w->b, v.u.s->s, v.u.s->len); else if (isnumv(v)) jnum(vm, &w->b, v); else sb_s(vm, &w->b, "null");
}
FN(j_stringify) { NEED(1); Jw w = { vm, {0}, T(1), c > 2 && a[2].t == V_FUNC ? a[2].u.f : 0 }; jval(&w, a[0], 0); return sb_done(vm, &w.b); }
static void jds(Vm *vm, Sb *b, Val v, int depth) {              /* lists and maps */
    Ds *d = v.sz == SUB_LIST ? ds_at(vm, LIST, v_int(vm, v)) : v.sz == SUB_MAP ? ds_at(vm, MAP, v_int(vm, v)) : 0; if (depth > 200) vm_err(vm, "json_encode: nested too deep, or a map contains itself");
    if (d && v.sz == SUB_LIST) { sb_add(vm, b, "[ ", 2); for (int i = 0; i < d->n; i++) { if (i) sb_add(vm, b, ", ", 2); jds(vm, b, d->v[i], depth + 1); } sb_add(vm, b, " ]", 2); }
    else if (d) { sb_add(vm, b, "{ ", 2); int n = 0; for (int i = 0; i < d->used; i++) if (d->e[i].k.t != GONE) { if (n++) sb_add(vm, b, ", ", 2); Str *s = v_string(vm, d->e[i].k).u.s; jstr(vm, b, s->s, s->len); sb_add(vm, b, ": ", 2); jds(vm, b, d->e[i].v, depth + 1); } sb_add(vm, b, " }", 2); }
    else if (v.t == V_STR) jstr(vm, b, v.u.s->s, v.u.s->len); else if (isnumv(v)) jnum(vm, b, v);
    else { Jw w = { vm, *b, 0, 0 }; jval(&w, v, depth); *b = w.b; }
}
FN(j_encode) { NEED(1); ds(vm, MAP, a[0]); Val v = v_real(N(0)); v.sz = SUB_MAP; Sb b = {0}; jds(vm, &b, v, 0); return sb_done(vm, &b); }

typedef struct { Vm *vm; const char *p; int ds, depth; Sb t; Str **seen; int hint; } Jr;     /* seen: short texts made while reading, to be shared (texts never change). Also with later sources, until the next collection */
static void ws(Jr *r) { while (*r->p == ' ' || *r->p == '\n' || *r->p == '\r' || *r->p == '\t') r->p++; }
static int utf8(char *o, uint32_t k) {
    if (k < 0x80) { o[0] = k; return 1; } if (k < 0x800) { o[0] = 0xC0 | k >> 6; o[1] = 0x80 | (k & 63); return 2; }
    if (k < 0x10000) { o[0] = 0xE0 | k >> 12; o[1] = 0x80 | (k >> 6 & 63); o[2] = 0x80 | (k & 63); return 3; } o[0] = 0xF0 | (k >> 18 & 7); o[1] = 0x80 | (k >> 12 & 63); o[2] = 0x80 | (k >> 6 & 63); o[3] = 0x80 | (k & 63); return 4;
}
static int hex4(const char *p) { int v = 0; for (int i = 0; i < 4; i++) { int k = nib(p[i]); if (k < 0) return -1; v = v << 4 | k; } return v; }
static int rdstr(Jr *r) {                   /* text into r->t, ended by 0 */
    Vm *vm = r->vm; if (*r->p != '"') return 0;
    r->p++; r->t.n = 0;
    for (;;) {
        /* D14: texts inside texts are full of \\" and \\\\: as far as only those occur, everything is copied in one go */
        { const char *s = r->p; for (;;) {
            sb_room(vm, &r->t, 256); char *d = r->t.d + r->t.n, *e = d + 256; int k = 0;
            while (d < e) { k = (uint8_t)*s; if (k == '\\' && (s[1] == '"' || s[1] == '\\')) { *d++ = s[1]; s += 2; k = 0; continue; } if (k < 32 || k == '"' || k == '\\') break; *d++ = (char)k; s++; k = 0; }
            r->t.n = (size_t)(d - r->t.d); if (d < e) break; }
          r->p = s; }
        const char *s = r->p; while ((uint8_t)*r->p >= 32 && *r->p != '"' && *r->p != '\\') r->p++; if (*r->p && *r->p != '"' && *r->p != '\\') { r->p++; sb_add(vm, &r->t, s, r->p - s); continue; }    /* raw control characters are accepted */
        sb_add(vm, &r->t, s, r->p - s); if (!*r->p) return 0;
        if (*r->p++ == '"') { sb_room(vm, &r->t, 0); r->t.d[r->t.n] = 0; return 1; }
        int k = *r->p++; switch (k) {
        case 'n': k = '\n'; break; case 't': k = '\t'; break; case 'r': k = '\r'; break; case 'b': k = '\b'; break; case 'f': k = '\f'; break; case '"': case '\\': case '/': break;
        case 'u': { int u = hex4(r->p); if (u < 0) return 0; r->p += 4; if (u >= 0xD800 && u < 0xDC00 && r->p[0] == '\\' && r->p[1] == 'u') { int l = hex4(r->p + 2); if (l >= 0xDC00 && l < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00); r->p += 6; } } if (!u) continue; char o[4]; sb_add(vm, &r->t, o, utf8(o, u)); continue; }
        default: return 0; }
        sb_c(vm, &r->t, k);
    }
}
static Str *rdplain(Jr *r) {                 /* D13: a text without escapes is taken straight from the source. 0 = not that simple, nothing was read */
    const char *s = r->p; if (*s != '"') return 0; const char *e = ++s; while ((uint8_t)*e >= 32 && *e != '"' && *e != '\\') e++; if (*e != '"') return 0;
    r->p = e + 1; size_t n = (size_t)(e - s); if (!r->seen || !n || n > 16) return str_new(r->vm, s, n);
    Str **q = &r->seen[(n * 7 + (uint8_t)s[0] * 5 + (uint8_t)s[n-1] * 3 + (uint8_t)s[n/2] * 11) & 511]; if (*q && (*q)->len == n) { const char *t = (*q)->s; size_t i = 0; while (i < n && t[i] == s[i]) i++; if (i == n) return *q; }
    return *q = str_new(r->vm, s, n);
}
static int rdval(Jr *r, Val *o) {
    Vm *vm = r->vm; ws(r); int k = *r->p; Str *plain;
    if (k == '"' && (plain = rdplain(r))) *o = v_str(plain);
    else if (k == '"') { if (!rdstr(r)) return 0; *o = v_str(str_new(vm, r->t.d, r->t.n)); }
    else if (k == '-' || (k >= '0' && k <= '9')) {
        const char *s = r->p; int neg = k == '-', v = 0, n = 0; s += neg; while (*s >= '0' && *s <= '9' && n < 9) { v = v * 10 + *s++ - '0'; n++; } if (!n) return 0;
        if ((*s >= '0' && *s <= '9') || *s == '.' || *s == 'e' || *s == 'E') {
#ifdef GM_REAL32
            const char *q; float f; if (num_plain(r->p, &q, &f)) { *o = v_real(f); r->p = q; return 1; }
#endif
            char *e; *o = v_real(STRTOR(r->p, &e)); r->p = e; } else { *o = v_real((gm_real)(neg ? -v : v)); r->p = s; }
    }
    else if (!strncmp(r->p, "true", 4)) { *o = v_bool(1); r->p += 4; } else if (!strncmp(r->p, "false", 5)) { *o = v_bool(0); r->p += 5; } else if (!strncmp(r->p, "null", 4)) { *o = V_U; r->p += 4; }
    else if (k == '[' || k == '{') {
        int end = k == '[' ? ']' : '}', id = 0; Arr *A = 0; Obj *O = 0; Ds *d = 0; if (++r->depth > 200) return 0; r->p++;
        if (r->ds) { id = ds_make(vm, k == '[' ? LIST : MAP); d = D(vm)->t[k == '[' ? LIST : MAP].p[id];
            if (k == '{' && r->hint > 8 && r->hint <= 64) { int nc = 16, xc = 32; while (nc < r->hint) { nc *= 2; xc *= 2; } d->e = mem(vm, 0, nc * sizeof *d->e); d->cap = nc; d->ix = mem(vm, 0, xc * sizeof *d->ix); d->ixcap = xc; memset(d->ix, -1, xc * sizeof *d->ix); }      /* D14: probably as many entries as the one before */
        } else if (k == '[') { A = arr_new(vm, 0); A->owned = 1; } else O = obj_new(vm);
        ws(r); int ok = 1; if (*r->p == end) r->p++; else for (;;) {
            Val key = V_U, v; int nm = 0; ok = 0; ws(r);
            if (k == '{') { if (vm_breath) vm_breath(); if (r->ds && (plain = rdplain(r))) key = v_str(plain); else if (!rdstr(r)) break; else if (r->ds) key = v_str(str_new(vm, r->t.d, r->t.n)); else nm = name_id(vm, r->t.d); ws(r); if (*r->p++ != ':') { r->p--; break; } }
            if (!rdval(r, &v)) break;
            if (A) { arr_grow(vm, A, A->n + 1); A->v[A->n-1] = v; } else if (O) *map_put(&O->m, nm) = v; else if (k == '[') append(vm, d, v); else mput(vm, d, key, v);
            ws(r); if (*r->p == ',') { r->p++; ok = 1; continue; } if (*r->p == end) { r->p++; ok = 1; } break;
        }
        r->depth--; if (!ok) { if (r->ds) ds_free(vm, k == '[' ? LIST : MAP, id); return 0; }
        if (r->ds) { if (k == '{') r->hint = d->n; *o = v_real(id); o->sz = k == '[' ? SUB_LIST : SUB_MAP; } else *o = A ? v_arr(A) : v_obj(O);
    } else return 0;
    return 1;
}
FN(j_parse) { NEED(1); Str *s = v_string(vm, a[0]).u.s; Jr r = { vm, s->s, 0, 0, {0}, 0 }; Val v; int ok = rdval(&r, &v); ws(&r); free(r.t.d); if (!ok || *r.p) vm_err(vm, "json_parse: the text is not valid near character %d", (int)(r.p - s->s)); return v; }
FN(j_decode) {
    NEED(1); Str *s = v_string(vm, a[0]).u.s; static Str *seen[512]; static unsigned at; if (at != vm_gcs) { at = vm_gcs; memset(seen, 0, sizeof seen); } Jr r = { vm, s->s, 1, 0, {0}, seen }; Val v; int ok = rdval(&r, &v); ws(&r); free(r.t.d); if (!ok) RET(-1);
    if (*r.p) { if (v.sz < 4) ds_free(vm, v.sz == SUB_LIST ? LIST : MAP, v_int(vm, v)); RET(-1); }
    if (v.sz == SUB_MAP) return out(v);
    int m = ds_make(vm, MAP); mput(vm, D(vm)->t[MAP].p[m], cstr(vm, "default"), v); RET(m);
}

/* ---------- strings (positions start at 1 and count characters, not bytes) ---------- */
static Str *S(Vm *vm, Val v) { return v_string(vm, v).u.s; }
static uint32_t at8(Str *s, int64_t n) { uint32_t p = 0; while (n > 0 && p < s->len) { p++; while (p < s->len && (s->s[p] & 0xC0) == 0x80) p++; n--; } return p; }  /* byte offset of character n */
static int len8(const char *s, size_t n) { int k = 0; for (size_t i = 0; i < n; i++) k += (s[i] & 0xC0) != 0x80; return k; }
static uint32_t code8(const char *s, uint32_t n, uint32_t *used) {
    uint8_t k = s[0]; uint32_t w = k < 0xC0 ? 1 : k < 0xE0 ? 2 : k < 0xF0 ? 3 : 4, v = w == 1 ? k : k & (0x7F >> w); if (w > n) w = 1;
    for (uint32_t i = 1; i < w; i++) v = v << 6 | (s[i] & 63);
    if (used) *used = w;
    return v;
}
static int64_t find(Str *h, Str *n, uint32_t from) { if (!n->len || n->len > h->len) return -1; for (uint32_t i = from, e = h->len - n->len; i <= e; i++) if (h->s[i] == n->s[0] && !memcmp(h->s + i, n->s, n->len)) return i; return -1; }
static int64_t rfind(Str *h, Str *n, int64_t from) { if (!n->len || n->len > h->len) return -1; if (from > h->len - n->len) from = h->len - n->len; for (; from >= 0; from--) if (!memcmp(h->s + from, n->s, n->len)) return from; return -1; }
static Val pos8(Str *h, int64_t p) { RET(p < 0 ? 0 : len8(h->s, p) + 1); }
static Val repl(Vm *vm, int c, Val *a, int all) {
    NEED(3); Str *h = S(vm, a[0]), *n = S(vm, a[1]), *r = S(vm, a[2]); int64_t p = find(h, n, 0); if (p < 0) return v_str(h);
    Sb b = {0}; uint32_t q = 0; while (p >= 0) { sb_add(vm, &b, h->s + q, p - q); sb_add(vm, &b, r->s, r->len); q = (uint32_t)p + n->len; if (!all) break; p = find(h, n, q); } sb_add(vm, &b, h->s + q, h->len - q); return sb_done(vm, &b);
}
FN(t_repl) { return repl(vm, c, a, 0); } FN(t_replall) { return repl(vm, c, a, 1); }
FN(t_count) { NEED(2); Str *n = S(vm, a[0]), *h = S(vm, a[1]); int k = 0; for (int64_t p = find(h, n, 0); p >= 0; p = find(h, n, (uint32_t)p + n->len)) k++; RET(k); }
FN(t_insert) { NEED(3); Str *n = S(vm, a[0]), *h = S(vm, a[1]); uint32_t p = at8(h, v_int(vm, a[2]) - 1); Str *r = str_new(vm, 0, (size_t)h->len + n->len); memcpy(r->s, h->s, p); memcpy(r->s + p, n->s, n->len); memcpy(r->s + p + n->len, h->s + p, h->len - p); return v_str(r); }
FN(t_repeat) { NEED(2); Str *s = S(vm, a[0]); int64_t n = v_int(vm, a[1]); if (n < 0 || !s->len) n = 0; if (n > 0 && n > 100000000 / s->len) vm_err(vm, "string_repeat: the result is too long"); Str *r = str_new(vm, 0, (size_t)n * s->len); for (int64_t i = 0; i < n; i++) memcpy(r->s + i * s->len, s->s, s->len); return v_str(r); }
static Val filt(Vm *vm, int c, Val *a, int dig, int let) { NEED(1); Str *s = S(vm, a[0]); Sb b = {0}; for (uint32_t i = 0; i < s->len; i++) { int k = s->s[i]; if ((dig && k >= '0' && k <= '9') || (let && ((k >= 'a' && k <= 'z') || (k >= 'A' && k <= 'Z')))) sb_c(vm, &b, k); } return sb_done(vm, &b); }
FN(t_digits) { return filt(vm, c, a, 1, 0); } FN(t_letters) { return filt(vm, c, a, 0, 1); } FN(t_both) { return filt(vm, c, a, 1, 1); }
FN(t_format) { NEED(3); int t = I(1), d = I(2); t = t < 0 ? 0 : t > 100 ? 100 : t; d = d < 0 ? 0 : d > 30 ? 30 : d; char b[512]; int n = snprintf(b, sizeof b, "%*.*f", t + (d ? d + 1 : 0), d, (double)N(0)); return v_str(str_new(vm, b, n)); }
FN(t_last) { NEED(2); Str *h = S(vm, a[1]); return pos8(h, rfind(h, S(vm, a[0]), h->len)); }
FN(t_posx) { NEED(3); Str *h = S(vm, a[1]); int64_t i = v_int(vm, a[2]); return pos8(h, find(h, S(vm, a[0]), at8(h, i))); }        /* starts after character i */
FN(t_lastx) { NEED(3); Str *h = S(vm, a[1]); int64_t i = v_int(vm, a[2]); if (i < 1) RET(0); return pos8(h, rfind(h, S(vm, a[0]), at8(h, i - 1))); }
static Val trim(Vm *vm, int c, Val *a, int ends) {
    NEED(1); Str *s = S(vm, a[0]); const char *p = s->s, *e = p + s->len; Arr *l = c > 1 && a[1].t == V_ARR ? a[1].u.a : 0;
    if (!l) { if (ends & 1) while (p < e && strchr(" \t\n\r\v\f", *p)) p++; if (ends & 2) while (e > p && strchr(" \t\n\r\v\f", e[-1])) e--; }
    else for (int again = 1; again;) { again = 0; for (int i = 0; i < l->n; i++) { Str *t = S(vm, l->v[i]); if (!t->len) continue; if (ends & 1 && (uint32_t)(e - p) >= t->len && !memcmp(p, t->s, t->len)) { p += t->len; again = 1; } if (ends & 2 && (uint32_t)(e - p) >= t->len && !memcmp(e - t->len, t->s, t->len)) { e -= t->len; again = 1; } } }
    return v_str(str_new(vm, p, e - p));
}
FN(t_trim) { return trim(vm, c, a, 3); } FN(t_trims) { return trim(vm, c, a, 1); } FN(t_trime) { return trim(vm, c, a, 2); }
static Val split(Vm *vm, int c, Val *a, Val *dl, int nd) {      /* text, delimiter(s), [remove empty, [most splits]] */
    Str *s = S(vm, a[0]); int drop = T(2), max = c > 3 ? I(3) : INT32_MAX; Arr *r = arr_new(vm, 0); uint32_t q = 0; int cuts = 0;
    for (;;) {
        int64_t p = -1; uint32_t w = 0; if (cuts < max) for (int i = 0; i < nd; i++) { Str *n = S(vm, dl[i]); int64_t k = find(s, n, q); if (k >= 0 && (p < 0 || k < p)) { p = k; w = n->len; } }
        uint32_t e = p < 0 ? s->len : (uint32_t)p; if (!drop || e > q) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_str(str_new(vm, s->s + q, e - q)); cuts++; } if (p < 0) break; q = e + w;
    }
    return v_arr(r);
}
static Arr *A(Vm *vm, Val v) { if (v.t != V_ARR) vm_err(vm, "an array is needed, but the value is %s", vm_typename(v)); return v.u.a; }
FN(t_split) { NEED(2); return split(vm, c, a, a + 1, 1); }
FN(t_splitx) { NEED(2); Arr *d = A(vm, a[1]); return split(vm, c, a, d->v, d->n); }
static Val join(Vm *vm, Str *d, Val *v, int n, int step) { Sb b = {0}; for (int i = 0; i < n; i++) { if (i && d) sb_add(vm, &b, d->s, d->len); Str *s = S(vm, v[i*step]); sb_add(vm, &b, s->s, s->len); } return sb_done(vm, &b); }
FN(t_join) { NEED(1); return join(vm, S(vm, a[0]), a + 1, c - 1, 1); } FN(t_concat) { return join(vm, 0, a, c, 1); }
static int span(Vm *vm, int n, int c, Val *a, int k, int *step) {       /* optional offset and count at a[k], a[k+1]; negative: from the end, backwards. Returns the first index, *step = +-count */
    int64_t o = c > k ? v_int(vm, a[k]) : 0, m = c > k + 1 ? v_int(vm, a[k+1]) : INT32_MAX; if (o < 0) o += n; if (o < 0) o = 0;
    if (m >= 0) { if (o >= n) m = 0; else if (m > n - o) m = n - o; } else { if (o >= n) o = n - 1; if (-m > o + 1) m = -(o + 1); } *step = (int)m; return (int)o;
}
FN(t_joinx) { NEED(2); Arr *r = A(vm, a[1]); int m, o = span(vm, r->n, c, a, 2, &m), s = m < 0 ? -1 : 1; return join(vm, S(vm, a[0]), r->v + o, m * s, s); }
FN(t_concatx) { NEED(1); Arr *r = A(vm, a[0]); int m, o = span(vm, r->n, c, a, 1, &m), s = m < 0 ? -1 : 1; return join(vm, 0, r->v + o, m * s, s); }
static Val templ(Vm *vm, Str *f, Val *v, int n) {               /* "{0} and {1}" */
    Sb b = {0}; for (uint32_t i = 0; i < f->len; i++) { uint32_t j = i + 1; int k = 0; if (f->s[i] == '{') { while (j < f->len && f->s[j] >= '0' && f->s[j] <= '9' && k < 1000) k = k * 10 + f->s[j++] - '0'; if (j > i + 1 && j < f->len && f->s[j] == '}' && k < n) { Str *s = S(vm, v[k]); sb_add(vm, &b, s->s, s->len); i = j; continue; } } sb_c(vm, &b, f->s[i]); } return sb_done(vm, &b);
}
FN(t_string) { NEED(1); if (a[0].t != V_STR || c < 2) return v_string(vm, a[0]); return templ(vm, a[0].u.s, a + 1, c - 1); }
FN(t_ext) { NEED(2); Arr *r = A(vm, a[1]); return templ(vm, S(vm, a[0]), r->v, r->n); }
FN(t_starts) { NEED(2); Str *s = S(vm, a[0]), *p = S(vm, a[1]); return v_bool(p->len <= s->len && !memcmp(s->s, p->s, p->len)); }
FN(t_ends) { NEED(2); Str *s = S(vm, a[0]), *p = S(vm, a[1]); return v_bool(p->len <= s->len && !memcmp(s->s + s->len - p->len, p->s, p->len)); }
FN(t_byteat) { NEED(2); Str *s = S(vm, a[0]); int64_t i = v_int(vm, a[1]) - 1; if (i < 0) i = 0; RET(i < s->len ? (uint8_t)s->s[i] : 0); }
FN(t_bytelen) { NEED(1); RET(S(vm, a[0])->len); }
FN(t_setbyte) { NEED(3); Str *s = S(vm, a[0]); int64_t i = v_int(vm, a[1]) - 1; if (i < 0 || i >= s->len) return v_str(s); Str *r = str_new(vm, s->s, s->len); r->s[i] = (char)I(2); return v_str(r); }
FN(t_ordat) { NEED(2); Str *s = S(vm, a[0]); int64_t i = v_int(vm, a[1]); uint32_t p = at8(s, i - 1); if (p >= s->len) RET(-1); RET(code8(s->s + p, s->len - p, 0)); }
FN(t_ord) { NEED(1); Str *s = S(vm, a[0]); RET(s->len ? code8(s->s, s->len, 0) : 0); }
FN(t_chr) { NEED(1); int64_t k = v_int(vm, a[0]); char o[4]; if (k <= 0 || k > 0x10FFFF) return v_str(str_new(vm, "", 0)); return v_str(str_new(vm, o, utf8(o, (uint32_t)k))); }
FN(t_hash) { NEED(1); Str *s = S(vm, a[0]); Sb b = {0}; for (uint32_t i = 0; i < s->len; i++) { if (s->s[i] == '\\' && i + 1 < s->len && s->s[i+1] == '#') { sb_c(vm, &b, '#'); i++; } else sb_c(vm, &b, s->s[i] == '#' ? '\n' : s->s[i]); } return sb_done(vm, &b); }
FN(t_each) { NEED(2); Str *s = S(vm, a[0]); Method *m = F(vm, a[1]); int k = 0; for (uint32_t p = 0, w; p < s->len; p += w) { code8(s->s + p, s->len - p, &w); Val x[2] = { v_str(str_new(vm, s->s + p, w)), v_real(++k) }; call(vm, m, 2, x); } return V_U; }

/* ---------- arrays ---------- */
static void aput(Vm *vm, Arr *r, int i, Val v) { v = keep(vm, v); if (i >= r->n) arr_grow(vm, r, i + 1); r->v[i] = v; }
static int aindex(Vm *vm, Val v) { int64_t i = v_int(vm, v); if (i < 0 || i >= 16000000) vm_err(vm, "array index %lld is out of range", (long long)i); return (int)i; }
FN(a_get) { NEED(2); Arr *r = A(vm, a[0]); int i = aindex(vm, a[1]); if (i >= r->n) vm_err(vm, "array index %d out of range (length %d)", i, r->n); return out(r->v[i]); }
static Val aset(Vm *vm, int c, Val *a, int post) { NEED(3); Arr *r = A(vm, a[0]); int i = aindex(vm, a[1]); Val o = i < r->n ? r->v[i] : V_U; aput(vm, r, i, a[2]); return post ? out(o) : out(r->v[i]); }
FN(a_set) { aset(vm, c, a, 0); return V_U; } FN(a_pre) { return aset(vm, c, a, 0); } FN(a_post) { return aset(vm, c, a, 1); }
FN(a_len2) { NEED(2); if (a[0].t != V_ARR) RET(0); Arr *r = a[0].u.a; int64_t i = v_int(vm, a[1]); if (vm->g->v23) RET(i >= 0 && i < r->n && r->v[i].t == V_ARR ? r->v[i].u.a->n : 0); r = i == 0 ? r : i > 0 && i <= r->nrow ? r->row[i-1] : 0; RET(r ? r->n : 0); }
FN(a_copy) {
    NEED(5); Arr *d = A(vm, a[0]), *s = A(vm, a[2]); int di = aindex(vm, a[1]), m, o = span(vm, s->n, c, a, 3, &m), st = m < 0 ? -1 : 1; m *= st; if (!m) return V_U; if (m > 16000000 - di) vm_err(vm, "array too large");
    Val *t = mem(vm, 0, m * sizeof(Val)); for (int i = 0; i < m; i++) t[i] = keep(vm, s->v[o + i * st]); if (di + m > d->n) arr_grow(vm, d, di + m); memcpy(d->v + di, t, m * sizeof(Val)); free(t); return V_U;
}
static int aequal(Vm *vm, Arr *x, Arr *y, int depth) { if (x == y) return 1; if (x->n != y->n || depth > 100) return 0; for (int i = 0; i < x->n; i++) if (!(x->v[i].t == V_ARR && y->v[i].t == V_ARR ? aequal(vm, x->v[i].u.a, y->v[i].u.a, depth + 1) : same(vm, x->v[i], y->v[i]))) return 0; return 1; }
FN(a_equals) { NEED(2); return v_bool(a[0].t == V_ARR && a[1].t == V_ARR && aequal(vm, a[0].u.a, a[1].u.a, 0)); }
FN(a_insert) { NEED(3); Arr *r = A(vm, a[0]); int64_t i = v_int(vm, a[1]); int n = r->n, k = c - 2; if (i < 0) i += n; if (i < 0) i = 0; if (i > 16000000) vm_err(vm, "array too large"); int e = i > n ? (int)i : n; arr_grow(vm, r, e + k); if (i < n) memmove(r->v + i + k, r->v + i, (n - i) * sizeof(Val)); for (int j = 0; j < k; j++) r->v[i+j] = keep(vm, a[2+j]); return V_U; }
FN(a_delete) { NEED(3); Arr *r = A(vm, a[0]); int m, o = span(vm, r->n, c, a, 1, &m); if (m < 0) { o += m + 1; m = -m; } if (m) { memmove(r->v + o, r->v + o + m, (r->n - o - m) * sizeof(Val)); r->n -= m; } return V_U; }
FN(a_resize) { NEED(2); Arr *r = A(vm, a[0]); int n = I(1); if (n < 0) n = 0; if (n < r->n) r->n = n; else arr_grow(vm, r, n); return V_U; }
FN(a_sort) { NEED(1); Arr *r = A(vm, a[0]); int n = r->n; if (n < 2) return V_U; int f = c > 1 && a[1].t == V_FUNC; Key *k = sorted(vm, r->v, n, 1, f ? a[1].u.f : 0, c > 1 && !f && !v_true(a[1])); if (r->n < n) n = r->n; for (int i = 0; i < n; i++) r->v[i] = k[i].v; free(k); return V_U; }
static int aseek(Vm *vm, int c, Val *a) { NEED(2); Arr *r = A(vm, a[0]); int m, o = span(vm, r->n, c, a, 2, &m), s = m < 0 ? -1 : 1; for (int i = 0; i != m; i += s) if (same(vm, r->v[o+i], a[1])) return o + i; return -1; }
FN(a_has) { return v_bool(aseek(vm, c, a) >= 0); } FN(a_index) { RET(aseek(vm, c, a)); }
FN(a_first) { NEED(1); Arr *r = A(vm, a[0]); return r->n ? out(r->v[0]) : V_U; } FN(a_last) { NEED(1); Arr *r = A(vm, a[0]); return r->n ? out(r->v[r->n-1]) : V_U; }
FN(a_shift) { NEED(1); Arr *r = A(vm, a[0]); if (!r->n) return V_U; Val v = r->v[0]; memmove(r->v, r->v + 1, --r->n * sizeof(Val)); return out(v); }
static Val sub(Vm *vm, int c, Val *a, int rev) { NEED(1); Arr *s = A(vm, a[0]); int m, o = span(vm, s->n, c, a, 1, &m), st = m < 0 ? -1 : 1; m *= st; Arr *r = arr_new(vm, m); for (int i = 0; i < m; i++) r->v[rev ? m - 1 - i : i] = s->v[o + i*st]; return v_arr(r); }
FN(a_reverse) { return sub(vm, c, a, 1); }
FN(a_shuffle) { Val r = sub(vm, c, a, 0); shuffle(vm, r.u.a->v, r.u.a->n); return r; }
FN(a_reversex) { NEED(1); Val r = sub(vm, c, a, 1); int m, o = span(vm, a[0].u.a->n, c, a, 1, &m); if (m < 0) o += m + 1; if (r.u.a->n) memcpy(a[0].u.a->v + o, r.u.a->v, r.u.a->n * sizeof(Val)); RET(r.u.a->n); }
FN(a_shufflex) { NEED(1); Arr *r = A(vm, a[0]); int m, o = span(vm, r->n, c, a, 1, &m); if (m < 0) { o += m + 1; m = -m; } shuffle(vm, r->v + o, m); RET(m); }
FN(a_concat) { UNUSED; Arr *r = arr_new(vm, 0); for (int i = 0; i < c; i++) { Arr *s = A(vm, a[i]); int n = r->n; if (!s->n) continue; arr_grow(vm, r, n + s->n); memcpy(r->v + n, s->v, s->n * sizeof(Val)); } return v_arr(r); }
FN(a_unique) { Arr *s = sub(vm, c, a, 0).u.a, *r = arr_new(vm, 0); for (int i = 0; i < s->n; i++) { int j = 0; while (j < r->n && !same(vm, r->v[j], s->v[i])) j++; if (j == r->n) { arr_grow(vm, r, j + 1); r->v[j] = s->v[i]; } } return v_arr(r); }
enum { EACH, MAPS, FILTER, ANY, ALL, FINDI };
static Val walk(Vm *vm, int c, Val *a, int k) {                 /* function(value, index) over a range */
    NEED(2); Arr *s = A(vm, a[0]), *r = k == MAPS || k == FILTER ? arr_new(vm, 0) : 0; Method *f = F(vm, a[1]); int m, o = span(vm, s->n, c, a, 2, &m), st = m < 0 ? -1 : 1;
    for (int i = 0; i != m; i += st) {
        if (o + i >= s->n) break;           /* the function made the array shorter */
        Val x[2] = { s->v[o+i], v_real(o + i) }, y = call(vm, f, 2, x);
        if (k == MAPS) aput(vm, r, r->n, y); else if (k == FILTER) { if (v_true(y)) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = x[0]; } } else if (k == ANY && v_true(y)) return v_bool(1); else if (k == ALL && !v_true(y)) return v_bool(0); else if (k == FINDI && v_true(y)) RET(o + i);
    }
    if (k == FINDI) RET(-1);
    return r ? v_arr(r) : k == EACH ? V_U : v_bool(k == ALL);
}
FN(a_each) { return walk(vm, c, a, EACH); } FN(a_map) { return walk(vm, c, a, MAPS); } FN(a_filter) { return walk(vm, c, a, FILTER); } FN(a_any) { return walk(vm, c, a, ANY); } FN(a_all) { return walk(vm, c, a, ALL); } FN(a_findi) { return walk(vm, c, a, FINDI); }
FN(a_reduce) { NEED(2); Arr *s = A(vm, a[0]); Method *f = F(vm, a[1]); int m, o = span(vm, s->n, c, a, 3, &m), st = m < 0 ? -1 : 1, i = 0; Val r = c > 2 ? a[2] : V_U; if (r.t == V_UNDEF && m) { r = s->v[o]; i = st; } for (; i != m && o + i < s->n; i += st) { Val x[3] = { r, s->v[o+i], v_real(o + i) }; r = call(vm, f, 3, x); } return r; }
FN(a_createx) { NEED(2); int n = I(0); Method *f = F(vm, a[1]); Arr *r = arr_new(vm, n < 0 ? 0 : n); for (int i = 0; i < n; i++) { Val x = v_real(i), y = call(vm, f, 1, &x); aput(vm, r, i, y); } return v_arr(r); }
FN(b_mcall) { NEED(1); Method *f = F(vm, a[0]); if (c < 2) return call(vm, f, 0, 0); Arr *r = A(vm, a[1]); int m, o = span(vm, r->n, c, a, 2, &m); if (m < 0) { o += m + 1; m = -m; } if (m > 256) vm_err(vm, "too many arguments"); Val t[256]; for (int i = 0; i < m; i++) t[i] = r->v[o+i]; return call(vm, f, m, t); }

/* the _ext forms that change the array itself return how many items the range has afterwards */
static void grown(Vm *vm, Arr *r, Val v) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v; }
static int range(Vm *vm, Arr *r, int c, Val *a, int k, int *n) { int m, o = span(vm, r->n, c, a, k, &m); if (m < 0) { o += m + 1; m = -m; } *n = m; return o; }      /* the same range, always upwards */
static Val shrink(Arr *s, int o, int m, Arr *r) {               /* put r in place of items o..o+m */
    int k = r->n; if (o + m > s->n) m = s->n > o ? s->n - o : 0; if (k > m) k = m;
    if (k) memcpy(s->v + o, r->v, k * sizeof(Val)); if (m > k) { memmove(s->v + o + k, s->v + o + m, (s->n - o - m) * sizeof(Val)); s->n -= m - k; } RET(k);
}
FN(a_mapx) { NEED(2); Arr *s = A(vm, a[0]), *r = walk(vm, c, a, MAPS).u.a; int m, o = span(vm, s->n, c, a, 2, &m), st = m < 0 ? -1 : 1; for (int i = 0; i != m && i * st < r->n; i += st) s->v[o+i] = r->v[i*st]; RET(m * st); }
FN(a_filterx) { NEED(2); Arr *s = A(vm, a[0]), *r = arr_new(vm, 0); Method *f = F(vm, a[1]); int m, o = range(vm, s, c, a, 2, &m); for (int i = 0; i < m && o + i < s->n; i++) { Val x[2] = { s->v[o+i], v_real(o + i) }; if (v_true(call(vm, f, 2, x))) grown(vm, r, x[0]); } return shrink(s, o, m, r); }
FN(a_uniquex) { NEED(1); Arr *s = A(vm, a[0]), *r = arr_new(vm, 0); int m, o = range(vm, s, c, a, 1, &m); for (int i = 0; i < m; i++) { int j = 0; while (j < r->n && !same(vm, r->v[j], s->v[o+i])) j++; if (j == r->n) grown(vm, r, s->v[o+i]); } return shrink(s, o, m, r); }
static int holds(Vm *vm, Arr *r, Val v, int o, int m) { for (int i = o; i < o + m; i++) if (same(vm, r->v[i], v)) return 1; return 0; }
FN(a_hasx) { NEED(2); Arr *s = A(vm, a[0]), *q = A(vm, a[1]); int all = T(2), m, o = range(vm, s, c, a, 3, &m); for (int i = 0; i < q->n; i++) if (holds(vm, s, q->v[i], o, m) != all) return v_bool(!all); return v_bool(all); }
FN(a_union) { UNUSED; Arr *r = arr_new(vm, 0); for (int i = 0; i < c; i++) { Arr *s = A(vm, a[i]); for (int j = 0; j < s->n; j++) if (!holds(vm, r, s->v[j], 0, r->n)) grown(vm, r, s->v[j]); } return v_arr(r); }
FN(a_inter) { NEED(1); Arr *r = arr_new(vm, 0), *s = A(vm, a[0]); for (int j = 0; j < s->n; j++) { int ok = !holds(vm, r, s->v[j], 0, r->n); for (int i = 1; i < c && ok; i++) { Arr *t = A(vm, a[i]); ok = holds(vm, t, s->v[j], 0, t->n); } if (ok) grown(vm, r, s->v[j]); } return v_arr(r); }

/* ---------- maths ---------- */
#define M1(n, e) FN(n) { NEED(1); gm_real x = N(0); RET(e); }
M1(x_acos, MF(acos)(x)) M1(x_asin, MF(asin)(x)) M1(x_datan, MF(atan)(x) / RAD) M1(x_dtan, MF(tan)(x * RAD)) M1(x_dacos, MF(acos)(x) / RAD) M1(x_dasin, MF(asin)(x) / RAD) M1(x_log2, MF(log2)(x)) M1(x_log10, MF(log10)(x))
FN(x_datan2) { NEED(2); RET(MF(atan2)(N(0), N(1)) / RAD); } FN(x_logn) { NEED(2); RET(MF(log)(N(1)) / MF(log)(N(0))); }
FN(x_dot) { NEED(4); RET(N(0) * N(2) + N(1) * N(3)); } FN(x_dot3) { NEED(6); RET(N(0) * N(3) + N(1) * N(4) + N(2) * N(5)); }
FN(x_dotn) { NEED(4); gm_real l = MF(sqrt)((N(0)*N(0) + N(1)*N(1)) * (N(2)*N(2) + N(3)*N(3))); RET(l > 0 ? (N(0) * N(2) + N(1) * N(3)) / l : 0); }
FN(x_dist3) { NEED(6); gm_real x = N(3) - N(0), y = N(4) - N(1), z = N(5) - N(2); RET(MF(sqrt)(x*x + y*y + z*z)); }
FN(x_mean) { if (!c) RET(0); gm_real s = 0; for (int i = 0; i < c; i++) s += N(i); RET(s / c); }
FN(x_median) { if (!c) RET(0); Key *k = sorted(vm, a, c, 1, 0, 0); Val v = k[(c-1)/2].v; free(k); RET(v_num(vm, v)); }     /* even count: the lower of the middle two */
FN(x_angdiff) { NEED(2); gm_real d = MF(fmod)(N(0) - N(1), 360); if (d > 180) d -= 360; else if (d <= -180) d += 360; RET(d); }
FN(x_inrect) { NEED(6); gm_real x = N(0), y = N(1); return v_bool(x >= N(2) && x <= N(4) && y >= N(3) && y <= N(5)); }
FN(x_incirc) { NEED(5); gm_real x = N(0) - N(2), y = N(1) - N(3), r = N(4); return v_bool(x*x + y*y <= r*r); }
FN(x_intri) { NEED(8); gm_real x = N(0), y = N(1), p = (x - N(4)) * (N(3) - N(5)) - (N(2) - N(4)) * (y - N(5)), q = (x - N(6)) * (N(5) - N(7)) - (N(4) - N(6)) * (y - N(7)), r = (x - N(2)) * (N(7) - N(3)) - (N(6) - N(2)) * (y - N(3)); return v_bool(!((p < 0 || q < 0 || r < 0) && (p > 0 || q > 0 || r > 0))); }
FN(x_rectrect) {                            /* 0 apart, 1 first inside second, 2 overlapping */
    NEED(8); gm_real s[4] = { N(0), N(1), N(2), N(3) }, d[4] = { N(4), N(5), N(6), N(7) }, t; for (int i = 0; i < 2; i++) { if (s[i] > s[i+2]) { t = s[i]; s[i] = s[i+2]; s[i+2] = t; } if (d[i] > d[i+2]) { t = d[i]; d[i] = d[i+2]; d[i+2] = t; } }
    if (s[0] > d[2] || s[2] < d[0] || s[1] > d[3] || s[3] < d[1]) RET(0);
    RET(s[0] >= d[0] && s[2] <= d[2] && s[1] >= d[1] && s[3] <= d[3] ? 1 : 2);
}
FN(x_rectcirc) { NEED(7); gm_real x = N(4), y = N(5), r = N(6), l = MF(fmin)(N(0), N(2)) - x, q = MF(fmax)(N(0), N(2)) - x, t = MF(fmin)(N(1), N(3)) - y, b = MF(fmax)(N(1), N(3)) - y, nx = l > 0 ? l : q < 0 ? q : 0, ny = t > 0 ? t : b < 0 ? b : 0, fx = MF(fmax)(-l, q), fy = MF(fmax)(-t, b); r *= r; RET(nx*nx + ny*ny > r ? 0 : fx*fx + fy*fy <= r ? 1 : 2); }
static void seed(Vm *vm, int64_t n) { D(vm)->seed = n; vm->rng = (uint64_t)n * 2654435761u + 0x9E3779B97F4A7C15u; if (!vm->rng) vm->rng = 1; }
FN(x_seed) { NEED(1); seed(vm, v_int(vm, a[0])); return V_U; }
static int64_t now_us(Vm *vm) { struct timespec t; if (timespec_get(&t, TIME_UTC) != TIME_UTC) return (int64_t)v_num(vm, vm->gv[G_current_time]) * 1000; return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000; }
FN(x_randomize) { UNUSED; uint64_t k = ((uint64_t)now_us(vm) ^ vm->nop) * 0x9E3779B97F4A7C15u; seed(vm, k >> 40); RET(D(vm)->seed); }
FN(x_getseed) { UNUSED; RET(D(vm)->seed); }

/* ---------- colours: 0xBBGGRR ---------- */
static int byte(Vm *vm, Val v) { int k = toint(vm, v); return k < 0 ? 0 : k > 255 ? 255 : k; }
static int rgb(int r, int g, int b) { return r | g << 8 | b << 16; }
FN(c_rgb) { NEED(3); RET(rgb(I(0) & 255, I(1) & 255, I(2) & 255)); }
FN(c_hsv) {
    NEED(3); float h = byte(vm, a[0]) * (6.0f / 255), s = byte(vm, a[1]) / 255.0f, v = byte(vm, a[2]); int i = (int)h; float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f)), r, g, b; if (i >= 6) { i = 0; t = p; }
    switch (i) { case 0: r = v; g = t; b = p; break; case 1: r = q; g = v; b = p; break; case 2: r = p; g = v; b = t; break; case 3: r = p; g = q; b = v; break; case 4: r = t; g = p; b = v; break; default: r = v; g = p; b = q; } RET(rgb((int)(r + 0.5f), (int)(g + 0.5f), (int)(b + 0.5f)));
}
FN(c_red) { NEED(1); RET(I(0) & 255); } FN(c_green) { NEED(1); RET(I(0) >> 8 & 255); } FN(c_blue) { NEED(1); RET(I(0) >> 16 & 255); }
static int hsv(int k, int w) {              /* 0 hue, 1 saturation, 2 value */
    int r = k & 255, g = k >> 8 & 255, b = k >> 16 & 255, mx = r > g ? r : g, mn = r < g ? r : g; if (b > mx) mx = b; if (b < mn) mn = b; int d = mx - mn; if (w == 2) return mx; if (!d) return 0; if (w == 1) return (d * 255 + mx / 2) / mx;
    float h = r == mx ? (float)(g - b) / d : g == mx ? 2 + (float)(b - r) / d : 4 + (float)(r - g) / d; if (h < 0) h += 6; return (int)(h * (255 / 6.0f) + 0.5f);
}
FN(c_hue) { NEED(1); RET(hsv(I(0), 0)); } FN(c_sat) { NEED(1); RET(hsv(I(0), 1)); } FN(c_val) { NEED(1); RET(hsv(I(0), 2)); }
FN(c_merge) { NEED(3); int p = I(0), q = I(1), o = 0; float t = (float)N(2); t = t < 0 ? 0 : t > 1 ? 1 : t; for (int i = 0; i < 24; i += 8) { int x = p >> i & 255, y = q >> i & 255; o |= (int)(x + (y - x) * t) << i; } RET(o); }

/* ---------- files: everything goes through vm->plat ---------- */
static const char *fname(Vm *vm, Val v, char *o) {              /* o has 256 bytes. Absolute paths (working_directory and the like) lose their folders; relative ones keep them */
    Str *s = S(vm, v); const char *p = s->s; if (p[0] == '/' || p[0] == '\\' || (p[0] && p[1] == ':')) for (const char *q = p; *q; q++) if (*q == '/' || *q == '\\') p = q + 1;
    int n = 0; while (*p) {
        const char *q = p; while (*q && *q != '/' && *q != '\\') q++; int l = (int)(q - p);
        if (l && !(l == 1 && p[0] == '.') && !(l == 2 && p[0] == '.' && p[1] == '.')) { if (n + l + 2 > 256) vm_err(vm, "file name too long"); if (n) o[n++] = '/'; memcpy(o + n, p, l); n += l; } p = *q ? q + 1 : q;
    } o[n] = 0; return o;
}
static uint8_t *fload(Vm *vm, const char *n, uint32_t *len) { *len = 0; return *n && vm->plat && vm->plat->load ? vm->plat->load(n, len) : 0; }
static int fsave(Vm *vm, const char *n, const void *d, size_t len) { return *n && vm->plat && vm->plat->save ? vm->plat->save(n, d ? d : "", (uint32_t)len) : -1; }
FN(f_exists) { NEED(1); char b[256]; uint32_t n; uint8_t *d = fload(vm, fname(vm, a[0], b), &n); free(d); return v_bool(d != 0); }
FN(f_delete) { NEED(1); char b[256]; fname(vm, a[0], b); return v_bool(*b && vm->plat && vm->plat->del && vm->plat->del(b) == 0); }
static Val fcopy(Vm *vm, int c, Val *a, int mv) { NEED(2); char p[256], q[256]; uint32_t n; fname(vm, a[0], p); fname(vm, a[1], q); uint8_t *d = fload(vm, p, &n); if (!d) return v_bool(0); int ok = fsave(vm, q, d, n) == 0; free(d); if (ok && mv && strcmp(p, q) && vm->plat->del) vm->plat->del(p); return v_bool(ok); }
FN(f_copy) { return fcopy(vm, c, a, 0); } FN(f_rename) { return fcopy(vm, c, a, 1); }
FN(b_true) { UNUSED; return v_bool(1); } FN(b_no) { UNUSED; return v_bool(0); } FN(b_nop) { UNUSED; return V_U; } FN(b_zero) { UNUSED; RET(0); } FN(b_empty) { UNUSED; return v_str(str_new(vm, "", 0)); }
static Val fpart(Vm *vm, int c, Val *a, int k) {                /* 0 name, 1 path with the slash, 2 folder, 3 extension with the dot */
    NEED(1); Str *s = S(vm, a[0]); uint32_t p = s->len, d; while (p && s->s[p-1] != '/' && s->s[p-1] != '\\') p--; for (d = s->len; d > p && s->s[d-1] != '.';) d--;
    return v_str(k == 0 ? str_new(vm, s->s + p, s->len - p) : k == 1 ? str_new(vm, s->s, p) : k == 2 ? str_new(vm, s->s, p ? p - 1 : 0) : d > p ? str_new(vm, s->s + d - 1, s->len - d + 1) : str_new(vm, "", 0));
}
FN(f_name) { return fpart(vm, c, a, 0); } FN(f_path) { return fpart(vm, c, a, 1); } FN(f_dir) { return fpart(vm, c, a, 2); } FN(f_ext) { return fpart(vm, c, a, 3); }
FN(f_chext) { NEED(2); Str *s = S(vm, a[0]), *e = fpart(vm, c, a, 3).u.s; return v_str(str_cat(vm, str_new(vm, s->s, s->len - e->len), S(vm, a[1]))); }

uint8_t *data_load(Vm *vm, const char *name, uint32_t *n) { char b[256]; return fload(vm, fname(vm, cstr(vm, name), b), n); }
int data_save(Vm *vm, const char *name, const void *d, size_t n) { char b[256]; return fsave(vm, fname(vm, cstr(vm, name), b), d, n); }

/* text files */
static Txt *txt(Vm *vm, Val v, int mode) { int64_t n = v_int(vm, v); Txt *t = n >= 0 && n < 32 ? &D(vm)->f[n] : 0; if (!t || !t->mode) vm_err(vm, "text file %lld is not open", (long long)n); if (t->mode != mode) vm_err(vm, "text file %lld is not open for %s", (long long)n, mode == 1 ? "reading" : "writing"); return t; }
static Val topen(Vm *vm, int c, Val *a, int k) {                /* 1 read, 2 write, 3 append, 4 from a string */
    NEED(1); Txt *t = D(vm)->f; int i = 0; while (i < 32 && t[i].mode) i++; if (i == 32) vm_err(vm, "too many text files are open"); t += i; char b[256] = ""; Sb s = {0}; if (k != 4) fname(vm, a[0], b);
    if (k == 4) { Str *q = S(vm, a[0]); sb_add(vm, &s, q->s, q->len); } else if (k != 2) { uint32_t n; uint8_t *d = fload(vm, b, &n); if (!d && k == 1) RET(-1); if (d) { sb_add(vm, &s, (char *)d, n); free(d); } }
    memset(t, 0, sizeof *t); t->mode = k == 1 || k == 4 ? 1 : 2; memcpy(t->name, b, sizeof b); t->b = s; if (t->mode == 1) { sb_room(vm, &t->b, 0); t->b.d[t->b.n] = 0; if (t->b.n >= 3 && !memcmp(t->b.d, "\xEF\xBB\xBF", 3)) t->pos = 3; } RET(i);
}
FN(x_read) { return topen(vm, c, a, 1); } FN(x_write) { return topen(vm, c, a, 2); } FN(x_append) { return topen(vm, c, a, 3); } FN(x_fromstr) { return topen(vm, c, a, 4); }
FN(x_close) { NEED(1); int64_t n = v_int(vm, a[0]); Txt *t = n >= 0 && n < 32 ? &D(vm)->f[n] : 0; if (!t || !t->mode) return V_U; if (t->mode == 2) fsave(vm, t->name, t->b.d, t->b.n); free(t->b.d); memset(t, 0, sizeof *t); return V_U; }
static size_t eol(Txt *t) { size_t p = t->pos; while (p < t->b.n && t->b.d[p] != '\n' && t->b.d[p] != '\r') p++; return p; }
FN(x_rstr) { NEED(1); Txt *t = txt(vm, a[0], 1); size_t e = eol(t); Val v = v_str(str_new(vm, t->b.d + t->pos, e - t->pos)); t->pos = e; return v; }
FN(x_rreal) { NEED(1); Txt *t = txt(vm, a[0], 1); while (t->pos < t->b.n && strchr(" \t\r\n", t->b.d[t->pos])) t->pos++; if (t->pos >= t->b.n) RET(0); char *s = t->b.d + t->pos, *e; gm_real r = STRTOR(s, &e); t->pos += e - s; RET(r); }
FN(x_rln) { NEED(1); Txt *t = txt(vm, a[0], 1); size_t s = t->pos, e = eol(t); if (e < t->b.n && t->b.d[e] == '\r') e++; if (e < t->b.n && t->b.d[e] == '\n') e++; t->pos = e; return v_str(str_new(vm, t->b.d + s, e - s)); }
FN(x_eof) { NEED(1); Txt *t = txt(vm, a[0], 1); return v_bool(t->pos >= t->b.n); } FN(x_eoln) { NEED(1); Txt *t = txt(vm, a[0], 1); return v_bool(eol(t) == t->pos); }
FN(x_wstr) { NEED(2); Txt *t = txt(vm, a[0], 2); Str *s = S(vm, a[1]); sb_add(vm, &t->b, s->s, s->len); return V_U; }
FN(x_wreal) { NEED(2); Txt *t = txt(vm, a[0], 2); char b[48]; snprintf(b, sizeof b, " %.*g", sizeof(gm_real) == 4 ? 9 : 15, (double)N(1)); sb_s(vm, &t->b, b); return V_U; }
FN(x_wln) { NEED(1); sb_s(vm, &txt(vm, a[0], 2)->b, "\r\n"); return V_U; }

/* files of single bytes: mode 0 read, 1 write, 2 both. Inside: Txt.mode 3 = open, 4 = changed */
static Txt *bin(Vm *vm, Val v) { int64_t n = v_int(vm, v); Txt *t = n >= 0 && n < 32 ? &D(vm)->f[n] : 0; if (!t || t->mode < 3) vm_err(vm, "binary file %lld is not open", (long long)n); return t; }
FN(y_open) {
    NEED(2); Txt *t = D(vm)->f; int i = 0, m = I(1); while (i < 32 && t[i].mode) i++; if (i == 32) vm_err(vm, "too many files are open"); t += i; char b[256]; fname(vm, a[0], b); uint32_t n = 0; uint8_t *d = m == 1 ? 0 : fload(vm, b, &n); if (!d && !m) RET(-1);
    Sb s = {0}; if (d) { sb_add(vm, &s, (char *)d, n); free(d); } memset(t, 0, sizeof *t); memcpy(t->name, b, sizeof b); t->b = s; t->mode = m == 1 ? 4 : 3; RET(i);
}
FN(y_close) { NEED(1); Txt *t = bin(vm, a[0]); if (t->mode == 4) fsave(vm, t->name, t->b.d, t->b.n); free(t->b.d); memset(t, 0, sizeof *t); return V_U; }
FN(y_rewrite) { NEED(1); Txt *t = bin(vm, a[0]); t->b.n = 0; t->pos = 0; t->mode = 4; return V_U; }
FN(y_pos) { NEED(1); RET(bin(vm, a[0])->pos); } FN(y_size) { NEED(1); RET(bin(vm, a[0])->b.n); }
FN(y_seek) { NEED(2); Txt *t = bin(vm, a[0]); int64_t p = v_int(vm, a[1]); t->pos = p < 0 ? 0 : p > (int64_t)t->b.n ? t->b.n : (size_t)p; return V_U; }
FN(y_read) { NEED(1); Txt *t = bin(vm, a[0]); RET(t->pos < t->b.n ? (uint8_t)t->b.d[t->pos++] : 0); }
FN(y_write) { NEED(2); Txt *t = bin(vm, a[0]); int k = I(1); if (t->pos < t->b.n) t->b.d[t->pos] = (char)k; else sb_c(vm, &t->b, k); t->pos++; t->mode = 4; return V_U; }
FN(y_csv) {                                 /* a grid of strings, or -1 */
    NEED(1); char b[256]; uint32_t n; uint8_t *d = fload(vm, fname(vm, a[0], b), &n); if (!d) RET(-1);
    const char *p = (char *)d, *e = p + n; if (n >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) p += 3; const char *p0 = p; int id = ds_make(vm, GRID), w = 0, h = 0; Ds *g = D(vm)->t[GRID].p[id]; Sb s = {0};
    for (int pass = 0; pass < 2; pass++) {  /* count, then fill */
        p = p0; for (int x = 0, y = 0; p < e;) {
            s.n = 0; if (*p == '"') { for (p++; p < e; p++) { if (*p == '"') { if (p + 1 < e && p[1] == '"') p++; else { p++; break; } } sb_c(vm, &s, *p); } } while (p < e && *p != ',' && *p != '\n' && *p != '\r') sb_c(vm, &s, *p++);
            if (pass) *cell(g, x, y) = v_str(str_new(vm, s.d ? s.d : "", s.n)); else { if (x >= w) w = x + 1; if (y >= h) h = y + 1; }
            x++; if (p < e && *p == ',') { p++; if (p < e) continue; } if (p < e && *p == '\r') p++; if (p < e && *p == '\n') p++; x = 0; y++;
        }
        if (!pass) { gsize(vm, g, w, h); for (int i = 0; i < g->n; i++) g->v[i] = cstr(vm, ""); }
    }
    free(s.d); free(d); RET(id);
}

/* ini files: one at a time, kept in memory until ini_close */
static char *dup0(Vm *vm, const char *s, size_t n) { char *p = mem(vm, 0, n + 1); memcpy(p, s, n); p[n] = 0; return p; }
static IniSec *isec(Vm *vm, const char *s, size_t n, int make) {
    Dat *d = D(vm); for (int i = 0; i < d->nsec; i++) if (strlen(d->sec[i].name) == n && !memcmp(d->sec[i].name, s, n)) return &d->sec[i]; if (!make) return 0;
    if (d->nsec == d->capsec) { int k = d->capsec ? d->capsec * 2 : 8; d->sec = mem(vm, d->sec, k * sizeof *d->sec); d->capsec = k; } d->sec[d->nsec] = (IniSec){ dup0(vm, s, n), 0, 0, 0 }; return &d->sec[d->nsec++];
}
static IniKey *ikey(Vm *vm, IniSec *s, const char *k, size_t n, int make) {
    if (!s) return 0;
    for (int i = 0; i < s->n; i++) if (strlen(s->k[i].k) == n && !memcmp(s->k[i].k, k, n)) return &s->k[i];
    if (!make) return 0;
    if (s->n == s->cap) { int m = s->cap ? s->cap * 2 : 8; s->k = mem(vm, s->k, m * sizeof *s->k); s->cap = m; }
    s->k[s->n] = (IniKey){ dup0(vm, k, n), 0 }; return &s->k[s->n++];
}
static void iput(Vm *vm, IniSec *s, const char *k, size_t kn, const char *v, size_t vn) { char *t = dup0(vm, v, vn); IniKey *q = ikey(vm, s, k, kn, 1); free(q->v); q->v = t; }
static void isecfree(IniSec *s) { for (int i = 0; i < s->n; i++) { free(s->k[i].k); free(s->k[i].v); } free(s->k); free(s->name); }
static void sp(const char **p, const char **e) { while (*p < *e && (**p == ' ' || **p == '\t')) ++*p; while (*e > *p && ((*e)[-1] == ' ' || (*e)[-1] == '\t' || (*e)[-1] == '\r')) --*e; }
static void iparse(Vm *vm, const char *p, const char *end) {
    int cur = -1; if (end - p >= 3 && !memcmp(p, "\xEF\xBB\xBF", 3)) p += 3;
    while (p < end) {
        const char *e = memchr(p, '\n', end - p), *nx; if (!e) e = end; nx = e + 1; sp(&p, &e);
        if (p < e && *p == '[') { const char *q = memchr(p, ']', e - p); if (q) cur = (int)(isec(vm, p + 1, q - p - 1, 1) - D(vm)->sec); }
        else if (p < e && *p != ';' && *p != '#' && cur >= 0) { const char *q = memchr(p, '=', e - p); if (q) { const char *ke = q, *v = q + 1; sp(&p, &ke); sp(&v, &e); if (v < e && *v == '"') { const char *z = e - 1; while (z > v && *z != '"') z--; if (z > v) { v++; e = z; } } IniSec *s = &D(vm)->sec[cur]; if (!ikey(vm, s, p, ke - p, 0)) iput(vm, s, p, ke - p, v, e - v); } }
        p = nx;
    }
}
static Val iclose(Vm *vm) {
    Dat *d = D(vm); Sb b = {0}; if (!d->ini) return v_str(str_new(vm, "", 0));
    for (int i = 0; i < d->nsec; i++) { sb_c(vm, &b, '['); sb_s(vm, &b, d->sec[i].name); sb_s(vm, &b, "]\r\n"); for (int j = 0; j < d->sec[i].n; j++) { sb_s(vm, &b, d->sec[i].k[j].k); sb_s(vm, &b, "=\""); sb_s(vm, &b, d->sec[i].k[j].v); sb_s(vm, &b, "\"\r\n"); } isecfree(&d->sec[i]); }
    d->nsec = 0; if (d->dirty) fsave(vm, d->ininame, b.d, b.n); d->ini = d->dirty = 0; return sb_done(vm, &b);
}
FN(i_open) { NEED(1); iclose(vm); Dat *d = D(vm); fname(vm, a[0], d->ininame); d->ini = 1; uint32_t n; uint8_t *p = fload(vm, d->ininame, &n); if (p) { iparse(vm, (char *)p, (char *)p + n); free(p); } return V_U; }
FN(i_openstr) { NEED(1); iclose(vm); Dat *d = D(vm); d->ininame[0] = 0; d->ini = 1; Str *s = S(vm, a[0]); iparse(vm, s->s, s->s + s->len); return V_U; }
FN(i_close) { UNUSED; return iclose(vm); }
static const char *iget(Vm *vm, Val *a) { Str *s = S(vm, a[0]), *k = S(vm, a[1]); IniKey *q = ikey(vm, isec(vm, s->s, s->len, 0), k->s, k->len, 0); return q ? q->v : 0; }
FN(i_rstr) { NEED(3); const char *s = iget(vm, a); return s ? cstr(vm, s) : v_string(vm, a[2]); }
FN(i_rreal) { NEED(3); const char *s = iget(vm, a); char *e; if (!s) return v_real(N(2)); gm_real r = STRTOR(s, &e); return e == s ? v_real(N(2)) : v_real(r); }
static Val iset(Vm *vm, Val *a, const char *v, size_t n) { if (!D(vm)->ini) return V_U; Str *s = S(vm, a[0]), *k = S(vm, a[1]); iput(vm, isec(vm, s->s, s->len, 1), k->s, k->len, v, n); D(vm)->dirty = 1; return V_U; }
FN(i_wstr) { NEED(3); Str *s = S(vm, a[2]); return iset(vm, a, s->s, s->len); }
FN(i_wreal) { NEED(3); char b[400]; int n = snprintf(b, sizeof b, "%f", (double)N(2)); return iset(vm, a, b, n); }
FN(i_hassec) { NEED(1); Str *s = S(vm, a[0]); return v_bool(isec(vm, s->s, s->len, 0) != 0); } FN(i_haskey) { NEED(2); return v_bool(iget(vm, a) != 0); }
FN(i_delkey) { NEED(2); Str *s = S(vm, a[0]), *k = S(vm, a[1]); IniSec *q = isec(vm, s->s, s->len, 0); IniKey *p = ikey(vm, q, k->s, k->len, 0); if (p) { free(p->k); free(p->v); memmove(p, p + 1, (char *)(q->k + q->n) - (char *)(p + 1)); q->n--; D(vm)->dirty = 1; } return V_U; }
FN(i_delsec) { NEED(1); Dat *d = D(vm); Str *s = S(vm, a[0]); IniSec *q = isec(vm, s->s, s->len, 0); if (q) { isecfree(q); memmove(q, q + 1, (char *)(d->sec + d->nsec) - (char *)(q + 1)); d->nsec--; d->dirty = 1; } return V_U; }

/* ---------- buffers ---------- */
enum { FIXED, GROW, WRAP, FAST };
static const uint8_t BSZ[14] = { 0, 1, 1, 2, 2, 4, 4, 2, 4, 8, 1, 0, 8, 0 };     /* u8 s8 u16 s16 u32 s32 f16 f32 f64 bool string u64 text */
static Buf *buf(Vm *vm, Val v) { int64_t n = v_int(vm, v); Dat *d = D(vm); if (n < 0 || n >= d->nb || !d->b[n]) vm_err(vm, "buffer %lld does not exist", (long long)n); return d->b[n]; }
static int bmake(Vm *vm, int64_t n, int type, int align) {
    if (n < 0) n = 0;
    if (n > 256 << 20) vm_err(vm, "buffer too large (%lld bytes)", (long long)n);
    Dat *d = D(vm); int i = 0; while (i < d->nb && d->b[i]) i++; if (i == d->nb) { d->b = mem(vm, d->b, (i + 1) * sizeof *d->b); d->b[i] = 0; d->nb++; }
    Buf *b = mem(vm, 0, sizeof *b); *b = (Buf){ calloc(n ? n : 1, 1), (uint32_t)n, 0, align < 1 ? 1 : align > 1024 ? 1024 : align, 0, type }; if (!b->d) { free(b); vm_err(vm, "out of memory"); } d->b[i] = b; return i;
}
static void bsize(Vm *vm, Buf *b, uint64_t n) { if (n > 256 << 20) vm_err(vm, "buffer too large"); b->d = mem(vm, b->d, n); if (n > b->n) memset(b->d + b->n, 0, n - b->n); b->n = (uint32_t)n; }
static uint8_t *bspan(Vm *vm, Buf *b, uint32_t *p, uint32_t n, int wr) {        /* n bytes at *p, or 0 when they do not fit */
    if (b->type == WRAP && b->n && *p >= b->n) *p %= b->n;
    uint64_t e = (uint64_t)*p + n;
    if (e > b->n) { if (b->type == WRAP && n <= b->n) { *p = 0; e = n; } else if (b->type != GROW || !wr) return 0; else bsize(vm, b, e > (uint64_t)b->n * 2 ? e : (uint64_t)b->n * 2); }
    if (wr && e > b->used) b->used = (uint32_t)e;
    return b->d + *p;
}
static float half(uint16_t h) { int e = h >> 10 & 31, m = h & 1023; float f = e == 31 ? (m ? NAN : INFINITY) : e ? ldexpf((float)(m + 1024), e - 25) : ldexpf((float)m, -24); return h & 0x8000 ? -f : f; }
static uint16_t tohalf(float f) { uint16_t s = signbit(f) ? 0x8000 : 0; f = fabsf(f); if (isnan(f)) return s | 0x7E00; if (f >= 65520) return s | 0x7C00; if (f < 6.103515625e-05f) return s | (uint16_t)lrintf(f * 16777216.0f); int e; float m = frexpf(f, &e); return s | (uint16_t)(((e + 14) << 10) + (int)lrintf(m * 2048) - 1024); }
static int bput(Vm *vm, Buf *b, uint32_t *p, int t, Val v) {
    if (t == 11 || t == 13) { Str *s = S(vm, v); uint32_t n = s->len + (t == 11); uint8_t *q = bspan(vm, b, p, n, 1); if (!q) return 0; memcpy(q, s->s, n); *p += n; return 1; }
    if (t < 1 || t > 13) vm_err(vm, "bad buffer type %d", t);
    uint8_t *q = bspan(vm, b, p, BSZ[t], 1); if (!q) return 0;
    if (t == 7) { uint16_t h = tohalf((float)v_num(vm, v)); memcpy(q, &h, 2); } else if (t == 8) { float f = (float)v_num(vm, v); memcpy(q, &f, 4); } else if (t == 9) { double d = v_num(vm, v); memcpy(q, &d, 8); } else if (t == 10) *q = v_true(v); else { int64_t n = v_int(vm, v); memcpy(q, &n, BSZ[t]); }
    *p += BSZ[t]; return 1;
}
static Val bget(Vm *vm, Buf *b, uint32_t *p, int t) {
    if (t == 11 || t == 13) { if (*p >= b->n) return v_str(str_new(vm, "", 0)); uint8_t *s = b->d + *p, *e = memchr(s, 0, b->n - *p); uint32_t n = e ? (uint32_t)(e - s) : b->n - *p; *p += n + (t == 11 && e); return v_str(str_new(vm, (char *)s, n)); }
    if (t < 1 || t > 13) vm_err(vm, "bad buffer type %d", t);
    uint8_t *q = bspan(vm, b, p, BSZ[t], 0); if (!q) return v_real(0); *p += BSZ[t];
    switch (t) { case 1: RET(*q); case 2: RET((int8_t)*q); case 3: { uint16_t x; memcpy(&x, q, 2); RET(x); } case 4: { int16_t x; memcpy(&x, q, 2); RET(x); } case 5: { uint32_t x; memcpy(&x, q, 4); if (sizeof(gm_real) == 4 && x > 1u << 24) return v_i64(x); RET(x); } case 6: { int32_t x; memcpy(&x, q, 4); if (sizeof(gm_real) == 4) return v_i32(x); RET(x); }
    case 7: { uint16_t x; memcpy(&x, q, 2); RET(half(x)); } case 8: { float x; memcpy(&x, q, 4); RET(x); } case 9: { double x; memcpy(&x, q, 8); RET(x); } case 10: return v_bool(*q); }
    int64_t x; memcpy(&x, q, 8); return v_i64(x);
}
static void balign(Buf *b) { b->pos = (b->pos + b->align - 1) / b->align * b->align; }
FN(u_create) { NEED(3); RET(bmake(vm, v_int(vm, a[0]), I(1), I(2))); }
FN(u_delete) { NEED(1); Buf *b = buf(vm, a[0]); D(vm)->b[v_int(vm, a[0])] = 0; free(b->d); free(b); return V_U; }
FN(u_exists) { NEED(1); if (!isnumv(a[0])) return v_bool(0); int64_t n = v_int(vm, a[0]); return v_bool(n >= 0 && n < D(vm)->nb && D(vm)->b[n]); }
FN(u_write) { NEED(3); Buf *b = buf(vm, a[0]); balign(b); RET(bput(vm, b, &b->pos, I(1), a[2]) ? 0 : -1); }
FN(u_read) { NEED(2); Buf *b = buf(vm, a[0]); balign(b); return bget(vm, b, &b->pos, I(1)); }
FN(u_poke) { NEED(4); int64_t p = v_int(vm, a[1]); Buf *b = buf(vm, a[0]); if (p < 0 || p > UINT32_MAX / 2) return V_U; uint32_t q = (uint32_t)p; if (b->type == GROW && q >= b->n) return V_U; bput(vm, b, &q, I(2), a[3]); return V_U; }
FN(u_peek) { NEED(3); int64_t p = v_int(vm, a[1]); Buf *b = buf(vm, a[0]); if (p < 0 || p > UINT32_MAX / 2) return v_real(0); uint32_t q = (uint32_t)p; return bget(vm, b, &q, I(2)); }
FN(u_seek) { NEED(3); Buf *b = buf(vm, a[0]); int k = I(1); int64_t p = (int64_t)I(2) + (k == 1 ? b->pos : k == 2 ? b->n : 0); if (p < 0) p = 0; if (p > b->n) p = b->type == WRAP && b->n ? p % b->n : b->n; b->pos = (uint32_t)p; RET(p); }
FN(u_tell) { NEED(1); RET(buf(vm, a[0])->pos); } FN(u_size) { NEED(1); RET(buf(vm, a[0])->n); } FN(u_type) { NEED(1); RET(buf(vm, a[0])->type); } FN(u_align) { NEED(1); RET(buf(vm, a[0])->align); } FN(u_used) { NEED(1); RET(buf(vm, a[0])->used); }
FN(u_sizeof) { NEED(1); int t = I(0); RET(t > 0 && t < 14 ? BSZ[t] : 0); }
FN(u_resize) { NEED(2); Buf *b = buf(vm, a[0]); int64_t n = v_int(vm, a[1]); bsize(vm, b, n < 0 ? 0 : n); if (b->pos > b->n) b->pos = b->n; if (b->used > b->n) b->used = b->n; return V_U; }
FN(u_fill) { NEED(5); Buf *b = buf(vm, a[0]); int t = I(2); int64_t p = v_int(vm, a[1]), e = p + v_int(vm, a[4]); if (t < 1 || t > 13 || !BSZ[t] || p < 0) return V_U; if (e > b->n) e = b->n; while (p + BSZ[t] <= e) { uint32_t q = (uint32_t)p; bput(vm, b, &q, t, a[3]); p += (BSZ[t] + b->align - 1) / b->align * b->align; } return V_U; }
static int brange(Vm *vm, Buf *b, Val o, Val n, uint32_t *p, uint32_t *l) { int64_t x = v_int(vm, o), m = v_int(vm, n); if (x < 0 || x >= b->n) return 0; if (m < 0 || m > b->n - x) m = b->n - x; *p = (uint32_t)x; *l = (uint32_t)m; return m > 0; }
static void bplace(Vm *vm, Buf *d, int64_t at, const uint8_t *s, uint32_t n) { if (at < 0 || at > 256 << 20) return; if (at + n > d->n) { if (d->type == GROW) bsize(vm, d, at + n); else if (at >= d->n) return; else n = d->n - (uint32_t)at; } memmove(d->d + at, s, n); if (at + n > d->used) d->used = (uint32_t)at + n; }
FN(u_copy) { NEED(5); Buf *s = buf(vm, a[0]), *d = buf(vm, a[3]); uint32_t p, n; if (!brange(vm, s, a[1], a[2], &p, &n)) return V_U; uint8_t *t = mem(vm, 0, n); memcpy(t, s->d + p, n); bplace(vm, d, v_int(vm, a[4]), t, n); free(t); return V_U; }
FN(u_save) { NEED(2); Buf *b = buf(vm, a[0]); char n[256]; fsave(vm, fname(vm, a[1], n), b->d, b->n); return V_U; }
FN(u_savex) { NEED(4); Buf *b = buf(vm, a[0]); char n[256]; uint32_t p = 0, l = 0; brange(vm, b, a[2], a[3], &p, &l); fsave(vm, fname(vm, a[1], n), b->d + p, l); return V_U; }
FN(u_load) { NEED(1); char b[256]; uint32_t n; uint8_t *d = fload(vm, fname(vm, a[0], b), &n); if (!d) RET(-1); int i = bmake(vm, n, GROW, 1); memcpy(D(vm)->b[i]->d, d, n); D(vm)->b[i]->used = n; free(d); RET(i); }
FN(u_loadx) { NEED(3); Buf *b = buf(vm, a[0]); char f[256]; uint32_t n; int64_t at = v_int(vm, a[2]); uint8_t *d = fload(vm, fname(vm, a[1], f), &n); if (d) { bplace(vm, b, at, d, n); free(d); } return V_U; }
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static Val b64(Vm *vm, const uint8_t *s, size_t n) { Str *r = str_new(vm, 0, (n + 2) / 3 * 4); char *o = r->s; for (size_t i = 0; i < n; i += 3) { uint32_t v = s[i] << 16 | (i + 1 < n ? s[i+1] << 8 : 0) | (i + 2 < n ? s[i+2] : 0); *o++ = B64[v >> 18]; *o++ = B64[v >> 12 & 63]; *o++ = i + 1 < n ? B64[v >> 6 & 63] : '='; *o++ = i + 2 < n ? B64[v & 63] : '='; } return v_str(r); }
static uint8_t *unb64(Vm *vm, Str *s, size_t *n) { uint8_t *o = mem(vm, 0, s->len / 4 * 3 + 4); uint32_t v = 0; int k = 0; *n = 0; for (uint32_t i = 0; i < s->len; i++) { const char *q = s->s[i] ? strchr(B64, s->s[i]) : 0; if (!q) continue; v = v << 6 | (uint32_t)(q - B64); if (++k == 4) { o[(*n)++] = v >> 16; o[(*n)++] = v >> 8; o[(*n)++] = v; v = 0; k = 0; } } if (k > 1) o[(*n)++] = v >> (k == 2 ? 4 : 10); if (k == 3) o[(*n)++] = v >> 2; return o; }
FN(b_b64e) { NEED(1); Str *s = S(vm, a[0]); return b64(vm, (uint8_t *)s->s, s->len); } FN(b_b64d) { NEED(1); size_t n; uint8_t *d = unb64(vm, S(vm, a[0]), &n); Val v = v_str(str_new(vm, (char *)d, n)); free(d); return v; }
FN(u_b64e) { NEED(3); Buf *b = buf(vm, a[0]); uint32_t p = 0, n = 0; if (!brange(vm, b, a[1], a[2], &p, &n)) n = 0; return b64(vm, b->d + p, n); }
FN(u_b64d) { NEED(1); size_t n; uint8_t *d = unb64(vm, S(vm, a[0]), &n); int i = bmake(vm, n, GROW, 1); memcpy(D(vm)->b[i]->d, d, n); D(vm)->b[i]->used = (uint32_t)n; free(d); RET(i); }
FN(u_b64dx) { NEED(3); Buf *b = buf(vm, a[0]); int64_t at = v_int(vm, a[2]); size_t n; uint8_t *d = unb64(vm, S(vm, a[1]), &n); bplace(vm, b, at, d, (uint32_t)n); free(d); return V_U; }
uint8_t *data_buf(Vm *vm, Val id, uint32_t *n) { Buf *b = buf(vm, id); *n = b->n; return b->d; }
int data_buf_new(Vm *vm, const uint8_t *d, uint32_t n) { int i = bmake(vm, n, GROW, 1); if (n) memcpy(D(vm)->b[i]->d, d, n); D(vm)->b[i]->used = n; return i; }
void data_buf_put(Vm *vm, Val id, int64_t at, const uint8_t *d, uint32_t n) { bplace(vm, buf(vm, id), at, d, n); }
FN(u_setused) { NEED(2); Buf *b = buf(vm, a[0]); int64_t n = v_int(vm, a[1]); b->used = n < 0 ? 0 : n > b->n ? b->n : (uint32_t)n; return V_U; }
/* ds_map_secure_save: the map as JSON in base64. Files written by GameMaker have their own secret form and cannot be read. */
FN(m_ssave) { NEED(2); Str *s = j_encode(vm, 1, a).u.s; s = b64(vm, (uint8_t *)s->s, s->len).u.s; char b[256]; fsave(vm, fname(vm, a[1], b), s->s, s->len); return V_U; }
FN(m_sload) { NEED(1); char b[256]; uint32_t n; uint8_t *d = fload(vm, fname(vm, a[0], b), &n); if (!d) RET(-1); Val s = v_str(str_new(vm, (char *)d, n)); free(d); s = b_b64d(vm, 1, &s); return j_decode(vm, 1, &s); }
FN(u_crc) { NEED(3); Buf *b = buf(vm, a[0]); uint32_t p, n, r = ~0u; if (brange(vm, b, a[1], a[2], &p, &n)) while (n--) { r ^= b->d[p++]; for (int i = 0; i < 8; i++) r = r >> 1 ^ (0xEDB88320u & -(r & 1)); } return v_i64((uint32_t)~r); }

/* ---------- input ---------- */
/* a cleared key stays up until it is released or pressed again */
static int khit(Vm *vm, int k, int w) { Dat *d = D(vm); Input *in = &vm->in; if (d->blocked[k] && (!in->held[k] || in->pressed[k])) d->blocked[k] = 0; return !d->blocked[k] && (w == 0 ? in->held : w == 1 ? in->pressed : in->released)[k]; }
static Val key(Vm *vm, int c, Val *a, int w) { NEED(1); int k = I(0); if (k < 0 || k > 255) return v_bool(0); if (k > 1) return v_bool(khit(vm, k, w)); int any = 0; for (int i = 2; i < 256 && !any; i++) any = khit(vm, i, w); return v_bool(any == k); }
FN(n_key) { return key(vm, c, a, 0); } FN(n_keyp) { return key(vm, c, a, 1); } FN(n_keyr) { return key(vm, c, a, 2); }
static void kclear(Vm *vm, int k) { D(vm)->blocked[k] = 1; vm->in.pressed[k] = vm->in.released[k] = 0; }
FN(n_kclear) { NEED(1); int k = I(0); if (k >= 0 && k < 256) kclear(vm, k); return v_bool(1); }
FN(n_ioclear) { UNUSED; for (int k = 0; k < 256; k++) kclear(vm, k); Input *in = &vm->in; in->mheld = in->mpressed = in->mreleased = 0; in->pad = in->pad_pressed = in->pad_released = 0; in->lastkey = 0; return V_U; }
FN(n_press) { NEED(1); int k = I(0); if (k > 1 && k < 256) { vm->in.pressed[k] = !vm->in.held[k]; vm->in.held[k] = 1; vm->in.lastkey = k; } return V_U; } FN(n_release) { NEED(1); int k = I(0); if (k > 1 && k < 256) { vm->in.released[k] = vm->in.held[k]; vm->in.held[k] = 0; } return V_U; }
static Val mouse(int k, int m) { m &= 7; return v_bool(k == -1 ? m != 0 : k == 0 ? !m : k >= 1 && k <= 3 ? m >> (k - 1) & 1 : 0); }      /* mb_any -1, none 0, left 1, right 2, middle 3 */
FN(n_mb) { NEED(1); return mouse(I(0), vm->in.mheld); } FN(n_mbp) { NEED(1); return mouse(I(0), vm->in.mpressed); } FN(n_mbr) { NEED(1); return mouse(I(0), vm->in.mreleased); }
FN(n_mclear) { NEED(1); int k = I(0); if (k >= 1 && k <= 3) { int m = ~(1 << (k - 1)); vm->in.mheld &= m; vm->in.mpressed &= m; vm->in.mreleased &= m; } return v_bool(1); }
FN(n_dmb) { NEED(2); return I(0) ? v_bool(0) : mouse(I(1), vm->in.mheld); } FN(n_dmbp) { NEED(2); return I(0) ? v_bool(0) : mouse(I(1), vm->in.mpressed); } FN(n_dmbr) { NEED(2); return I(0) ? v_bool(0) : mouse(I(1), vm->in.mreleased); }
FN(n_mx) { NEED(1); RET(I(0) ? 0 : v_num(vm, vm->gv[G_mouse_x])); } FN(n_my) { NEED(1); RET(I(0) ? 0 : v_num(vm, vm->gv[G_mouse_y])); }
FN(n_gcount) { UNUSED; RET(1); } FN(n_gcon) { NEED(1); return v_bool(!I(0) && vm->in.pad_present); }
static int pad(Vm *vm, int c, Val *a, uint32_t m) { NEED(2); int k = I(1); if (k >= 32769) k -= 32769; return !I(0) && vm->in.pad_present && k >= 0 && k < PAD_N && (m >> k & 1); }      /* PAD_* is in the order of the gp_ numbers */
FN(n_gb) { return v_bool(pad(vm, c, a, vm->in.pad)); } FN(n_gbp) { return v_bool(pad(vm, c, a, vm->in.pad_pressed)); } FN(n_gbr) { return v_bool(pad(vm, c, a, vm->in.pad_released)); } FN(n_gval) { RET(pad(vm, c, a, vm->in.pad)); }
FN(n_gaxis) { NEED(2); int k = I(1); if (k >= 32785) k -= 32785; if (I(0) || !vm->in.pad_present || k < 0 || k > 3) RET(0); float v = vm->in.axis[k]; RET(fabsf(v) <= D(vm)->dead ? 0 : v); }
FN(n_gdead) { NEED(2); if (!I(0)) D(vm)->dead = (float)N(1); return V_U; } FN(n_ggdead) { UNUSED; RET(D(vm)->dead); }
FN(n_gbcount) { NEED(1); RET(!I(0) && vm->in.pad_present ? PAD_N : 0); } FN(n_gacount) { NEED(1); RET(!I(0) && vm->in.pad_present ? 4 : 0); } FN(n_gdesc) { NEED(1); return cstr(vm, !I(0) && vm->in.pad_present ? "Gamepad" : ""); } FN(n_gthr) { UNUSED; RET(0.5f); }

/* ---------- time and the machine ---------- */
FN(o_timer) { UNUSED; return v_i64(now_us(vm)); }
static Val fromdate(int64_t days, int64_t s) { RET((gm_real)days + (gm_real)s / 86400); }       /* days since 30 December 1899, UTC */
FN(o_now) { UNUSED; int64_t t = now_us(vm) / 1000000; return fromdate(t / 86400 + 25569, t % 86400); }
static int64_t dayno(int y, int m, int d) { y -= m <= 2; int64_t e = (y >= 0 ? y : y - 399) / 400; int k = (int)(y - e * 400), n = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; return e * 146097 + k * 365 + k / 4 - k / 100 + n - 719468 + 25569; }
FN(o_mkdate) { NEED(6); int m = I(1); if (m < 1) m = 1; if (m > 12) m = 12; return fromdate(dayno(I(0) % 100000, m, I(2)), (int64_t)I(3) * 3600 + (int64_t)I(4) * 60 + I(5)); }
static Val datepart(Vm *vm, int c, Val *a, int k) {             /* year month day hour minute second weekday */
    NEED(1); gm_real v = N(0); if (!(v > -1e7f && v < 1e7f)) RET(0); int64_t z = (int64_t)MF(floor)(v), s = (int64_t)((v - z) * 86400 + (gm_real)0.5); if (s >= 86400) { s -= 86400; z++; } if (k == 6) RET(((z - 1) % 7 + 7) % 7); if (k > 2) RET(k == 3 ? s / 3600 : k == 4 ? s / 60 % 60 : s % 60);
    z += 719468 - 25569; int64_t e = (z >= 0 ? z : z - 146096) / 146097; int d = (int)(z - e * 146097), y = (d - d / 1460 + d / 36524 - d / 146096) / 365, n = d - (365 * y + y / 4 - y / 100), m = (5 * n + 2) / 153; RET(k == 2 ? n - (153 * m + 2) / 5 + 1 : k == 1 ? (m < 10 ? m + 3 : m - 9) : y + e * 400 + (m >= 10));
}
FN(o_year) { return datepart(vm, c, a, 0); } FN(o_month) { return datepart(vm, c, a, 1); } FN(o_day) { return datepart(vm, c, a, 2); } FN(o_hour) { return datepart(vm, c, a, 3); } FN(o_minute) { return datepart(vm, c, a, 4); } FN(o_second) { return datepart(vm, c, a, 5); } FN(o_weekday) { return datepart(vm, c, a, 6); }
static int64_t days(Vm *vm, Val v, int64_t *s) { gm_real r = v_num(vm, v); if (!(r > -1e7f && r < 1e7f)) r = 0; int64_t z = (int64_t)MF(floor)(r); *s = (int64_t)((r - z) * 86400 + (gm_real)0.5); if (*s >= 86400) { *s -= 86400; z++; } return z; }      /* whole days, and seconds in that day */
static int leap(int y) { return (y % 4 == 0 && y % 100) || y % 400 == 0; }
static int mdays(int y, int m) { return m == 2 ? 28 + leap(y) : m == 4 || m == 6 || m == 9 || m == 11 ? 30 : 31; }
static int part(Vm *vm, Val v, int k) { return (int)v_num(vm, datepart(vm, 1, &v, k)); }
static Val incmonth(Vm *vm, Val *a, int64_t by) { int64_t s; days(vm, a[0], &s); if (by > 100000) by = 100000; if (by < -100000) by = -100000; int64_t m = (int64_t)part(vm, a[0], 0) * 12 + part(vm, a[0], 1) - 1 + by, y = m >= 0 ? m / 12 : -((11 - m) / 12); int d = part(vm, a[0], 2), n = (int)(m - y * 12) + 1; if (d > mdays((int)y, n)) d = mdays((int)y, n); return fromdate(dayno((int)y, n, d), s); }
FN(o_incy) { NEED(2); int64_t n = I(1); return incmonth(vm, a, n * 12); } FN(o_incm) { NEED(2); return incmonth(vm, a, I(1)); }
static Val incsec(Vm *vm, Val *a, int64_t unit) { int64_t s, z = days(vm, a[0], &s), n = I(1); s += n * unit; int64_t q = s >= 0 ? s / 86400 : -((86399 - s) / 86400); return fromdate(z + q, s - q * 86400); }
FN(o_incw) { NEED(2); return incsec(vm, a, 604800); } FN(o_incd) { NEED(2); return incsec(vm, a, 86400); } FN(o_inch) { NEED(2); return incsec(vm, a, 3600); } FN(o_incn) { NEED(2); return incsec(vm, a, 60); } FN(o_incs) { NEED(2); return incsec(vm, a, 1); }
static Val dcmp(Vm *vm, int c, Val *a, int k) { NEED(2); int64_t s, t, p = days(vm, a[0], &s), q = days(vm, a[1], &t); if (k != 2 && p != q) RET(p < q ? -1 : 1); if (k == 1) RET(0); RET(s < t ? -1 : s > t); }     /* 0 both, 1 date only, 2 time only */
FN(o_cmp) { return dcmp(vm, c, a, 0); } FN(o_cmpd) { return dcmp(vm, c, a, 1); } FN(o_cmpt) { return dcmp(vm, c, a, 2); }
FN(o_dateof) { NEED(1); int64_t s; RET(days(vm, a[0], &s)); } FN(o_timeof) { NEED(1); int64_t s; days(vm, a[0], &s); return fromdate(0, s); }
static Val dtext(Vm *vm, int c, Val *a, int k) { NEED(1); char b[96]; int n = 0; if (k & 1) n = snprintf(b, sizeof b, "%d/%d/%d", part(vm, a[0], 1), part(vm, a[0], 2), part(vm, a[0], 0)); if (k & 2) { int h = part(vm, a[0], 3); n += snprintf(b + n, sizeof b - n, "%s%d:%02d:%02d %s", n ? " " : "", h % 12 ? h % 12 : 12, part(vm, a[0], 4), part(vm, a[0], 5), h < 12 ? "AM" : "PM"); } return v_str(str_new(vm, b, n)); }
FN(o_dts) { return dtext(vm, c, a, 3); } FN(o_ds) { return dtext(vm, c, a, 1); } FN(o_ts) { return dtext(vm, c, a, 2); }
FN(o_dim) { NEED(1); RET(mdays(part(vm, a[0], 0), part(vm, a[0], 1))); } FN(o_diy) { NEED(1); RET(365 + leap(part(vm, a[0], 0))); } FN(o_leap) { NEED(1); return v_bool(leap(part(vm, a[0], 0))); }
static int yday(Vm *vm, Val v) { int64_t s; return (int)(days(vm, v, &s) - dayno(part(vm, v, 0), 1, 1)); }      /* 0 = 1 January */
FN(o_doy) { NEED(1); RET(yday(vm, a[0]) + 1); } FN(o_week) { NEED(1); RET(yday(vm, a[0]) / 7); } FN(o_hoy) { NEED(1); int64_t s; days(vm, a[0], &s); RET((int64_t)yday(vm, a[0]) * 24 + s / 3600); } FN(o_moy) { NEED(1); int64_t s; days(vm, a[0], &s); RET((int64_t)yday(vm, a[0]) * 1440 + s / 60); } FN(o_soy) { NEED(1); int64_t s; days(vm, a[0], &s); RET((int64_t)yday(vm, a[0]) * 86400 + s); }
FN(o_today) { NEED(1); int64_t s; return v_bool(days(vm, a[0], &s) == now_us(vm) / 1000000 / 86400 + 25569); }
FN(o_valid) { NEED(6); int y = I(0), m = I(1), d = I(2), h = I(3), n = I(4), s = I(5); return v_bool(y >= 1 && y < 10000 && m >= 1 && m <= 12 && d >= 1 && d <= mdays(y, m) && h >= 0 && h < 24 && n >= 0 && n < 60 && s >= 0 && s < 60); }
static Val dspan(Vm *vm, int c, Val *a, gm_real unit) { NEED(2); int64_t s, t, p = days(vm, a[0], &s), q = days(vm, a[1], &t), d = (q - p) * 86400 + t - s; RET((d < 0 ? -d : d) / unit); }
FN(o_hspan) { return dspan(vm, c, a, 3600); } FN(o_nspan) { return dspan(vm, c, a, 60); } FN(o_wspan) { return dspan(vm, c, a, 604800); } FN(o_mspan) { return dspan(vm, c, a, 2629746); } FN(o_yspan) { return dspan(vm, c, a, 31556952); }       /* months and years of average length */
FN(o_span) { NEED(2); RET(MF(fabs)(N(1) - N(0)) * 86400); } FN(o_dspan) { NEED(2); RET(MF(fabs)(N(1) - N(0))); }
FN(o_getspeed) { NEED(1); gm_real f = v_num(vm, vm->gv[G_room_speed]); RET(I(0) ? (f > 0 ? 1000000 / f : 0) : f); }
FN(o_setspeed) { NEED(2); gm_real v = N(0); if (v > 0) vm->gv[G_room_speed] = v_real(I(1) ? 1000000 / v : v); return V_U; }
FN(o_print) { NEED(1); if (vm->print) vm->print(S(vm, a[0])->s); return V_U; }
FN(o_error) { NEED(1); if (T(1)) vm_err(vm, "%.200s", S(vm, a[0])->s); return o_print(vm, c, a); }
FN(o_second_arg) { NEED(2); return a[1]; }
FN(o_lang) { UNUSED; return cstr(vm, "en"); } FN(o_region) { UNUSED; return cstr(vm, "US"); } FN(o_config) { UNUSED; return cstr(vm, "Default"); }

/* chr, ord, string and random_set_seed replace the simpler ones in builtins.c once those are taken out of bi_core */
const Builtin bi_data[] = {
    {"ds_exists",ds_exists},
#define DS(n, P) {"ds_" n "_create",P##create},{"ds_" n "_destroy",P##destroy},{"ds_" n "_clear",P##clear},{"ds_" n "_copy",P##copy},{"ds_" n "_write",P##write},{"ds_" n "_read",P##read}
    DS("list", l_),DS("map", m_),DS("stack", s_),DS("queue", q_),DS("grid", g_),DS("priority", p_),
#define SZ(n, P) {"ds_" n "_size",P##size},{"ds_" n "_empty",P##empty}
    SZ("list", l_),SZ("map", m_),SZ("stack", s_),SZ("queue", q_),SZ("priority", p_),
    {"ds_list_find_value",l_get},{"ds_list_set",l_set},{"ds_list_set_pre",l_pre},{"ds_list_set_post",l_post},{"ds_list_add",l_add},{"ds_list_replace",l_repl},{"ds_list_find_index",l_index},{"ds_list_insert",l_insert},{"ds_list_delete",l_delete},{"ds_list_sort",l_sort},{"ds_list_shuffle",l_shuffle},
    {"ds_list_mark_as_list",l_mlist},{"ds_list_mark_as_map",l_mmap},{"ds_list_is_list",l_islist},{"ds_list_is_map",l_ismap},
    {"ds_map_find_value",m_get},{"ds_map_set",m_set},{"ds_map_set_pre",m_pre},{"ds_map_set_post",m_post},{"ds_map_add",m_add},{"ds_map_replace",m_set},{"ds_map_exists",m_has},{"ds_map_delete",m_del},{"ds_map_find_first",m_first},{"ds_map_find_last",m_last},{"ds_map_find_next",m_next},{"ds_map_find_previous",m_prev},
    {"ds_map_keys_to_array",m_keys},{"ds_map_values_to_array",m_vals},{"ds_map_add_list",m_addl},{"ds_map_add_map",m_addm},{"ds_map_replace_list",m_addl},{"ds_map_replace_map",m_addm},{"ds_map_is_list",m_islist},{"ds_map_is_map",m_ismap},
    {"ds_stack_push",s_push},{"ds_stack_pop",s_pop},{"ds_stack_top",s_top},{"ds_queue_enqueue",q_add},{"ds_queue_dequeue",q_pop},{"ds_queue_head",q_head},{"ds_queue_tail",q_tail},
    {"ds_priority_add",p_add},{"ds_priority_change_priority",p_change},{"ds_priority_find_priority",p_prio},{"ds_priority_delete_value",p_delv},{"ds_priority_find_min",p_min},{"ds_priority_find_max",p_max},{"ds_priority_delete_min",p_dmin},{"ds_priority_delete_max",p_dmax},
    {"ds_grid_get",g_get},{"ds_grid_set",g_set},{"ds_grid_set_pre",g_pre},{"ds_grid_set_post",g_post},{"ds_grid_width",g_width},{"ds_grid_height",g_height},{"ds_grid_resize",g_resize},{"ds_grid_sort",g_sort},{"ds_grid_shuffle",g_shuffle},{"ds_grid_add",g_add},{"ds_grid_multiply",g_mul},
    {"ds_grid_set_region",g_setr},{"ds_grid_add_region",g_addr},{"ds_grid_multiply_region",g_mulr},{"ds_grid_set_disk",g_setd},{"ds_grid_add_disk",g_addd},{"ds_grid_multiply_disk",g_muld},{"ds_grid_set_grid_region",g_blit},{"ds_grid_add_grid_region",g_blita},{"ds_grid_multiply_grid_region",g_blitm},
    {"ds_grid_get_sum",g_sum},{"ds_grid_get_max",g_max},{"ds_grid_get_min",g_min},{"ds_grid_get_mean",g_mean},{"ds_grid_get_disk_sum",g_dsum},{"ds_grid_get_disk_max",g_dmax},{"ds_grid_get_disk_min",g_dmin},{"ds_grid_get_disk_mean",g_dmean},
    {"ds_grid_value_exists",g_vex},{"ds_grid_value_x",g_vx},{"ds_grid_value_y",g_vy},{"ds_grid_value_disk_exists",g_dvex},{"ds_grid_value_disk_x",g_dvx},{"ds_grid_value_disk_y",g_dvy},
    {"json_encode",j_encode},{"json_decode",j_decode},{"json_stringify",j_stringify},{"json_parse",j_parse},
    {"string_replace",t_repl},{"string_replace_all",t_replall},{"string_count",t_count},{"string_insert",t_insert},{"string_repeat",t_repeat},{"string_digits",t_digits},{"string_letters",t_letters},{"string_lettersdigits",t_both},{"string_format",t_format},
    {"string_last_pos",t_last},{"string_pos_ext",t_posx},{"string_last_pos_ext",t_lastx},{"string_trim",t_trim},{"string_trim_start",t_trims},{"string_trim_end",t_trime},{"string_split",t_split},{"string_split_ext",t_splitx},{"string_join",t_join},{"string_join_ext",t_joinx},{"string_concat",t_concat},{"string_concat_ext",t_concatx},
    {"string_ext",t_ext},{"string_starts_with",t_starts},{"string_ends_with",t_ends},{"string_byte_at",t_byteat},{"string_byte_length",t_bytelen},{"string_set_byte_at",t_setbyte},{"string_ord_at",t_ordat},{"string_hash_to_newline",t_hash},{"string_foreach",t_each},{"ansi_char",t_chr},{"chr",t_chr},{"ord",t_ord},{"string",t_string},
    {"array_get",a_get},{"array_set",a_set},{"array_set_pre",a_pre},{"array_set_post",a_post},{"array_length_2d",a_len2},{"array_copy",a_copy},{"array_equals",a_equals},{"array_insert",a_insert},{"array_delete",a_delete},{"array_resize",a_resize},{"array_sort",a_sort},{"array_contains",a_has},{"array_get_index",a_index},{"array_first",a_first},{"array_last",a_last},{"array_shift",a_shift},
    {"array_reverse",a_reverse},{"array_reverse_ext",a_reversex},{"array_shuffle",a_shuffle},{"array_shuffle_ext",a_shufflex},{"array_concat",a_concat},{"array_unique",a_unique},{"array_foreach",a_each},{"array_map",a_map},{"array_filter",a_filter},{"array_any",a_any},{"array_all",a_all},{"array_find_index",a_findi},{"array_reduce",a_reduce},{"array_create_ext",a_createx},{"method_call",b_mcall},
    {"variable_struct_set",v_set},{"variable_struct_remove",v_del},{"variable_struct_names_count",v_count},{"variable_struct_get_names",v_names},{"struct_get",v_get},{"struct_set",v_set},{"struct_exists",v_has},{"struct_remove",v_del},{"struct_names_count",v_count},{"struct_get_names",v_names},{"struct_foreach",v_each},
    {"variable_instance_exists",v_has},{"variable_instance_get",v_get},{"variable_instance_set",v_set},{"variable_instance_names_count",v_count},{"variable_instance_get_names",v_names},{"variable_global_set",v_gset},{"variable_clone",v_clone},
    {"variable_get_hash",v_hash},{"struct_get_from_hash",v_hget},{"struct_set_from_hash",v_hset},{"variable_struct_get_from_hash",v_hget},{"variable_struct_set_from_hash",v_hset},{"struct_exists_from_hash",v_hhas},{"instanceof",b_instanceof},{"is_instanceof",b_isinstof},{"static_get",b_static},{"method_get_self",b_mself},{"method_get_index",b_mindex},
    {"is_int32",b_isi32},{"is_int64",b_isi64},{"is_numeric",b_isnumeric},{"is_nan",b_isnan},{"is_infinity",b_isinf},{"is_callable",b_iscall},{"is_ptr",b_isptr},{"is_handle",b_false},
    {"arccos",x_acos},{"arcsin",x_asin},{"darctan",x_datan},{"darctan2",x_datan2},{"dtan",x_dtan},{"darccos",x_dacos},{"darcsin",x_dasin},{"log2",x_log2},{"log10",x_log10},{"logn",x_logn},{"dot_product",x_dot},{"dot_product_3d",x_dot3},{"dot_product_normalised",x_dotn},{"dot_product_normalized",x_dotn},{"point_distance_3d",x_dist3},
    {"mean",x_mean},{"median",x_median},{"angle_difference",x_angdiff},{"point_in_rectangle",x_inrect},{"point_in_circle",x_incirc},{"point_in_triangle",x_intri},{"rectangle_in_rectangle",x_rectrect},{"rectangle_in_circle",x_rectcirc},{"randomize",x_randomize},{"randomise",x_randomize},{"random_get_seed",x_getseed},{"random_set_seed",x_seed},
#define COL(w) {"make_" w "_rgb",c_rgb},{"make_" w "_hsv",c_hsv},{w "_get_red",c_red},{w "_get_green",c_green},{w "_get_blue",c_blue},{w "_get_hue",c_hue},{w "_get_saturation",c_sat},{w "_get_value",c_val},{"merge_" w,c_merge}
    COL("color"),COL("colour"),
    {"file_exists",f_exists},{"file_delete",f_delete},{"file_copy",f_copy},{"file_rename",f_rename},{"directory_exists",b_true},{"directory_create",b_nop},{"file_find_first",b_empty},{"file_find_next",b_empty},{"file_find_close",b_nop},{"filename_name",f_name},{"filename_path",f_path},{"filename_dir",f_dir},{"filename_ext",f_ext},{"filename_change_ext",f_chext},
    {"file_text_open_read",x_read},{"file_text_open_write",x_write},{"file_text_open_append",x_append},{"file_text_open_from_string",x_fromstr},{"file_text_close",x_close},{"file_text_read_string",x_rstr},{"file_text_read_real",x_rreal},{"file_text_readln",x_rln},{"file_text_eof",x_eof},{"file_text_eoln",x_eoln},{"file_text_write_string",x_wstr},{"file_text_write_real",x_wreal},{"file_text_writeln",x_wln},
    {"ini_open",i_open},{"ini_open_from_string",i_openstr},{"ini_close",i_close},{"ini_read_string",i_rstr},{"ini_read_real",i_rreal},{"ini_write_string",i_wstr},{"ini_write_real",i_wreal},{"ini_section_exists",i_hassec},{"ini_key_exists",i_haskey},{"ini_key_delete",i_delkey},{"ini_section_delete",i_delsec},
    {"buffer_create",u_create},{"buffer_delete",u_delete},{"buffer_exists",u_exists},{"buffer_write",u_write},{"buffer_read",u_read},{"buffer_poke",u_poke},{"buffer_peek",u_peek},{"buffer_seek",u_seek},{"buffer_tell",u_tell},{"buffer_get_size",u_size},{"buffer_get_type",u_type},{"buffer_get_alignment",u_align},{"buffer_get_used_size",u_used},{"buffer_sizeof",u_sizeof},{"buffer_resize",u_resize},{"buffer_fill",u_fill},{"buffer_copy",u_copy},
    {"buffer_save",u_save},{"buffer_save_ext",u_savex},{"buffer_load",u_load},{"buffer_load_ext",u_loadx},{"buffer_base64_encode",u_b64e},{"buffer_base64_decode",u_b64d},{"buffer_base64_decode_ext",u_b64dx},{"buffer_crc32",u_crc},{"base64_encode",b_b64e},{"base64_decode",b_b64d},
    {"keyboard_check",n_key},{"keyboard_check_direct",n_key},{"keyboard_check_pressed",n_keyp},{"keyboard_check_released",n_keyr},{"keyboard_clear",n_kclear},{"io_clear",n_ioclear},{"keyboard_key_press",n_press},{"keyboard_key_release",n_release},
    {"mouse_check_button",n_mb},{"mouse_check_button_pressed",n_mbp},{"mouse_check_button_released",n_mbr},{"mouse_clear",n_mclear},{"mouse_wheel_up",b_no},{"mouse_wheel_down",b_no},{"device_mouse_check_button",n_dmb},{"device_mouse_check_button_pressed",n_dmbp},{"device_mouse_check_button_released",n_dmbr},{"device_mouse_x",n_mx},{"device_mouse_y",n_my},
    {"gamepad_is_supported",b_true},{"gamepad_is_connected",n_gcon},{"gamepad_get_device_count",n_gcount},{"gamepad_button_check",n_gb},{"gamepad_button_check_pressed",n_gbp},{"gamepad_button_check_released",n_gbr},{"gamepad_button_value",n_gval},{"gamepad_axis_value",n_gaxis},{"gamepad_set_axis_deadzone",n_gdead},{"gamepad_get_axis_deadzone",n_ggdead},{"gamepad_button_count",n_gbcount},{"gamepad_axis_count",n_gacount},{"gamepad_hat_count",b_zero},{"gamepad_get_description",n_gdesc},{"gamepad_get_button_threshold",n_gthr},{"gamepad_set_button_threshold",b_nop},{"gamepad_set_vibration",b_nop},{"gamepad_set_color",b_nop},{"gamepad_set_colour",b_nop},
    {"array_map_ext",a_mapx},{"array_filter_ext",a_filterx},{"array_unique_ext",a_uniquex},{"array_contains_ext",a_hasx},{"array_union",a_union},{"array_intersection",a_inter},{"ds_map_secure_save",m_ssave},{"ds_map_secure_load",m_sload},{"buffer_set_used_size",u_setused},
    {"file_bin_open",y_open},{"file_bin_close",y_close},{"file_bin_rewrite",y_rewrite},{"file_bin_position",y_pos},{"file_bin_size",y_size},{"file_bin_seek",y_seek},{"file_bin_read_byte",y_read},{"file_bin_write_byte",y_write},{"load_csv",y_csv},{"file_attributes",b_zero},{"directory_destroy",b_nop},{"get_open_filename",b_empty},{"get_save_filename",b_empty},{"get_open_filename_ext",b_empty},{"get_save_filename_ext",b_empty},
    {"date_inc_year",o_incy},{"date_inc_month",o_incm},{"date_inc_week",o_incw},{"date_inc_day",o_incd},{"date_inc_hour",o_inch},{"date_inc_minute",o_incn},{"date_inc_second",o_incs},{"date_compare_datetime",o_cmp},{"date_compare_date",o_cmpd},{"date_compare_time",o_cmpt},{"date_date_of",o_dateof},{"date_time_of",o_timeof},{"date_datetime_string",o_dts},{"date_date_string",o_ds},{"date_time_string",o_ts},{"date_days_in_month",o_dim},{"date_days_in_year",o_diy},{"date_leap_year",o_leap},{"date_is_today",o_today},{"date_valid_datetime",o_valid},
    {"date_get_day_of_year",o_doy},{"date_get_week",o_week},{"date_get_hour_of_year",o_hoy},{"date_get_minute_of_year",o_moy},{"date_get_second_of_year",o_soy},{"date_hour_span",o_hspan},{"date_minute_span",o_nspan},{"date_week_span",o_wspan},{"date_month_span",o_mspan},{"date_year_span",o_yspan},{"date_get_timezone",b_zero},{"date_set_timezone",b_nop},
    {"get_timer",o_timer},{"date_current_datetime",o_now},{"date_create_datetime",o_mkdate},{"date_get_year",o_year},{"date_get_month",o_month},{"date_get_day",o_day},{"date_get_hour",o_hour},{"date_get_minute",o_minute},{"date_get_second",o_second},{"date_get_weekday",o_weekday},{"date_second_span",o_span},{"date_day_span",o_dspan},
    {"game_get_speed",o_getspeed},{"game_set_speed",o_setspeed},{"parameter_count",b_zero},{"parameter_string",b_empty},{"environment_get_variable",b_empty},{"os_get_language",o_lang},{"os_get_region",o_region},{"os_get_config",o_config},{"os_is_paused",b_no},{"os_is_network_connected",b_no},{"code_is_compiled",b_no},{"gc_collect",b_nop},{"gc_enable",b_nop},
    {"show_message",o_print},{"show_error",o_error},{"show_question",b_no},{"get_string",o_second_arg},{"get_integer",o_second_arg},{"url_open",b_nop},
    {0,0}
};
