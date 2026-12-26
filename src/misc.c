/* Asynchronous events, time sources, hashes, compression, the action_* functions of Drag and Drop, and small leftovers. */
#include "vm_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define N(i) v_num(vm, a[i])
#define RET(x) return v_real((gm_real)(x))
typedef struct { int kind, id, status, x, age; Val v; } Async;
enum { TS_INITIAL, TS_ACTIVE, TS_PAUSED, TS_STOPPED };          /* the time_source_state_ constants */
typedef struct { int id, parent, state, frames, reps, done, after, once, wait; gm_real period, left; Method *fn; Arr *args; } Timer;     /* frames: the unit is frames, not seconds. wait: made or started in this frame */
typedef struct {
    Async *q; int n, cap, next; int group, gid, gok; char gname[64];    /* group: between buffer_async_group_begin and _end */
    Timer *t; int nt, capt, nextt; Val clip; struct { char name[64]; gm_real v; } hs[10]; int relative; int32_t head[4096];
} Misc;
static Misc *MS(Vm *vm) { if (!vm->misc) { Misc *m = calloc(1, sizeof *m); if (!m) vm_err(vm, "out of memory"); m->nextt = 2; m->next = 1; m->clip = V_U; for (int i = 0; i < 10; i++) strcpy(m->hs[i].name, "<nobody>"); vm->misc = m; } return vm->misc; }
static void *mem(Vm *vm, void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) vm_err(vm, "out of memory"); return p; }
static Str *S(Vm *vm, Val v) { return v_string(vm, v).u.s; }
static Val cstr(Vm *vm, const char *s) { return v_str(str_new(vm, s, strlen(s))); }
static int toint(Vm *vm, Val v) { int64_t n = v_int(vm, v); return n > INT32_MAX ? INT32_MAX : n < INT32_MIN ? INT32_MIN : (int)n; }
#define I(i) toint(vm, a[i])
void misc_mark(Vm *vm) { Misc *m = vm->misc; if (!m) return; vm_markv(&m->clip); for (int i = 0; i < m->n; i++) vm_markv(&m->q[i].v); for (int i = 0; i < m->nt; i++) { Val f = { V_FUNC, 16, { .f = m->t[i].fn } }; vm_markv(&f); if (m->t[i].args) { Val x = v_arr(m->t[i].args); vm_markv(&x); } } }
static Method *script(Vm *vm, int64_t n) { if (n >= 100000) n -= 100000; if (n < 0 || n >= vm->g->nscr) return 0; Method *m = method_new(vm); m->code = vm->g->scr[n].code; m->builtin = -1; return m; }
Method *misc_fn(Vm *vm, Val v) { if (v.t == V_FUNC) return v.u.f; Method *m = script(vm, v_int(vm, v)); if (!m) vm_err(vm, "a function is needed, but the value is %s", vm_typename(v)); return m; }

/* ---------- asynchronous events ---------- */
static const uint8_t SUB[] = { 72, 72, 80, 63, 60, 70 };                /* event number of each kind, under Other */
void async_post(Vm *vm, int kind, int id, int status, int x, Val v) {        /* also called while mixing, where an error could not be reported: a full queue drops the event */
    if (!vm->has_ev[7][SUB[kind]]) return;
    if (!vm->misc) { Misc *z = calloc(1, sizeof *z); if (!z) return; z->nextt = 2; z->next = 1; z->clip = V_U; for (int i = 0; i < 10; i++) strcpy(z->hs[i].name, "<nobody>"); vm->misc = z; } Misc *m = vm->misc;
    if (m->n >= 4096) return;
    if (m->n == m->cap) { int k = m->cap ? m->cap * 2 : 16; Async *q = realloc(m->q, k * sizeof *q); if (!q) return; m->q = q; m->cap = k; }
    m->q[m->n++] = (Async){ kind, id, status, x, 0, v };
}
static void fire(Vm *vm, int sub, int map) {                    /* async_load is there only during the event */
    Val was = vm->gv[G_async_load]; vm->gv[G_async_load] = v_real(map); int n = vm->ninst;
    for (int i = 0; i < n && i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (!o->dead) vm_event(vm, o, o, 7, sub, o->obj); }
    vm->gv[G_async_load] = was; data_map_free(vm, map);
}
static void send(Vm *vm, Async *e) {
    int m = data_map(vm);
    switch (e->kind) {
    case AS_VIDEO: data_map_put(vm, m, "type", cstr(vm, e->status ? "video_start" : "video_end")); break;
    case AS_GROUP: data_map_put(vm, m, "type", cstr(vm, "audiogroup_load")); data_map_put(vm, m, "group_id", v_real(e->id)); break;
    case AS_SOUND: data_map_put(vm, m, "sound_id", v_real(e->id)); data_map_put(vm, m, "asset_id", v_real(e->x)); data_map_put(vm, m, "was_stopped", v_bool(e->status)); break;
    case AS_IMAGE: data_map_put(vm, m, "filename", e->v); data_map_put(vm, m, "id", v_real(e->id)); data_map_put(vm, m, "status", v_real(e->status)); break;
    default: data_map_put(vm, m, "id", v_real(e->id)); data_map_put(vm, m, "status", v_bool(e->status)); if (e->kind == AS_DIALOG && e->v.t != V_UNDEF) data_map_put(vm, m, e->v.t == V_STR ? "result" : "value", e->v); }
    fire(vm, SUB[e->kind], m);
}
static int childof(Misc *m, int id, int top) { for (int k = 0; k < 64 && id > 1; k++) { if (id == top) return 1; int p = 0; for (int i = 0; i < m->nt; i++) if (m->t[i].id == id) p = m->t[i].parent; id = p; } return id == top; }
static Timer *timer(Vm *vm, Val v) { Misc *m = MS(vm); if (v.t == V_UNDEF) return 0; int64_t id = v_int(vm, v); for (int i = 0; i < m->nt; i++) if (m->t[i].id == id) return &m->t[i]; return 0; }
static int held(Misc *m, Timer *t) { for (int k = 0, id = t->parent; k < 64 && id > 1; k++) { int i = 0; while (i < m->nt && m->t[i].id != id) i++; if (i == m->nt) return 0; if (m->t[i].state == TS_PAUSED) return 1; id = m->t[i].parent; } return 0; }   /* by a paused parent */
static void timers(Vm *vm) {
    Misc *m = vm->misc; int n = m->nt; if (!n) return; gm_real fps = v_num(vm, vm->gv[G_room_speed]); if (!(fps >= 1)) fps = 60;
    int32_t *id = mem(vm, 0, n * sizeof *id); for (int i = 0; i < n; i++) id[i] = m->t[i].id;        /* functions may add and remove timers */
    Arr *keep = arr_new(vm, n); for (int i = 0; i < n; i++) keep->v[i] = v_i32(id[i]); free(id);     /* the array is freed by itself, also after an error */
    for (int i = 0; i < n; i++) {
        Timer *t = timer(vm, keep->v[i]); if (!t || t->state != TS_ACTIVE || held(m, t)) continue; if (t->wait) { t->wait = 0; continue; }
        gm_real dt = t->frames ? 1 : 1 / fps; t->left -= dt; if (t->left > (t->after ? dt * (gm_real)0.01 : dt / 2)) continue;
        int go = t->id; Method *f = t->fn; Arr *r = t->args; t->done++; if (t->reps >= 0 && t->done >= t->reps) t->state = TS_STOPPED; else { t->left += t->period; if (!(t->left > 0)) t->left = dt; }
        int k = r ? r->n : 0; if (k > 256) k = 256; Val x[256]; if (k) memcpy(x, r->v, k * sizeof(Val)); vm_call(vm, f, vm->global, vm->global, k, x);
        t = timer(vm, v_i32(go)); if (t && t->once && t->state == TS_STOPPED) { *t = m->t[--m->nt]; }
    }
}
void async_frame(Vm *vm) {
    Misc *m = vm->misc; if (!m) return; vm->sp = 0; timers(vm);
    int k = 0; while (k < m->n && m->q[k].age) k++;
    for (int i = k; i < m->n; i++) m->q[i].age = 1;             /* posted in this frame: wait for the next */
    while (k-- > 0 && m->n) { Async e = m->q[0]; memmove(m->q, m->q + 1, --m->n * sizeof *m->q); send(vm, &e); }
}
FN(e_async) {                               /* event number, map */
    NEED(2); int64_t s = v_int(vm, a[0]), m = v_int(vm, a[1]); if (s < 0 || s > 255) return V_U; fire(vm, (int)s, m < 0 || m > INT32_MAX ? -1 : (int)m); return V_U;
}

/* Files are read and written at once; only the news of it comes later. Files outside a group go to the folder "default". */
static void where(Misc *m, char *o, size_t n, Str *f) { snprintf(o, n, "%s/%s", m->group && *m->gname ? m->gname : "default", f->s); }
static Val asked(Vm *vm, int ok) { Misc *m = MS(vm); if (m->group) { m->gok &= ok; RET(m->gid); } int id = m->next++; async_post(vm, AS_BUFFER, id, ok, 0, V_U); RET(id); }
FN(u_save) {                                /* buffer, file, offset, size */
    NEED(4); Misc *m = MS(vm); uint32_t n; uint8_t *d = data_buf(vm, a[0], &n); Str *f = S(vm, a[1]); int64_t p = v_int(vm, a[2]), k = v_int(vm, a[3]); char b[256]; if (p < 0) p = 0; if (p > n) p = n; if (k < 0 || k > n - p) k = n - p; if (f->len > 180) return asked(vm, 0);
    where(m, b, sizeof b, f); return asked(vm, data_save(vm, b, d + p, (size_t)k) == 0 || data_save(vm, f->s, d + p, (size_t)k) == 0);      /* a host without folders gets the plain name */
}
FN(u_load) {
    NEED(4); Misc *m = MS(vm); uint32_t n; data_buf(vm, a[0], &n); Str *f = S(vm, a[1]); int64_t p = v_int(vm, a[2]), k = v_int(vm, a[3]); char b[256]; if (f->len > 180) return asked(vm, 0);
    where(m, b, sizeof b, f); uint8_t *d = data_load(vm, b, &n); if (!d) d = data_load(vm, f->s, &n); if (!d) return asked(vm, 0);
    if (k >= 0 && k < n) n = (uint32_t)k;
    data_buf_put(vm, a[0], p < 0 ? 0 : p, d, n); free(d); return asked(vm, 1);
}
FN(u_begin) { NEED(1); Misc *m = MS(vm); Str *s = S(vm, a[0]); m->group = 1; m->gok = 1; m->gid = m->next++; snprintf(m->gname, sizeof m->gname, "%s", s->s); return V_U; }
FN(u_end) { UNUSED; Misc *m = MS(vm); if (!m->group) RET(-1); m->group = 0; async_post(vm, AS_BUFFER, m->gid, m->gok, 0, V_U); RET(m->gid); }
/* there is no keyboard for questions: they are answered with their default */
static Val ask(Vm *vm, Val v) { int id = MS(vm)->next++; async_post(vm, AS_DIALOG, id, 1, 0, v); RET(id); }
FN(k_message) { NEED(1); if (vm->print) vm->print(S(vm, a[0])->s); return ask(vm, V_U); } FN(k_question) { NEED(1); if (vm->print) vm->print(S(vm, a[0])->s); return ask(vm, V_U); }
FN(k_string) { NEED(2); return ask(vm, v_string(vm, a[1])); } FN(k_integer) { NEED(2); return ask(vm, v_real(N(1))); }

/* ---------- time sources ---------- */
static Timer *mktimer(Vm *vm, Val period, Val unit, Val fn, Arr *args, int reps, int after, int parent) {
    Misc *m = MS(vm); gm_real p = v_num(vm, period); int fr = v_true(unit); Method *f = misc_fn(vm, fn); if (!(p > 0)) p = 0; if (fr) p = p < 1 ? 1 : (gm_real)floor((double)p);
    if (m->nt == m->capt) { if (m->nt >= 10000) vm_err(vm, "too many time sources"); int k = m->capt ? m->capt * 2 : 16; m->t = mem(vm, m->t, k * sizeof *m->t); m->capt = k; }
    Timer *t = &m->t[m->nt++]; *t = (Timer){ .id = m->nextt++, .parent = parent, .frames = fr, .reps = reps, .after = after, .period = p, .left = p, .fn = f, .args = args }; return t;
}
FN(t_later) { NEED(3); Timer *t = mktimer(vm, a[0], a[1], a[2], 0, c > 3 && v_true(a[3]) ? -1 : 1, 0, 1); t->once = t->wait = 1; t->state = TS_ACTIVE; RET(t->id); }
static void untimer(Misc *m, int id) { for (int i = 0; i < m->nt; i++) if (m->t[i].id == id) { m->t[i] = m->t[--m->nt]; return; } }
FN(t_cancel) { NEED(1); Timer *t = timer(vm, a[0]); if (t) untimer(vm->misc, t->id); return V_U; }
static Arr *arrof(Val *a, int c, int i) { return c > i && a[i].t == V_ARR ? a[i].u.a : 0; }
FN(t_create) { NEED(4); RET(mktimer(vm, a[1], a[2], a[3], arrof(a, c, 4), c > 5 ? I(5) : 1, c > 6 && v_true(a[6]), I(0))->id); }
#define TS NEED(1); Timer *t = timer(vm, a[0])
static void rewind_(Timer *t) { t->left = t->period; t->done = 0; }
FN(t_config) { NEED(4); TS; if (!t) return V_U; int id = t->id, on = t->state; Timer n = *mktimer(vm, a[1], a[2], a[3], arrof(a, c, 4), c > 5 ? I(5) : 1, c > 6 && v_true(a[6]), 0); Misc *m = vm->misc; m->nt--; t = timer(vm, v_i32(id)); n.id = id; n.parent = t->parent; n.once = t->once; n.state = on; *t = n; return V_U; }
FN(t_start) { TS; if (t) { rewind_(t); t->state = TS_ACTIVE; t->wait = 1; } return V_U; } FN(t_stop) { TS; if (t) t->state = TS_STOPPED; return V_U; }
FN(t_pause) { TS; if (t && t->state == TS_ACTIVE) t->state = TS_PAUSED; return V_U; } FN(t_resume) { TS; if (t && t->state == TS_PAUSED) t->state = TS_ACTIVE; return V_U; } FN(t_reset) { TS; if (t) { rewind_(t); t->state = TS_INITIAL; } return V_U; }
FN(t_destroy) { TS; if (t) { Misc *m = vm->misc; int id = t->id; for (int i = m->nt - 1; i >= 0; i--) if (i < m->nt && m->t[i].id != id && childof(m, m->t[i].id, id)) untimer(m, m->t[i--].id); untimer(m, id); } return V_U; }        /* with everything below it */
FN(t_exists) { NEED(1); return v_bool(a[0].t != V_UNDEF && (v_int(vm, a[0]) == 0 || v_int(vm, a[0]) == 1 || timer(vm, a[0]))); }
FN(t_state) { TS; RET(t ? t->state : v_int(vm, a[0]) == 0 || v_int(vm, a[0]) == 1 ? TS_ACTIVE : -1); } FN(t_period) { TS; RET(t ? t->period : -1); } FN(t_left) { TS; RET(t ? t->left : -1); } FN(t_done) { TS; RET(t ? t->done : -1); }
FN(t_reps) { TS; RET(t ? t->reps < 0 ? -1 : t->reps - t->done : -1); } FN(t_units) { TS; RET(t ? t->frames : 0); } FN(t_parent) { TS; RET(t ? t->parent : -1); }
FN(t_children) { NEED(1); Misc *m = MS(vm); int64_t p = v_int(vm, a[0]); Arr *r = arr_new(vm, 0); for (int i = 0; i < m->nt; i++) if (m->t[i].parent == p && !m->t[i].once) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_real(m->t[i].id); } return v_arr(r); }
FN(t_bpm) { NEED(1); gm_real b = N(0); RET(b > 0 ? 60 / b : 0); } FN(t_tobpm) { NEED(1); gm_real b = N(0); RET(b > 0 ? 60 / b : 0); }

/* ---------- MD5 (RFC 1321) and SHA-1 (FIPS 180-4) ---------- */
static uint32_t rol(uint32_t x, int n) { return x << n | x >> (32 - n); }
static void md5b(uint32_t *h, const uint8_t *p) {
    static const uint8_t R[4][4] = { {7,12,17,22}, {5,9,14,20}, {4,11,16,23}, {6,10,15,21} };
    static const uint32_t K[64] = {      /* the first 32 bits of |sin(i + 1)| */
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3]; for (int i = 0; i < 16; i++) w[i] = p[4*i] | p[4*i+1] << 8 | p[4*i+2] << 16 | (uint32_t)p[4*i+3] << 24;
    for (int i = 0; i < 64; i++) { uint32_t f; int g; if (i < 16) { f = (b & c) | (~b & d); g = i; } else if (i < 32) { f = (d & b) | (~d & c); g = (5*i + 1) & 15; } else if (i < 48) { f = b ^ c ^ d; g = (3*i + 5) & 15; } else { f = c ^ (b | ~d); g = 7*i & 15; } f += a + K[i] + w[g]; a = d; d = c; c = b; b += rol(f, R[i >> 4][i & 3]); }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
}
static void sha1b(uint32_t *h, const uint8_t *p) {
    uint32_t w[80], a = h[0], b = h[1], c = h[2], d = h[3], e = h[4]; for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4*i] << 24 | p[4*i+1] << 16 | p[4*i+2] << 8 | p[4*i+3]; for (int i = 16; i < 80; i++) w[i] = rol(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    for (int i = 0; i < 80; i++) { uint32_t t = rol(a, 5) + e + w[i] + (i < 20 ? ((b & c) | (~b & d)) + 0x5A827999 : i < 40 ? (b ^ c ^ d) + 0x6ED9EBA1 : i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDC : (b ^ c ^ d) + 0xCA62C1D6); e = d; d = c; c = rol(b, 30); b = a; a = t; }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}
static Val hash(Vm *vm, const uint8_t *d, size_t n, int sha) {  /* hexadecimal, small letters */
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 }; void (*f)(uint32_t *, const uint8_t *) = sha ? sha1b : md5b; size_t i = 0; for (; n - i >= 64; i += 64) f(h, d + i);
    uint8_t t[128] = {0}; size_t r = n - i, e = r < 56 ? 64 : 128; if (r) memcpy(t, d + i, r); t[r] = 0x80; uint64_t bits = (uint64_t)n * 8; for (int k = 0; k < 8; k++) t[e - 8 + k] = (uint8_t)(bits >> (sha ? 56 - 8 * k : 8 * k)); f(h, t); if (e > 64) f(h, t + 64);
    char o[41]; int k = 0; for (int j = 0; j < (sha ? 5 : 4); j++) for (int b = 0; b < 4; b++) { int x = h[j] >> (sha ? 24 - 8 * b : 8 * b) & 255; o[k++] = "0123456789abcdef"[x >> 4]; o[k++] = "0123456789abcdef"[x & 15]; } return v_str(str_new(vm, o, k));
}
static Val hstr(Vm *vm, int c, Val *a, int sha, int wide) {     /* wide: as UTF-16, low byte first */
    NEED(1); Str *s = S(vm, a[0]); if (!wide) return hash(vm, (uint8_t *)s->s, s->len, sha);
    uint8_t *o = mem(vm, 0, (size_t)s->len * 2 + 4); size_t n = 0;
    for (uint32_t i = 0; i < s->len;) { uint32_t k = (uint8_t)s->s[i++]; int m = k < 0xC0 ? 0 : k < 0xE0 ? 1 : k < 0xF0 ? 2 : 3; if (m) k &= 0x3F >> m; while (m-- && i < s->len && (s->s[i] & 0xC0) == 0x80) k = k << 6 | (s->s[i++] & 63); uint32_t u[2] = { k, 0 }; int q = 1; if (k > 0xFFFF) { k -= 0x10000; u[0] = 0xD800 | (k >> 10 & 1023); u[1] = 0xDC00 | (k & 1023); q = 2; } for (int j = 0; j < q; j++) { o[n++] = (uint8_t)u[j]; o[n++] = (uint8_t)(u[j] >> 8); } }
    Val v = hash(vm, o, n, sha); free(o); return v;
}
static Val hfile(Vm *vm, int c, Val *a, int sha) { NEED(1); uint32_t n; uint8_t *d = data_load(vm, S(vm, a[0])->s, &n); if (!d) return cstr(vm, ""); Val v = hash(vm, d, n, sha); free(d); return v; }
static uint8_t *part(Vm *vm, int c, Val *a, uint32_t *n) { NEED(1); uint8_t *d = data_buf(vm, a[0], n); int64_t p = c > 1 ? v_int(vm, a[1]) : 0, k = c > 2 ? v_int(vm, a[2]) : -1; if (p < 0) p = 0; if (p > *n) p = *n; if (k < 0 || k > *n - p) k = *n - p; *n = (uint32_t)k; return d + p; }     /* buffer, offset, size */
FN(h_md5) { return hstr(vm, c, a, 0, 0); } FN(h_md5w) { return hstr(vm, c, a, 0, 1); } FN(h_sha) { return hstr(vm, c, a, 1, 0); } FN(h_shaw) { return hstr(vm, c, a, 1, 1); } FN(h_md5f) { return hfile(vm, c, a, 0); } FN(h_shaf) { return hfile(vm, c, a, 1); }
FN(h_md5b) { uint32_t n; uint8_t *d = part(vm, c, a, &n); return hash(vm, d, n, 0); } FN(h_shab) { uint32_t n; uint8_t *d = part(vm, c, a, &n); return hash(vm, d, n, 1); }

/* ---------- buffer_compress and buffer_decompress: zlib (RFC 1950 and 1951) ---------- */
typedef struct { uint8_t *d; size_t n, cap; uint32_t acc; int k; } Bw;
static void bits(Vm *vm, Bw *b, uint32_t v, int n) { b->acc |= v << b->k; b->k += n; while (b->k >= 8) { if (b->n == b->cap) { b->cap = b->cap * 2 + 64; b->d = mem(vm, b->d, b->cap); } b->d[b->n++] = (uint8_t)b->acc; b->acc >>= 8; b->k -= 8; } }
static uint32_t flip(uint32_t v, int n) { uint32_t r = 0; while (n--) { r = r << 1 | (v & 1); v >>= 1; } return r; }
static void sym(Vm *vm, Bw *b, int s) { if (s < 144) bits(vm, b, flip(0x30 + s, 8), 8); else if (s < 256) bits(vm, b, flip(0x190 + s - 144, 9), 9); else if (s < 280) bits(vm, b, flip(s - 256, 7), 7); else bits(vm, b, flip(0xC0 + s - 280, 8), 8); }      /* the fixed code */
static const uint16_t LB[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 }, DB[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const uint8_t LX[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 }, DX[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
static uint32_t adler(const uint8_t *d, size_t n) { uint32_t p = 1, q = 0; while (n) { int k = n < 5000 ? (int)n : 5000; n -= k; while (k--) { p += *d++; q += p; } p %= 65521; q %= 65521; } return q << 16 | p; }
FN(z_pack) {
    uint32_t n; uint8_t *d = part(vm, c, a, &n); Misc *m = MS(vm); Bw b = {0}; memset(m->head, -1, sizeof m->head); bits(vm, &b, 0x9C78, 16); bits(vm, &b, 3, 3);
    for (uint32_t i = 0; i < n;) {
        uint32_t len = 0, dist = 0; if (n - i >= 4) { uint32_t h = ((d[i] | d[i+1] << 8 | d[i+2] << 16) * 2654435761u) >> 20; int32_t p = m->head[h]; m->head[h] = (int32_t)i; if (p >= 0 && i - p <= 32768) { uint32_t top = n - i < 258 ? n - i : 258; while (len < top && d[p + len] == d[i + len]) len++; dist = i - (uint32_t)p; } }
        if (len < 4) { sym(vm, &b, d[i++]); continue; }
        int k = 28; while (LB[k] > len) k--; sym(vm, &b, 257 + k); bits(vm, &b, len - LB[k], LX[k]); k = 29; while (DB[k] > dist) k--; bits(vm, &b, flip(k, 5), 5); bits(vm, &b, dist - DB[k], DX[k]); i += len;
    }
    sym(vm, &b, 256); bits(vm, &b, 0, (8 - b.k) & 7); uint32_t s = adler(d, n); for (int i = 24; i >= 0; i -= 8) bits(vm, &b, s >> i & 255, 8);
    int id = data_buf_new(vm, b.d, (uint32_t)b.n); free(b.d); RET(id);
}
typedef struct { const uint8_t *p, *e; uint32_t acc; int k, bad; } Br;
static uint32_t gb(Br *r, int n) { while (r->k < n) { if (r->p == r->e) { r->bad = 1; return 0; } r->acc |= (uint32_t)*r->p++ << r->k; r->k += 8; } uint32_t v = r->acc & ((1u << n) - 1); r->acc >>= n; r->k -= n; return v; }
typedef struct { uint16_t cnt[16], sym[288]; } Huf;
static void huf(Huf *h, const uint8_t *len, int n) { uint16_t at[16]; memset(h->cnt, 0, sizeof h->cnt); for (int i = 0; i < n; i++) h->cnt[len[i]]++; h->cnt[0] = 0; at[1] = 0; for (int i = 1; i < 15; i++) at[i+1] = at[i] + h->cnt[i]; for (int i = 0; i < n; i++) if (len[i]) h->sym[at[len[i]]++] = (uint16_t)i; }
static int code(Br *r, Huf *h) { int v = 0, first = 0, at = 0; for (int l = 1; l < 16; l++) { v |= (int)gb(r, 1); if (r->bad) return -1; int k = h->cnt[l]; if (v - first < k) return h->sym[at + v - first]; at += k; first = (first + k) << 1; v <<= 1; } r->bad = 1; return -1; }
#define MOST (64u << 20)                    /* largest result */
static int unpack(Vm *vm, const uint8_t *d, size_t n, Bw *o) {  /* 1 = good */
    if (n < 6 || (d[0] & 15) != 8 || (d[0] << 8 | d[1]) % 31 || d[1] & 32) return 0; Br r = { d + 2, d + n, 0, 0, 0 }; int last = 0;
#define OUT(b) do { if (o->n == o->cap) { if (o->cap >= MOST) return 0; o->cap = o->cap * 2 + 256; o->d = mem(vm, o->d, o->cap); } o->d[o->n++] = (uint8_t)(b); } while (0)
    while (!last) {
        last = (int)gb(&r, 1); int t = (int)gb(&r, 2); if (r.bad || t == 3) return 0;
        if (!t) { gb(&r, r.k & 7); uint32_t l = gb(&r, 16), k = gb(&r, 16); if (r.bad || (l ^ k) != 0xFFFF) return 0; while (l--) { uint32_t b = gb(&r, 8); if (r.bad) return 0; OUT(b); } continue; }
        uint8_t len[320]; int nl = 288, nd = 30; Huf L, D;
        if (t == 1) { for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8; memset(len + 288, 5, 30); }
        else {
            static const uint8_t ord[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 }; nl = (int)gb(&r, 5) + 257; nd = (int)gb(&r, 5) + 1; int nc = (int)gb(&r, 4) + 4; if (r.bad || nl > 286 || nd > 30) return 0;
            uint8_t cl[19] = {0}; for (int i = 0; i < nc; i++) cl[ord[i]] = (uint8_t)gb(&r, 3); huf(&L, cl, 19);
            for (int i = 0; i < nl + nd;) { int s = code(&r, &L); if (s < 0) return 0; if (s < 16) { len[i++] = (uint8_t)s; continue; } if (s == 16 && !i) return 0; int v = s == 16 ? len[i-1] : 0, k = s == 16 ? 3 + (int)gb(&r, 2) : s == 17 ? 3 + (int)gb(&r, 3) : 11 + (int)gb(&r, 7); if (r.bad || i + k > nl + nd) return 0; while (k--) len[i++] = (uint8_t)v; }
        }
        huf(&L, len, nl); huf(&D, len + nl, nd);
        for (;;) {
            int s = code(&r, &L); if (s < 0) return 0; if (s < 256) { OUT(s); continue; } if (s == 256) break; s -= 257; if (s > 28) return 0;
            int k = LB[s] + (int)gb(&r, LX[s]), q = code(&r, &D); if (q < 0 || q > 29) return 0; size_t dist = DB[q] + gb(&r, DX[q]); if (r.bad || dist > o->n) return 0; while (k--) { int b = o->d[o->n - dist]; OUT(b); }
        }
    }
    gb(&r, r.k & 7); uint32_t s = 0; for (int i = 0; i < 4; i++) s = s << 8 | gb(&r, 8); return !r.bad && s == adler(o->d, o->n);
}
FN(z_unpack) { uint32_t n; uint8_t *d = part(vm, c, a, &n); Bw o = {0}; int ok = unpack(vm, d, n, &o), id = ok ? data_buf_new(vm, o.d, (uint32_t)o.n) : -1; free(o.d); RET(id); }

/* ---------- scripts, structs, the machine ---------- */
FN(s_exists) { NEED(1); if (a[0].t == V_FUNC) return v_bool(1); if (a[0].t == V_UNDEF || a[0].t == V_STR) return v_bool(0); int64_t n = v_int(vm, a[0]); if (n >= 100000) n -= 100000; return v_bool(n >= 0 && n < vm->g->nscr); }
FN(s_execx) {                               /* script, array, [offset, count] */
    NEED(1); Method *f = misc_fn(vm, a[0]); Arr *r = arrof(a, c, 1); if (!r) return vm_call(vm, f, vm->cur_self, vm->cur_other, 0, 0); int64_t o = c > 2 ? v_int(vm, a[2]) : 0, n = c > 3 ? v_int(vm, a[3]) : r->n; if (o < 0) o += r->n; if (o < 0) o = 0; if (o > r->n) o = r->n; int st = n < 0 ? -1 : 1; n = n < 0 ? (n < -(o + 1) ? o + 1 : -n) : n > r->n - o ? r->n - o : n; if (st < 0 && o == r->n) o--, n = n > r->n ? r->n : n;
    if (n > 256) vm_err(vm, "too many arguments"); Val x[256]; for (int i = 0; i < n; i++) x[i] = r->v[o + i * st]; return vm_call(vm, f, vm->cur_self, vm->cur_other, (int)n, x);
}
static int nameof(Vm *vm, const char *s) { return gm_find(vm->g, s); }
FN(w_new) { NEED(1); Obj *o = obj_new(vm); int k = nameof(vm, "ref"); if (k >= 0) *map_put(&o->m, k) = a[0]; return v_obj(o); }      /* the struct inside stays alive with it */
FN(w_alive) { NEED(1); int k = nameof(vm, "ref"); Val *p = a[0].t == V_OBJ && k >= 0 ? map_get(&a[0].u.o->m, k) : 0; return v_bool(a[0].t == V_OBJ && (!p || (p->t != V_UNDEF && !(p->t == V_OBJ && p->u.o->dead == 1)))); }
FN(i_get) { NEED(1); int64_t i = v_int(vm, a[0]); if (i >= 0) for (int k = 0; k < vm->ninst; k++) if (!vm->inst[k]->dead && !i--) RET(vm->inst[k]->iid); RET(-4); }
FN(x_geteps) { UNUSED; RET(vm->eps); } FN(x_lin) { NEED(1); RET(pow(10, (double)N(0) / 20)); } FN(x_db) { NEED(1); double v = (double)N(0); RET(v > 0 ? 20 * log10(v) : -144); }
FN(x_recttri) {                             /* rectangle, then triangle: 0 apart, 1 the rectangle is inside, 2 they overlap */
    NEED(10); double x0 = N(0), y0 = N(1), x1 = N(2), y1 = N(3), t; if (x0 > x1) { t = x0; x0 = x1; x1 = t; } if (y0 > y1) { t = y0; y0 = y1; y1 = t; } double q[3][2], p[4][2] = {{x0,y0},{x1,y0},{x1,y1},{x0,y1}}; for (int i = 0; i < 6; i++) q[i/2][i%2] = N(4 + i);
    double ar = (q[1][0]-q[0][0])*(q[2][1]-q[0][1]) - (q[2][0]-q[0][0])*(q[1][1]-q[0][1]), lx = fmin(q[0][0], fmin(q[1][0], q[2][0])), rx = fmax(q[0][0], fmax(q[1][0], q[2][0])), ty = fmin(q[0][1], fmin(q[1][1], q[2][1])), by = fmax(q[0][1], fmax(q[1][1], q[2][1])); int all = 1; if (rx < x0 || lx > x1 || by < y0 || ty > y1) RET(0);
    for (int i = 0; i < 3; i++) { int j = (i + 1) % 3, out = 0; for (int k = 0; k < 4; k++) { double d = (q[j][0]-q[i][0])*(p[k][1]-q[i][1]) - (q[j][1]-q[i][1])*(p[k][0]-q[i][0]); if (ar < 0) d = -d; if (d < 0) out++; } if (out == 4) RET(0); if (out) all = 0; } RET(all ? 1 : 2);
}
FN(k_set) { NEED(1); MS(vm)->clip = v_string(vm, a[0]); return V_U; } FN(k_get) { UNUSED; Val v = MS(vm)->clip; return v.t == V_STR ? v : cstr(vm, ""); } FN(k_has) { UNUSED; Val v = MS(vm)->clip; return v_bool(v.t == V_STR && v.u.s->len); }
FN(d_msgx) { NEED(1); Str *f = S(vm, a[0]); Arr *r = arrof(a, c, 1); Str *o = str_new(vm, "", 0); uint32_t from = 0; for (uint32_t i = 0; i < f->len; i++) if (f->s[i] == '{') { uint32_t j = i + 1; int k = 0; while (j < f->len && f->s[j] >= '0' && f->s[j] <= '9' && k < 1000) k = k * 10 + f->s[j++] - '0'; if (j > i + 1 && j < f->len && f->s[j] == '}' && r && k < r->n) { o = str_cat(vm, str_cat(vm, o, str_new(vm, f->s + from, i - from)), S(vm, r->v[k])); from = j + 1; i = j; } } o = str_cat(vm, o, str_new(vm, f->s + from, f->len - from)); if (vm->print) vm->print(o->s); return V_U; }
FN(o_info) { UNUSED; RET(data_map(vm)); } FN(o_stack) { UNUSED; Arr *r = arr_new(vm, 1); r->v[0] = cstr(vm, vm->cur_code ? vm->cur_code : ""); return v_arr(r); }
static Room *rm(Vm *vm, Val v) { int64_t i = v_int(vm, v); return i >= 0 && i < vm->g->nroom ? &vm->g->room[i] : 0; }
static Val beside(Vm *vm, int c, Val *a, int d) { NEED(1); Gm *g = vm->g; int64_t r = v_int(vm, a[0]); for (int i = 0; i < g->norder; i++) if (g->order[i] == r) RET(i + d >= 0 && i + d < g->norder ? g->order[i+d] : -1); RET(-1); }
FN(r_next) { return beside(vm, c, a, 1); } FN(r_prev) { return beside(vm, c, a, -1); }
static int span_(int n) { return n < 1 ? 1 : n > 1000000 ? 1000000 : n; } FN(r_width) { NEED(2); Room *r = rm(vm, a[0]); if (r) r->w = span_(I(1)); return V_U; } FN(r_height) { NEED(2); Room *r = rm(vm, a[0]); if (r) r->h = span_(I(1)); return V_U; }
/* the ten best scores, kept while the game runs */
FN(s_add) { NEED(2); Misc *m = MS(vm); Str *s = S(vm, a[0]); gm_real v = N(1); int i = 0; while (i < 10 && !(v > m->hs[i].v)) i++; if (i == 10) return V_U; memmove(&m->hs[i+1], &m->hs[i], (9 - i) * sizeof m->hs[0]); snprintf(m->hs[i].name, sizeof m->hs[i].name, "%s", s->s); m->hs[i].v = v; return V_U; }
FN(s_clear) { UNUSED; Misc *m = MS(vm); for (int i = 0; i < 10; i++) { strcpy(m->hs[i].name, "<nobody>"); m->hs[i].v = 0; } return V_U; }
FN(s_name) { NEED(1); int64_t i = v_int(vm, a[0]); return cstr(vm, i >= 1 && i <= 10 ? MS(vm)->hs[i-1].name : ""); } FN(s_value) { NEED(1); int64_t i = v_int(vm, a[0]); RET(i >= 1 && i <= 10 ? MS(vm)->hs[i-1].v : 0); }
FN(u_partial) { NEED(5); uint32_t n; data_buf(vm, a[0], &n); uint8_t *d = data_load(vm, S(vm, a[1])->s, &n); int64_t p = v_int(vm, a[2]), k = v_int(vm, a[3]), to = v_int(vm, a[4]); if (!d) return V_U; if (p < 0) p = 0; if (p > n) p = n; if (k < 0 || k > n - p) k = n - p; data_buf_put(vm, a[0], to < 0 ? 0 : to, d + p, (uint32_t)k); free(d); return V_U; }
static Val nums(Val v, int n) { if (v.t != V_ARR || v.u.a->n != n) return v_bool(0); for (int i = 0; i < n; i++) { int t = v.u.a->v[i].t; if (t == V_STR || t == V_UNDEF || t == V_ARR || t == V_OBJ || t == V_FUNC) return v_bool(0); } return v_bool(1); } FN(is_mat) { NEED(1); return nums(a[0], 16); } FN(is_v3) { NEED(1); return nums(a[0], 3); } FN(is_v4) { NEED(1); return nums(a[0], 4); }
FN(f_drive) { NEED(1); Str *s = S(vm, a[0]); return v_str(str_new(vm, s->s, s->len > 1 && s->s[1] == ':' ? 2 : 0)); }
FN(w_any) { NEED(1); if (a[0].t == V_ARR) for (int i = 0; i < a[0].u.a->n; i++) { Val v = a[0].u.a->v[i]; if (v_true(w_alive(vm, 1, &v))) return v_bool(1); } return v_bool(0); }
FN(p24) { UNUSED; RET(24); } FN(empty) { UNUSED; return cstr(vm, ""); } FN(nop) { UNUSED; return V_U; } FN(zero) { UNUSED; RET(0); } FN(no) { UNUSED; return v_bool(0); } FN(yes) { UNUSED; return v_bool(1); }

/* ---------- Drag and Drop: action_* ----------
 * "Relative" is a setting that action_set_relative makes just before the action. Angles, directions and comparison numbers as in the old
 * action library: 0 equal, 1 smaller, 2 larger, 3 smaller or equal, 4 larger or equal. */
static int find(int *k, const char *n) { if (!*k) *k = vm_builtin_find(n) + 1; return *k - 1; }
#define DO(name, n, ...) do { static int k_; int f_ = find(&k_, name); Val x_[] = { __VA_ARGS__ }; if (f_ >= 0) vm_builtin_call(vm, f_, n, x_); } while (0)
#define GIVE(name, n, ...) do { static int k_; int f_ = find(&k_, name); Val x_[] = { __VA_ARGS__ }; return f_ >= 0 ? vm_builtin_call(vm, f_, n, x_) : v_real(0); } while (0)
#define ME Obj *o = vm->cur_self; if (!o || !o->is_inst) return V_U
static gm_real rel(Vm *vm, gm_real v, gm_real base) { return MS(vm)->relative ? v + base : v; }
#define PX(i) v_real(rel(vm, N(i), R(o, I_x)))
#define PY(i) v_real(rel(vm, N(i), R(o, I_y)))
static void put(Vm *vm, Obj *o, int i, gm_real v) { o->bv[i] = v_real(v); WROTE(o, i); vm_stored(vm, o, i, -1); }
static Val compare(gm_real x, gm_real y, int64_t op) { return v_bool(op == 1 ? x < y : op == 2 ? x > y : op == 3 ? x <= y : op == 4 ? x >= y : x == y); }
FN(a_rel) { NEED(1); MS(vm)->relative = v_true(a[0]); return V_U; }
FN(a_move) {                                /* nine digits in the order of the number keys: 1 = down left, 5 = stop, 9 = up right */
    static const int16_t D[9] = { 225, 270, 315, 180, -1, 0, 135, 90, 45 }; NEED(2); ME; Str *s = S(vm, a[0]); int k[9], n = 0; for (uint32_t i = 0; i < 9 && i < s->len; i++) if (s->s[i] == '1') k[n++] = (int)i; if (!n) return V_U;
    static int r_; Val nine = v_real(n - 1); int f = find(&r_, "irandom"); int i = n > 1 ? k[(int)v_int(vm, vm_builtin_call(vm, f, 1, &nine))] : k[0]; if (D[i] < 0) { put(vm, o, I_speed, 0); return V_U; } gm_real sp = rel(vm, N(1), R(o, I_speed)); put(vm, o, I_direction, D[i]); put(vm, o, I_speed, sp); return V_U;
}
FN(a_motion) { NEED(2); if (MS(vm)->relative) DO("motion_add", 2, a[0], a[1]); else DO("motion_set", 2, a[0], a[1]); return V_U; }
FN(a_hsp) { NEED(1); ME; put(vm, o, I_hspeed, rel(vm, N(0), R(o, I_hspeed))); return V_U; } FN(a_vsp) { NEED(1); ME; put(vm, o, I_vspeed, rel(vm, N(0), R(o, I_vspeed))); return V_U; }
FN(a_grav) { NEED(2); ME; put(vm, o, I_gravity_direction, rel(vm, N(0), R(o, I_gravity_direction))); put(vm, o, I_gravity, rel(vm, N(1), R(o, I_gravity))); return V_U; } FN(a_fric) { NEED(1); ME; put(vm, o, I_friction, rel(vm, N(0), R(o, I_friction))); return V_U; }
FN(a_point) { NEED(3); ME; DO("move_towards_point", 3, PX(0), PY(1), a[2]); return V_U; } FN(a_revx) { UNUSED; ME; put(vm, o, I_hspeed, -R(o, I_hspeed)); return V_U; } FN(a_revy) { UNUSED; ME; put(vm, o, I_vspeed, -R(o, I_vspeed)); return V_U; }
FN(a_to) { NEED(2); ME; Val x = PX(0), y = PY(1); o->bv[I_x] = x; o->bv[I_y] = y; WROTE(o, I_x); return V_U; } FN(a_home) { UNUSED; ME; o->bv[I_x] = o->bv[I_xstart]; o->bv[I_y] = o->bv[I_ystart]; WROTE(o, I_x); return V_U; }
FN(a_snap) { NEED(2); DO("move_snap", 2, a[0], a[1]); return V_U; } FN(a_wrap) { NEED(1); int64_t k = v_int(vm, a[0]); DO("move_wrap", 3, v_bool(k != 1), v_bool(k != 0), v_real(0)); return V_U; }
FN(a_contact) { NEED(3); if (v_true(a[2])) DO("move_contact_all", 2, a[0], a[1]); else DO("move_contact_solid", 2, a[0], a[1]); return V_U; } FN(a_bounce) { NEED(2); if (v_true(a[1])) DO("move_bounce_all", 1, a[0]); else DO("move_bounce_solid", 1, a[0]); return V_U; }
FN(a_path) { NEED(4); DO("path_start", 4, a[0], a[1], a[2], a[3]); return V_U; } FN(a_pathend) { UNUSED; DO("path_end", 0, V_U); return V_U; } FN(a_pathpos) { NEED(1); ME; put(vm, o, I_path_position, rel(vm, N(0), R(o, I_path_position))); return V_U; } FN(a_pathsp) { NEED(1); ME; put(vm, o, I_path_speed, rel(vm, N(0), R(o, I_path_speed))); return V_U; }
FN(a_linear) { NEED(4); ME; DO("mp_linear_step", 4, PX(0), PY(1), a[2], a[3]); return V_U; } FN(a_potential) { NEED(4); ME; DO("mp_potential_step", 4, PX(0), PY(1), a[2], a[3]); return V_U; }
static Obj *create(Vm *vm, Val ob, Val x, Val y) { static int k_; int f = find(&k_, "instance_create"); Val p[3] = { x, y, ob }; return inst_find(vm, v_int(vm, vm_builtin_call(vm, f, 3, p))); }
FN(a_create) { NEED(3); ME; create(vm, a[0], PX(1), PY(2)); return V_U; } FN(a_createm) { NEED(5); ME; Obj *n = create(vm, a[0], PX(1), PY(2)); if (n) { put(vm, n, I_direction, N(4)); put(vm, n, I_speed, N(3)); } return V_U; }
FN(a_creater) { NEED(6); ME; int k[4], n = 0; for (int i = 0; i < 4; i++) if (a[i].t != V_UNDEF && v_int(vm, a[i]) >= 0) k[n++] = i; if (!n) return V_U; static int r_; Val top = v_real(n - 1); int i = k[(int)v_int(vm, vm_builtin_call(vm, find(&r_, "irandom"), 1, &top))]; create(vm, a[i], PX(4), PY(5)); return V_U; }
FN(a_change) { NEED(2); inst_change(vm, vm->cur_self, I(0), v_true(a[1])); return V_U; } FN(a_kill) { UNUSED; ME; inst_destroy(vm, o, 1); return V_U; } FN(a_killpos) { NEED(2); ME; DO("position_destroy", 2, PX(0), PY(1)); return V_U; }
FN(a_sprite) { NEED(3); ME; put(vm, o, I_sprite_index, N(0)); if (N(1) >= 0) put(vm, o, I_image_index, N(1)); put(vm, o, I_image_speed, N(2)); return V_U; }
FN(a_trans) { NEED(4); ME; int64_t m = v_int(vm, a[3]); put(vm, o, I_image_xscale, m & 1 ? -N(0) : N(0)); put(vm, o, I_image_yscale, m & 2 ? -N(1) : N(1)); put(vm, o, I_image_angle, N(2)); return V_U; } FN(a_color) { NEED(2); ME; put(vm, o, I_image_blend, N(0)); put(vm, o, I_image_alpha, N(1)); return V_U; }
FN(a_sound) { NEED(2); DO("audio_play_sound", 3, a[0], v_real(0), a[1]); return V_U; } FN(a_nosound) { NEED(1); DO("audio_stop_sound", 1, a[0]); return V_U; } FN(a_ifsound) { NEED(1); GIVE("audio_is_playing", 1, a[0]); }
FN(a_room) { NEED(1); DO("room_goto", 1, a[0]); return V_U; } FN(a_next) { UNUSED; DO("room_goto_next", 0, V_U); return V_U; } FN(a_prev) { UNUSED; DO("room_goto_previous", 0, V_U); return V_U; } FN(a_again) { UNUSED; DO("room_restart", 0, V_U); return V_U; } FN(a_end) { UNUSED; vm->quit = 1; return V_U; } FN(a_restart) { UNUSED; vm->restart = 1; return V_U; }
static Val placed(Vm *vm, int d) { Gm *g = vm->g; for (int i = 0; i < g->norder; i++) if (g->order[i] == vm->room) return v_bool(i + d >= 0 && i + d < g->norder); return v_bool(0); } FN(a_ifnext) { UNUSED; return placed(vm, 1); } FN(a_ifprev) { UNUSED; return placed(vm, -1); }
FN(a_alarm) { NEED(2); ME; int64_t k = v_int(vm, a[1]); Val *p = &o->bv[I_alarm]; gm_real was = p->t == V_ARR && k >= 0 && k < p->u.a->n ? v_num(vm, p->u.a->v[k]) : 0; DO("alarm_set", 2, a[1], v_real(rel(vm, N(0), was < 0 ? 0 : was))); return V_U; }
FN(a_msg) { NEED(1); if (vm->print) vm->print(S(vm, a[0])->s); return V_U; }
FN(a_free) { NEED(3); ME; if (v_true(a[2])) GIVE("place_empty", 2, PX(0), PY(1)); GIVE("place_free", 2, PX(0), PY(1)); } FN(a_hit) { NEED(3); return v_bool(!v_true(a_free(vm, c, a))); } FN(a_at) { NEED(3); ME; GIVE("place_meeting", 3, PX(1), PY(2), a[0]); }
FN(a_count) { NEED(3); static int k_; return compare(v_num(vm, vm_builtin_call(vm, find(&k_, "instance_number"), 1, a)), N(1), v_int(vm, a[2])); }
FN(a_dice) { NEED(1); gm_real n = N(0); if (!(n > 1)) return v_bool(1); static int k_; Val v = v_real(n); return v_bool(v_num(vm, vm_builtin_call(vm, find(&k_, "random"), 1, &v)) < 1); } FN(a_mouse) { NEED(1); GIVE("mouse_check_button", 1, a[0]); } FN(a_aligned) { NEED(2); GIVE("place_snapped", 2, a[0], a[1]); }
FN(a_exec) { NEED(1); Method *f = misc_fn(vm, a[0]); return vm_call(vm, f, vm->cur_self, vm->cur_other, c > 6 ? 5 : c - 1, a + 1); } FN(a_inherit) { UNUSED; GIVE("event_inherited", 0, V_U); } FN(a_if) { NEED(1); return v_bool(v_true(a[0])); }
FN(a_ifvar) { NEED(3); if (a[0].t == V_STR || a[1].t == V_STR) { int64_t k = v_int(vm, a[2]); return v_bool(a[0].t == a[1].t && compare((gm_real)strcmp(a[0].u.s->s, a[1].u.s->s), 0, k).u.i); } return compare(N(0), N(1), v_int(vm, a[2])); }
#define COUNTER(n, g) FN(n##_s) { NEED(1); vm->gv[g] = v_real(rel(vm, N(0), v_num(vm, vm->gv[g]))); vm_stored(vm, 0, -1, g); return V_U; } FN(n##_i) { NEED(2); return compare(v_num(vm, vm->gv[g]), N(0), v_int(vm, a[1])); }
#define SHOWN(n, g) FN(n##_d) { NEED(2); ME; Str *s = c > 2 ? S(vm, a[2]) : str_new(vm, "", 0); DO("draw_text", 3, PX(0), PY(1), v_str(str_cat(vm, s, S(vm, vm->gv[g])))); return V_U; }
SHOWN(a_score, G_score) SHOWN(a_life, G_lives) COUNTER(a_score, G_score) COUNTER(a_life, G_lives) COUNTER(a_health, G_health)
FN(a_font) { NEED(2); DO("draw_set_font", 1, a[0]); DO("draw_set_halign", 1, a[1]); return V_U; } FN(a_drawcol) { NEED(1); DO("draw_set_color", 1, a[0]); return V_U; }
FN(a_text) { NEED(3); ME; DO("draw_text", 3, PX(1), PY(2), a[0]); return V_U; } FN(a_drawspr) { NEED(4); ME; DO("draw_sprite", 4, a[0], a[3], PX(1), PY(2)); return V_U; } FN(a_drawbg) { NEED(4); ME; if (v_true(a[3])) DO("draw_background_tiled", 3, a[0], PX(1), PY(2)); else DO("draw_background", 3, a[0], PX(1), PY(2)); return V_U; }
#define SHAPE(n, f) FN(n) { NEED(5); ME; DO(f, 5, PX(0), PY(1), PX(2), PY(3), a[4]); return V_U; }
FN(d_scores) {                              /* x1, y1, x2, y2: names on the left, scores on the right */
    NEED(4); Misc *m = MS(vm); gm_real x0 = N(0), y0 = N(1), x1 = N(2), h = (N(3) - y0) / 10; for (int i = 0; i < 10; i++) { Val s = v_real(m->hs[i].v); DO("draw_set_halign", 1, v_real(0)); DO("draw_text", 3, v_real(x0), v_real(y0 + i * h), cstr(vm, m->hs[i].name)); DO("draw_set_halign", 1, v_real(2)); DO("draw_text", 3, v_real(x1), v_real(y0 + i * h), s); } DO("draw_set_halign", 1, v_real(0)); return V_U;
}
FN(m_random) {                              /* a free place in the room, on the grid of the two steps */
    NEED(2); ME; static int r_, f_; int rnd = find(&r_, "random"), fr = find(&f_, "place_free"); gm_real sx = N(0), sy = N(1), was[2] = { R(o, I_x), R(o, I_y) };
    for (int i = 0; i < 100; i++) { Val x = vm->gv[G_room_width], y = vm->gv[G_room_height]; x = vm_builtin_call(vm, rnd, 1, &x); y = vm_builtin_call(vm, rnd, 1, &y); Val p[2] = { v_real(sx > 0 ? (gm_real)floor((double)(v_num(vm, x) / sx)) * sx : (gm_real)floor((double)v_num(vm, x))), v_real(sy > 0 ? (gm_real)floor((double)(v_num(vm, y) / sy)) * sy : (gm_real)floor((double)v_num(vm, y))) }; if (v_true(vm_builtin_call(vm, fr, 2, p))) { o->bv[I_x] = p[0]; o->bv[I_y] = p[1]; WROTE(o, I_x); return V_U; } }
    o->bv[I_x] = v_real(was[0]); o->bv[I_y] = v_real(was[1]); WROTE(o, I_x); return V_U;
}
SHAPE(a_rect, "draw_rectangle") SHAPE(a_ellipse, "draw_ellipse") SHAPE(a_arrow, "draw_arrow") FN(a_line) { NEED(4); ME; DO("draw_line", 4, PX(0), PY(1), PX(2), PY(3)); return V_U; }

/* Videos are not supported. A game that opens one is told that it began and ended, so that it goes on. */
FN(vd_open) { UNUSED; async_post(vm, AS_VIDEO, 0, 1, 0, V_U); async_post(vm, AS_VIDEO, 0, 0, 0, V_U); return V_U; }
FN(vd_draw) { UNUSED; Arr *r = arr_new(vm, 1); r->v[0] = v_real(-1); return v_arr(r); }
FN(vd_zero) { UNUSED; return v_real(0); }
FN(vd_none) { UNUSED; return V_U; }

const Builtin bi_misc[] = {
    {"video_open",vd_open},{"video_draw",vd_draw},{"video_get_status",vd_zero},{"video_get_format",vd_zero},{"video_get_position",vd_zero},{"video_get_duration",vd_zero},{"video_close",vd_none},{"video_pause",vd_none},{"video_resume",vd_none},{"video_set_volume",vd_none},{"video_enable_loop",vd_none},{"video_seek_to",vd_none},
    {"buffer_save_async",u_save},{"buffer_load_async",u_load},{"buffer_async_group_begin",u_begin},{"buffer_async_group_option",nop},{"buffer_async_group_end",u_end},{"event_perform_async",e_async},{"show_message_async",k_message},{"show_question_async",k_question},{"get_string_async",k_string},{"get_integer_async",k_integer},
    {"call_later",t_later},{"call_cancel",t_cancel},{"time_source_create",t_create},{"time_source_destroy",t_destroy},{"time_source_start",t_start},{"time_source_stop",t_stop},{"time_source_pause",t_pause},{"time_source_resume",t_resume},{"time_source_reset",t_reset},{"time_source_reconfigure",t_config},{"time_source_exists",t_exists},{"time_source_get_state",t_state},{"time_source_get_period",t_period},{"time_source_get_time_remaining",t_left},{"time_source_get_reps_completed",t_done},{"time_source_get_reps_remaining",t_reps},{"time_source_get_units",t_units},{"time_source_get_parent",t_parent},{"time_source_get_children",t_children},{"time_bpm_to_seconds",t_bpm},{"time_seconds_to_bpm",t_tobpm},
    {"md5_string_utf8",h_md5},{"md5_string_unicode",h_md5w},{"md5_file",h_md5f},{"sha1_string_utf8",h_sha},{"sha1_string_unicode",h_shaw},{"sha1_file",h_shaf},{"buffer_md5",h_md5b},{"buffer_sha1",h_shab},{"buffer_compress",z_pack},{"buffer_decompress",z_unpack},
    {"script_exists",s_exists},{"script_execute_ext",s_execx},{"weak_ref_create",w_new},{"weak_ref_alive",w_alive},{"instance_id_get",i_get},{"math_get_epsilon",x_geteps},{"db_to_lin",x_lin},{"lin_to_db",x_db},{"rectangle_in_triangle",x_recttri},
    {"clipboard_set_text",k_set},{"clipboard_get_text",k_get},{"clipboard_has_text",k_has},{"show_debug_message_ext",d_msgx},{"show_debug_overlay",nop},{"os_get_info",o_info},{"os_powersave_enable",nop},{"os_lock_orientation",nop},{"os_check_permission",yes},{"debug_get_callstack",o_stack},{"debug_event",nop},{"gml_pragma",nop},{"gml_release_mode",nop},{"gc_is_enabled",yes},{"gc_target_frame_time",nop},{"ds_set_precision",nop},
    {"room_next",r_next},{"room_previous",r_prev},{"room_set_width",r_width},{"room_set_height",r_height},{"highscore_add",s_add},{"highscore_clear",s_clear},{"highscore_name",s_name},{"highscore_value",s_value},{"draw_highscore",d_scores},{"move_random",m_random},{"buffer_load_partial",u_partial},{"is_matrix",is_mat},{"is_vec3",is_v3},{"is_vec4",is_v4},{"filename_drive",f_drive},{"weak_ref_any_alive",w_any},{"draw_get_circle_precision",p24},
    {"application_surface_is_enabled",yes},{"surface_format_is_supported",yes},{"surface_depth_disable",nop},{"surface_get_depth_disable",yes},{"surface_has_depth",no},{"sprite_set_cache_size",nop},{"sprite_flush_multi",nop},{"sprite_prefetch_multi",nop},{"texture_debug_messages",nop},{"texturegroup_set_mode",nop},{"os_set_orientation_lock",nop},{"screen_refresh",nop},{"font_enable_effects",nop},{"font_enable_sdf",nop},{"font_get_sdf_enabled",no},{"font_set_cache_size",nop},{"font_add_enable_aa",nop},{"font_add_get_enable_aa",yes},{"layer_enable_fx",nop},{"layer_clear_fx",nop},{"layer_fx_is_enabled",no},{"window_view_mouse_set",nop},{"gc_get_target_frame_time",zero},{"keyboard_set_numlock",nop},{"url_open_ext",nop},
    {"screen_save",nop},{"screen_save_part",nop},{"keyboard_virtual_show",nop},{"keyboard_virtual_hide",nop},{"keyboard_virtual_status",no},{"keyboard_virtual_height",zero},{"keyboard_get_numlock",no},{"device_mouse_dbclick_enable",nop},{"device_is_keypad_open",no},{"device_get_tilt_x",zero},{"device_get_tilt_y",zero},{"device_get_tilt_z",zero},{"gamepad_hat_value",zero},{"gamepad_get_mapping",empty},{"gamepad_test_mapping",nop},{"gamepad_remove_mapping",nop},{"gamepad_get_guid",empty},{"gamepad_set_option",nop},{"gamepad_get_option",zero},
    {"action_set_relative",a_rel},{"action_move",a_move},{"action_set_motion",a_motion},{"action_set_hspeed",a_hsp},{"action_set_vspeed",a_vsp},{"action_set_gravity",a_grav},{"action_set_friction",a_fric},{"action_move_point",a_point},{"action_reverse_xdir",a_revx},{"action_reverse_ydir",a_revy},{"action_move_to",a_to},{"action_move_start",a_home},{"action_snap",a_snap},{"action_wrap",a_wrap},{"action_move_contact",a_contact},{"action_bounce",a_bounce},{"action_path",a_path},{"action_path_end",a_pathend},{"action_path_position",a_pathpos},{"action_path_speed",a_pathsp},{"action_linear_step",a_linear},{"action_potential_step",a_potential},
    {"action_create_object",a_create},{"action_create_object_motion",a_createm},{"action_create_object_random",a_creater},{"action_change_object",a_change},{"action_kill_object",a_kill},{"action_kill_position",a_killpos},{"action_sprite_set",a_sprite},{"action_sprite_transform",a_trans},{"action_sprite_color",a_color},{"action_sound",a_sound},{"action_end_sound",a_nosound},{"action_if_sound",a_ifsound},{"action_another_room",a_room},{"action_next_room",a_next},{"action_previous_room",a_prev},{"action_current_room",a_again},{"action_if_next_room",a_ifnext},{"action_if_previous_room",a_ifprev},{"action_end_game",a_end},{"action_restart_game",a_restart},{"action_set_alarm",a_alarm},{"action_message",a_msg},
    {"action_if_empty",a_free},{"action_if_collision",a_hit},{"action_if_object",a_at},{"action_if_number",a_count},{"action_if_dice",a_dice},{"action_if_mouse",a_mouse},{"action_if_aligned",a_aligned},{"action_execute_script",a_exec},{"action_inherited",a_inherit},{"action_if",a_if},{"action_if_variable",a_ifvar},{"action_set_score",a_score_s},{"action_if_score",a_score_i},{"action_draw_score",a_score_d},{"action_set_life",a_life_s},{"action_if_life",a_life_i},{"action_draw_life",a_life_d},{"action_set_health",a_health_s},{"action_if_health",a_health_i},
    {"action_font",a_font},{"action_color",a_drawcol},{"action_draw_text",a_text},{"action_draw_variable",a_text},{"action_draw_sprite",a_drawspr},{"action_draw_background",a_drawbg},{"action_draw_rectangle",a_rect},{"action_draw_ellipse",a_ellipse},{"action_draw_line",a_line},{"action_draw_arrow",a_arrow},{"action_fullscreen",nop},
    {0,0}
};
