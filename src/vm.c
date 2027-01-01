#if defined(__riscv) && !defined(NO_FASTRAM) && defined(__has_include)
#if __has_include("of_fastram.h")
#include "of_fastram.h"
#define D6_HOT OF_FASTTEXT                          /* on the Pocket the interpreter runs from fast memory */
#endif
#endif
#ifndef D6_HOT
#define D6_HOT __attribute__((noinline))
#endif
/* Bytecode interpreter and frame loop. Section numbers refer to docs/format-notes.md. */
#define VM_OWN
#include "vm_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>

#define SPMAX VM_STACK
static const uint8_t TSZ[16] = { 8,4,4,8,4,16,4,4,4,4,4,4,4,4,4,4 };

static int scrub;                       /* an error left frames in dcs.fr behind */
void vm_err(Vm *vm, const char *f, ...) {
    scrub = 1;
    va_list a; va_start(a, f); int n = snprintf(vm->err, sizeof vm->err, "%s: ", vm->cur_code ? vm->cur_code : "?");
    vsnprintf(vm->err + n, sizeof vm->err - n, f, a); va_end(a); longjmp(vm->jb, 1);
}

/* ---------- memory: mark and sweep ----------
 * Marking happens in vm_gc, only between events, when no script is running. Everything old then waits in side.sweep and is
 * freed a few objects at a time as new ones are made, so one frame does not pay for all of it. */
typedef struct { int32_t *id; int n, cap, head; } IdList;
static struct {                                                 /* belongs to the one running Vm; cleared when it makes its first object */
    Gc *sweep;
    IdList *ol; int nol;                                        /* per object: ids of its instances and its children's, in creation order */
    uint8_t *seen; int nseen;                                   /* per id: 1 = may be in a list */
    int stale;                                                  /* an instance changed its object: make the lists again */
} side;
unsigned vm_gcs;
static void side_reset(void) { vm_gcs++; for (int i = 0; i < side.nol; i++) free(side.ol[i].id); free(side.ol); free(side.seen); memset(&side, 0, sizeof side); }
static void sweep_some(Vm *vm, int k);
/* D14: the variables of an instance: all blocks have one size, so they are kept and used again */
static struct Bv { struct Bv *next; } *bv_list; static size_t bv_size;
static Val *bv_new(size_t n) { if (n != bv_size) { while (bv_list) { struct Bv *b = bv_list; bv_list = b->next; free(b); } bv_size = n; } if (bv_list) { struct Bv *b = bv_list; bv_list = b->next; return (Val *)(void *)b; } return aligned_alloc(64, n); }
static void bv_free(Val *v) {
#ifdef __SANITIZE_ADDRESS__
    free(v);
#else
    if (v) { struct Bv *b = (struct Bv *)(void *)v; b->next = bv_list; bv_list = b; }
#endif
}
static void *gcnew(Vm *vm, size_t n, int kind) {
    if (!vm->bytes) side_reset();
    if (side.sweep) sweep_some(vm, 4);
    Gc *o = calloc(1, n); if (!o) vm_err(vm, "out of memory");
    o->kind = kind; o->next = vm->all; vm->all = o; vm->bytes += n; vm->nalloc++; return o;
}
Str *str_new(Vm *vm, const char *s, size_t n) {
    size_t z = sizeof(Str) + n + 1; if (!s) { Str *p = gcnew(vm, z, V_STR); p->len = n; return p; }
    if (!vm->bytes) side_reset();                /* as gcnew, but only the head is cleared: the text is written anyway */
    if (side.sweep) sweep_some(vm, 4);
    Str *p = malloc(z); if (!p) vm_err(vm, "out of memory"); p->gc.mark = p->gc.still = 0; p->hash = 0; p->gc.kind = V_STR; p->gc.next = vm->all; vm->all = &p->gc; vm->bytes += z; vm->nalloc++;
    p->len = n; if (n <= 8) { for (size_t i = 0; i < n; i++) p->s[i] = s[i]; } else memcpy(p->s, s, n); p->s[n] = 0; return p;
}
Arr *arr_new(Vm *vm, int n) { Arr *a = gcnew(vm, sizeof(Arr), V_ARR); if (n) arr_grow(vm, a, n); return a; }
void arr_grow(Vm *vm, Arr *a, int n) {
    if (n > 16000000) vm_err(vm, "array too large (%d)", n);
    if (n > a->cap) { if (side.sweep) sweep_some(vm, 4); int c = a->cap ? a->cap : 4; while (c < n) c *= 2; a->v = realloc(a->v, c * sizeof(Val)); if (!a->v) vm_err(vm, "out of memory"); vm->bytes += (c - a->cap) * sizeof(Val); a->cap = c; }
    for (; a->n < n; a->n++) a->v[a->n] = v_real(0);
}
Obj *obj_new(Vm *vm) { return gcnew(vm, sizeof(Obj), V_OBJ); }
Method *method_new(Vm *vm) { Method *m = gcnew(vm, sizeof(Method), V_FUNC); m->base = m; return m; }
static void mark(Gc *o);
static void markv(Val *v) { switch (v->t) { case V_STR: v->u.s->gc.mark = 1; break; case V_ARR: mark(&v->u.a->gc); break; case V_OBJ: mark(&v->u.o->gc); break; case V_FUNC: mark(&v->u.f->gc); } }
static void mark(Gc *o) {
    if (!o || o->mark) return;
    o->mark = 1;
    if (o->kind == V_ARR) { Arr *a = (Arr *)o; for (int i = 0; i < a->n; i++) markv(&a->v[i]); for (int i = 0; i < a->nrow; i++) if (a->row[i]) mark(&a->row[i]->gc); }
    else if (o->kind == V_OBJ) { Obj *b = (Obj *)o; for (int i = 0; i < b->m.cap; i++) if (b->m.k[i] >= 0) markv(&b->m.v[i]); if (b->bv) for (int i = 0; i < I_phy_active; i++) markv(&b->bv[i]); if (b->ctor) mark(&b->ctor->gc); }
    else if (o->kind == V_FUNC) { Method *m = (Method *)o; if (m->self) mark(&m->self->gc); if (m->statics) mark(&m->statics->gc); if (m->base != m) mark(&m->base->gc); }
}
void vm_markv(Val *v) { markv(v); }
static void sweep_some(Vm *vm, int k) {
    while (side.sweep && k-- > 0) {
        Gc *o = side.sweep; side.sweep = o->next;
        if (o->mark) { o->mark = 0; o->next = vm->all; vm->all = o; continue; }
        if (o->kind == V_ARR) { Arr *a = (Arr *)o; vm->bytes -= a->cap * sizeof(Val) + sizeof *a; free(a->v); free(a->row); }
        else if (o->kind == V_OBJ) { Obj *b = (Obj *)o; vm->bytes -= sizeof *b; free(b->m.k); free(b->m.v); bv_free(b->bv); }
        else if (o->kind == V_STR) vm->bytes -= sizeof(Str) + ((Str *)o)->len + 1;
        else vm->bytes -= sizeof(Method);
        free(o);
    }
    if (!side.sweep) vm->gc_at = vm->bytes * 2 > 1<<20 ? vm->bytes * 2 : 1<<20;
}
void vm_gc(Vm *vm) {
    vm_gcs++;
    while (side.sweep) sweep_some(vm, 1000);                    /* the last round must be over: its marks are still set */
    data_mark(vm); rooms_mark(vm); mark(&vm->global->gc); for (int i = 0; i < vm->ninst; i++) mark(&vm->inst[i]->gc);
    for (int i = 0; i < vm->g->nfunc; i++) if (vm->fobj[i]) mark(&vm->fobj[i]->gc);
    if (vm->cobj) for (int i = 0; i < vm->g->ncode; i++) if (vm->cobj[i]) mark(&vm->cobj[i]->gc);
    for (int i = 0; i < G_COUNT; i++) markv(&vm->gv[i]);
    side.sweep = vm->all; vm->all = 0; vm->gc_at = SIZE_MAX;    /* set again when the sweep is over */
}

/* ---------- variable maps ---------- */
static inline Val *map_find(const VarMap *m, int k) {
    if (!m->cap) return 0;
    for (uint32_t h = (uint32_t)k * 2654435769u;; h++) { int i = h & (m->cap-1); if (m->k[i] == k) return &m->v[i]; if (m->k[i] < 0) return 0; }
}
Val *map_get(VarMap *m, int k) { return map_find(m, k); }
NEAR_RUN Val *map_put(VarMap *m, int k) {
    Val *p = map_get(m, k); if (p) return p;
    if (m->n * 4 >= m->cap * 3) {
        VarMap o = *m; m->cap = o.cap ? o.cap * 2 : 8; m->n = 0; m->k = malloc(m->cap * sizeof(int32_t)); m->v = calloc(m->cap, sizeof(Val)); memset(m->k, -1, m->cap * sizeof(int32_t));
        for (int i = 0; i < o.cap; i++) if (o.k[i] >= 0) *map_put(m, o.k[i]) = o.v[i];
        free(o.k); free(o.v);
    }
    for (uint32_t h = (uint32_t)k * 2654435769u;; h++) { int i = h & (m->cap-1); if (m->k[i] < 0) { m->k[i] = k; m->n++; return &m->v[i]; } }
}

/* ---------- conversions (section 9) ---------- */
const char *vm_typename(Val v) { static const char *n[] = { "undefined","number","int32","int64","bool","string","array","struct","method" }; return n[v.t]; }
gm_real v_num(Vm *vm, Val v) {
    switch (v.t) {
    case V_REAL: return v.u.r; case V_I32: case V_BOOL: return v.u.i; case V_I64: return (gm_real)v.u.l;
    case V_OBJ: if (v.u.o->is_inst) return v.u.o->iid; break;
    case V_STR: {
#ifdef GM_REAL32
        const char *q; float r; if (num_plain(v.u.s->s, &q, &r) && !*q) return r;
#endif
        char *e; double d = strtod(v.u.s->s, &e); while (*e == ' ') e++; if (e != v.u.s->s && !*e) return (gm_real)d; vm_err(vm, "cannot convert string \"%.40s\" to a number", v.u.s->s); }
    }
    vm_err(vm, "a number is needed, but the value is %s", vm_typename(v)); return 0;
}
int64_t v_int(Vm *vm, Val v) {
    if (v.t == V_I32 || v.t == V_BOOL) return v.u.i;
    if (v.t == V_I64) return v.u.l;
    gm_real r = v_num(vm, v); if (r > (gm_real)-2e9 && r < (gm_real)2e9) return (int32_t)r;
    return r != r ? 0 : r >= (gm_real)9.2e18 ? INT64_MAX : r <= (gm_real)-9.2e18 ? INT64_MIN : (int64_t)r;
}
static inline int small(const Val *v, int32_t *i) {             /* v_int when it is quick and fits 32 bits */
    if (v->t == V_I32 || v->t == V_BOOL) { *i = v->u.i; return 1; }
    if (v->t == V_REAL && v->u.r > (gm_real)-2e9 && v->u.r < (gm_real)2e9) { *i = (int32_t)v->u.r; return 1; }
    return 0;
}
int v_true(Val v) {
    switch (v.t) { case V_REAL: return v.u.r > (gm_real)0.5; case V_I32: return v.u.i > 0; case V_BOOL: return v.u.i != 0; case V_I64: return v.u.l > 0; case V_STR: return v.u.s->len > 0; case V_OBJ: case V_FUNC: return 1; } return 0;
}
static int digits(char *b, int neg, uint32_t u, int dec) {     /* dec: digits after the point */
    char t[12]; int k = 0, n = 0; do { t[k++] = '0' + u % 10; u /= 10; } while (u || k <= dec);
    if (neg) b[n++] = '-';
    while (k) { if (k == dec) b[n++] = '.'; b[n++] = t[--k]; }
    b[n] = 0; return n;
}
static int quick(gm_real r, char *b) {                          /* same text as "%.0f" or "%.2f", for ordinary sizes; 0 = not handled */
    if (!(r > (gm_real)-1e7 && r < (gm_real)1e7)) return 0;
    int32_t i = (int32_t)r; int neg = signbit(r) != 0;
    if ((gm_real)i == r) return digits(b, neg, (uint32_t)(neg ? -i : i), 0);
#ifdef GM_REAL32
    uint32_t u; memcpy(&u, &r, 4); int e = u >> 23 & 255, s = 150 - e; if (!e) return 0;       /* r = m / 2^s exactly, s > 0 because r is not whole */
    uint32_t m = ((u & 0x7FFFFF) | 0x800000) * 100, q = 0; if (s < 32) { q = m >> s; uint32_t rest = m << (32 - s); q += rest > 0x80000000u || (rest == 0x80000000u && (q & 1)); }
    return digits(b, neg, q, 2);
#else
    return 0;
#endif
}
static int tostr(Vm *vm, Val v, char *b, int n) {
    if (v.t == V_REAL) { int k = quick(v.u.r, b); if (k) return k; }
    switch (v.t) {
    case V_REAL: return v.u.r == (gm_real)floor((double)v.u.r) && fabs((double)v.u.r) < 1e15 ? snprintf(b, n, "%.0f", (double)v.u.r) : snprintf(b, n, "%.2f", (double)v.u.r);
    case V_I32: case V_BOOL: return snprintf(b, n, "%d", v.u.i); case V_I64: return snprintf(b, n, "%lld", (long long)v.u.l);
    case V_UNDEF: return snprintf(b, n, "undefined"); case V_FUNC: return snprintf(b, n, "function");
    case V_OBJ: return v.u.o->is_inst ? snprintf(b, n, "%d", v.u.o->iid) : snprintf(b, n, "{ struct }");
    } return 0;
}
Val v_string(Vm *vm, Val v) {
    if (v.t == V_STR) return v;
    if (v.t == V_ARR) {
        Str *s = str_new(vm, "[ ", 2);
        for (int i = 0; i < v.u.a->n; i++) { Val e = v_string(vm, v.u.a->v[i]); s = str_cat(vm, s, e.u.s); if (i + 1 < v.u.a->n) s = str_cat(vm, s, str_new(vm, ",", 1)); }
        return v_str(str_cat(vm, s, str_new(vm, " ]", 2)));
    }
    static Str *num[100];                                       /* D14: 0 to 99 are made once and stay, like the texts in the game file */
    int w = v.t == V_REAL && v.u.r >= 0 && v.u.r < 100 && !signbit(v.u.r) && (gm_real)(int)v.u.r == v.u.r ? (int)v.u.r : -1; if (w >= 0 && num[w]) return v_str(num[w]);
    char b[400]; int n = tostr(vm, v, b, sizeof b);
    if (w >= 0) { Str *p = calloc(1, sizeof(Str) + n + 1); if (p) { p->gc.kind = V_STR; p->len = n; memcpy(p->s, b, n); num[w] = p; return v_str(p); } }
    return v_str(str_new(vm, b, n));
}
Str *str_cat(Vm *vm, Str *a, Str *b) { Str *s = str_new(vm, 0, (size_t)a->len + b->len); char *d = s->s; if (a->len + b->len <= 12) { for (uint32_t i = 0; i < a->len; i++) *d++ = a->s[i]; for (uint32_t i = 0; i < b->len; i++) *d++ = b->s[i]; return s; } memcpy(d, a->s, a->len); memcpy(d + a->len, b->s, b->len); return s; }

static Val conv(Vm *vm, Val v, int to) {
    switch (to) {
    case 0: case 1: v = v_real(v_num(vm, v)); break;
    case 2: case 15: v = v_i32((int32_t)v_int(vm, v)); break;
    case 3: v = v_i64(v_int(vm, v)); break;
    case 4: v = v_bool(v_true(v)); break;
    case 6: v = v_string(vm, v); break;
    }
    v.sz = TSZ[to]; return v;
}
static int isint(Val v) { return v.t == V_I32 || v.t == V_BOOL || v.t == V_I64; }
static int isnum(Val v) { return isint(v) || v.t == V_REAL || (v.t == V_OBJ && v.u.o->is_inst); }
int v_cmp(Vm *vm, Val a, Val b, int kind) {
    int c;                                                      /* -1, 0, 1; 2 = unordered */
    if (isnum(a) && isnum(b)) {
        if (isint(a) && isint(b)) { int64_t x = v_int(vm, a), y = v_int(vm, b); c = x < y ? -1 : x > y; }
        else { gm_real x = v_num(vm, a), y = v_num(vm, b), d = x - y; c = x == y ? 0 : d != d ? 2 : d < -vm->eps ? -1 : d > vm->eps ? 1 : 0; }
    } else if (a.t == V_STR && b.t == V_STR) { const uint8_t *p = (const uint8_t *)a.u.s->s, *q = (const uint8_t *)b.u.s->s; if (p == q) c = 0; else if (*p != *q) c = *p < *q ? -1 : 1; else { c = strcmp(a.u.s->s, b.u.s->s); c = c < 0 ? -1 : c > 0; } }
    else if (a.t != b.t) c = 2;
    else c = a.t == V_UNDEF ? 0 : a.t == V_ARR ? (a.u.a == b.u.a ? 0 : 2) : a.t == V_FUNC ? (a.u.f->base == b.u.f->base && a.u.f->self == b.u.f->self ? 0 : 2) : a.u.o == b.u.o ? 0 : 2;
    switch (kind) { case 1: return c == -1; case 2: return c == -1 || c == 0; case 3: return c == 0; case 4: return c != 0; case 5: return c == 0 || c == 1; case 6: return c == 1; }
    vm_err(vm, "bad comparison kind %d", kind); return 0;
}
static int restype(int op, int right, int left) {               /* 8.1: needed because dup counts bytes */
    if (right == 15) right = 2;
    if (left == 15) left = 2;
    if ((right == 6 || left == 6) && (op == 9 || op == 13 || op == 11 || (op >= 14 && op <= 16) || op == 19 || op == 20)) return 0;
    int rr = right == 5 ? 2 : right == 0 || right == 3, rl = left == 5 ? 2 : left == 0 || left == 3;
    return rr > rl ? right : rl > rr ? left : right < left ? right : left;
}
static Val arith(Vm *vm, int op, Val a, Val b) {
    if (a.t == V_REAL && b.t == V_REAL) switch (op) { case 12: return v_real(a.u.r + b.u.r); case 13: return v_real(a.u.r - b.u.r); case 8: return v_real(a.u.r * b.u.r); case 9: return v_real(a.u.r / b.u.r); }
    if (op == 12 && a.t == V_STR && b.t == V_STR) return v_str(str_cat(vm, a.u.s, b.u.s));
    if (op == 12 && (a.t == V_STR || b.t == V_STR)) vm_err(vm, "cannot add %s and %s", vm_typename(a), vm_typename(b));
    int ii = isint(a) && isint(b), l64 = a.t == V_I64 || b.t == V_I64;
    if (op == 9) {
        if (a.t == V_I64 && b.t == V_I64) { if (!b.u.l) vm_err(vm, "integer division by zero"); return v_i64(b.u.l == -1 ? (int64_t)-(uint64_t)a.u.l : a.u.l / b.u.l); }
        return v_real(v_num(vm, a) / v_num(vm, b));
    }
    if (op == 10 || op == 11) {                                 /* small whole numbers without 64-bit or soft-float work */
        int32_t x, y; if (small(&a, &x) && small(&b, &y) && y > 0 && (op == 10 || ii || (x > 0 && (gm_real)x == v_num(vm, a) && (gm_real)y == v_num(vm, b)))) { x = op == 10 ? x / y : x % y; return ii ? v_i32(x) : v_real((gm_real)x); }
    }
    if (op == 11 && !ii) { gm_real y = v_num(vm, b); if (y == 0) vm_err(vm, "mod by zero"); 
#ifdef GM_REAL32
        return v_real(fmodf(v_num(vm, a), y)); }
#else
        return v_real(fmod(v_num(vm, a), y)); }
#endif
    if (!ii && (op == 8 || op == 12 || op == 13)) { gm_real x = v_num(vm, a), y = v_num(vm, b); return v_real(op == 8 ? x*y : op == 12 ? x+y : x-y); }
    int64_t x = v_int(vm, a), y = v_int(vm, b), r = 0;
    switch (op) {
    case 8: if (!l64) { r = x * y; break; } r = (int64_t)((uint64_t)x * (uint64_t)y); break;
    case 12: r = (int64_t)((uint64_t)x + (uint64_t)y); break;
    case 13: r = (int64_t)((uint64_t)x - (uint64_t)y); break;
    case 10: case 11: if (!y) vm_err(vm, "%s by zero", op == 10 ? "div" : "mod"); r = y == -1 ? (op == 10 ? (int64_t)-(uint64_t)x : 0) : op == 10 ? x / y : x % y; if (!ii) return v_real((gm_real)r); break;
    case 14: r = x & y; break; case 15: r = x | y; break; case 16: r = x ^ y; break;
    case 19: r = y < 0 || y > 63 ? 0 : (int64_t)((uint64_t)x << y); l64 = 1; break;
    case 20: r = y < 0 ? 0 : x >> (y > 63 ? 63 : y); l64 = 1; break;
    }
    if (op >= 14 && op <= 16 && a.t == V_BOOL && b.t == V_BOOL) return v_bool(r != 0);
    if (l64 || !ii) return v_i64(r);
    return r == (int32_t)r ? v_i32((int32_t)r) : v_real((gm_real)r);
}

/* ---------- instances ---------- */
int obj_is(Gm *g, int o, int want) { for (; o >= 0; o = g->obj[o].parent) if (o == want) return 1; return 0; }
int inst_collect(Vm *, int obj, Obj **out); void inst_changed(Vm *);
/* dead: 1 = removed for good, 2 = switched off and may come back, so it keeps its place */
static inline Obj *listed(Vm *vm, int32_t id) { Obj *o = vm->byid[id - ID0]; return o && o->dead != 1 ? o : 0; }      /* its object is right: inst_changed() makes the lists again */
static void enlist(Vm *vm, int obj, int32_t id) {
    for (int p = obj; p >= 0; p = vm->g->obj[p].parent) {
        IdList *l = &side.ol[p]; if (l->n * 2 >= l->cap) inst_collect(vm, p, 0);
        if (l->n * 4 >= l->cap) { int c = l->cap ? l->cap * 2 : 8; int32_t *q = realloc(l->id, c * sizeof *q); if (!q) vm_err(vm, "out of memory"); l->id = q; l->cap = c; }
        l->id[l->n++] = id;
    }
    side.seen[id - ID0] = 1;
}
static void relist(Vm *vm) {
    side.stale = 0; for (int i = 0; i < side.nol; i++) side.ol[i].n = side.ol[i].head = 0; if (side.nseen) memset(side.seen, 0, side.nseen);
    for (int i = 0; i < vm->ninst; i++) if (vm->inst[i]->dead != 1) enlist(vm, vm->inst[i]->obj, vm->inst[i]->iid);
}
static inline void fresh(Vm *vm) { if (side.stale) relist(vm); }
unsigned d8_epoch;
void inst_changed(Vm *vm) { (void)vm; side.stale = 1; d8_epoch++; }        /* call after giving an instance another object */
Obj *inst_find(Vm *vm, int64_t n) {                             /* id, or first instance of an object */
    if (n >= ID0) { int64_t i = n - ID0; Obj *o = i < vm->nbyid ? vm->byid[i] : 0; return o && !o->dead ? o : 0; }
    if (n < 0) return 0;
    fresh(vm); if (n >= side.nol) return 0;
    IdList *l = &side.ol[n];
    for (int i = l->head; i < l->n; i++) { Obj *o = listed(vm, l->id[i]); if (o && !o->dead) return o; if (!o && i == l->head) l->head++; }
    return 0;
}
int inst_collect(Vm *vm, int obj, Obj **out) {                  /* returns how many; out = 0 only counts. vm->ninst places are always enough */
    fresh(vm); if (obj < 0 || obj >= side.nol) return 0;
    IdList *l = &side.ol[obj]; int k = 0, n = 0;                /* drops removed instances from the list on the way */
    for (int i = l->head; i < l->n; i++) { int32_t id = l->id[i]; Obj *o = listed(vm, id); if (!o) continue; if (k != i) l->id[k] = id; k++; if (!o->dead) { if (out) out[n] = o; n++; } }
    l->n = k; l->head = 0; return n;
}
void (*vm_breath)(void), (*vm_drawing)(int);
Obj *inst_new(Vm *vm, int obj, double x, double y, int depth, int32_t id) {
    if (vm_breath) vm_breath();
    Gm *g = vm->g; if (obj < 0 || obj >= g->nobj) vm_err(vm, "no such object (%d)", obj);
    Object *O = &g->obj[obj]; Obj *o = obj_new(vm); o->is_inst = 1; o->obj = obj; o->bv = bv_new((vm->nbv * sizeof(Val) + 63) & ~(size_t)63); if (!o->bv) vm_err(vm, "out of memory"); memset(o->bv, 0, vm->nbv * sizeof(Val));
    if (id < 0) id = (int32_t)(g->next_id < ID0 ? (g->next_id = ID0) : g->next_id);
    if (id < ID0 || id - ID0 > 50000000) vm_err(vm, "bad instance id %d", id);
    if ((uint32_t)id >= g->next_id) g->next_id = id + 1;
    o->iid = id; int k = id - ID0;
    if (k >= vm->nbyid) { int n = vm->nbyid ? vm->nbyid : 1024; while (n <= k) n *= 2; Obj **q = realloc(vm->byid, n * sizeof(Obj *)); if (!q) vm_err(vm, "out of memory"); vm->byid = q; memset(vm->byid + vm->nbyid, 0, (n - vm->nbyid) * sizeof(Obj *)); vm->nbyid = n; }
    vm->byid[k] = o;
    if (!side.ol) { side.ol = calloc(g->nobj, sizeof(IdList)); if (!side.ol) vm_err(vm, "out of memory"); side.nol = g->nobj; }
    if (side.nseen < vm->nbyid) { uint8_t *p = realloc(side.seen, vm->nbyid); if (!p) vm_err(vm, "out of memory"); side.seen = p; memset(p + side.nseen, 0, vm->nbyid - side.nseen); side.nseen = vm->nbyid; }
    if (side.seen[k]) { vm->byid[k] = 0; relist(vm); vm->byid[k] = o; }      /* a room brings an id back: forget its earlier place */
    fresh(vm); enlist(vm, obj, id);
    if (vm->ninst == vm->capinst) { int n = vm->capinst ? vm->capinst * 2 : 256; Obj **q = realloc(vm->inst, n * sizeof(Obj *)); if (!q) vm_err(vm, "out of memory"); vm->inst = q; vm->capinst = n; }
    vm->inst[vm->ninst++] = o;
    for (int i = 0; i < I_phy_active; i++) o->bv[i] = v_real(0);
    SETV(x, x); SETV(y, y); SETV(xprevious, x); SETV(yprevious, y); SETV(xstart, x); SETV(ystart, y); SETV(gravity_direction, 270); SETV(image_speed, 1); SETV(image_xscale, 1); SETV(image_yscale, 1); SETV(image_alpha, 1);
    SETV(image_blend, 0xFFFFFF); SETV(sprite_index, O->sprite); SETV(mask_index, O->mask); SETV(depth, depth); SETV(visible, O->visible); SETV(solid, O->solid); SETV(persistent, O->persistent); SETV(id, id); SETV(object_index, obj); SETV(layer, -1); SETV(path_index, -1); SETV(path_scale, 1); SETV(timeline_index, -1); SETV(timeline_speed, 1);
    Arr *al = arr_new(vm, 12); al->owned = 1; for (int i = 0; i < 12; i++) al->v[i] = v_real(-1);
    o->bv[I_alarm] = v_arr(al); return o;
}
static const uint8_t EASY[I_COUNT] = {                          /* writing these has no side effect */
    [I_x] = 1, [I_y] = 1, [I_xprevious] = 1, [I_yprevious] = 1, [I_xstart] = 1, [I_ystart] = 1, [I_gravity] = 1, [I_gravity_direction] = 1, [I_friction] = 1, [I_image_index] = 1, [I_image_speed] = 1, [I_image_xscale] = 1, [I_image_yscale] = 1,
    [I_image_angle] = 1, [I_image_alpha] = 1, [I_image_blend] = 1, [I_sprite_index] = 1, [I_mask_index] = 1, [I_depth] = 1, [I_visible] = 1, [I_solid] = 1, [I_persistent] = 1,
    [I_timeline_index] = 1, [I_timeline_position] = 1, [I_timeline_speed] = 1, [I_timeline_running] = 1, [I_timeline_loop] = 1 };
static void computed(Vm *vm, Obj *o, int i) {                   /* variables worked out from others when read */
    if (i >= I_phy_active) { o->bv[i] = phys_get(vm, o, i); return; }
    if (i != I_image_number && (i < I_sprite_width || i > I_bbox_bottom)) return;
    int si = (int)R(o, I_sprite_index); Sprite *s = si >= 0 && si < vm->g->nspr ? &vm->g->spr[si] : 0;
    gm_real v = 0, xs = R(o, I_image_xscale), ys = R(o, I_image_yscale);
    switch (i) {
    case I_sprite_width: v = s ? s->w * xs : 0; break; case I_sprite_height: v = s ? s->h * ys : 0; break; case I_image_number: v = s ? s->nframes : 0; break;
    case I_sprite_xoffset: v = s ? s->ox * xs : 0; break; case I_sprite_yoffset: v = s ? s->oy * ys : 0; break;
    default: { double b[4]; inst_bbox(vm, o, b); v = (gm_real)b[i == I_bbox_left ? 0 : i == I_bbox_top ? 1 : i == I_bbox_right ? 2 : 3]; }
    }
    o->bv[i] = v_real((gm_real)v);
}
/* sine and cosine of degrees. The 32-bit build uses only +, - and *, so every CPU gives the same bits */
#ifdef GM_REAL32
static gm_real turn(gm_real d, int quarter) {
    if (!(d > -1e6f && d < 1e6f)) return (gm_real)(quarter ? cos((double)d * DEG) : sin((double)d * DEG));
    int q = (int)(d * (1 / 90.0f) + (d < 0 ? -0.5f : 0.5f)); gm_real t = (d - (gm_real)(q * 90)) * (gm_real)DEG, u = t * t, v; q += quarter;
    if (q & 1) v = 1 + u * (-0.5f + u * (1 / 24.0f + u * (-1 / 720.0f + u * (1 / 40320.0f))));
    else v = t + t * u * (-1 / 6.0f + u * (1 / 120.0f + u * (-1 / 5040.0f + u * (1 / 362880.0f))));
    return q & 2 ? -v : v;
}
gm_real vm_sind(gm_real d) { return turn(d, 0); }
gm_real vm_cosd(gm_real d) { return turn(d, 1); }
#define SQRT sqrtf
#define ATAN2 atan2f
#else
gm_real vm_sind(gm_real d) { return sin(d * DEG); }
gm_real vm_cosd(gm_real d) { return cos(d * DEG); }
#define SQRT sqrt
#define ATAN2 atan2
#endif
void vm_stored(Vm *vm, Obj *o, int ibv, int gbv) {          /* side effects of writing a built-in */
    if (gbv == G_room) { vm->room_next = (int)v_int(vm, vm->gv[G_room]); vm->gv[G_room] = v_real(vm->room); }
    if (!o || !o->is_inst) return;
    if (ibv >= I_phy_active) { phys_set(vm, o, ibv); return; }
    if (ibv == I_speed || ibv == I_direction) { gm_real s = R(o, I_speed), d = R(o, I_direction); SETV(hspeed, s * vm_cosd(d)); SETV(vspeed, -s * vm_sind(d)); }
    else if (ibv == I_hspeed || ibv == I_vspeed) { gm_real h = R(o, I_hspeed), v = R(o, I_vspeed); SETV(speed, SQRT(h*h + v*v)); if (h || v) { gm_real d = ATAN2(-v, h) / (gm_real)DEG; SETV(direction, d < 0 ? d + 360 : d); } }
    else if (ibv == I_id) SETV(id, o->iid);
    else if (ibv == I_object_index) SETV(object_index, o->obj);
}

/* ---------- running code ----------
 * One frame on the value stack: arguments (16 or more), 4 slots of local names, 16 local values, then the working stack.
 * Arguments that were not given are cleared only when a script touches them. Locals move to the heap after 12 names. */
enum { LSLOTS = 16, LKEYS = LSLOTS * sizeof(int32_t) / sizeof(Val) };
typedef struct Env { struct Env *up; Obj *self, *other; int n, i; int *ob; unsigned epoch; Obj *l[]; } Env;      /* ob: the object of each in l when the loop began, right while epoch is d8_epoch; 0 = not noted */
typedef struct Fr { Obj *self, *other; Method *fn; Val *arg; int argc, argset; VarMap loc; int32_t *lk; Val *lo, *hi;
    Env *env, *floor; int ne; Val ret;                          /* open with loops; floor: the newest one that a try block must leave alone */
    struct Fr *up; Code *c; uint32_t pc; Val *sp; int lvl, skip, pend; struct Dc *dc; uint32_t ops, lim, full, nb; int pushes, type, sub, own; uint64_t done; struct Slot *back; Val *out, *ra; Val exc; } Fr;    /* ops + done: instructions so far, lim: when to look at the limit, nb: built-in calls; back, out, ra: where fast() goes on afterwards, and where the result goes; pushes: 1 = keep the result, 256 = an event: put type, sub, own back */
      /* lo, hi: working stack limits */
typedef struct { VarMap *m; Obj *o; int all; } Tgt;             /* all: object index, so a write goes to every instance */

static __attribute__((noinline)) Val *loc_put(Fr *f, int k) {
    VarMap *m = &f->loc;
    if (!m->cap) { m->cap = LSLOTS; m->k = f->lk; m->v = (Val *)f->lk + LKEYS; memset(m->k, -1, LSLOTS * sizeof(int32_t)); }
    Val *p = map_find(m, k); if (p) return p;
    if (m->k == f->lk && m->n * 4 >= m->cap * 3) {
        VarMap o = *m; *m = (VarMap){0};
        for (int i = 0; i < o.cap; i++) if (o.k[i] >= 0) *map_put(m, o.k[i]) = o.v[i];
    }
    p = map_put(m, k); *p = V_U; return p;
}
static inline Val *argref(Fr *f, int i) { while (f->argset <= i) f->arg[f->argset++] = V_U; return &f->arg[i]; }

static __attribute__((noinline)) Method *statics_of(Vm *vm, Fr *f) {        /* whose static variables these are: the function's, or those of an event of an object */
    if (f->fn) return f->fn->base; int i = (int)(f->c - vm->g->code);
    if (!vm->cobj && !(vm->cobj = calloc((size_t)vm->g->ncode + 1, sizeof *vm->cobj))) vm_err(vm, "out of memory");
    if (!vm->cobj[i]) { Method *m = method_new(vm); m->code = i; m->builtin = -1; vm->cobj[i] = m; } return vm->cobj[i]->base;
}
static Tgt target(Vm *vm, Fr *f, Val v) {
    Tgt t = { 0, 0, -1 };
    if (v.t == V_OBJ) t.o = v.u.o;
    else if (v.t == V_FUNC) { Method *b = v.u.f->base; if (!b->statics) b->statics = obj_new(vm); t.o = b->statics; }
    else {
        int32_t s; int64_t n = small(&v, &s) ? s : v_int(vm, v);
        switch (n) {
        case -1: t.o = f->self; break; case -2: t.o = f->other; break; case -5: t.o = vm->global; break; case -6: case -15: t.o = f->self; break;
        case -7: t.m = &f->loc; return t;
        case -16: { Method *b = statics_of(vm, f); if (!b->statics) b->statics = obj_new(vm); t.o = b->statics; break; }
        default: t.o = inst_find(vm, n); if (!t.o && n >= ID0 && n - ID0 < vm->nbyid) t.o = vm->byid[n - ID0];       /* removed or switched off: its variables stay until the end of the step */
            if (n >= 0 && n < ID0) t.all = (int)n; if (!t.o && t.all < 0) vm_err(vm, "instance %lld does not exist", (long long)n);
        }
    }
    if (t.o) t.m = &t.o->m;
    return t;
}
static Tgt target_of(Vm *vm, Fr *f, int n, int name) { if (n == -6 && vm->ni[name].gbv >= 0) return (Tgt){ &vm->global->m, vm->global, -1 }; return target(vm, f, v_i32(n)); }      /* -6: a built-in variable, also where self is a struct */
static Val *vref(Vm *vm, Fr *f, Tgt t, int name, int create) {
    if (t.m == &f->loc) return create ? loc_put(f, name) : map_get(t.m, name);
    NameInfo ni = vm->ni[name];
    if (ni.arg >= 0 && ni.arg < 16) return argref(f, ni.arg);
    if (ni.gbv >= 0 && (!t.o || t.o->is_inst || t.o == vm->global)) { if (ni.gbv == G_argument_count) vm->gv[ni.gbv] = v_real(f->argc); return &vm->gv[ni.gbv]; }
    if (!t.o) { if (create) vm_err(vm, "variable %s has no instance to belong to", vm->g->names[name]); return 0; }
    if (ni.ibv >= 0 && t.o->is_inst) { if (ni.ibv == I_alarm) ALARMED(t.o); if (create) WROTE(t.o, ni.ibv); computed(vm, t.o, ni.ibv); return &t.o->bv[ni.ibv]; }
    if (create) return map_put(t.m, name);
    for (Obj *o = t.o; o; o = o->ctor ? o->ctor->base->statics : 0) { Val *p = map_get(&o->m, name); if (p) return p; }   /* struct, then its constructor's statics */
    return 0;
}
/* the common cases of target + vref for reading: an existing variable that needs no work. 0 = use the full path */
static inline __attribute__((always_inline)) Val *plain(Vm *vm, Fr *f, const NameInfo *q, int name, int scope) {
    Obj *o;
    switch (scope) {
    case -7: return map_find(&f->loc, name);
    case -1: o = f->self; break;
    case -5: o = vm->global; break;
    case -6: case -15:
        o = f->self;
        if (q->arg >= 0) return q->arg < f->argset && q->arg < 16 ? &f->arg[q->arg] : 0;
        if (q->gbv >= 0) return q->gbv != G_argument_count && (scope == -6 || (o && o->is_inst)) ? &vm->gv[q->gbv] : 0;
        break;
    default: return 0;
    }
    if (!o || q->gbv >= 0 || q->arg >= 0) return 0;
    if (q->ibv >= 0 && o->is_inst) { if (q->ibv == I_alarm) ALARMED(o); return (q->ibv < I_sprite_width || q->ibv > I_bbox_bottom) && q->ibv != I_image_number && q->ibv < I_phy_active ? &o->bv[q->ibv] : 0; }
    return map_find(&o->m, name);
}
static Val *item(Vm *vm, Arr *a, int64_t i, int create) {       /* 8.4: before 2.3 the index is row * 32000 + column */
    if (i < 0) vm_err(vm, "array index %lld is negative", (long long)i);
    if (i >= 32000 && !vm->g->v23) {
        if (i >= 32000 * (int64_t)100000) vm_err(vm, "array index %lld is out of range", (long long)i);
        int r = (int)(i / 32000) - 1; i %= 32000;
        if (r >= a->nrow) { if (!create) vm_err(vm, "array row %d does not exist", r + 1); a->row = realloc(a->row, (r+1) * sizeof(Arr *)); if (!a->row) vm_err(vm, "out of memory"); memset(a->row + a->nrow, 0, (r + 1 - a->nrow) * sizeof(Arr *)); a->nrow = r + 1; }
        if (!a->row[r]) { if (!create) vm_err(vm, "array row %d does not exist", r + 1); a->row[r] = arr_new(vm, 0); }
        a = a->row[r];
    }
    if (i >= a->n) { if (!create) vm_err(vm, "array index %lld out of range (length %d)", (long long)i, a->n); arr_grow(vm, a, (int)(i > 16000000 ? 16000001 : i + 1)); }
    return &a->v[i];
}
static Arr *arr_copy(Vm *vm, Arr *s) {
    Arr *a = arr_new(vm, s->n); if (s->n) memcpy(a->v, s->v, s->n * sizeof(Val));
    if (s->nrow) { a->row = calloc(s->nrow, sizeof(Arr *)); if (!a->row) vm_err(vm, "out of memory"); a->nrow = s->nrow; for (int i = 0; i < s->nrow; i++) if (s->row[i]) a->row[i] = arr_copy(vm, s->row[i]); }
    return a;
}
static Val keep(Vm *vm, Val v) {                                /* value as it is held in a variable */
    if (v.t == V_I32) v = v_real((gm_real)v.u.i);
    else if (v.t == V_ARR) { if (vm->g->cow && v.u.a->owned) v.u.a = arr_copy(vm, v.u.a); v.u.a->owned = 1; }
    v.sz = 16; return v;
}
static inline void put(Val *p, const Val *v) {                  /* keep() for a value that is not an array */
    if (v->t == V_I32) { p->t = V_REAL; p->u.r = (gm_real)v->u.i; } else *p = *v;
    p->sz = 16;
}
static __attribute__((noreturn, noinline)) void stack_err(Vm *vm, int over) { vm_err(vm, over ? "stack overflow" : "stack underflow"); }
#define HAVE(n) do { if (sp - (n) < f.lo) stack_err(vm, 0); } while (0)
#define ROOM() do { if (sp >= f.hi) stack_err(vm, 1); } while (0)
static Val take(Vm *vm, Fr *f, Val **sp) { if (*sp <= f->lo) stack_err(vm, 0); return *--*sp; }
static Val popinst(Vm *vm, Fr *f, Val **sp) { Val v = take(vm, f, sp); if (v.t == V_I32 && v.u.i == -9) v = take(vm, f, sp); return v; }

static Arr *arrvar(Vm *vm, Fr *f, Tgt t, int name, int create) {
    Val *p = vref(vm, f, t, name, create); if (!p) vm_err(vm, "variable %s is not set", vm->g->names[name]);
    if (p->t != V_ARR && !create && vm->ni[name].ibv >= I_phy_collision_x && t.m != &f->loc) return phys_list(vm, vm->ni[name].ibv).u.a;
    if (p->t != V_ARR) { if (!create) vm_err(vm, "variable %s is not an array", vm->g->names[name]); Arr *a = arr_new(vm, 0); *p = v_arr(a); a->owned = 1; }
    return p->u.a;
}
static void store1(Vm *vm, Fr *f, Tgt t, int name, int isarr, int64_t idx, Val v) {
    Val k = keep(vm, v);
    /* D4: GameMaker emits indexed operations for the single room-wide enable flag. */
    if(isarr && idx==0 && vm->ni[name].gbv==G_view_enabled && t.m!=&f->loc) isarr=0;
    if (isarr) *item(vm, arrvar(vm, f, t, name, 1), idx, 1) = k; else *vref(vm, f, t, name, 1) = k;
    if (t.m != &f->loc && (vm->ni[name].ibv >= 0 || vm->ni[name].gbv >= 0)) vm_stored(vm, t.o, vm->ni[name].ibv, vm->ni[name].gbv);
}
static void store(Vm *vm, Fr *f, Tgt t, int name, int isarr, int64_t idx, Val v) {
    if (isarr && vm->ni[name].arg == 100) { if (idx < 0 || idx >= (f->argc > 16 ? f->argc : 16)) vm_err(vm, "argument[%lld] does not exist", (long long)idx); *argref(f, (int)idx) = v; return; }
    if (t.all < 0) { store1(vm, f, t, name, isarr, idx, v); return; }
    if (vm->ni[name].gbv >= 0) { if (t.o) store1(vm, f, t, name, isarr, idx, v); return; }
    fresh(vm); if (t.all >= side.nol) return;                   /* nothing was ever created from it */
    for (int i = 0; i < side.ol[t.all].n; i++) { Obj *o = vm->byid[side.ol[t.all].id[i] - ID0]; if (!o || o->dead) continue; t.o = o; t.m = &o->m; store1(vm, f, t, name, isarr, idx, v); }
}

/* full versions of variable push and pop; vm_exec handles the common cases itself */
static D6_HOT Val *push_var(Vm *vm, Fr *fr, Val *sp, uint32_t w, uint32_t v32) {
    Gm *g = vm->g; int op = w >> 24, ex = (int16_t)w, name = v32 & 0x7FFFFFF, rt = v32 >> 24 & 0xF8, isarr = 0; int64_t idx = 0; Tgt t; Val v;
    int whole = op != 0xC0 && (rt == 0x10 || rt == 0x90);
    if (rt == 0 || ((rt == 0x10 || rt == 0x90) && !whole)) { isarr = 1; idx = v_int(vm, take(vm, fr, &sp)); t = target(vm, fr, popinst(vm, fr, &sp)); }
    else if (rt == 0x80) t = target(vm, fr, popinst(vm, fr, &sp));
    else if (rt == 0xE0) t = target(vm, fr, v_i32(ID0 + (w & 0xFFFF)));
    else if (op == 0xC0 && ex == -9) t = target(vm, fr, take(vm, fr, &sp));
    else t = target_of(vm, fr, op == 0xC1 ? -7 : op == 0xC2 ? -5 : op == 0xC3 ? -6 : ex, name);
    if (isarr && vm->ni[name].arg == 100) { if (idx < 0 || idx >= fr->argc) vm_err(vm, "argument[%lld] was not given", (long long)idx); v = *argref(fr, (int)idx); }
    else {
        Val *p;
        if(isarr && rt==0 && (idx==0 || idx==1) && vm->ni[name].gbv==G_view_enabled && t.m!=&fr->loc) p=&vm->gv[G_view_enabled];
        else if (isarr) p = item(vm, arrvar(vm, fr, t, name, rt == 0x90), idx, rt == 0x90);
        else { p = vref(vm, fr, t, name, whole && rt == 0x90); static const Val none = { .t = V_UNDEF }; if (!p && !strncmp(fr->c->name, "gml_RoomCC_", 11)) p = (Val *)&none;       /* a door to a room that was removed: harmless until it is used */
            if (!p) vm_err(vm, "variable %s is not set before it is read", g->names[name]); }
        if (rt == 0x90 && p->t != V_ARR) { Arr *a = arr_new(vm, 0); *p = v_arr(a); a->owned = 1; }
        v = *p;
    }
    if (sp >= fr->hi) stack_err(vm, 1);
    v.sz = 16; *sp++ = v; return sp;
}
static D6_HOT Val *pop_var(Vm *vm, Fr *fr, Val *sp, uint32_t w, uint32_t v32) {
    int t1 = w >> 16 & 15, ex = (int16_t)w, name = v32 & 0x7FFFFFF, rt = v32 >> 24 & 0xF8;
    if (rt == 0 || rt == 0x80) {
        Val v = V_U; int64_t idx = 0; if (t1 == 2) v = take(vm, fr, &sp);
        if (rt == 0) idx = v_int(vm, take(vm, fr, &sp));
        Val in = popinst(vm, fr, &sp); if (t1 != 2) v = take(vm, fr, &sp);
        store(vm, fr, target(vm, fr, in), name, rt == 0, idx, v);
    } else { Val in = ex == -9 ? take(vm, fr, &sp) : v_i32(rt == 0xE0 ? ID0 + (int)(w & 0xFFFF) : ex); Val v = take(vm, fr, &sp); store(vm, fr, rt != 0xE0 && ex == -6 ? target_of(vm, fr, -6, name) : target(vm, fr, in), name, 0, 0, v); }
    return sp;
}
static __attribute__((noinline)) Val *dup_swap(Vm *vm, Fr *fr, Val *top, uint32_t w) {     /* 8.6: sizes are in bytes, slots carry their size */
    int e = w & 0xFFFF, t1 = w >> 16 & 15, lo = e & 0x7FF, hi = e >> 11 & 15, u = t1 == 15 ? 16 : TSZ[t1], T = (t1 == 15 ? hi : lo) * u, Bt = (t1 == 15 ? lo : hi) * u; if (!T) return top;
    Val *a = top; int n = 0; while (n < T && a > fr->lo) n += (--a)->sz;
    Val *b = a; int m = 0; while (m < Bt && b > fr->lo) m += (--b)->sz;
    if (n != T || m != Bt) vm_err(vm, "dup swap does not match the stack (%d/%d, %d/%d)", n, T, m, Bt);
    int nt = (int)(top - a), nb = (int)(a - b); if (nt + nb > 64) vm_err(vm, "dup swap too large");
    if (top + nb > fr->hi) stack_err(vm, 1);
    memcpy(top, b, nb * sizeof(Val)); memmove(b, a, nt * sizeof(Val)); memcpy(b + nt, top, nb * sizeof(Val)); return top;
}

Val vm_call(Vm *vm, Method *m, Obj *self, Obj *other, int argc, Val *argv) {
    if (m->bound) { other = self; self = m->self; }
    if (m->builtin >= 0) { Obj *s = vm->cur_self, *o = vm->cur_other; vm->cur_self = self; vm->cur_other = other; vm->nbuiltin++; Val r = vm_builtin_call(vm, m->builtin, argc, argv); vm->cur_self = s; vm->cur_other = o; return r; }
    if (m->code < 0) return v_real(0);
    return vm_exec(vm, m->code, m, self, other, argc, argv);
}
Method *vm_method(Vm *vm, int fi) {
    if (!vm->fobj[fi]) { Method *m = method_new(vm); m->code = vm->g->func[fi].code; m->builtin = vm->g->func[fi].builtin; vm->fobj[fi] = m; }
    return vm->fobj[fi];
}

static __attribute__((noinline)) Env *with_start(Vm *vm, Fr *f, Val v) {
    int32_t s; int64_t n = v.t == V_OBJ ? 0 : v.t == V_UNDEF ? -4 : small(&v, &s) ? s : v_int(vm, v); int all = v.t != V_OBJ && (n == -3 || (n >= 0 && n < ID0));
    if (all) fresh(vm);
    int max = !all ? 1 : n == -3 ? vm->ninst : inst_living_of(vm, (int)n, 0, 0, 1);     /* the same call as below: it also lists the dead that are not swept yet */
    int noted = all && n >= 0 && max > 8; Env *e = malloc(sizeof(Env) + (max + 1) * (sizeof(Obj *) + (noted ? sizeof(int) : 0))); if (!e) vm_err(vm, "out of memory");
    e->self = f->self; e->other = f->other; e->n = e->i = 0; e->ob = 0; Obj *o = 0;
    if (v.t == V_OBJ) o = v.u.o;
    else if (n == -1) o = f->self; else if (n == -2) o = f->other; else if (n == -5) o = vm->global; else if (n >= ID0) o = inst_find(vm, n);
    else if (n == -3) { for (int i = 0; i < vm->ninst; i++) if (!vm->inst[i]->dead) e->l[e->n++] = vm->inst[i]; }
    else if (all) { if (noted) e->ob = (int *)(void *)(e->l + max + 1); e->n = inst_living_of(vm, (int)n, e->l, e->ob, 1); e->epoch = d8_epoch; while (e->i < e->n && e->l[e->i]->dead) e->i++; if (e->i == e->n) e->i = e->n = 0; }
    if (o) e->l[e->n++] = o;
    return e;
}

static inline uint32_t word(const uint8_t *p) { uint32_t w; memcpy(&w, __builtin_assume_aligned(p, 4), 4); return w; }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define W(o) word(B + (o))                                      /* the loader checked that code is 4-byte aligned */
#else
#define W(o) ((uint32_t)(B[o] | B[(o)+1] << 8 | B[(o)+2] << 16 | (uint32_t)B[(o)+3] << 24))
#endif
/* operand bytes that follow an instruction word (7.1) */
#define OPERAND(n) do { if (len - pc < (n)) goto cut; v32 = W(pc); pc += (n); } while (0)
#define JUMP(from, w) ((from) + (uint32_t)(((int32_t)((w) << 9) >> 9) * 4))
#define NUM(v) ((v)->t == V_REAL ? (v)->u.r : (gm_real)(v)->u.i)       /* for V_REAL, V_I32, V_BOOL */
#define ISNUM(v) ((1u << V_REAL | 1u << V_I32 | 1u << V_BOOL) >> (v)->t & 1)
#define LIKELY(x) __builtin_expect(!!(x), 1)

/* ---------- try, catch and finally (8.11) ----------
 * run() works on one code entry. The part between try and its end runs in a second run() inside guard(), which is where an error
 * lands; the frame *fp is shared, so locals keep their values. run() returns 1 when the entry is finished, 0 at the end of the try part. */
static int run(Vm *vm, Fr *fp, uint32_t pc, Val *sp);
static inline Val fnone(void) { Val v; v.t = V_UNDEF; v.sz = 16; v.u.l = 0; return v; }
static inline Method *asfn(Val v) { return v.u.f; }
static inline Val fnval(Method *m) { Val v; v.t = V_FUNC; v.sz = 4; v.u.l = 0; v.u.f = m; return v; }
static void drop(Env **e, Env *stop) { while (*e != stop) { Env *x = *e; *e = x->up; free(x); } }
static void leave(Fr *f) { drop(&f->env, 0); if (f->loc.k != f->lk) { free(f->loc.k); free(f->loc.v); } f->loc = (VarMap){0}; f->floor = 0; f->ne = f->lvl = f->skip = f->pend = 0; f->done = 0; }
Val vm_caught(Vm *vm) {                                     /* what the catch block receives */
    Val v = vm->thrown; vm->thrown = V_U; if (vm->throwing) { vm->throwing = 0; return v; }
    const char *m = strstr(vm->err, ": "); m = m ? m + 2 : vm->err; Obj *o = obj_new(vm); static const char *k[] = { "message", "longMessage", "script", "stacktrace" };
    for (int i = 0; i < 4; i++) { const char *t = i == 0 ? m : i == 1 ? vm->err : vm->cur_code ? vm->cur_code : ""; Val s = v_str(str_new(vm, t, strlen(t))); if (i == 3) { Arr *a = arr_new(vm, 1); a->owned = 1; a->v[0] = s; s = v_arr(a); } s.sz = 16; *map_put(&o->m, name_id(vm, k[i])) = s; }
    return v_obj(o);
}
static int unhooks(Vm *vm, Code *c, uint32_t pc) {              /* does the code at pc begin by removing its handler? */
    Gm *g = vm->g; const uint8_t *B = gm_at(g, c->base);
    for (int i = 0; i < 3 && pc + 8 <= c->len; i++) { uint32_t w, v; memcpy(&w, B + pc, 4); memcpy(&v, B + pc + 4, 4); if (w >> 24 == 0xD9) return v < (uint32_t)g->nfunc && g->func[v].code == F_UNHOOK; pc += w >> 24 == 0x45 && (w >> 16 & 15) != 15 ? 8 : 4; }
    return 0;
}
static __attribute__((noinline)) int guard(Vm *vm, Fr *fp, uint32_t pc, Val *base, int32_t cat, int32_t fin) {
    struct { jmp_buf jb; Obj *self, *other, *fs, *fo; Method *fn; Env *floor; int depth, type, sub, own, lvl, skip; const char *code; uint32_t ops, lim; uint64_t done; } k;
    memcpy(&k.jb, &vm->jb, sizeof k.jb); k.self = vm->cur_self; k.other = vm->cur_other; k.fs = fp->self; k.fo = fp->other; k.fn = vm->cur_fn; k.floor = fp->floor; k.depth = vm->depth; k.type = vm->ev_type; k.sub = vm->ev_sub; k.own = vm->ev_owner; k.lvl = fp->lvl; k.skip = fp->skip; k.code = vm->cur_code; k.ops = fp->ops; k.lim = fp->lim; k.done = fp->done; fp->ops = 0; fp->done = 0; fp->lim = vm->oplimit > 1u << 30 ? 1u << 30 : (uint32_t)vm->oplimit;
    if (++vm->depth > VM_DEPTH) vm_err(vm, "calls are nested too deep");
    if (!setjmp(vm->jb)) { fp->lvl++; fp->skip = 0; fp->floor = fp->env; int r = run(vm, fp, pc, base + 1); memcpy(&vm->jb, &k.jb, sizeof k.jb); vm->depth = k.depth; fp->lvl = k.lvl; fp->skip = k.skip; fp->floor = k.floor; fp->ops = k.ops; fp->lim = k.lim; fp->done = k.done; return r; }
    memcpy(&vm->jb, &k.jb, sizeof k.jb); if (vm->fatal || (cat < 0 && fin < 0)) longjmp(vm->jb, 1);
    fp->ops = k.ops; fp->lim = k.lim; fp->done = k.done;
    while (vm->top && vm->top != fp) { Fr *x = vm->top; vm->top = x->up; leave(x); } scrub = 0;
    drop(&fp->env, fp->floor); fp->ne = 0; for (Env *e = fp->env; e; e = e->up) fp->ne++;
    fp->floor = k.floor; fp->self = k.fs; fp->other = k.fo; fp->lvl = k.lvl; fp->skip = k.skip; vm->cur_self = k.self; vm->cur_other = k.other; vm->cur_fn = k.fn; vm->depth = k.depth; vm->ev_type = k.type; vm->ev_sub = k.sub; vm->ev_owner = k.own;
    Val v = vm_caught(vm); vm->cur_code = k.code; v.sz = 16; fp->pc = (uint32_t)(cat >= 0 ? cat : fin); fp->sp = base; if (fp->pc >= fp->c->len || fp->pc & 3) vm_err(vm, "a catch address is outside the code");
    if (cat >= 0) *fp->sp++ = v; else { fp->pend = 1; fp->exc = v; }
    if (unhooks(vm, fp->c, fp->pc)) fp->skip++;
    return 0;
}

static void dc_reset(Vm *vm);
/* D8: what a name means, worked out once. >= 0: a built-in variable that is read without work; -2: an ordinary variable; -3: anything else */
static int16_t *d8dir; static uint32_t d8dirn; static uint8_t d8sz[4][256];
void d8_vm_ready(Vm *vm) {
    free(d8dir); d8dirn = 0; d8dir = malloc(((size_t)vm->nni + 1) * sizeof *d8dir); if (!d8dir) return; d8dirn = (uint32_t)vm->nni;
    for (int i = 0; i < vm->nni; i++) { const NameInfo *q = &vm->ni[i]; int k = q->ibv;
        d8dir[i] = (int16_t)(q->gbv >= 0 || q->arg >= 0 ? -3 : k < 0 ? -2 : k != I_alarm && (k < I_sprite_width || k > I_bbox_bottom) && k != I_image_number && k < I_phy_active ? k : -3); }
    dc_reset(vm);
    for (int m = 0; m < 256; m++) { int a = m & 15, b = m >> 4; d8sz[0][m] = TSZ[restype(12, a, b)]; d8sz[1][m] = TSZ[restype(13, a, b)]; for (int k = 0; k < 2; k++) d8sz[2 + k][m] = a == 5 || b == 5 ? 16 : d8sz[k][m]; }
}
static inline __attribute__((always_inline)) void copy16(Val *d, const Val *s) {       /* *d = *s; d->sz = 16 */
#if defined(GM_REAL32) && __SIZEOF_POINTER__ == 4 && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    typedef uint32_t __attribute__((may_alias)) W32; const W32 *a = (const W32 *)s; W32 *b = (W32 *)d; uint32_t t = a[0], x = a[2], y = a[3]; b[2] = x; b[3] = y; b[0] = (t & 255) | 16 << 8;
#else
    *d = *s; d->sz = 16;
#endif
}
#ifndef WARM
#define WARM 1
#endif
/* ---------- decoded code ----------
 * A code entry that runs more than once is turned into slots of 8 bytes. A slot stands for one or more instructions; fast() runs them.
 * fast() only does the common cases. For anything else it stops, before any effect, at the first instruction that the slot stands for, and
 * slow() runs from there until it reaches an instruction where a slot starts and the stack has the height that the slot expects.
 * So errors, try blocks and rare values have one implementation. Stack heights are worked out here, which is why fast() does not check them. */
typedef struct Slot { uint16_t h, a; union { uint32_t u; int32_t i; float r; struct { int16_t to, n; } j; } b; } Slot;    /* h: place of the handler; j: jump distance in slots, instructions to count */
typedef struct Dc { Slot *in; uint16_t *map, *pc, *ord, *dep; int n, deep, first, easy; Code *c; const char *name; } Dc;     /* easy: see known_script(). map: instruction word -> slot. For each slot: its first instruction (in words), how many come before it, stack height */
#define OPS(X) X(BAIL) X(K) X(KD) X(S) X(A) X(V) X(B) X(L) X(G) X(GB) X(C) X(XPUSH) X(ARR) X(ADD) X(SUB) X(MUL) X(DIV) X(ARI) X(NEG) X(NOTB) X(CONVV) X(CONVI) X(CONVR) X(CONVB) X(DUP) X(CMP) X(CMPBR) X(KCMPBR) X(DKCMPBR) X(BRT) X(JMP) \
    X(POPV) X(POPB) X(POPL) X(POPG) X(XPOP) X(ARRSET) X(ARRSET2) X(POPZ) X(REV) X(CALLB) X(CALLBZ) X(CALLS) X(CALLSZ) X(EVP) X(WEND) X(RET) X(RETL) X(EXIT) X(END) PAIRS(X)
#define PAIRS(X) X(EVPW) X(AASUB) X(AACMP) X(AA) X(BB) X(AADD) X(KCALLBT) X(CALLBT)
enum {
#define X(n) O_##n,
    OPS(X) O_COUNT
#undef X
};
static struct { Dc **of; uint8_t *heat; int n; size_t bytes; uint16_t h[O_COUNT]; int ok; const char *base; Fr *fr; } dcs;       /* fr: frames of scripts that fast() runs without calling itself, by call depth */
#define DC_MAX (1536u << 10)                                    /* most bytes of decoded code */
static int fast(Vm *vm, Fr *fp, Slot *ip, Val *sp, Dc *dc);
static void dc_reset(Vm *vm) {
    for (int i = 0; i < dcs.n; i++) free(dcs.of[i]);
    free(dcs.of); free(dcs.heat); free(dcs.fr); memset(&dcs, 0, sizeof dcs); int n = vm->g->ncode; if (n <= 0) return;
    dcs.of = calloc((size_t)n, sizeof *dcs.of); dcs.heat = calloc((size_t)n, 1); dcs.fr = calloc(VM_DEPTH + 1, sizeof *dcs.fr); scrub = 0; if (!dcs.of || !dcs.heat || !dcs.fr) { free(dcs.of); free(dcs.heat); free(dcs.fr); memset(&dcs, 0, sizeof dcs); return; }
    dcs.n = n; fast(0, 0, 0, 0, 0);
}
/* what an instruction does to the stack */
typedef struct { int16_t dep; uint8_t size, lead, flow, stop; uint32_t tops; } Seen;      /* dep: -1 = never reached. flow: 1 goes on to the next, 2 may jump. tops: a digit per value from the top: 1 4 bytes, 2 8 bytes, 3 16 bytes, +4 it is the constant -9 */
static int szcode(int sz) { return sz == 4 ? 1 : sz == 8 ? 2 : 3; }
static int opsz(uint32_t w) { int o = w >> 24, t = w >> 16 & 15; return o >= 0xC0 && o <= 0xC3 ? (t == 15 ? 4 : t == 0 || t == 3 ? 12 : 8) : o == 0x45 ? (t == 15 ? 4 : 8) : o == 0xD9 ? 8 : o == 0xFF && t == 2 ? 8 : 4; }
static int shape(Vm *vm, uint32_t w, uint32_t v, Seen *s, int *deep, int *dep, uint32_t *tops) {       /* 0 = cannot tell */
    int o = w >> 24, a = w >> 16 & 15, b = w >> 20 & 15, e = (int16_t)w, rt = v >> 24 & 0xF8, d = *dep, out = 0, in = 0; uint32_t t = *tops; s->flow = 1;
    switch (o) {
    case 0xC0: case 0xC1: case 0xC2: case 0xC3:
        if (a != 5) { out = szcode(TSZ[a]) | ((a == 15 && e == -9) || (a == 2 && (int32_t)v == -9 && e != 0x4655) ? 4 : 0); break; }
        out = 3; int whole = o != 0xC0 && (rt == 0x10 || rt == 0x90);
        if (((rt == 0 || ((rt == 0x10 || rt == 0x90) && !whole)) && !(t >> 4 & 3)) || (rt == 0x80 && !(t & 3))) return 0;     /* it may be the constant -9: that takes one value more */
        if (rt == 0 || ((rt == 0x10 || rt == 0x90) && !whole)) in = 2 + (t >> 6 & 1); else if (rt == 0x80) in = 1 + (t >> 2 & 1); else if (rt != 0xE0 && o == 0xC0 && e == -9) in = 1;
        break;
    case 0x84: out = 1 | (e == -9 ? 4 : 0); break;
    case 0x45: if (a == 15) { if (d < (e == 6 ? 4 : 3)) return 0; t &= ~0xFFFFu; break; }
        if (rt == 0 || rt == 0x80) { int skip = (a == 2) + (rt == 0); if (!(t >> (skip * 4) & 3)) return 0; in = 2 + (rt == 0) + (skip < 8 ? t >> (skip * 4 + 2) & 1 : 0); } else in = 1 + (e == -9); break;
    case 7: if (d < 1) return 0; if (t & 3) t = (t & ~3u) | (uint32_t)szcode(TSZ[b]); break;
    case 8: case 9: case 10: case 11: case 12: case 13: case 14: case 15: case 16: case 19: case 20: in = 2; out = szcode(TSZ[restype(o, a, b)]); break;
    case 0x11: case 0x12: if (d < 1) return 0; t &= ~4u; break;                /* in place. The size may be unknown here (a digit 0), after a jump */
    case 0x15: in = 2; out = 1; break;
    case 0x86: {
        uint32_t u = w & 0xFFFF; if (vm->g->v23 && u & 0x8000) { t = 0; break; }
        int want = ((int)(vm->g->bc >= 17 ? u & 0x7FFF : u & 0xFF) + 1) * TSZ[a], n = 0, k = 0; while (n < want && k < 8) { int z = t >> (4 * k++) & 3; if (!z) return 0; n += 2 << z; } if (n != want || k > 4 || k > d) return 0;
        t = t << (4 * k) | (t & ((1u << (4 * k)) - 1)); d += k; break; }
    case 0x9E: in = 1; break; case 0x9C: in = 1; s->flow = 0; break; case 0x9D: s->flow = 0; break; case 0xB6: s->flow = 2; break; case 0xB7: case 0xB8: in = 1; s->flow = 3; break;
    case 0xBA: if (!(t & 3)) return 0; in = 1 + (t >> 2 & 1); s->flow = 3; break;
    case 0xBB: s->flow = (w & 0xFFFFFF) == 0xF00000 ? 1 : 3; break;
    case 0xD9: case 0x99: in = (w & 0xFFFF) + (o == 0x99 ? 2 : 0); if (in > 300) return 0; out = 3; break;
    case 0xFF: if (vm->g->bc < 17) break;
        switch (e) { case -1: case -7: case -8: case -9: break; case -2: case -4: in = 2; out = 3; break; case -3: in = 3; break; case -5: in = 1; break; case -6: out = 1; break; case -10: out = 1; break; case -11: out = 3; break; default: return 0; } break;
    default: return 0;
    }
    if (in > d) return 0;
    d -= in; t = in < 8 ? t >> (4 * in) : 0; if (out) { d++; t = t << 4 | (uint32_t)out; } if (d > *deep) *deep = d; if (d > 30000) return 0;
    *dep = d; *tops = t; return 1;
}
typedef struct { Vm *vm; const uint8_t *B; uint32_t len; Seen *s; Slot *in; uint16_t *pc, *ord, *dep; int n; struct { int at; } it[24]; int ni; } Mk;     /* it: values worked out without side effects just now, each by the slots from at on */
static Slot *slot(Mk *m, int op, int a, uint32_t b, uint32_t pc, int ord) { Slot *x = &m->in[m->n]; x->h = (uint16_t)op; x->a = (uint16_t)a; x->b.u = b; m->pc[m->n] = (uint16_t)(pc >> 2); m->ord[m->n] = (uint16_t)ord; m->dep[m->n] = (uint16_t)m->s[pc >> 2].dep; m->n++; return x; }
static void pushed(Mk *m) { if (m->ni == 24) { memmove(m->it, m->it + 1, 23 * sizeof *m->it); m->ni--; } m->it[m->ni++].at = m->n - 1; }
static uint32_t at_word(const Mk *m, uint32_t pc) { return pc + 4 <= m->len ? word(m->B + pc) : 0; }
static int follows(const Mk *m, uint32_t pc) { return pc < m->len && m->s[pc >> 2].dep >= 0 && !m->s[pc >> 2].lead && !m->s[pc >> 2].stop; }      /* reached only from the instruction before it */
static int branch_after(const Mk *m, uint32_t *pc, int *cnt) {      /* skips "not" on a truth value. 0 = no branch, 1 = jumps when true, 2 = jumps when false. pc: the branch */
    int flip = 0; for (;;) { if (!follows(m, *pc)) return 0; uint32_t w = at_word(m, *pc); int o = w >> 24; if (o == 0x12 && (w >> 16 & 15) == 4) { flip ^= 1; *pc += 4; ++*cnt; continue; } return o == 0xB7 ? 1 + flip : o == 0xB8 ? 2 - flip : 0; }
}
static const Builtin *const BTAB[] = { bi_core, bi_data, bi_col, bi_snd, bi_draw, bi_layer, bi_path, bi_rooms, bi_part, bi_seq, bi_grid, bi_misc, bi_shader, bi_spr, bi_phys };
static uint32_t builtin_ref(int i, const char *name) {          /* 32-bit: the function itself, 0 = not found; else its number */
#if __SIZEOF_POINTER__ == 4
    for (unsigned t = 0; t < sizeof BTAB / sizeof *BTAB; t++) for (int k = 0; BTAB[t][k].n && k <= (i & 4095); k++) if (k == (i & 4095) && !strcmp(BTAB[t][k].n, name)) return (uint32_t)(uintptr_t)BTAB[t][k].f;
    return 0;
#else
    (void)BTAB; (void)name; return (uint32_t)i;
#endif
}
static int constnum(const Slot *x) { return x->h == O_K; }
static Val constval(const Slot *x) { Val v; v.t = x->a & 255; v.sz = x->a >> 8; v.u.l = 0; if (v.t == V_REAL) v.u.r = x->b.r; else v.u.i = x->b.i; return v; }
static int putconst(Mk *m, Val v, uint32_t pc, int ord) {
    if (v.t == V_REAL) { float r = (float)v.u.r; if ((gm_real)r != v.u.r) {
#ifdef GM_REAL32
            r = v.u.r;
#else
            slot(m, O_KD, v.t | v.sz << 8, 0, pc, ord); pushed(m); slot(m, O_BAIL, 0, 0, pc, ord); memcpy(&m->in[m->n - 1], &v.u.r, 8); return 1;
#endif
        }
        Slot *x = slot(m, O_K, v.t | v.sz << 8, 0, pc, ord); x->b.r = r; pushed(m); return 1; }
    slot(m, O_K, v.t | v.sz << 8, (uint32_t)v.u.i, pc, ord); pushed(m); return 1;
}
static int scope_of(uint32_t w) { int o = w >> 24; return o == 0xC0 ? (int16_t)w : o == 0xC1 ? -7 : o == 0xC2 ? -5 : -6; }
/* Two small scripts that some games run for every moving thing in every step, told by their instructions and worked out by easy() in one go.
 * 1: wrap(value, low, high): r = ((value - low) mod (high - low) + (high - low)) mod (high - low) + low; return r
 * 2: a = a + image_speed; a = (1)(a, 0, image_number), a being a variable of the instance */
static int known_script(const Slot *x, int n) {
    static const uint8_t W[] = { O_AASUB, O_A, O_SUB, O_AASUB, O_A, O_SUB, O_ARI, O_AASUB, O_A, O_SUB, O_ADD, O_AASUB, O_A, O_SUB, O_ARI, O_AADD, O_ADD, O_RETL }, A[] = { O_V, O_B, O_ADD, O_POPV, O_V, O_K, O_C, O_CALLS, O_POPV };
    static const int8_t arg[] = { 0, 1, -1, 2, 1, -1, -1, 2, 1, -1, -1, 2, 1, -1, -1, 1 }; int i;
    if (n == (int)sizeof W + 1) { for (i = 0; i < (int)sizeof W; i++) if (x[i].h != W[i] || (i < (int)sizeof arg && arg[i] >= 0 && x[i].a != arg[i]) || (W[i] == O_ARI && (x[i].a & 255) != 11)) return 0; return 1; }
    if (n < (int)sizeof A + 1 || x[sizeof A].h != O_END) return 0; for (i = 0; i < (int)sizeof A; i++) if (x[i].h != A[i]) return 0;
    return x[1].a == I_image_speed && x[6].a == I_image_number && (x[5].a & 255) == V_I32 && !x[5].b.i && x[7].a == (3 | 1 << 8) && x[3].b.i == x[0].b.i && x[4].b.i == x[0].b.i && x[8].b.i == x[0].b.i ? 2 : 0;
}
static Dc *decode(Vm *vm, Code *c) {
    Gm *g = vm->g; uint32_t words = c->len >> 2; if (!words || words > 60000 || c->start >= c->len || c->start & 3) return 0;
    Mk M = { .vm = vm, .B = gm_at(g, c->base), .len = words * 4 }, *m = &M; const uint8_t *B = M.B; uint32_t len = M.len; Dc *D = 0; int nseen = 0, deep = 0; struct { uint32_t pc; int dep; } *todo = 0; int ntodo = 0;
    if (len != c->len) return 0;
    Seen *s = M.s = malloc(words * sizeof *s); todo = malloc((words + 2) * sizeof *todo); if (!s || !todo) goto out;
    for (uint32_t i = 0; i < words; i++) s[i] = (Seen){ .dep = -1 };
    todo[ntodo].pc = c->start; todo[ntodo++].dep = 0; s[c->start >> 2].lead = 1;
    while (ntodo) {                                             /* every instruction that can be reached, and the stack height there */
        uint32_t pc = todo[--ntodo].pc; int dep = todo[ntodo].dep; uint32_t tops = 0;
        while (pc < len) {
            Seen *x = &s[pc >> 2]; if (x->dep >= 0) { if (x->dep != dep) goto out; break; }
            uint32_t w = word(B + pc); int z = opsz(w); x->dep = (int16_t)dep; x->size = (uint8_t)z; nseen++;
            if (pc + (uint32_t)z > len) { x->stop = 1; x->size = 4; x->flow = 0; break; }
            if (!shape(vm, w, z > 4 ? word(B + pc + 4) : 0, x, &deep, &dep, &tops)) { x->stop = 1; x->flow = 0; break; }
            if (x->flow & 2) { uint32_t t = JUMP(pc, w); if (t & 3) goto out; if (t < len) { s[t >> 2].lead = 1; if (s[t >> 2].dep < 0) { if (ntodo > (int)words) goto out; todo[ntodo].pc = t; todo[ntodo++].dep = dep; } else if (s[t >> 2].dep != dep) goto out; } }
            if (!(x->flow & 1)) break;
            pc += (uint32_t)z;
        }
    }
    int cap = nseen * 2 + 4; if (cap > 64000 || nseen > 32000) goto out;
    size_t need = sizeof(Dc) + cap * (sizeof(Slot) + 6) + words * 2; if (dcs.bytes + need > DC_MAX) goto out;
    D = malloc(sizeof(Dc) + cap * (sizeof(Slot) + 6) + words * 2); if (!D) goto out;
    D->in = M.in = (Slot *)(D + 1); D->pc = M.pc = (uint16_t *)(D->in + cap); D->ord = M.ord = D->pc + cap; D->dep = M.dep = D->ord + cap; D->map = D->dep + cap; D->deep = deep; D->easy = 0; D->c = c; D->name = c->name;
    int ord = 0; uint32_t next = c->start; int falls = 0; memset(D->map, 255, words * 2);
    for (uint32_t pc = 0; pc < len; ) {
        Seen *x = &s[pc >> 2]; if (x->dep < 0) { if (falls && pc == next) goto bad; pc += 4; continue; }
        if (falls && pc != next) goto bad;                      /* instructions overlap */
        if (x->lead) m->ni = 0;
        uint32_t w = word(B + pc), p0 = pc, end = pc + x->size, v = x->size > 4 ? word(B + pc + 4) : 0; int o = w >> 24, a = w >> 16 & 15, b = w >> 20 & 15, e = (int16_t)w, n0 = m->n, ord0 = ord, used = 1, pure = 0; uint32_t name = v & 0x7FFFFFF; int rt = v >> 24 & 0xF8;
        Slot *last = m->ni && m->it[m->ni-1].at == m->n - 1 ? &m->in[m->n-1] : 0;       /* the value just pushed by one slot */
        D->map[pc >> 2] = (uint16_t)m->n; falls = x->flow & 1;
#define DROP1 (m->n--, m->ni--)
#define FROM(k) (p0 = (uint32_t)m->pc[k] * 4, ord0 = m->ord[k])
        if (x->stop) { slot(m, O_BAIL, 0, 0, pc, ord); goto emitted; }
        switch (o) {
        case 0x84: putconst(m, v_i32(e), pc, ord); pure = 1; break;
        case 0xC0: case 0xC1: case 0xC2: case 0xC3:
            if (a != 5) {
                if (a == 15) putconst(m, v_i32(e), pc, ord); else if (a == 2 && e != 0x4655) putconst(m, v_i32((int32_t)v), pc, ord); else if (a == 4) putconst(m, v_bool(v != 0), pc, ord);
                else if (a == 1) { float r; memcpy(&r, &v, 4); Val k = v_real(r); k.sz = 4; putconst(m, k, pc, ord); }
                else if (a == 0) { uint64_t u = v | (uint64_t)word(B + pc + 8) << 32; double r; memcpy(&r, &u, 8); putconst(m, v_real((gm_real)r), pc, ord); }
                else if (a == 6 && v < (uint32_t)g->nstr) { slot(m, O_S, 4, v, pc, ord); pushed(m); }
                else { slot(m, O_BAIL, 0, 0, pc, ord); break; }
                pure = 1; break;
            }
            if (name >= (uint32_t)g->nnames || name >= d8dirn) { slot(m, O_BAIL, 0, 0, pc, ord); break; }
            { const NameInfo *q = &vm->ni[name]; int sc = scope_of(w), k = d8dir[name];
              if (rt == 0 && q->arg < 0) { slot(m, O_ARR, 0, name, pc, ord); break; }
              if (rt == 0 || rt == 0x80 || ((rt == 0x10 || rt == 0x90) && o == 0xC0) || (o == 0xC0 && e == -9 && rt != 0xE0)) { slot(m, O_BAIL, 0, 0, pc, ord); break; }
              pure = 1; int op = O_XPUSH, A = 0; uint32_t bb = 0;
              if (rt != 0xA0) {}
              else if (sc == -7) { op = O_L; bb = name; }
              else if (sc == -1 || sc == -6 || sc == -15) {
                  if (q->arg >= 0) { if (q->arg < 16) op = O_A, A = q->arg; } else if (q->gbv >= 0) { if (q->gbv != G_argument_count) op = O_GB, A = q->gbv; }
                  else if (k >= 0) op = O_B, A = k; else if (k == -2) { op = O_V; bb = name; } else if (q->ibv >= 0 && q->ibv < I_phy_active) op = O_C, A = q->ibv;
              } else if (sc == -5 && q->arg < 0) { if (q->gbv < 0) { op = O_G; bb = name; } else if (q->gbv != G_argument_count) op = O_GB, A = q->gbv; }
              if (op == O_XPUSH) pure = 0;
              slot(m, op, A, bb, pc, ord); if (pure) pushed(m); }
            break;
        case 0x45:
            if (a == 15 || name >= (uint32_t)g->nnames || name >= d8dirn) { slot(m, O_BAIL, 0, 0, pc, ord); break; }
            { const NameInfo *q = &vm->ni[name]; int k = d8dir[name];
              if (rt == 0 && q->arg < 0 && q->gbv < 0 && (q->ibv < 0 || q->ibv == I_alarm)) { slot(m, a == 2 ? O_ARRSET2 : O_ARRSET, 0, name, pc, ord); break; }
              if (rt == 0 || rt == 0x80 || e == -9) { slot(m, O_BAIL, 0, 0, pc, ord); break; }
              if (rt == 0xA0 && e == -7) {
                  uint32_t w2 = at_word(m, end), w3 = at_word(m, end + 8);     /* local = value; return local */
                  if (follows(m, end) && follows(m, end + 8) && (w2 >> 24 == 0xC1 || (w2 >> 24 == 0xC0 && (int16_t)w2 == -7)) && (w2 >> 16 & 15) == 5 && at_word(m, end + 4) == v && w3 >> 24 == 0x9C) { slot(m, O_RETL, 0, (uint32_t)(ord + 3), pc, ord); used = 3; end += 12; falls = 0; break; }
                  slot(m, O_POPL, 0, name, pc, ord); break;
              }
              if (rt == 0xA0 && e == -1 && k == -2) { slot(m, O_POPV, 0, name, pc, ord); break; }
              if (rt == 0xA0 && e == -1 && k >= 0 && EASY[k]) { slot(m, O_POPB, k, 0, pc, ord); break; }
              if (rt == 0xA0 && e == -5 && q->gbv < 0 && q->arg < 0) { slot(m, O_POPG, 0, name, pc, ord); break; }
              slot(m, O_XPOP, 0, 0, pc, ord); }
            break;
        case 7: {
            pure = 1;
            if (last && constnum(last) && (b == 0 || b == 2 || b == 15 || b == 5)) {      /* a constant: do it now */
                Val k = constval(last); if (b == 5) k.sz = 16; else k = conv(vm, k, b);
                int q = m->n - 1; FROM(q); if (b != 0 || (gm_real)(float)k.u.r == k.u.r) { last->a = (uint16_t)(k.t | k.sz << 8); if (k.t == V_REAL) last->b.r = (float)k.u.r; else last->b.i = k.u.i; m->n = q + 1; break; }
            }
            if (b == 5) { if (last && last->h == O_S) { last->a = 16; break; } if (last && (last->h == O_A || last->h == O_V || last->h == O_B || last->h == O_L || last->h == O_G || last->h == O_GB || last->h == O_C)) break;
                slot(m, O_CONVV, 0, 0, pc, ord); break; }
            if (b == 2 || b == 15) { slot(m, O_CONVI, 0, 0, pc, ord); break; }
            if (b == 0) { slot(m, O_CONVR, 0, 0, pc, ord); break; }
            if (b == 4) {
                uint32_t q = end; int cnt = 1, r = branch_after(m, &q, &cnt);
                if (r) { used = cnt + 1; end = q + 4; pure = 0; goto branch; }
                slot(m, O_CONVB, 0, 0, pc, ord); break;
            branch:;
                uint32_t bw = at_word(m, q), t = JUMP(q, bw); falls = 1;
                if (last && constnum(last)) { int go = v_true(constval(last)) == (r == 1); FROM(m->n - 1); DROP1; if (go) { slot(m, O_JMP, 0, t, p0, ord0); falls = 0; } break; }
                slot(m, O_BRT, r == 1, t, pc, ord); break;
            }
            pure = 0; slot(m, O_BAIL, 0, 0, pc, ord); break; }
        case 0xB7: case 0xB8: {                                 /* the same without a conversion */
            uint32_t t = JUMP(pc, w); int r = o == 0xB7 ? 1 : 2;
            if (last && constnum(last)) { int go = v_true(constval(last)) == (r == 1); FROM(m->n - 1); DROP1; if (go) { slot(m, O_JMP, 0, t, p0, ord0); falls = 0; } break; }
            slot(m, O_BRT, r == 1, t, pc, ord); break; }
        case 0x12: {
            if (a != 4) { slot(m, O_BAIL, 0, 0, pc, ord); break; }
            uint32_t q = pc; int cnt = 0, r = follows(m, end) ? 0 : 0; { uint32_t q2 = end; int c2 = 1; r = branch_after(m, &q2, &c2); q = q2; cnt = c2; }
            if (r) { slot(m, O_BRT, r == 2, JUMP(q, at_word(m, q)), pc, ord); used = cnt + 1; end = q + 4; falls = 1; break; }
            slot(m, O_NOTB, 0, 0, pc, ord); pure = 1; break; }
        case 0x11: slot(m, O_NEG, 0, 0, pc, ord); pure = 1; break;
        case 8: case 9: case 12: case 13: { uint32_t k = w >> 16 & 255; int z = o == 9 || o == 13; slot(m, o == 8 ? O_MUL : o == 9 ? O_DIV : o == 12 ? O_ADD : O_SUB, d8sz[2 + z][k] | d8sz[z][k] << 8, 0, pc, ord); if (m->ni >= 2) m->ni--; else m->ni = 0; pure = 1; break; }
        case 10: case 11: case 14: case 15: case 16: case 19: case 20: slot(m, O_ARI, o | TSZ[restype(o, a, b)] << 8, 0, pc, ord); break;
        case 0x15: {
            static const uint8_t MASK[7] = { 0, 1, 3, 2, 13, 6, 4 }; unsigned kind = w >> 8 & 255; if (kind - 1u >= 6) { slot(m, O_BAIL, 0, 0, pc, ord); break; }
            uint32_t q = end; int cnt = 1, r = branch_after(m, &q, &cnt), mask = MASK[kind];        /* 1 less, 2 equal, 4 greater, 8 no order */
            if (!r) { slot(m, O_CMP, mask, kind, pc, ord); if (m->ni >= 2) m->ni--; else m->ni = 0; pure = 1; break; }
            if (r == 2) mask ^= 15;
            uint32_t t = JUMP(q, at_word(m, q)); used = cnt + 1; end = q + 4; falls = 1; int k = kind | (r == 2 ? 8 : 0);
            if (last && constnum(last)) {
                Slot K = *last; FROM(m->n - 1); DROP1; int op = O_KCMPBR; if (m->n && m->in[m->n-1].h == O_DUP && m->in[m->n-1].a == 16 && !s[p0 >> 2].lead && m->pc[m->n-1] * 4u + 4 == p0) { FROM(m->n - 1); m->n--; op = O_DKCMPBR; }
                slot(m, op, mask | k << 8, t, p0, ord0); slot(m, O_BAIL, (K.a & 255) == V_REAL, K.b.u, p0, ord0); break;
            }
            slot(m, O_CMPBR, mask | k << 8, t, pc, ord); break; }
        case 0x86: if (!(g->v23 && w & 0x8000) && (g->bc >= 17 ? w & 0x7FFF : w & 0xFF) == 0) slot(m, O_DUP, TSZ[a], 0, pc, ord); else slot(m, O_BAIL, 0, 0, pc, ord); break;
        case 0x9E: slot(m, O_POPZ, 0, 0, pc, ord); break;
        case 0x9C: slot(m, O_RET, 0, (uint32_t)(ord + 1), pc, ord); break;
        case 0x9D: slot(m, O_EXIT, 0, (uint32_t)(ord + 1), pc, ord); break;
        case 0xB6: slot(m, O_JMP, 0, JUMP(pc, w), pc, ord); break;
        case 0xBB: if (x->flow == 3) slot(m, O_WEND, 0, JUMP(pc, w), pc, ord); else slot(m, O_BAIL, 0, 0, pc, ord); break;
        case 0xD9: {
            int n = w & 0xFFFF, z = follows(m, end) && at_word(m, end) >> 24 == 0x9E; if (n > 250 || v >= (uint32_t)g->nfunc || (g->func[v].builtin < 0 && g->func[v].code < 0)) { slot(m, O_BAIL, 0, 0, pc, ord); break; }
            const Func *F = &g->func[v]; uint32_t ref = v;
            if (F->builtin >= 0) {
                if (z && n == 2 && m->ni >= 2 && !strcmp(F->name, "event_perform") && last && constnum(last) && last->a == (V_I32 | 16 << 8) && m->it[m->ni-2].at == m->n - 2 && constnum(last - 1) && last[-1].a == last->a) {
                    int ty = last->b.i, sub = last[-1].b.i;     /* the first argument is pushed last */
                    if (ty >= 0 && ty < 16 && ty != 4 && sub >= 0 && sub < 256) { FROM(m->n - 2); m->n -= 2; m->ni -= 2; slot(m, O_EVP, ty | sub << 4, (uint32_t)(int32_t)vm->evslot[ty][sub], p0, ord0); used = 2; end += 4; break; }
                }
                ref = builtin_ref(F->builtin, F->name); if (!ref && sizeof(void *) == 4) { slot(m, O_BAIL, 0, 0, pc, ord); break; }
            }
            int grp = -1; if (n >= 2) {
                if (m->ni >= n) {                               /* put the arguments on the stack in the order in which functions get them */
                    int f0 = m->it[m->ni - n].at, k = m->n - f0; Slot *t = malloc((size_t)k * sizeof *t);
                    if (t) { int q = 0; for (int i = m->ni - 1; i >= m->ni - n; i--) { int from = m->it[i].at, to = i == m->ni - 1 ? m->n : m->it[i+1].at; memcpy(t + q, m->in + from, (size_t)(to - from) * sizeof *t); q += to - from; }
                        memcpy(m->in + f0, t, (size_t)k * sizeof *t); free(t); grp = f0; for (int i = f0 + 1; i < m->n; i++) m->pc[i] = m->pc[f0], m->ord[i] = m->ord[f0], m->dep[i] = m->dep[f0]; }
                    else slot(m, O_REV, n, 0, pc, ord);
                } else slot(m, O_REV, n, 0, pc, ord);
            }
            slot(m, (F->builtin >= 0 ? O_CALLB : O_CALLS) + z, F->builtin >= 0 ? n : n | !z << 8, ref, pc, ord); if (grp >= 0) m->pc[m->n-1] = m->pc[grp];       /* slow() pushes in the usual order, so it must not come back between the arguments and the call */
            if (z) { used = 2; end += 4; } break; }
        default: slot(m, O_BAIL, 0, 0, pc, ord);
        }
    emitted:
        if (!pure) m->ni = 0;
        (void)n0; ord += used; next = end; pc = end;
        if (m->n > cap - 3) goto bad;
    }
    if (falls && next < len) goto bad;
    { Slot *x = &m->in[m->n]; x->h = O_END; x->a = 0; x->b.u = (uint32_t)ord; m->pc[m->n] = 0xFFFF; m->ord[m->n] = (uint16_t)ord; m->dep[m->n] = 0; m->n++; }
    if (m->ord[D->map[c->start >> 2]]) goto bad;
    D->n = m->n; D->first = D->map[c->start >> 2];
    {   /* instructions before each place, for counting along jumps */
        uint16_t *before = malloc(words * 2 + 2); if (!before) goto bad; int k = 0; for (uint32_t i = 0; i < words; i++) { before[i] = (uint16_t)k; if (s[i].dep >= 0) k++; }
        int fine = k == ord; uint32_t from = 0;
        for (int i = 0; i < m->n && fine; i++) {
            Slot *x = &m->in[i]; int op = x->h;
            if (op == O_JMP || op == O_BRT || op == O_CMPBR || op == O_KCMPBR || op == O_DKCMPBR || op == O_WEND) {
                uint32_t t = x->b.u; int to = t < len ? D->map[t >> 2] : m->n - 1, nt = t < len ? before[t >> 2] : ord; if (t < len && s[t >> 2].dep < 0) { fine = 0; break; }
                /* the jump is the last instruction that this slot stands for */
                int nj; { uint32_t p = (uint32_t)m->pc[i] * 4; while (p < len) { uint32_t w = word(B + p); int oo = w >> 24; if ((oo == 0xB6 || oo == 0xB7 || oo == 0xB8 || oo == 0xBB)) break; p += (uint32_t)opsz(w); } nj = p < len ? before[p >> 2] + 1 : -1; }
                int d = to - i, n = nj - nt; if (nj < 0 || to == 0xFFFF || d < -32000 || d > 32000 || n < -32000 || n > 32000) { fine = 0; break; }
                x->b.j.to = (int16_t)d; x->b.j.n = (int16_t)n;
            }
            if (op == O_KCMPBR || op == O_DKCMPBR || op == O_KD) i++;
            (void)from;
        }
        free(before); if (!fine) goto bad;
    }
    for (int i = 0; i + 1 < m->n; i++) {                        /* two or three slots at once. The later ones stay as they are, for jumps to them */
        Slot *x = &m->in[i]; int p = x->h, q = x[1].h, r = i + 2 < m->n ? x[2].h : 0; if (p == O_KCMPBR || p == O_DKCMPBR || p == O_KD) { i++; continue; }
        x->h = (uint16_t)(p == O_EVP && q == O_WEND && x[1].b.j.to == -1 ? O_EVPW : p == O_A && q == O_A ? (r == O_SUB ? O_AASUB : r == O_CMPBR ? O_AACMP : O_AA) : p == O_A && q == O_ADD ? O_AADD : p == O_B && q == O_B ? O_BB
            : p == O_CALLB && q == O_BRT ? O_CALLBT : p == O_K && q == O_CALLB && r == O_BRT ? O_KCALLBT : p);
    }
    D->easy = known_script(m->in, m->n);
    for (int i = 0; i < m->n; i++) { Slot *x = &m->in[i]; int op = x->h, two = op == O_KCMPBR || op == O_DKCMPBR || op == O_KD; x->h = dcs.h[op]; if (two) i++; }
    dcs.bytes += need; goto out;
bad: free(D); D = 0;
out: free(s); free(todo); return D;
}
static Dc *warm(Vm *vm, int ci) {                               /* decoded code of an entry; made on its second run, or when it loops */
    if (ci >= dcs.n) return 0;
    if (dcs.of[ci] || dcs.heat[ci] == 2) return dcs.of[ci];
    if (dcs.heat[ci]++ < WARM) return 0;
    dcs.heat[ci] = 2; return dcs.of[ci] = dcs.ok ? decode(vm, &vm->g->code[ci]) : 0;
}
static Dc *looped(Vm *vm, Fr *fp) {                             /* a first run that jumps back: decode now */
    int ci = (int)(fp->c - vm->g->code); if (ci >= dcs.n || dcs.heat[ci] == 2) return fp->dc;
    dcs.heat[ci] = WARM; Dc *dc = warm(vm, ci); if (dc && fp->hi - fp->lo <= dc->deep) dc = 0; return fp->dc = dc;
}
#if defined(GM_REAL32) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define WORDS32 1                                               /* a value is four words: kind and size, nothing, number, 0 or high half */
typedef uint32_t __attribute__((may_alias)) Wd;
#endif
static inline __attribute__((always_inline)) void setconst(Val *d, const Slot *x) {
#ifdef WORDS32
    Wd *b = (Wd *)d; b[0] = x->a; b[2] = x->b.u; b[3] = 0;
#else
    d->t = x->a & 255; d->sz = x->a >> 8; d->u.l = 0; if (d->t == V_REAL) d->u.r = x->b.r; else d->u.i = x->b.i;
#endif
}
static inline __attribute__((always_inline)) void setnum(Val *d, int t, int sz) {     /* kind and size at once */
#ifdef WORDS32
    *(Wd *)d = (uint32_t)(t | sz << 8);
#else
    d->t = (uint8_t)t; d->sz = (uint8_t)sz;
#endif
}
static inline __attribute__((always_inline)) int truth(const Val *p) { return p->t == V_REAL ? p->u.r > (gm_real)0.5 : p->t == V_BOOL ? p->u.i != 0 : v_true(*p); }
static __attribute__((noinline)) int place(const VarMap *m, int name) { Val *p = map_find(m, name); return p ? (int)(p - m->v) : -1; }
static __attribute__((noinline)) int place_new(Vm *vm, Fr *fp, VarMap *m, int name) { Val *p = m == &fp->loc ? loc_put(fp, name) : map_put(m, name); return (int)(p - m->v); }
static __attribute__((noinline)) Val *indexed(Vm *vm, Fr *fp, int name, const Val *in, const Val *ix) {    /* an existing element of an existing array */
    if (in->t != V_I32 || ix->t != V_I32) return 0;
    Val *p = plain(vm, fp, &vm->ni[name], name, in->u.i); uint32_t i = (uint32_t)ix->u.i; return p && p->t == V_ARR && i < (uint32_t)p->u.a->n && (i < 32000 || vm->g->v23) ? &p->u.a->v[i] : 0;
}
static __attribute__((noinline)) void too_long(Vm *vm, Fr *fp) {     /* fp->ops instructions more; an error when that is too many */
    fp->done += fp->ops; fp->ops = 0; if (fp->done > vm->oplimit) vm->fatal = 1, vm_err(vm, "ran more than %llu instructions without finishing", (unsigned long long)vm->oplimit);
    uint64_t k = vm->oplimit - fp->done; fp->lim = k > 1u << 30 ? 1u << 30 : (uint32_t)k;
}
static D6_HOT void enter(Vm *vm, int ci, Method *fn, Obj *self, Obj *other, int argc, Val *argv, Val *out);
#ifdef __riscv
#define HANDLER(h) (void *)(base + (h))
#else
#define HANDLER(h) (void *)JT[h]
#endif
#ifdef AUDIT
#include <stdio.h>
#define GO(k) { ip += (k); size_t z_ = (size_t)(ip - dc->in); if (dc->pc[z_] != 0xFFFF && (!z_ || dc->pc[z_] != dc->pc[z_-1]) && sp != fp->lo + dc->dep[z_]) { fprintf(stderr, "AUDIT stack %s pc %x: %d, not %d\n", dc->name, dc->pc[z_] * 4, (int)(sp - fp->lo), dc->dep[z_]); abort(); } goto *HANDLER(ip->h); }
#else
#define GO(k) { ip += (k); goto *HANDLER(ip->h); }
#endif
#define TAKE(x) { const Slot *j_ = (x); int to_ = j_->b.j.to; ops += j_->b.j.n; ip = (Slot *)j_ + to_; if (to_ <= 0 && __builtin_expect(ops > (int32_t)fp->lim, 0)) goto many; GO(0) }
#define FIND(m, op) { const VarMap *m_ = (m); uint32_t s_ = ip->a; if (LIKELY(s_ < (uint32_t)m_->cap && m_->k[s_] == ip->b.i)) p = &m_->v[s_]; else { int q_ = place(m_, ip->b.i); if (q_ < 0) { op } else { if (q_ < 65536) ip->a = (uint16_t)q_; p = &m_->v[q_]; } } }
#define PUT1(m) { if (sp[-1].t == V_ARR) goto bail; VarMap *w_ = (m); FIND(w_, { q_ = place_new(vm, fp, w_, ip->b.i); if (q_ < 65536) ip->a = (uint16_t)q_; p = &w_->v[q_]; }) sp--; put(p, sp); }
#define ORDER(m, x, y) { gm_real d_ = (x) - (y), e_ = vm->eps; m = d_ < -e_ ? 1 : d_ > e_ ? 4 : d_ == d_ || (x) == (y) ? 2 : 8; }
#define ORDER2(m, a, b) { if ((a)->t != V_REAL && (b)->t != V_REAL) m = (a)->u.i < (b)->u.i ? 1 : (a)->u.i > (b)->u.i ? 4 : 2; else { gm_real x_ = NUM(a), y_ = NUM(b); ORDER(m, x_, y_) } }
/* the usual case of the scripts that known_script() knows, with the same steps in the same order; 0 = something is not as usual, nothing was done */
static int wrapped(const Val *v, const Val *lo, const Val *hi, gm_real *r) {
    if (v->t != V_REAL || (lo->t != V_REAL && (lo->t != V_I32 || lo->u.i < -8000000 || lo->u.i > 8000000)) || (hi->t != V_REAL && (hi->t != V_I32 || hi->u.i < -8000000 || hi->u.i > 8000000))) return 0;
    gm_real l = NUM(lo), x = v->u.r - l, y = NUM(hi) - l; if (!(x >= 0 && y > 0 && x < y + y)) return 0;
    if (x >= y) x = x - y; x = x + y; if (!(x >= y && x < y + y)) return 0; x = x - y; *r = x + l; return 1;
}
static __attribute__((noinline)) int easy(Vm *vm, Obj *self, const Dc *d, const Val *a, int n, Val *out) {
    gm_real r; if (d->easy == 1) { if (n != 3 || !wrapped(a, a + 1, a + 2, &r)) return 0; *out = v_real(r); out->sz = 16; return 1; }
    const Slot *x = d->in; if (!self->is_inst) return 0; const Method *m = vm->fobj[x[7].b.u]; const Dc *w; if (!m || m->bound || m->code >= dcs.n || !(w = dcs.of[m->code]) || w->easy != 1) return 0;
    int k = place(&self->m, x[0].b.i); const Val *s = &self->bv[I_sprite_index], *v = &self->bv[I_image_speed]; if (k < 0 || s->t != V_REAL || v->t != V_REAL) return 0; Val *p = &self->m.v[k]; if (p->t != V_REAL && (p->t != V_I32 || p->u.i < -8000000 || p->u.i > 8000000)) return 0;
    int i = (int)s->u.r; Val z = v_i32(0), h = v_real(i >= 0 && i < vm->g->nspr ? vm->g->spr[i].nframes : 0), t = v_real(NUM(p) + v->u.r); if (!wrapped(&t, &z, &h, &r)) return 0;
    t.u.r = r; put(p, &t); vm->ncall++; vm->nop += (uint32_t)w->in[w->n - 1].b.i; *out = fnone(); return 1;
}
/* begin a script or an event in a frame from dcs.fr. a: arguments and result. Frames there are always clean: no with loops, no locals, zero ne, lvl, skip, pend and done */
#define FITS(d, a) (vm->depth < VM_DEPTH && (a) + 16 + LKEYS + LSLOTS + (d)->deep < fp->hi)
#define BEGIN(d_, fn_, a_, n_, back_, pushes_) { Fr *q = &dcs.fr[++vm->depth]; vm->ncall++; fp->ops = (uint32_t)ops; \
        q->self = self; q->other = fp->other; q->fn = fn_; q->arg = a_; q->argc = q->argset = n_; q->lk = (int32_t *)((a_) + 16); q->lo = (a_) + 16 + LKEYS + LSLOTS; q->hi = fp->hi; \
        q->up = fp; q->c = (d_)->c; q->dc = d_; q->lim = fp->full; q->full = fp->full; q->nb = 0; q->out = q->ra = a_; q->back = back_; q->pushes = pushes_; \
        vm->top = q; vm->cur_code = (d_)->name; vm->cur_fn = fn_; fp = q; dc = d_; ops = 0; sp = q->lo; ip = dc->in + dc->first; GO(0) }
#define BEGIN_EVENT(x_, back_) { q = &dcs.fr[vm->depth + 1]; q->type = vm->ev_type; q->sub = vm->ev_sub; q->own = vm->ev_owner; vm->ev_type = ip->a & 15; vm->ev_sub = ip->a >> 4; vm->ev_owner = (x_)->owner; Slot *to = back_; BEGIN(d, 0, sp, 0, to, 1 << 8) }
/* returns 1 when the entry is finished, 0 when slow() has to go on at fp->pc */
static D6_HOT __attribute__((optimize("no-crossjumping", "no-gcse"))) int fast(Vm *vm, Fr *fp, Slot *ip, Val *sp, Dc *dc) {
    static const void *const JT[O_COUNT] = {
#define X(n) &&L_##n,
        OPS(X)
#undef X
    };
#ifdef __riscv
    const char *base = (const char *)&&L_BAIL;
    if (!vm) { const char *lo = base; for (int i = 0; i < O_COUNT; i++) if ((const char *)JT[i] < lo) lo = JT[i];
        dcs.ok = 1; for (int i = 0; i < O_COUNT; i++) { size_t d = (size_t)((const char *)JT[i] - lo); if (d > 65535) dcs.ok = 0; dcs.h[i] = (uint16_t)d; } dcs.base = lo; return 0; }
    base = dcs.base;
#else
    if (!vm) { dcs.ok = 1; for (int i = 0; i < O_COUNT; i++) dcs.h[i] = (uint16_t)i; return 0; }
#endif
    Obj *self = fp->self; int32_t ops = (int32_t)fp->ops; Val *p; GO(0)

L_K: setconst(sp, ip); sp++; GO(1)
L_KD: sp->t = V_REAL; sp->sz = (uint8_t)(ip->a >> 8); sp->u.l = 0; memcpy(&sp->u.r, ip + 1, sizeof sp->u.r); sp++; GO(2)
L_S: { Str *s = vm->lit[ip->b.u]; if (!s) s = vm_lit(vm, ip->b.i); sp->u.l = 0; sp->u.s = s; setnum(sp, V_STR, ip->a); sp++; GO(1) }
L_A: { int i = ip->a; if (i >= fp->argset) goto bail; copy16(sp, &fp->arg[i]); sp++; GO(1) }
L_V: FIND(&self->m, goto bail;) copy16(sp, p); sp++; GO(1)
L_B: if (!self->is_inst) goto bail; copy16(sp, &self->bv[ip->a]); sp++; GO(1)
L_L: FIND(&fp->loc, goto bail;) copy16(sp, p); sp++; GO(1)
L_G: FIND(&vm->global->m, goto bail;) copy16(sp, p); sp++; GO(1)
L_GB: if (!self->is_inst && self != vm->global) goto bail; copy16(sp, &vm->gv[ip->a]); sp++; GO(1)
L_C: if (!self->is_inst) goto bail; if (ip->a == I_image_number && (p = &self->bv[I_sprite_index])->t == V_REAL) { int i = (int)p->u.r; setnum(sp, V_REAL, 16); sp->u.l = 0; sp->u.r = i >= 0 && i < vm->g->nspr ? vm->g->spr[i].nframes : 0; sp++; GO(1) }
    if (ip->a == I_alarm) ALARMED(self); else computed(vm, self, ip->a); copy16(sp, &self->bv[ip->a]); sp++; GO(1)
L_XPUSH: L_XPOP: { const uint8_t *B = gm_at(vm->g, fp->c->base) + (uint32_t)dc->pc[ip - dc->in] * 4; uint32_t w = word(B), v = word(B + 4); sp = w >> 24 == 0x45 ? pop_var(vm, fp, sp, w, v) : push_var(vm, fp, sp, w, v); GO(1) }
L_ARR: p = indexed(vm, fp, ip->b.i, sp - 2, sp - 1); if (!p) goto bail; sp--; copy16(sp - 1, p); GO(1)
L_ARRSET: if (sp[-3].t == V_ARR || !(p = indexed(vm, fp, ip->b.i, sp - 2, sp - 1))) goto bail; sp -= 3; put(p, sp); GO(1)
L_ARRSET2: if (sp[-1].t == V_ARR || !(p = indexed(vm, fp, ip->b.i, sp - 3, sp - 2))) goto bail; put(p, sp - 1); sp -= 3; GO(1)
#define ARITH(E, OVER) { Val *a = sp - 2, *b = sp - 1; if (LIKELY(a->t == V_REAL && b->t == V_REAL)) { gm_real x = a->u.r, y = b->u.r; a->u.r = E; a->sz = (uint8_t)ip->a; sp--; GO(1) } \
        if (!ISNUM(a) || !ISNUM(b)) goto bail; int32_t r; if (a->t != V_REAL && b->t != V_REAL && !OVER(a->u.i, b->u.i, &r)) { a->t = V_I32; a->u.l = 0; a->u.i = r; a->sz = ip->a >> 8; sp--; GO(1) } \
        gm_real x = NUM(a), y = NUM(b); if (a->t != V_REAL && b->t != V_REAL) goto bail; a->t = V_REAL; a->u.r = E; a->sz = (uint8_t)ip->a; sp--; GO(1) }
L_AASUB: { int i = ip->a, j = ip[1].a, k = fp->argset; const Val *g = fp->arg, *a = g + i, *b = g + j; if (i >= k || j >= k) goto L_A;
    gm_real x, y; if (a->t == V_REAL) { x = a->u.r; if (b->t == V_REAL) y = b->u.r; else if (b->t == V_I32) y = (gm_real)b->u.i; else goto L_A; } else if (a->t == V_I32 && b->t == V_REAL) { x = (gm_real)a->u.i; y = b->u.r; } else goto L_A;
    setnum(sp, V_REAL, (uint8_t)ip[2].a); sp->u.l = 0; sp->u.r = x - y; sp++; GO(3) }
L_AACMP: { int i = ip->a, j = ip[1].a, k = fp->argset, m; const Val *g = fp->arg, *a = g + i, *b = g + j; if (i >= k || j >= k) goto L_A;
    gm_real x, y; if (a->t == V_REAL) { x = a->u.r; if (b->t == V_REAL) y = b->u.r; else if (b->t == V_I32) y = (gm_real)b->u.i; else goto L_A; } else if (a->t == V_I32 && b->t == V_REAL) { x = (gm_real)a->u.i; y = b->u.r; } else goto L_A;
    ORDER(m, x, y) ip += 2; if (m & ip->a) TAKE(ip) GO(1) }
L_AA: { int i = ip->a; if (i >= fp->argset) goto bail; copy16(sp, &fp->arg[i]); sp++; ip++; goto L_A; }
L_BB: if (!self->is_inst) goto bail; copy16(sp, &self->bv[ip->a]); sp++; ip++; goto L_B;
L_AADD: { int i = ip->a; const Val *b = &fp->arg[i]; if (i >= fp->argset || sp[-1].t != V_REAL) goto L_A; if (b->t == V_REAL) sp[-1].u.r += b->u.r; else if (b->t == V_I32) sp[-1].u.r += (gm_real)b->u.i; else goto L_A; sp[-1].sz = (uint8_t)ip[1].a; GO(2) }
L_ADD: if (__builtin_expect(sp[-1].t == V_STR, 0) && sp[-2].t == V_STR) { sp--; sp[-1].u.s = str_cat(vm, sp[-1].u.s, sp->u.s); sp[-1].sz = ip->a >> 8; GO(1) }
    ARITH(x + y, __builtin_add_overflow)
L_SUB: ARITH(x - y, __builtin_sub_overflow)
L_MUL: ARITH(x * y, __builtin_mul_overflow)
L_DIV: { Val *a = sp - 2, *b = sp - 1; if (!ISNUM(a) || !ISNUM(b)) goto bail; gm_real x = NUM(a), y = NUM(b); a->t = V_REAL; a->u.r = x / y; a->sz = (uint8_t)ip->a; sp--; GO(1) }
L_ARI: { Val *a = sp - 2, *b = sp - 1; int op = ip->a & 255;
    if (op == 11 && a->t == V_REAL && (b->t == V_REAL || b->t == V_I32)) {         /* the usual small cases of fmod, which is exact */
        gm_real x = a->u.r, y = b->t == V_REAL ? b->u.r : (gm_real)b->u.i; if (x >= 0 && x < y) { a->sz = ip->a >> 8; sp--; GO(1) }
        if (x >= y && y > 0 && x < y + y) { a->u.r = x - y; a->sz = ip->a >> 8; sp--; GO(1) }
    }
    Val r = arith(vm, op, *a, *b); r.sz = ip->a >> 8; *a = r; sp--; GO(1) }
L_NEG: if (sp[-1].t != V_REAL) goto bail; sp[-1].u.r = -sp[-1].u.r; GO(1)
L_NOTB: { int r = !truth(sp - 1); sp[-1].t = V_BOOL; sp[-1].u.l = 0; sp[-1].u.i = r; GO(1) }
L_CONVV: sp[-1].sz = 16; GO(1)
L_CONVI: { int32_t i; if (!small(sp - 1, &i)) goto bail; setnum(sp - 1, V_I32, 4); sp[-1].u.l = 0; sp[-1].u.i = i; GO(1) }
L_CONVR: { p = sp - 1; if (!ISNUM(p)) goto bail; if (p->t != V_REAL) { gm_real r = (gm_real)p->u.i; p->u.l = 0; p->u.r = r; } setnum(p, V_REAL, 8); GO(1) }
L_CONVB: { int r = truth(sp - 1); setnum(sp - 1, V_BOOL, 4); sp[-1].u.l = 0; sp[-1].u.i = r; GO(1) }
L_DUP: if (sp[-1].sz != ip->a) goto bail; *sp = sp[-1]; sp++; GO(1)
L_CMP: { Val *a = sp - 2, *b = sp - 1; int r; if (LIKELY(ISNUM(a) && ISNUM(b))) { int m; ORDER2(m, a, b) r = (m & ip->a) != 0; } else r = v_cmp(vm, *a, *b, ip->b.i); setnum(a, V_BOOL, 4); a->u.l = 0; a->u.i = r; sp--; GO(1) }
L_CMPBR: { Val *a = sp - 2, *b = sp - 1; int r; sp -= 2; if (LIKELY(ISNUM(a) && ISNUM(b))) { int m; ORDER2(m, a, b) r = m & ip->a; }
    else if (a->t == V_STR && b->t == V_STR && a->u.s->s[0] != b->u.s->s[0] && ((ip->a >> 8 & 7) == 3 || (ip->a >> 8 & 7) == 4)) r = ((ip->a >> 8 & 7) == 4) ^ (ip->a >> 11 & 1);      /* texts that differ in the first letter */
    else r = v_cmp(vm, *a, *b, ip->a >> 8 & 7) ^ (ip->a >> 11 & 1); if (r & 15) TAKE(ip) GO(1) }
#define KCMP(q) { const Val *a = (q); int m; if (LIKELY(a->t == V_REAL)) { gm_real x_ = a->u.r, y_ = ip[1].a ? (gm_real)ip[1].b.r : (gm_real)ip[1].b.i; ORDER(m, x_, y_) } \
        else if (LIKELY(ISNUM(a) && !ip[1].a)) m = a->u.i < ip[1].b.i ? 1 : a->u.i > ip[1].b.i ? 4 : 2; \
        else { Val k; k.t = ip[1].a ? V_REAL : V_I32; k.sz = 4; k.u.l = 0; if (ip[1].a) k.u.r = ip[1].b.r; else k.u.i = ip[1].b.i; m = v_cmp(vm, *a, k, ip->a >> 8 & 7) ^ (ip->a >> 11 & 1) ? 15 : 0; } \
        if (m & ip->a & 15) TAKE(ip) GO(2) }
L_KCMPBR: sp--; KCMP(sp)
L_DKCMPBR: if (sp[-1].sz != 16) goto bail; KCMP(sp - 1)
L_BRT: { sp--; int r = truth(sp); if (r == ip->a) TAKE(ip) GO(1) }
L_JMP: TAKE(ip)
L_POPV: PUT1(&self->m) GO(1)
L_POPB: if (!self->is_inst || sp[-1].t == V_ARR) goto bail; sp--; put(&self->bv[ip->a], sp); WROTE(self, ip->a); GO(1)
L_POPL: PUT1(&fp->loc) GO(1)
L_POPG: PUT1(&vm->global->m) GO(1)
L_POPZ: sp--; GO(1)
L_REV: { Val *a = sp - ip->a, *b = sp - 1; while (a < b) { Val x = *a; *a++ = *b; *b-- = x; } GO(1) }
#if __SIZEOF_POINTER__ == 4
#define CALLB_ ((Val (*)(Vm *, int, Val *))(uintptr_t)ip->b.u)(vm, n, a)
#else
#define CALLB_ vm_builtin_call(vm, ip->b.i, n, a)
#endif
#define BUILTIN Val *a; Val r; { int n = ip->a; a = sp - n; vm->cur_self = self; vm->cur_other = fp->other; vm->sp = (int)(sp - vm->st); fp->nb++; r = CALLB_; (void)r; }
L_KCALLBT: setconst(sp, ip); sp++; ip++;
L_CALLBT: { BUILTIN sp = a; ip++; int t = truth(&r); if (t == ip->a) TAKE(ip) GO(1) }
L_CALLB: { BUILTIN copy16(a, &r); sp = a + 1; GO(1) }
L_CALLBZ: { BUILTIN sp = a; GO(1) }
L_CALLS: L_CALLSZ: {                                        /* most scripts run right here, in a frame from dcs.fr */
    int n = ip->a & 255; Val *a = sp - n; Method *m = vm->fobj[ip->b.u]; Dc *d; vm->sp = (int)(sp - vm->st);
    if (__builtin_expect(!m, 0)) m = vm_method(vm, ip->b.i);
    if (LIKELY(m->code < dcs.n && (d = dcs.of[m->code]) != 0 && !m->bound && n <= 16 && FITS(d, a))) { Val r; if (d->easy && easy(vm, self, d, a, n, &r)) { vm->ncall++; ops += d->in[d->n - 1].b.i; copy16(a, &r); sp = a + (ip->a >> 8); GO(1) } BEGIN(d, m, a, n, ip + 1, ip->a >> 8) }
    if (__builtin_expect(m->bound, 0)) { Val r = vm_call(vm, m, self, fp->other, n, a); copy16(a, &r); } else enter(vm, m->code, m, self, fp->other, n, a, a);
    sp = a + (ip->a >> 8); GO(1) }
L_EVP: { int k = ip->b.i, from = self->obj; fp->nb++; if (k >= 0 && from >= 0 && vm->evtab[(size_t)from * vm->nslot + k].code >= 0) { const struct EvRef *x = &vm->evtab[(size_t)from * vm->nslot + k]; Dc *d; Fr *q; vm->cur_self = self; vm->cur_other = fp->other; vm->sp = (int)(sp - vm->st); if (x->code < dcs.n && (d = dcs.of[x->code]) != 0 && FITS(d, sp)) BEGIN_EVENT(x, ip + 1) vm_event(vm, self, fp->other, ip->a & 15, ip->a >> 4, from); } GO(1) }
L_EVPW: {                                                 /* with (...) event_perform(...): the loop in one go. Most instances have no such event */
    Env *e = fp->env; const Slot *w = ip + 1; int k = ip->b.i; if (e == fp->floor) goto L_EVP; const struct EvRef *t = vm->evtab + (k < 0 ? 0 : k); int ns = vm->nslot;
    for (;;) {
        int from = self->obj; fp->nb++;
        if (k >= 0 && from >= 0 && t[(size_t)from * ns].code >= 0) { const struct EvRef *x = &t[(size_t)from * ns]; Dc *d; Fr *q; vm->cur_self = self; vm->cur_other = fp->other; vm->sp = (int)(sp - vm->st); if (LIKELY(x->code < dcs.n && (d = dcs.of[x->code]) != 0 && FITS(d, sp))) BEGIN_EVENT(x, ip + 1) vm_event(vm, self, fp->other, ip->a & 15, ip->a >> 4, from); }
        int i = e->i + 1, n = e->n; Obj *o = 0;
        if (e->ob && e->epoch == d8_epoch && k >= 0) { const int *q = e->ob; int i0 = i; for (;; i++) { int c; while (i < n && (q[i] < 0 || (c = t[(size_t)q[i] * ns].code) < 0 || (c < vm->g->ncode && vm->g->code[c].start >= vm->g->code[c].len))) i++; if (i >= n || !(o = e->l[i])->dead) break; } fp->nb += (uint32_t)(i - i0); ops += (i - i0) * w->b.j.n; }       /* those without the event are passed over untouched */
        else while (i < n && (o = e->l[i])->dead) i++;
        if (i >= n) { ip++; goto L_WEND; }
        e->i = i; fp->self = self = o; ops += w->b.j.n; if (__builtin_expect(ops > (int32_t)fp->lim, 0)) goto many;
    } }
L_WEND: { Env *e = fp->env; if (e == fp->floor) goto bail; int i = e->i + 1, n = e->n; while (i < n && e->l[i]->dead) i++;
    if (i < n) { e->i = i; fp->self = self = e->l[i]; TAKE(ip) }
    Obj *o = e->self; if (!o) goto bail; fp->self = self = o; fp->other = e->other; fp->env = e->up; fp->ne--; free(e); GO(1) }
L_RETL: if (sp[-1].t == V_ARR) goto bail; put(fp->out, sp - 1); goto finish;
L_RET: copy16(fp->out, sp - 1); goto finish;
L_EXIT: L_END: *fp->out = fnone();
finish: ops += ip->b.i; if (!fp->back) { fp->ops = (uint32_t)ops; return 1; }
back: { Fr *q = fp; vm->nop += (uint32_t)ops; vm->nbuiltin += q->nb; if (__builtin_expect(q->env || q->done, 0)) { vm->nop += q->done; leave(q); } else if (q->loc.k) { if (__builtin_expect(q->loc.k != q->lk, 0)) leave(q); else q->loc = (VarMap){0}; }
    fp = q->up; vm->top = fp; vm->depth--; vm->cur_code = fp->c->name; vm->cur_fn = fp->fn; vm->sp = (int)(q->arg + q->argc - vm->st); sp = q->ra + (q->pushes & 1); if (q->pushes >> 8) { vm->ev_type = q->type; vm->ev_sub = q->sub; vm->ev_owner = q->own; } ip = q->back; dc = fp->dc; self = fp->self; ops = (int32_t)fp->ops; GO(0) }
many: { uint32_t o = dc->ord[ip - dc->in]; fp->ops = (uint32_t)ops + o; too_long(vm, fp); ops = -(int32_t)o; GO(0) }
L_BAIL: bail: { size_t i = (size_t)(ip - dc->in); fp->pc = (uint32_t)dc->pc[i] * 4; fp->sp = fp->lo + dc->dep[i]; fp->ops = (uint32_t)ops + dc->ord[i]; fp->ret = fnone(); fp->out = &fp->ret; if (!fp->back) return 0;
    Slot *to = fp->back; fp->back = 0; run(vm, fp, fp->pc, fp->sp); fp->back = to; copy16(fp->ra, &fp->ret); fp->ne = fp->lvl = fp->skip = fp->pend = 0; if (!fp->env) fp->floor = 0; ops = 0; goto back; }     /* the rest of a script that runs in here */
}
/* a slot that starts exactly at pc, if the stack is as high as it expects */
static inline int resume_at(const Fr *fp, const Dc *dc, uint32_t pc, const Val *sp) { if (pc & 3) return -1; uint32_t i = dc->map[pc >> 2]; return i != 0xFFFF && dc->pc[i] == pc >> 2 && sp == fp->lo + dc->dep[i] && fp->self ? (int)i : -1; }
static int slow(Vm *vm, Fr *fp, uint32_t pc, Val *sp);          /* as run(), and 2 when fast() can go on at fp->pc */
static int run(Vm *vm, Fr *fp, uint32_t pc, Val *sp) {
    for (;;) {
        Dc *dc = fp->dc; int i, r;
        if (dc && pc < fp->c->len && (i = resume_at(fp, dc, pc, sp)) >= 0) { fp->ops -= dc->ord[i]; if (fast(vm, fp, dc->in + i, sp, dc)) { r = 1; goto end; } pc = fp->pc; sp = fp->sp; }
        r = slow(vm, fp, pc, sp); if (r == 2) { pc = fp->pc; sp = fp->sp; continue; }
    end: vm->nop += fp->done + fp->ops; fp->done = 0; fp->ops = 0; return r;
    }
}
static D6_HOT void enter(Vm *vm, int ci, Method *fn, Obj *self, Obj *other, int argc, Val *argv, Val *out) {      /* the result goes to *out. out == argv: the arguments are the top of the value stack and nobody needs them afterwards */
    Gm *g = vm->g; if (ci < 0 || ci >= g->ncode) vm_err(vm, "code entry %d does not exist", ci);
    Code *c = &g->code[ci]; const char *oldname = vm->cur_code; vm->cur_code = c->name;
    if (++vm->depth > VM_DEPTH) vm_err(vm, "calls are nested too deep");
    vm->ncall++;
    int keepsp = vm->sp, na = argc > 16 ? argc : 16; Fr f;
    if (keepsp + na + LKEYS + LSLOTS >= SPMAX) stack_err(vm, 1);
    f.self = self; f.other = other; f.fn = fn; f.argc = f.argset = argc; f.loc = (VarMap){0};
    if (out == argv) f.arg = argv; else { f.arg = vm->st + keepsp; for (int i = 0; i < argc; i++) f.arg[i] = argv[i]; }
    for (int i = 0; i < argc; i++) f.arg[i].sz = 16;
    f.lk = (int32_t *)(f.arg + na); f.lo = f.arg + na + LKEYS + LSLOTS; f.hi = vm->st + SPMAX;
    f.env = f.floor = 0; f.ne = f.lvl = f.skip = f.pend = 0; f.ret = V_U; f.c = c; f.up = vm->top; vm->top = &f;
    if (__builtin_expect(scrub, 0) && !f.up) { if (dcs.fr) memset(dcs.fr, 0, (VM_DEPTH + 1) * sizeof *dcs.fr); scrub = 0; }
    f.ops = 0; f.done = 0; f.nb = 0; f.back = 0; f.out = &f.ret; f.lim = f.full = vm->oplimit > 1u << 30 ? 1u << 30 : (uint32_t)vm->oplimit;
    Obj *cs = vm->cur_self, *co = vm->cur_other; Method *cf = vm->cur_fn; vm->cur_fn = fn;
    Dc *dc = ci < dcs.n ? dcs.of[ci] : 0; if (__builtin_expect(!dc, 0)) dc = warm(vm, ci);
    if (__builtin_expect(!dc || !self || f.hi - f.lo <= dc->deep, 0)) { f.dc = 0; run(vm, &f, c->start, f.lo); }
    else { f.dc = dc; if (LIKELY(fast(vm, &f, dc->in + dc->first, f.lo, dc))) vm->nop += f.done + f.ops; else run(vm, &f, f.pc, f.sp); }
    vm->cur_self = cs; vm->cur_other = co; vm->cur_fn = cf; vm->nbuiltin += f.nb;
    vm->top = f.up; if (f.env || (f.loc.k && f.loc.k != f.lk)) leave(&f);
    vm->sp = keepsp; vm->depth--; vm->cur_code = oldname; copy16(out, &f.ret);
}
Val vm_exec(Vm *vm, int ci, Method *fn, Obj *self, Obj *other, int argc, Val *argv) { Val r; enter(vm, ci, fn, self, other, argc, argv, &r); return r; }
#undef V_U
#define V_U fnone()          /* the short name f below would get into the usual form */
#define f (*fp)
/* go straight to the next instruction, so the branch predictor sees one jump per kind of instruction */
#define NEXT { if (pc >= len) goto done; if (look) continue; if (__builtin_expect(ops >= lim, 0)) continue; ops++; at = pc; w = W(pc); pc += 4; goto *JT[w >> 24]; }
#define AGAIN if (pc < at && !look && (dc = looped(vm, &f)) != 0) look = 1;
#define t1 ((int)(w >> 16 & 15))
#define t2 ((int)(w >> 20 & 15))
#define ex ((int)(int16_t)w)
static __attribute__((noinline)) int slow(Vm *vm, Fr *fp, uint32_t pc, Val *sp) {
    Gm *g = vm->g; Code *c = f.c; Method *fn = f.fn; int fin = 1;
    const uint8_t *B = gm_at(g, c->base); const NameInfo *NI = vm->ni; uint32_t len = c->len, nnames = (uint32_t)g->nnames, v32 = 0;
    static const void *const JT[256] = { [0 ... 255] = &&L_other, [0xC0 ... 0xC3] = &&L_push, [0x84] = &&L_84, [0x45] = &&L_pop, [7] = &&L_conv, [8] = &&L_arith, [9] = &&L_arith, [12] = &&L_arith, [13] = &&L_arith,
        [0x15] = &&L_cmp, [0x9E] = &&L_popz, [0xB6] = &&L_jmp, [0xB7] = &&L_br, [0xB8] = &&L_br, [0xBB] = &&L_wend, [0xD9] = &&L_call, [0x99] = &&L_call };
    uint32_t ops = f.ops, lim = f.lim; const Dc *dc = f.dc; int look = dc != 0, first = 1;      /* look: stop where fast() can go on */
    const int16_t *dir = d8dir; const uint32_t dirn = d8dirn; uint32_t at, w;
    while (pc < len) {
        if (look) { if (first) first = 0; else if (resume_at(&f, dc, pc, sp) >= 0) { f.pc = pc; f.sp = sp; f.ops = ops; return 2; } }
        at = pc; w = W(pc); pc += 4;
        if (!LIKELY(++ops <= lim)) { f.ops = ops; too_long(vm, &f); ops = 0; lim = f.lim; }
        L_other: switch (w >> 24) {
        L_push: case 0xC0: case 0xC1: case 0xC2: case 0xC3: {
            if (LIKELY(t1 == 5)) {
                if (LIKELY((w & 0xFF00FFFFu) == 0xC000FFFFu && len - pc >= 4)) {            /* a plain variable of self */
                    uint32_t name = W(pc) - 0xA0000000u; Obj *o = f.self;
                    if (LIKELY(name < dirn && o)) {
                        int k = dir[name]; const Val *p = k >= 0 && o->is_inst ? &o->bv[k] : k >= -2 ? map_find(&o->m, (int)name) : 0;
                        if (LIKELY(p)) { ROOM(); pc += 4; copy16(sp, p); sp++; NEXT }
                    }
                }
                OPERAND(4); uint32_t name = v32 & 0x7FFFFFF, rt = v32 >> 24 & 0xF8; if (name >= nnames) goto badname;
                const NameInfo *q = &NI[name];
                if (LIKELY(rt == 0xA0)) {
                    uint32_t op = w >> 24; Val *p = plain(vm, &f, q, name, op == 0xC0 ? ex : op == 0xC1 ? -7 : op == 0xC2 ? -5 : -6);
                    if (LIKELY(p)) { ROOM(); copy16(sp, p); sp++; NEXT }
                } else if (rt == 0 && sp - 2 >= f.lo && sp[-1].t == V_I32 && sp[-2].t == V_I32 && q->arg < 0) {
                    Val *p = plain(vm, &f, q, name, sp[-2].u.i); uint32_t i = (uint32_t)sp[-1].u.i;
                    if (p && p->t == V_ARR && i < (uint32_t)p->u.a->n && (i < 32000 || g->v23)) { sp--; sp[-1] = p->u.a->v[i]; sp[-1].sz = 16; NEXT }
                }
                sp = push_var(vm, &f, sp, w, v32); NEXT
            }
            ROOM();
            if (t1 == 15) { sp->t = V_I32; sp->u.l = 0; sp->u.i = ex; }
            else if (t1 == 0) {
                OPERAND(8); uint32_t h = W(pc - 4); sp->t = V_REAL;
#ifdef GM_REAL32
                uint32_t e = h >> 20 & 0x7FF, b;               /* double to float, round to even, without the soft-float library */
                if (LIKELY(e > 896 && e < 1150)) { b = (h & 0x80000000u) | (e - 896) << 23 | (h & 0xFFFFF) << 3 | v32 >> 29; uint32_t r = v32 << 3; b += r > 0x80000000u || (r == 0x80000000u && (b & 1)); memcpy(&sp->u.r, &b, 4); }
                else
#endif
                { uint64_t u = v32 | (uint64_t)h << 32; double d; memcpy(&d, &u, 8); *sp = v_real((gm_real)d); }
            }
            else if (t1 == 1) { OPERAND(4); float x; memcpy(&x, &v32, 4); *sp = v_real(x); }
            else if (t1 == 3) { OPERAND(8); *sp = v_i64((int64_t)(v32 | (uint64_t)W(pc - 4) << 32)); }
            else if (t1 == 4) { OPERAND(4); *sp = v_bool(v32 != 0); }
            else if (t1 == 6) { OPERAND(4); if (v32 >= (uint32_t)g->nstr) vm_err(vm, "bad string number"); *sp = v_str(vm_lit(vm, v32)); }
            else if (t1 == 2) { OPERAND(4); if ((w & 0xFFFF) == 0x4655) { if (v32 >= (uint32_t)g->nfunc) vm_err(vm, "bad function number"); *sp = fnval(vm_method(vm, v32)); } else *sp = v_i32((int32_t)v32); }
            else { OPERAND(4); vm_err(vm, "push of unknown type %d", t1); }
            sp->sz = TSZ[t1]; sp++; NEXT
        }
        L_84: case 0x84: ROOM(); sp->t = V_I32; sp->sz = 4; sp->u.l = 0; sp->u.i = ex; sp++; NEXT
        L_pop: case 0x45: {
            if (t1 == 15) {                                     /* 8.3 swap form */
                HAVE(3); Val b = sp[-1], a = sp[-2], x = sp[-3];
                if (ex == 6) { HAVE(4); Val in = sp[-4]; sp[-4] = b; sp[-3] = in; } else sp[-3] = b;
                sp[-2] = x; sp[-1] = a; NEXT
            }
            OPERAND(4); uint32_t name = v32 & 0x7FFFFFF, rt = v32 >> 24 & 0xF8; if (name >= nnames) goto badname;
            if (LIKELY(rt == 0xA0 && ex == -1 && name < dirn && sp > f.lo && sp[-1].t != V_ARR && f.self)) {
                int k = dir[name]; Obj *o = f.self; Val *p = 0;
                if (k >= 0 && o->is_inst) { if (EASY[k]) { p = &o->bv[k]; WROTE(o, k); } } else if (k >= -2) { p = map_find(&o->m, (int)name); if (!p) p = map_put(&o->m, (int)name); }
                if (LIKELY(p)) { sp--; put(p, sp); NEXT }
            }
            const NameInfo *q = &NI[name];
            if (LIKELY(rt == 0xA0)) {
                if (sp > f.lo && sp[-1].t != V_ARR) {
                    Val *p = 0;
                    if (ex == -7) { p = map_find(&f.loc, name); if (!p) p = loc_put(&f, name); }
                    else if ((ex == -1 || ex == -5) && q->gbv < 0 && q->arg < 0) {
                        Obj *o = ex == -1 ? f.self : vm->global;
                        if (!o) {}
                        else if (q->ibv < 0 || !o->is_inst) { p = map_find(&o->m, name); if (!p) p = map_put(&o->m, name); }
                        else if (EASY[q->ibv]) { p = &o->bv[q->ibv]; WROTE(o, q->ibv); }      /* writing these has no side effect */
                    }
                    if (LIKELY(p)) { sp--; put(p, sp); NEXT }
                }
            } else if (rt == 0 && sp - 3 >= f.lo && q->arg < 0 && q->gbv < 0) {
                Val *v = t1 == 2 ? sp - 1 : sp - 3, *in = t1 == 2 ? sp - 3 : sp - 2, *ix = in + 1;
                if (ix->t == V_I32 && in->t == V_I32 && v->t != V_ARR) {
                    Val *p = plain(vm, &f, q, name, in->u.i); uint32_t i = (uint32_t)ix->u.i;
                    if (p && p->t == V_ARR && i < (uint32_t)p->u.a->n && (i < 32000 || g->v23) && (q->ibv < 0 || q->ibv == I_alarm)) { put(&p->u.a->v[i], v); sp -= 3; NEXT }
                }
            }
            sp = pop_var(vm, &f, sp, w, v32); NEXT
        }
        L_conv: case 7: {
            HAVE(1); int32_t i;
            if (t2 == 5) sp[-1].sz = 16;
            else if ((t2 == 2 || t2 == 15) && small(sp - 1, &i)) { sp[-1].t = V_I32; sp[-1].sz = 4; sp[-1].u.l = 0; sp[-1].u.i = i; }
            else if (t2 == 4 && sp[-1].t == V_BOOL) sp[-1].sz = 4;
            else sp[-1] = conv(vm, sp[-1], t2);
            NEXT
        }
        L_arith: case 8: case 9: case 12: case 13: {
            HAVE(2); Val *a = sp - 2, *b = sp - 1; int op = w >> 24;
            if (ISNUM(a) && ISNUM(b)) {
                if (a->t == V_REAL || b->t == V_REAL || op == 9) {
                    gm_real x = NUM(a), y = NUM(b); a->t = V_REAL; a->u.r = op == 12 ? x + y : op == 13 ? x - y : op == 8 ? x * y : x / y;
                    a->sz = d8sz[2 + (op == 9 || op == 13)][w >> 16 & 255]; sp--; NEXT
                }
                int32_t r; if (!(op == 12 ? __builtin_add_overflow(a->u.i, b->u.i, &r) : op == 13 ? __builtin_sub_overflow(a->u.i, b->u.i, &r) : __builtin_mul_overflow(a->u.i, b->u.i, &r))) {
                    a->t = V_I32; a->u.l = 0; a->u.i = r; a->sz = d8sz[op == 9 || op == 13][w >> 16 & 255]; sp--; NEXT }
            }
            Val r = arith(vm, op, *a, *b); r.sz = TSZ[restype(op, t1, t2)]; sp--; sp[-1] = r; NEXT
        }
        case 10: case 11: case 14: case 15: case 16: case 19: case 20: {
            HAVE(2); int op = w >> 24; Val r = arith(vm, op, sp[-2], sp[-1]); r.sz = TSZ[restype(op, t1, t2)]; sp--; sp[-1] = r; NEXT
        }
        case 0x11: {
            HAVE(1); if (sp[-1].t == V_REAL) { sp[-1].u.r = -sp[-1].u.r; NEXT }
            Val v = sp[-1]; int s = v.sz; v = v.t == V_I64 ? v_i64((int64_t)-(uint64_t)v.u.l) : v.t == V_I32 && v.u.i != INT32_MIN ? v_i32(-v.u.i) : v_real(-v_num(vm, v)); v.sz = s; sp[-1] = v; NEXT
        }
        case 0x12: { HAVE(1); Val v = sp[-1]; int s = v.sz; if (t1 == 4) v = v_bool(!v_true(v)); else if (v.t == V_BOOL) v = v_bool(!v.u.i); else v = v.t == V_I32 ? v_i32(~v.u.i) : v_i64(~v_int(vm, v)); v.sz = s; sp[-1] = v; NEXT }
        L_cmp: case 0x15: {
            HAVE(2); Val *a = sp - 2, *b = sp - 1; int r, kind = w >> 8 & 255;
            if (LIKELY(ISNUM(a) && ISNUM(b) && kind - 1u < 6)) {
                int lt, gt, eq;
                if (a->t != V_REAL && b->t != V_REAL) { lt = a->u.i < b->u.i; gt = a->u.i > b->u.i; eq = !(lt | gt); }
                else { gm_real x = NUM(a), y = NUM(b), d = x - y; lt = d < -vm->eps; gt = d > vm->eps; eq = x == y || (!(lt | gt) && d == d); }
                r = kind == 1 ? lt : kind == 2 ? lt | eq : kind == 3 ? eq : kind == 4 ? !eq : kind == 5 ? gt | eq : gt;
            } else r = v_cmp(vm, *a, *b, kind);
            if (LIKELY(pc < len)) {                             /* a branch nearly always follows: take it here */
                uint32_t w2 = W(pc), op2 = w2 >> 24;
                if (op2 == 0xB7 || op2 == 0xB8) { sp -= 2; ops++; pc = (op2 == 0xB7) == r ? JUMP(pc, w2) : pc + 4; AGAIN NEXT }
            }
            a->t = V_BOOL; a->sz = 4; a->u.l = 0; a->u.i = r; sp--; NEXT
        }
        case 0x86: {
            uint32_t e = w & 0xFFFF; if (g->v23 && e & 0x8000) { sp = dup_swap(vm, &f, sp, w); NEXT }
            int want = ((int)(g->bc >= 17 ? e & 0x7FFF : e & 0xFF) + 1) * TSZ[t1], n = 0; Val *a = sp; while (n < want && a > f.lo) n += (--a)->sz;
            if (n != want) vm_err(vm, "dup does not match the stack (%d of %d bytes)", n, want);
            for (Val *top = sp; a < top; a++) { ROOM(); *sp++ = *a; }
            NEXT
        }
        L_popz: case 0x9E: HAVE(1); sp--; NEXT
        case 0x9C: HAVE(1); f.ret = *--sp; goto done;
        case 0x9D: goto done;
        L_jmp: case 0xB6: pc = JUMP(at, w); AGAIN NEXT
        L_br: case 0xB7: case 0xB8: { HAVE(1); sp--; int r = sp->t == V_BOOL ? sp->u.i != 0 : v_true(*sp); if ((w >> 24 == 0xB7) == r) { pc = JUMP(at, w); AGAIN } NEXT }
        case 0xBA: {                                            /* 8.8 */
            if (f.ne == 32) vm_err(vm, "with is nested too deep");
            Env *e = with_start(vm, &f, popinst(vm, &f, &sp)); e->up = f.env; f.env = e; f.ne++;
            if (!e->n) pc = JUMP(at, w); else { f.other = f.self; f.self = e->l[e->i]; }
            NEXT
        }
        L_wend: case 0xBB: {
            if (f.env == f.floor) vm_err(vm, "end of with without a start");
            Env *e = f.env; int brk = (w & 0xFFFFFF) == 0xF00000; if (!brk) { e->i++; while (e->i < e->n && e->l[e->i]->dead) e->i++; }
            if (!brk && e->i < e->n) { f.self = e->l[e->i]; pc = JUMP(at, w); AGAIN } else { f.self = e->self; f.other = e->other; f.env = e->up; f.ne--; free(e); }
            NEXT
        }
        L_call: case 0xD9: case 0x99: {
            int n = w & 0xFFFF; Method *m; Obj *s = f.self, *o = f.other;
            if (w >> 24 == 0xD9) {
                OPERAND(4); if (n > 16384) vm_err(vm, "too many arguments");      /* a list written out in a script is one call with all its values */
                if (v32 >= (uint32_t)g->nfunc) vm_err(vm, "bad function number");
                m = vm->fobj[v32]; if (!m) m = vm_method(vm, v32);
                if (m->builtin < 0 && m->code < 0) {
                    if (m->code > F_ENDFINALLY || m->code < F_HOOK) vm->missing[v32]++;
                    if (m->code == F_HOOK && n == 2) {
                        HAVE(2); int32_t cat = (int32_t)v_int(vm, sp[-1]), fi = (int32_t)v_int(vm, sp[-2]); Val *b = sp - 2; *b = V_U; vm->sp = (int)(sp - vm->st);
                        f.ops = ops; if (guard(vm, fp, pc, b, cat, fi)) goto done; pc = f.pc; sp = f.sp; vm->cur_code = c->name; ops = f.ops; NEXT
                    }
                    if (m->code == F_UNHOOK) { if (f.skip) f.skip--; else if (f.lvl) { if (!n) { ROOM(); *sp++ = V_U; } f.pc = pc; f.sp = sp; fin = 0; goto done; } }
                    if (m->code == F_ENDFINALLY && f.pend) { f.pend = 0; vm->thrown = f.exc; vm->throwing = 1; vm_err(vm, "an exception was not caught"); }
                }
            } else {
                if (n > 256) vm_err(vm, "too many arguments");
                HAVE(2); Val fv = *--sp, in = *--sp; if (fv.t != V_FUNC) vm_err(vm, "tried to call a value that is %s", vm_typename(fv)); m = asfn(fv); Tgt t = target(vm, &f, in); if (t.o) { o = f.self; s = t.o; }
            }
            if (sp - n < f.lo) vm_err(vm, "stack underflow in a call");
            if (!n) ROOM();
            Val *a = sp - n; for (int i = 0; i < n / 2; i++) { Val x = a[i]; a[i] = a[n-1-i]; a[n-1-i] = x; }   /* arg0 was on top */
            vm->cur_fn = fn; vm->sp = (int)(sp - vm->st); Val r = vm_call(vm, m, s, o, n, a); vm->cur_code = c->name; r.sz = 16; *a = r; if (pc < len && W(pc) >> 24 == 0x9E) { ops++; pc += 4; sp = a; NEXT } sp = a + 1; NEXT
        }
        case 0xFF:
            if (t1 == 2) OPERAND(4); else v32 = 0;
            if (g->bc < 17) break;
            switch (ex) {
            case -1: { HAVE(1); int64_t i = v_int(vm, sp[-1]); if (i < 0 || (i >= 32000 && !g->v23)) vm_err(vm, "array index %lld is out of range", (long long)i); break; }
            case -2: { HAVE(2); int64_t i = v_int(vm, sp[-1]); if (sp[-2].t != V_ARR) vm_err(vm, "indexed value is not an array"); sp--; sp[-1] = *item(vm, sp[-1].u.a, i, 0); sp[-1].sz = 16; break; }
            case -3: { HAVE(3); int64_t i = v_int(vm, sp[-1]); if (sp[-2].t != V_ARR) vm_err(vm, "indexed value is not an array"); Val v = keep(vm, sp[-3]); *item(vm, sp[-2].u.a, i, 1) = v; sp -= 3; break; }
            case -4: { HAVE(2); int64_t i = v_int(vm, sp[-1]); if (sp[-2].t != V_ARR) vm_err(vm, "indexed value is not an array"); Val *p = item(vm, sp[-2].u.a, i, 1); if (p->t != V_ARR) { Arr *a = arr_new(vm, 0); *p = v_arr(a); a->owned = 1; } sp--; sp[-1] = *p; sp[-1].sz = 16; break; }
            case -5: HAVE(1); sp--; break;
            case -6: ROOM(); *sp++ = v_bool(statics_of(vm, &f)->static_done); break;
            case -7: statics_of(vm, &f)->static_done = 1; break;
            case -8: case -9: break;
            case -10: HAVE(1); ROOM(); *sp = v_bool(sp[-1].t == V_UNDEF); sp++; break;
            case -11: { ROOM(); int ty = v32 >> 24, i = v32 & 0xFFFFFF, scr = g->v244 ? 5 : 6; Val v = v_i32(i); if (ty == scr) { if (i >= g->nfunc) vm_err(vm, "bad function number"); v = fnval(vm_method(vm, i)); } v.sz = 16; *sp++ = v; break; }
            default: vm_err(vm, "unknown extended instruction %d", ex);
            }
            break;
        default: vm_err(vm, "unknown instruction %02x at 0x%x", w >> 24, at);
        }
    }
done:
    f.ops = ops; return fin;
cut: vm_err(vm, "code is cut short");
badname: vm_err(vm, "bad variable number");
}
#undef t1
#undef t2
#undef ex
#undef NEXT
#undef f
#undef V_U
#define V_U ((Val){ V_UNDEF, 16, { .l = 0 } })

Str *vm_lit(Vm *vm, int i) {                                    /* string constants are made once and never freed */
    if (!vm->lit[i]) { const char *s = vm->g->str[i]; size_t n = strlen(s); Str *p = calloc(1, sizeof(Str) + n + 1); p->gc.kind = V_STR; p->len = n; memcpy(p->s, s, n); vm->lit[i] = p; }
    return vm->lit[i];
}
