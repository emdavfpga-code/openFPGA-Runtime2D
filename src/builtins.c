/* Core GML built-in functions: maths, strings, types, arrays, instances, rooms. */
#include "vm_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <tgmath.h>                         /* sin(x) and others follow the type: float in the 32-bit build */
#define N(i) (a[i].t == V_REAL ? a[i].u.r : v_num(vm, a[i]))
#define HALF ((gm_real)0.5)
#define RET(x) return v_real((gm_real)(x))
#define D2R ((gm_real)(3.14159265358979323846 / 180))

FN(b_debug) { NEED(1); Val s = v_string(vm, a[0]); if (vm->print) vm->print(s.u.s->s); return V_U; }
FN(b_real) { NEED(1); return v_real(v_num(vm, a[0])); }
FN(b_int64) { NEED(1); return v_i64(v_int(vm, a[0])); }
FN(b_bool) { NEED(1); return v_bool(v_true(a[0])); }
#define M1(n, e) FN(n) { NEED(1); gm_real x = N(0); RET(e); }
M1(b_floor, floor(x)) M1(b_ceil, ceil(x)) M1(b_abs, fabs(x)) M1(b_sign, (x > 0) - (x < 0)) M1(b_frac, x - trunc(x)) M1(b_sqr, x * x) M1(b_tan, tan(x))
#ifdef GM_REAL32
/* Things that sway count their angle up in the same steps, so the same few are asked for again and again: the last answers are kept */
static struct { uint32_t x; gm_real y; } seen_sin[64], seen_cos[64];
#define KEPT(n, f, tab) FN(n) { NEED(1); union { gm_real r; uint32_t u; } k = { N(0) }; unsigned i = (k.u ^ k.u >> 11 ^ k.u >> 19) & 63; if (tab[i].x != k.u || !k.u) { tab[i].y = f(k.r); tab[i].x = k.u; } return v_real(tab[i].y); }
KEPT(b_sin, sin, seen_sin) KEPT(b_cos, cos, seen_cos)
#else
M1(b_sin, sin(x)) M1(b_cos, cos(x))
#endif
M1(b_dsin, vm_sind(x)) M1(b_dcos, vm_cosd(x)) M1(b_arctan, atan(x)) M1(b_exp, exp(x)) M1(b_ln, log(x)) M1(b_degtorad, x * D2R) M1(b_radtodeg, x / D2R)
M1(b_round, x - floor(x) == HALF ? 2 * floor((floor(x) + 1) * HALF) : floor(x) + (x - floor(x) > HALF))
FN(b_sqrt) { NEED(1); gm_real x = N(0); if (x < 0) { if (x < -vm->eps) vm_err(vm, "square root of a negative number"); x = 0; } RET(sqrt(x)); }
FN(b_power) { NEED(2); RET(pow(N(0), N(1))); }
FN(b_arctan2) { NEED(2); RET(atan2(N(0), N(1))); }
FN(b_min) { NEED(1); gm_real r = N(0); for (int i = 1; i < c; i++) r = fmin(r, N(i)); RET(r); }
FN(b_max) { NEED(1); gm_real r = N(0); for (int i = 1; i < c; i++) r = fmax(r, N(i)); RET(r); }
FN(b_clamp) { NEED(3); RET(fmax(N(1), fmin(N(2), N(0)))); }
FN(b_lerp) { NEED(3); gm_real x = N(0); RET(x + (N(1) - x) * N(2)); }
FN(b_pdist) { NEED(4); gm_real x = N(2) - N(0), y = N(3) - N(1); RET(sqrt(x * x + y * y)); }
FN(b_pdir) { NEED(4); gm_real d = atan2(N(1) - N(3), N(2) - N(0)) / D2R; RET(d < 0 ? d + 360 : d); }
FN(b_ldx) { NEED(2); RET(N(0) * vm_cosd(N(1))); }
FN(b_ldy) { NEED(2); RET(-N(0) * vm_sind(N(1))); }
/* our own generator: results differ from GameMaker's for the same seed */
#include "rnd.h"
static inline uint64_t bits53(Vm *vm) { vm->rng ^= vm->rng << 13; vm->rng ^= vm->rng >> 7; vm->rng ^= vm->rng << 17; return vm->rng >> 11; }
FN(b_random) { NEED(1); uint64_t r = bits53(vm); return v_real(rnd_between(r, 0, N(0))); }
FN(b_irandom) { NEED(1); uint64_t r = bits53(vm); return v_real(rnd_upto(r, 0, floor(N(0)) + 1)); }
FN(b_random_range) { NEED(2); uint64_t r = bits53(vm); gm_real l = N(0); return v_real(rnd_between(r, l, N(1) - l)); }
FN(b_irandom_range) { NEED(2); uint64_t r = bits53(vm); double l = floor(N(0)); return v_real(rnd_upto(r, l, floor(N(1)) - l + 1)); }
FN(b_choose) { NEED(1); return a[rnd_pick(bits53(vm), c)]; }

static Str *S(Vm *vm, Val v) { return v_string(vm, v).u.s; }
static uint32_t u8from(Str *s, uint32_t p, int64_t n) {      /* byte offset of the character that is n further than the one at p */
    if (n <= 0 || p >= s->len) return p;
    uint32_t m = n > s->len ? s->len : (uint32_t)n;
    for (uint32_t w; m >= 4 && s->len - p > 4; p += 4, m -= 4) { memcpy(&w, s->s + p, 4); if ((w & 0x80808080u) || (s->s[p+4] & 0x80)) break; }      /* four at once while they are plain letters */
    while (m > 0 && p < s->len) { p++; while (p < s->len && (s->s[p] & 0xC0) == 0x80) p++; m--; }
    return p;
}
static uint32_t u8at(Str *s, int64_t n) { return u8from(s, 0, n); }
FN(b_slen) { NEED(1); Str *s = S(vm, a[0]); int n = 0; for (uint32_t i = 0; i < s->len; i++) n += (s->s[i] & 0xC0) != 0x80; RET(n); }
FN(b_scopy) { NEED(3); Str *s = S(vm, a[0]); int64_t i = v_int(vm, a[1]) - 1, n = v_int(vm, a[2]); if (i < 0) i = 0; if (n < 0) n = 0; uint32_t p = u8at(s, i), q = u8from(s, p, n); return v_str(str_new(vm, s->s + p, q - p)); }
FN(b_schar) { NEED(2); Val x[3] = { a[0], a[1], v_i32(1) }; return b_scopy(vm, 3, x); }
FN(b_sdel) { NEED(3); Str *s = S(vm, a[0]); int64_t i = v_int(vm, a[1]) - 1, n = v_int(vm, a[2]); if (i < 0 || n < 0) return a[0]; uint32_t p = u8at(s, i), q = u8at(s, i + n); return v_str(str_cat(vm, str_new(vm, s->s, p), str_new(vm, s->s + q, s->len - q))); }
FN(b_spos) { NEED(2); Str *n = S(vm, a[0]), *h = S(vm, a[1]); char *p = n->len ? strstr(h->s, n->s) : 0; if (!p) RET(0); int k = 1; for (char *q = h->s; q < p; q++) k += (*q & 0xC0) != 0x80; RET(k); }
FN(b_supper) { NEED(1); Str *s = S(vm, a[0]), *r = str_new(vm, s->s, s->len); for (uint32_t i = 0; i < r->len; i++) if (r->s[i] >= 'a' && r->s[i] <= 'z') r->s[i] -= 32; return v_str(r); }
FN(b_slower) { NEED(1); Str *s = S(vm, a[0]), *r = str_new(vm, s->s, s->len); for (uint32_t i = 0; i < r->len; i++) if (r->s[i] >= 'A' && r->s[i] <= 'Z') r->s[i] += 32; return v_str(r); }

#define TY(n, e) FN(n) { UNUSED; NEED(1); return v_bool(e); }
TY(b_isundef, a[0].t == V_UNDEF) TY(b_isstr, a[0].t == V_STR) TY(b_isreal, a[0].t == V_REAL || a[0].t == V_I32) TY(b_isarr, a[0].t == V_ARR) TY(b_isstruct, a[0].t == V_OBJ && !a[0].u.o->is_inst) TY(b_ismethod, a[0].t == V_FUNC) TY(b_isbool, a[0].t == V_BOOL)
FN(b_typeof) { NEED(1); const char *s = vm_typename(a[0]); return v_str(str_new(vm, s, strlen(s))); }
static Arr *A(Vm *vm, Val v) { if (v.t != V_ARR) vm_err(vm, "an array is needed, but the value is %s", vm_typename(v)); return v.u.a; }
FN(b_acreate) { NEED(1); int n = (int)v_int(vm, a[0]); if (n < 0) n = 0; Arr *r = arr_new(vm, n); for (int i = 0; i < n; i++) r->v[i] = c > 1 ? a[1] : v_real(0); return v_arr(r); }
FN(b_alen) { NEED(1); if (a[0].t != V_ARR) RET(0); RET(a[0].u.a->n); }
FN(b_aheight) { NEED(1); if (a[0].t != V_ARR) RET(0); RET(a[0].u.a->nrow + (a[0].u.a->n || a[0].u.a->nrow)); }
FN(b_apush) { NEED(1); Arr *r = A(vm, a[0]); for (int i = 1; i < c; i++) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = a[i]; } return V_U; }
FN(b_apop) { NEED(1); Arr *r = A(vm, a[0]); return r->n ? r->v[--r->n] : V_U; }

static int64_t oid(Vm *vm, Val v) { int64_t n = v_int(vm, v); if (n == -1 && vm->cur_self) return vm->cur_self->iid; if (n == -2 && vm->cur_other) return vm->cur_other->iid; return n; }
static Val own(Vm *vm, Val v, int always) { if (v.t != V_ARR || !(always || vm->g->cow)) return v; Arr *s = v.u.a, *r = arr_new(vm, s->n); if (s->n) memcpy(r->v, s->v, s->n * sizeof(Val)); r->owned = 1; if (s->nrow && (r->row = calloc(s->nrow, sizeof *r->row))) { r->nrow = s->nrow; for (int i = 0; i < s->nrow; i++) if (s->row[i]) { Arr *q = arr_new(vm, s->row[i]->n); if (q->n) memcpy(q->v, s->row[i]->v, q->n * sizeof(Val)); q->owned = 1; r->row[i] = q; } } v.u.a = r; return v; }     /* an array of its own where arrays are values */
static Val mk(Vm *vm, double x, double y, int depth, Val ob, Val nv) { Obj *o = inst_new(vm, (int)v_int(vm, ob), x, y, depth, -1); SETV(layer, vm->newlayer); vm->newlayer = -1; vm->newvars = nv.t == V_OBJ && !nv.u.o->is_inst ? nv.u.o : 0; vm_create(vm, o, -1, -1); return v_real(o->iid); }
FN(b_icdepth) { NEED(4); return mk(vm, N(0), N(1), (int)N(2), a[3], c > 4 ? a[4] : V_U); }
FN(b_icreate) { NEED(3); int k = (int)v_int(vm, a[2]); return mk(vm, N(0), N(1), k >= 0 && k < vm->g->nobj ? vm->g->obj[k].depth : 0, a[2], V_U); }
FN(b_iclayer) { NEED(4); int l = layer_lookup(vm, a[2]); if (l < 0 && a[2].t == V_STR && vm->gfx) vm_err(vm, "there is no layer called %.60s", a[2].u.s->s); vm->newlayer = l; return mk(vm, N(0), N(1), layer_depth_of(vm, l), a[3], c > 4 ? a[4] : V_U); }
void inst_destroy(Vm *vm, Obj *o, int ev) { if (o->dead || o->leaving) return; o->leaving = 1; /* its destroy event may destroy it, or everything, again */ if (ev) vm_event(vm, o, vm->cur_self, 1, 0, o->obj); vm_event(vm, o, vm->cur_self, 12, 0, o->obj); o->dead = 1; inst_dying = 1; { int p = o->pos < inst_q.n && vm->inst[o->pos] == o ? o->pos : inst_q.n; /* not in yet: it comes after those that are */ if (p < inst_lowest) inst_lowest = p; } }
FN(b_idestroy) {
    int64_t n = c ? oid(vm, a[0]) : vm->cur_self ? vm->cur_self->iid : -4; int ev = c > 1 ? v_true(a[1]) : 1;
    if (n >= ID0) { Obj *o = n - ID0 < vm->nbyid ? vm->byid[n - ID0] : 0; if (o && !o->dead) inst_destroy(vm, o, ev); return V_U; }
    int cnt = vm->ninst; for (int i = 0; i < cnt; i++) { Obj *o = vm->inst[i]; if (o->dead || !(n >= 100000 ? o->iid == n : n == -3 || (n >= 0 && obj_is(vm->g, o->obj, (int)n)))) continue; inst_destroy(vm, o, ev); }
    return V_U;
}
static inline int quick(const Val *v, int *k) { if (v->t == V_I32) { *k = v->u.i; return 1; } if (v->t == V_REAL && v->u.r > (gm_real)-2e9 && v->u.r < (gm_real)2e9) { *k = (int)v->u.r; return 1; } return 0; }        /* v_int for ordinary numbers */
FN(b_iexists) { NEED(1); int q; if (quick(&a[0], &q) && q >= 0) { if (q < ID0) return v_bool(inst_find(vm, q) != 0); Obj *o = q - ID0 < vm->nbyid ? vm->byid[q - ID0] : 0; return v_bool(o && !o->dead); } if (a[0].t == V_UNDEF || a[0].t == V_FUNC || (a[0].t == V_OBJ && !a[0].u.o->is_inst)) return v_bool(0); int64_t n = oid(vm, a[0]); return v_bool(n == -3 ? vm->ninst > 0 : inst_find(vm, n) != 0); }
FN(b_inumber) { NEED(1); int64_t n = v_int(vm, a[0]); int k = 0; if (n >= 0 && n < ID0) RET(inst_living(vm, (int)n, 0)); for (int i = 0; i < vm->ninst; i++) k += !vm->inst[i]->dead && (n == -3 || (n >= 100000 ? vm->inst[i]->iid == n : obj_is(vm->g, vm->inst[i]->obj, (int)n))); RET(k); }
FN(b_ifind) { NEED(2); int64_t n = v_int(vm, a[0]), k = v_int(vm, a[1]); for (int i = 0; i < vm->ninst; i++) if (!vm->inst[i]->dead && (n == -3 || obj_is(vm->g, vm->inst[i]->obj, (int)n)) && k-- == 0) RET(vm->inst[i]->iid); RET(-4); }
/* switched-off instances have dead = 2: skipped everywhere, but not removed */
static int which(Vm *vm, Obj *o, int64_t n) { return n == -3 || (n >= ID0 ? o->iid == n : obj_is(vm->g, o->obj, (int)n)); }
static void offs(Vm *vm) { inst_off = 0; for (int i = 0; i < vm->ninst; i++) if (vm->inst[i]->dead == 2) { inst_off = 1; return; } }
static void onoff(Vm *vm, int off, int64_t n, int notme, const double *r, int inside) {
    inst_relist = 1; if (off) inst_off = 1;
    for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (o->dead != (off ? 0 : 2) || !which(vm, o, n) || (notme && o == vm->cur_self)) continue; if (r) { double b[4]; inst_bbox(vm, o, b); if ((b[2] >= r[0] && b[0] < r[0] + r[2] && b[3] >= r[1] && b[1] < r[1] + r[3]) != inside) continue; } o->dead = off ? 2 : 0; }
    if (!off) offs(vm);
}
FN(b_offall) { NEED(1); onoff(vm, 1, -3, v_true(a[0]), 0, 0); return V_U; } FN(b_offobj) { NEED(1); onoff(vm, 1, oid(vm, a[0]), 0, 0, 0); return V_U; } FN(b_offreg) { NEED(6); double r[4] = { N(0), N(1), N(2), N(3) }; onoff(vm, 1, -3, v_true(a[5]), r, v_true(a[4])); return V_U; }
FN(b_onall) { UNUSED; onoff(vm, 0, -3, 0, 0, 0); return V_U; } FN(b_onobj) { NEED(1); onoff(vm, 0, v_int(vm, a[0]), 0, 0, 0); return V_U; } FN(b_onreg) { NEED(5); double r[4] = { N(0), N(1), N(2), N(3) }; onoff(vm, 0, -3, 0, r, v_true(a[4])); return V_U; }
FN(b_offlayer) { NEED(1); inst_relist = inst_off = 1; int l = layer_lookup(vm, a[0]); for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (!o->dead && (int)R(o, I_layer) == l) o->dead = 2; } return V_U; } FN(b_onlayer) { NEED(1); inst_relist = 1; int l = layer_lookup(vm, a[0]); for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (o->dead == 2 && (int)R(o, I_layer) == l) o->dead = 0; } offs(vm); return V_U; }
void inst_change(Vm *vm, Obj *o, int k, int ev) { if (!o || !o->is_inst || k < 0 || k >= vm->g->nobj) return; if (ev) vm_event(vm, o, o, 1, 0, o->obj); Object *O = &vm->g->obj[k]; o->obj = k; inst_changed(vm); SETV(object_index, k); SETV(sprite_index, O->sprite); SETV(mask_index, O->mask); SETV(solid, O->solid); SETV(visible, O->visible); if (vm->phys) phys_change(vm, o); if (ev) vm_event(vm, o, o, 0, 0, k); }
FN(b_change) { NEED(1); inst_change(vm, vm->cur_self, (int)v_int(vm, a[0]), c > 1 && v_true(a[1])); return V_U; }
FN(b_icopy) {                               /* with all variables; the create event only when asked for */
    NEED(1); Obj *s = vm->cur_self; if (!s || !s->is_inst) return v_real(-4); Obj *o = inst_new(vm, s->obj, R(s, I_x), R(s, I_y), (int)R(s, I_depth), -1); Val id = o->bv[I_id];
    memcpy(o->bv, s->bv, I_phy_active * sizeof(Val)); o->bv[I_id] = id; o->alarms = s->alarms; for (int i = 0; i < I_phy_active; i++) o->bv[i] = own(vm, o->bv[i], i == I_alarm); if (vm->phys) phys_copy(vm, o, s);
    for (int i = 0; i < s->m.cap; i++) if (s->m.k[i] >= 0) { Val v = own(vm, s->m.v[i], 0); *map_put(&o->m, s->m.k[i]) = v; }
    if (v_true(a[0])) vm_create(vm, o, -1, -1);
    return v_real(o->iid);
}
static __attribute__((noinline)) void perform(Vm *vm, Val *a) { if (vm->cur_self) vm_event(vm, vm->cur_self, vm->cur_other, (int)v_int(vm, a[0]), (int)v_int(vm, a[1]), vm->cur_self->obj); }
NEAR_RUN FN(b_perform) { NEED(2); Obj *s = vm->cur_self; int t, n; if (s && quick(&a[0], &t) && quick(&a[1], &n)) { if (t != 4 && (unsigned)t < 16 && (unsigned)n < 256) { int k = vm->evslot[t][n]; if (k < 0 || s->obj < 0 || vm->evtab[(size_t)s->obj * vm->nslot + k].code < 0) return V_U; } vm_event(vm, s, vm->cur_other, t, n, s->obj); } else perform(vm, a); return V_U; }
FN(b_performobj) { NEED(3); if (vm->cur_self) { int k = (int)v_int(vm, a[0]); if (k >= 0 && k < vm->g->nobj) vm_event(vm, vm->cur_self, vm->cur_other, (int)v_int(vm, a[1]), (int)v_int(vm, a[2]), k); } return V_U; }
FN(b_alarmset) { NEED(2); Val *p = vm->cur_self && vm->cur_self->is_inst ? &vm->cur_self->bv[I_alarm] : 0; int k = (int)v_int(vm, a[0]); if (p && p->t == V_ARR && k >= 0 && k < p->u.a->n) ALARMED(vm->cur_self), p->u.a->v[k] = v_real(v_num(vm, a[1])); return V_U; } FN(b_alarmget) { NEED(1); Val *p = vm->cur_self && vm->cur_self->is_inst ? &vm->cur_self->bv[I_alarm] : 0; int k = (int)v_int(vm, a[0]); return p && p->t == V_ARR && k >= 0 && k < p->u.a->n ? p->u.a->v[k] : v_real(-1); }
FN(b_restart) { UNUSED; vm->restart = 1; return V_U; }
FN(b_inherited) { UNUSED; if (vm->ev_owner >= 0 && vm->cur_self) { int p = vm->g->obj[vm->ev_owner].parent; if (p >= 0) vm_event(vm, vm->cur_self, vm->cur_other, vm->ev_type, vm->ev_sub, p); } return V_U; }
FN(b_user) { NEED(1); if (vm->cur_self) vm_event(vm, vm->cur_self, vm->cur_other, 7, 10 + (int)v_int(vm, a[0]), vm->cur_self->obj); return V_U; }
FN(b_roomgoto) { NEED(1); vm->room_next = (int)v_int(vm, a[0]); return V_U; }
static Val step(Vm *vm, int d) { Gm *g = vm->g; for (int i = 0; i < g->norder; i++) if (g->order[i] == vm->room) { if (i + d < 0 || i + d >= g->norder) vm_err(vm, "there is no %s room", d > 0 ? "next" : "previous"); vm->room_next = g->order[i+d]; } return V_U; }
FN(b_roomnext) { UNUSED; return step(vm, 1); }
FN(b_roomprev) { UNUSED; return step(vm, -1); }
FN(b_roomrestart) { UNUSED; vm->room_next = vm->room; return V_U; }
FN(b_end) { UNUSED; vm->quit = 1; return V_U; }

static Val self_val(Obj *o) { return !o ? v_i32(-4) : o->is_inst ? v_i32(o->iid) : v_obj(o); }
FN(b_this) { UNUSED; return self_val(vm->cur_self); }
FN(b_other) { UNUSED; return self_val(vm->cur_other); }
FN(b_global) { UNUSED; return v_obj(vm->global); }
FN(b_null) { UNUSED; return V_U; }
FN(b_getinst) { NEED(1); if (a[0].t == V_OBJ) return a[0]; int64_t n = oid(vm, a[0]); if (n == -5) return v_obj(vm->global); Obj *o = inst_find(vm, n); if (!o) vm_err(vm, "instance %lld does not exist", (long long)n); return v_i32(o->iid); }
FN(b_newarr) { UNUSED; Arr *r = arr_new(vm, c); for (int i = 0; i < c; i++) { r->v[i] = a[i]; if (r->v[i].t == V_I32) r->v[i] = v_real(a[i].u.i); } return v_arr(r); }
FN(b_newobj) { NEED(1); if (a[0].t != V_FUNC) vm_err(vm, "new needs a constructor"); Obj *o = obj_new(vm); o->ctor = a[0].u.f; Method *m = a[0].u.f; if (m->bound) m = m->base; Obj *s = vm->cur_self; vm_call(vm, m, o, s, c - 1, a + 1); return v_obj(o); }
FN(b_copystatic) { NEED(1); if (a[0].t == V_FUNC && vm->cur_fn) { Method *m = vm->cur_fn->base; if (!m->statics) m->statics = obj_new(vm); if (!m->statics->ctor && a[0].u.f->base != m) m->statics->ctor = a[0].u.f; } return V_U; }
FN(b_method) {
    NEED(2); if (a[1].t != V_FUNC) vm_err(vm, "method needs a function"); Method *b = a[1].u.f->base, *m = method_new(vm); m->code = b->code; m->builtin = b->builtin; m->base = b;
    if (a[0].t == V_OBJ) { m->self = a[0].u.o; m->bound = 1; }
    else if (a[0].t != V_UNDEF) { int64_t n = v_int(vm, a[0]); Obj *o = n == -1 || n == -16 ? vm->cur_self : n == -5 ? vm->global : inst_find(vm, n); if (o && n != -16) { m->self = o; m->bound = 1; } }
    if (m->self == vm->global) { m->self = 0; m->bound = 0; }       /* script functions keep the caller's self */
    return (Val){ V_FUNC, 16, { .f = m } };
}
FN(b_exec) { NEED(1); if (a[0].t == V_FUNC) return vm_call(vm, a[0].u.f, vm->cur_self, vm->cur_other, c - 1, a + 1); int64_t n = v_int(vm, a[0]); if (n >= 100000) n -= 100000; if (n < 0 || n >= vm->g->nscr) vm_err(vm, "script %lld does not exist", (long long)n); if (vm->g->scr[n].code < 0) return v_real(0);        /* an empty script has no code */
    return vm_exec(vm, vm->g->scr[n].code, 0, vm->cur_self, vm->cur_other, c - 1, a + 1); }
static Val *byname(Vm *vm, Obj *o, Val nm) { if (nm.t != V_STR || !o) return 0; int i = gm_find(vm->g, nm.u.s->s); return i >= 0 && i < vm->nni ? map_get(&o->m, i) : 0; }   /* names that no script mentions cannot be set yet */
FN(b_vgexists) { NEED(1); return v_bool(byname(vm, vm->global, a[0]) != 0); }
FN(b_vgget) { NEED(1); Val *p = byname(vm, vm->global, a[0]); return p ? *p : V_U; }
FN(b_vsexists) { NEED(2); return v_bool(a[0].t == V_OBJ && byname(vm, a[0].u.o, a[1]) != 0); }
FN(b_vsget) { NEED(2); Val *p = a[0].t == V_OBJ ? byname(vm, a[0].u.o, a[1]) : 0; return p ? *p : V_U; }
FN(b_eps) { NEED(1); vm->eps = v_num(vm, a[0]); return V_U; }

const Builtin bi_core[] = {
    {"show_debug_message",b_debug},{"real",b_real},{"int64",b_int64},{"bool",b_bool},{"floor",b_floor},{"ceil",b_ceil},{"round",b_round},{"abs",b_abs},{"sign",b_sign},{"frac",b_frac},{"sqr",b_sqr},{"sqrt",b_sqrt},
    {"sin",b_sin},{"cos",b_cos},{"tan",b_tan},{"dsin",b_dsin},{"dcos",b_dcos},{"arctan",b_arctan},{"arctan2",b_arctan2},{"exp",b_exp},{"ln",b_ln},{"power",b_power},{"degtorad",b_degtorad},{"radtodeg",b_radtodeg},
    {"min",b_min},{"max",b_max},{"clamp",b_clamp},{"lerp",b_lerp},{"point_distance",b_pdist},{"point_direction",b_pdir},{"lengthdir_x",b_ldx},{"lengthdir_y",b_ldy},
    {"random",b_random},{"irandom",b_irandom},{"random_range",b_random_range},{"irandom_range",b_irandom_range},{"choose",b_choose},{"math_set_epsilon",b_eps},
    {"string_length",b_slen},{"string_copy",b_scopy},{"string_char_at",b_schar},{"string_delete",b_sdel},{"string_pos",b_spos},{"string_upper",b_supper},{"string_lower",b_slower},
    {"is_undefined",b_isundef},{"is_string",b_isstr},{"is_real",b_isreal},{"is_array",b_isarr},{"is_struct",b_isstruct},{"is_method",b_ismethod},{"is_bool",b_isbool},{"typeof",b_typeof},
    {"array_create",b_acreate},{"array_length",b_alen},{"array_length_1d",b_alen},{"array_height_2d",b_aheight},{"array_push",b_apush},{"array_pop",b_apop},
    {"instance_create_depth",b_icdepth},{"instance_create_layer",b_iclayer},{"instance_create",b_icreate},{"instance_destroy",b_idestroy},{"instance_exists",b_iexists},{"instance_number",b_inumber},{"instance_find",b_ifind},
    {"instance_deactivate_all",b_offall},{"instance_deactivate_object",b_offobj},{"instance_deactivate_region",b_offreg},{"instance_activate_all",b_onall},{"instance_activate_object",b_onobj},{"instance_activate_region",b_onreg},{"instance_deactivate_layer",b_offlayer},{"instance_activate_layer",b_onlayer},{"instance_change",b_change},{"instance_copy",b_icopy},{"event_perform",b_perform},{"event_perform_object",b_performobj},{"alarm_set",b_alarmset},{"alarm_get",b_alarmget},{"game_restart",b_restart},{"event_inherited",b_inherited},{"event_user",b_user},{"room_goto",b_roomgoto},{"room_goto_next",b_roomnext},{"room_goto_previous",b_roomprev},{"room_restart",b_roomrestart},{"game_end",b_end},
    {"@@This@@",b_this},{"@@Other@@",b_other},{"@@Global@@",b_global},{"@@NullObject@@",b_null},{"@@GetInstance@@",b_getinst},{"@@NewGMLArray@@",b_newarr},{"@@NewGMLObject@@",b_newobj},{"@@CopyStatic@@",b_copystatic},{"@@SetStatic@@",b_null},{"method",b_method},{"script_execute",b_exec},
    {"variable_global_exists",b_vgexists},{"variable_global_get",b_vgget},{"variable_struct_exists",b_vsexists},{"variable_struct_get",b_vsget},
    {0,0}
};
const Builtin *const vm_tables[] = { bi_core, bi_data, bi_col, bi_snd, bi_draw, bi_layer, bi_path, bi_rooms, bi_part, bi_seq, bi_grid, bi_misc, bi_shader, bi_spr, bi_phys };        /* number = table * 4096 + place */
const int vm_ntables = sizeof vm_tables / sizeof *vm_tables;
int vm_builtin_find(const char *s) { for (int t = 0; t < (int)(sizeof vm_tables / sizeof *vm_tables); t++) for (int i = 0; vm_tables[t][i].n; i++) if (!strcmp(vm_tables[t][i].n, s)) return t * 4096 + i; return -1; }
