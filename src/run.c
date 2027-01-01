/* Events, rooms, the frame loop and start-up. Section numbers refer to docs/format-notes.md. */
#include "vm_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <limits.h>

/* ---------- events and frames (section 10) ---------- */
static int slow_find(Gm *g, int obj, int type, int sub, int *owner) {
    for (; obj >= 0; obj = g->obj[obj].parent) for (int i = 0; i < g->obj[obj].nev; i++) if (g->obj[obj].ev[i].type == type && g->obj[obj].ev[i].sub == sub) { if (owner) *owner = obj; return g->obj[obj].ev[i].code; }
    return -1;
}
int vm_find_event(Gm *g, int obj, int type, int sub, int *owner) { return slow_find(g, obj, type, sub, owner); }
static void event_table(Vm *vm) {                               /* one table entry per object and kind of event in use */
    Gm *g = vm->g; memset(vm->evslot, -1, sizeof vm->evslot); vm->has_draw = vm->has_ev[8];
    for (int o = 0; o < g->nobj; o++) for (int i = 0; i < g->obj[o].nev; i++) { Event *e = &g->obj[o].ev[i]; if (e->type < 0 || e->type > 15) continue; if (e->type == 4) { vm->has_ev[4][0] = 1; continue; } if (e->sub < 0 || e->sub > 255) continue; vm->has_ev[e->type][e->sub] = 1; if (vm->evslot[e->type][e->sub] < 0) vm->evslot[e->type][e->sub] = (int16_t)vm->nslot++; }
    vm->evtab = malloc(((size_t)g->nobj * vm->nslot + 1) * sizeof *vm->evtab); if (!vm->evtab) vm_err(vm, "out of memory");
    for (int t = 0; t < 16; t++) for (int s = 0; s < 256; s++) { int k = vm->evslot[t][s]; if (k >= 0) for (int o = 0; o < g->nobj; o++) { struct EvRef *x = &vm->evtab[(size_t)o * vm->nslot + k]; x->owner = -1; x->code = slow_find(g, o, t, s, &x->owner); } }
}
static inline __attribute__((always_inline)) void fire_at(Vm *, Obj *, Obj *, const struct EvRef *, int, int);
NEAR_RUN int vm_event(Vm *vm, Obj *o, Obj *other, int type, int sub, int from) {
    if (type != 4 && (unsigned)type < 16 && (unsigned)sub < 256) { int k = vm->evslot[type][sub]; if (k < 0 || from < 0) return 0; const struct EvRef *x = &vm->evtab[(size_t)from * vm->nslot + k]; if (x->code < 0) return 0; if (x->code < vm->g->ncode) { const Code *q = &vm->g->code[x->code]; if (q->start >= q->len) return 1; }      /* D16: there, but empty */
        fire_at(vm, o, other, x, type, sub); return 1; }
    int own = -1, c = slow_find(vm->g, from, type, sub, &own);
    if (c < 0) return 0;
    int t = vm->ev_type, s = vm->ev_sub, w = vm->ev_owner; vm->ev_type = type; vm->ev_sub = sub; vm->ev_owner = own;
    vm_exec(vm, c, 0, o, other, 0, 0); vm->ev_type = t; vm->ev_sub = s; vm->ev_owner = w; return 1;
}
/* ---------- what each instance needs from a frame (vm_int.h: inst_q) ---------- */
typedef struct { int *v, n, cap, seen; unsigned gen; } Lst;
struct InstQ inst_q; int inst_off; int inst_dying, inst_lowest, inst_relist = 1; static unsigned inst_gen = 1; static int cuts[64];     /* cuts: the first place that was not the same any more, for each of the last numbers */
static void moved(int from) { cuts[++inst_gen & 63] = from; }
int inst_kept(unsigned since) { unsigned d = inst_gen - since; if (d >= 64) return 0; int k = INT_MAX; while (d--) if (cuts[++since & 63] < k) k = cuts[since & 63]; return k; }
 static Lst *evl;     /* evl: places of the instances that have an event, per slot of evtab */
static struct { int nev, cap; unsigned epoch; gm_real fps; } wk;
static void quiet_reset(void) { free(inst_q.q); free(inst_q.box); free(inst_q.ext); free(inst_q.ob); free(inst_q.pk); free(inst_q.bk); free(inst_q.bok); free(inst_q.see); inst_relist = 1; for (int i = 0; i < wk.nev; i++) free(evl[i].v); free(evl); evl = 0; memset(&inst_q, 0, sizeof inst_q); memset(&wk, 0, sizeof wk); inst_dying = 1; inst_lowest = 0; moved(0); }
static const uint8_t TAKES[I_WATCHED + 1] = { [I_x] = Q_PREV | Q_BOX | Q_SEEN, [I_y] = Q_PREV | Q_BOX | Q_SEEN, [I_depth] = Q_LISTED, [I_visible] = Q_SEEN, [I_xprevious] = Q_PREV, [I_yprevious] = Q_PREV, [I_sprite_index] = Q_ANIM | Q_BOX | Q_EXT | Q_SEEN, [I_image_index] = Q_ANIM, [I_image_speed] = Q_ANIM,
    [I_path_index] = Q_MOVE, [I_friction] = Q_MOVE, [I_gravity] = Q_MOVE, [I_hspeed] = Q_MOVE, [I_vspeed] = Q_MOVE, [I_speed] = Q_MOVE, [I_image_xscale] = Q_BOX | Q_EXT | Q_SEEN, [I_image_yscale] = Q_BOX | Q_EXT | Q_SEEN, [I_image_angle] = Q_BOX | Q_EXT | Q_SEEN, [I_mask_index] = Q_BOX | Q_EXT };
uint32_t *inst_watch; unsigned inst_ver[32];
static __attribute__((noinline)) void budge(uint32_t w) { for (; w; w &= w - 1) inst_ver[__builtin_ctz(w)]++; }
void inst_wrote(Obj *o, int k) { int m = TAKES[k] & o->gc.still; if (m) { if (m & Q_LISTED) inst_relist = 1; if (m & Q_BOX && inst_watch && o->obj >= 0 && inst_watch[o->obj]) budge(inst_watch[o->obj]); o->gc.still &= (uint8_t)~m; inst_q.q[o->pos] &= (uint8_t)~m; } }
void inst_alarmed(Obj *o) { o->alarms = 1; if (o->pos < inst_q.n) inst_q.q[o->pos] &= (uint8_t)~Q_NOALARM; }        /* a new instance is not in yet: its place 0 only gets looked at once more */
void inst_forget(Vm *vm) { inst_relist = 1; budge(~0u); for (int i = 0; i < vm->ninst; i++) vm->inst[i]->gc.still = 0; for (int i = 0; i < inst_q.n; i++) inst_q.q[i] &= Q_NOALARM; }
unsigned inst_order(Vm *vm) {
    if (wk.epoch != d8_epoch || vm->ninst < inst_q.n) { wk.epoch = d8_epoch; moved(0); inst_q.n = 0; inst_dying = 1; inst_lowest = 0; }
    if (inst_q.n < vm->ninst) {
        if (vm->ninst > wk.cap) {
            int c = wk.cap ? wk.cap : 256; while (c < vm->ninst) c *= 2; uint8_t *q = realloc(inst_q.q, (size_t)c); if (q) inst_q.q = q; InstBox *b = realloc(inst_q.box, (size_t)c * sizeof *b); if (b) inst_q.box = b; InstBox *e = realloc(inst_q.ext, (size_t)c * sizeof *e); if (e) inst_q.ext = e;
            int *k = realloc(inst_q.ob, (size_t)c * sizeof *k); if (k) inst_q.ob = k; uint32_t (*pk)[2] = realloc(inst_q.pk, (size_t)c * sizeof *pk); if (pk) inst_q.pk = pk; uint32_t (*bk)[2] = realloc(inst_q.bk, ((size_t)c / 16 + 1) * sizeof *bk); if (bk) inst_q.bk = bk; SeeBox *see = realloc(inst_q.see, (size_t)c * sizeof *see); if (see) inst_q.see = see; uint8_t *bok = realloc(inst_q.bok, (size_t)c / 16 + 1); if (bok) { inst_q.bok = bok; memset(bok, 0, (size_t)c / 16 + 1); } if (!see || !bk || !bok || !q || !b || !e || !k || !pk) vm_err(vm, "out of memory"); wk.cap = c;
        }
        for (int i = inst_q.n; i < vm->ninst; i++) { Obj *o = vm->inst[i]; o->pos = i; o->gc.still = 0; inst_q.q[i] = o->alarms ? 0 : Q_NOALARM; inst_q.ob[i] = o->obj; }
        inst_q.n = vm->ninst;
    }
    return inst_gen;
}
/* first place from i on without all of these bits. The bytes are read four at a time; their number is a multiple of four */
static inline int without(int i, int n, uint32_t bit) {
    typedef uint32_t __attribute__((may_alias)) W4; const uint8_t *q = inst_q.q; uint32_t m = bit * 0x01010101u;
    for (; i < n; i++) { if (!(i & 3)) { while (i < n && (*(const W4 *)(const void *)(q + i) & m) == m) i += 4; if (i >= n) break; } if ((q[i] & bit) != bit) return i; }
    return n;
}
static inline void quiet(Obj *o, int i, int bit) { o->gc.still |= (uint8_t)bit; inst_q.q[i] |= (uint8_t)bit; }
int code_empty(Vm *, int);
static const Lst *having(Vm *vm, int slot) {
    unsigned gen = inst_order(vm); if (!evl) { evl = calloc((size_t)vm->nslot + 1, sizeof *evl); if (!evl) vm_err(vm, "out of memory"); wk.nev = vm->nslot; }
    Lst *l = &evl[slot]; if (l->gen != gen) { int k = inst_kept(l->gen); l->gen = gen; if (k < l->seen) { l->seen = k; while (l->n && l->v[l->n-1] >= k) l->n--; } }
    if (l->seen < inst_q.n) { const struct EvRef *t = vm->evtab + slot; int ns = vm->nslot; for (int i = l->seen; i < inst_q.n; i++) { int b = inst_q.ob[i]; if (b < 0 || t[(size_t)b * ns].code < 0 || code_empty(vm, t[(size_t)b * ns].code)) continue;
        if (l->n == l->cap) { int c = l->cap ? l->cap * 2 : 16; int *v = realloc(l->v, (size_t)c * sizeof *v); if (!v) vm_err(vm, "out of memory"); l->v = v; l->cap = c; } l->v[l->n++] = i; } l->seen = inst_q.n; }
    return l;
}
/* f for every live instance whose object has the event, oldest first; those made on the way wait. When one changes its object, the rest are looked at one by one */
static inline __attribute__((always_inline)) void over(Vm *vm, int type, int sub, void (*f)(Vm *, Obj *, const struct EvRef *, int, int)) {
    if (!vm->has_ev[type][sub]) return; int n = vm->ninst, ns = vm->nslot, slot = vm->evslot[type][sub]; const struct EvRef *t = vm->evtab + slot; const Lst *l = having(vm, slot); unsigned ep = d8_epoch;
    for (int k = 0; k < l->n; k++) {
        int i = l->v[k]; Obj *o = vm->inst[i]; if (o->dead) continue; f(vm, o, &t[(size_t)o->obj * ns], type, sub);
        if (d8_epoch != ep) { for (i++; i < n; i++) { o = vm->inst[i]; if (o->obj >= 0 && t[(size_t)o->obj * ns].code >= 0 && !o->dead) f(vm, o, &t[(size_t)o->obj * ns], type, sub); } return; }
    }
}
static inline __attribute__((always_inline)) void fire_at(Vm *vm, Obj *o, Obj *other, const struct EvRef *x, int type, int sub) {
    int t = vm->ev_type, s = vm->ev_sub, w = vm->ev_owner; vm->ev_type = type; vm->ev_sub = sub; vm->ev_owner = x->owner; vm_exec(vm, x->code, 0, o, other, 0, 0); vm->ev_type = t; vm->ev_sub = s; vm->ev_owner = w;
}
static void fire(Vm *vm, Obj *o, const struct EvRef *x, int type, int sub) { fire_at(vm, o, o, x, type, sub); }
static void all(Vm *vm, int type, int sub) { over(vm, type, sub, fire); }
static void outside(Vm *vm, Obj *o, const struct EvRef *x, int type, int sub) {
    double w = v_num(vm, vm->gv[G_room_width]), h = v_num(vm, vm->gv[G_room_height]), b[4]; inst_bbox(vm, o, b); int out = b[2] < 0 || b[3] < 0 || b[0] > w || b[1] > h; if (out && !o->outside) fire(vm, o, x, type, sub); o->outside = (uint8_t)out;
}
void vm_create(Vm *vm, Obj *o, int pcode, int ccode) {
    if (vm->phys && !o->body) phys_build(vm, o);
    Obj *q = vm->newvars; vm->newvars = 0; vm_event(vm, o, vm->cur_self ? vm->cur_self : o, 14, 0, o->obj); if (pcode >= 0) vm_exec(vm, pcode, 0, o, o, 0, 0);
    if (q) for (int i = 0; i < q->m.cap; i++) if (q->m.k[i] >= 0) vm_setvar(vm, o, q->m.k[i], q->m.v[i]);        /* instance_create_...(..., {name: value}): known before the create event */
    vm_event(vm, o, vm->cur_self ? vm->cur_self : o, 0, 0, o->obj); if (ccode >= 0) vm_exec(vm, ccode, 0, o, o, 0, 0);
}
static void sweep(Vm *vm) {
    inst_order(vm); if (inst_dying) {
        int n = vm->ninst, k = inst_lowest; inst_dying = 0; inst_lowest = INT_MAX;
#ifdef LISTCHECK
        for (int i = 0; i < k && i < n; i++) if (vm->inst[i]->dead == 1) { fprintf(stderr, "LISTCHECK lowest\n"); abort(); }
#endif
        while (k < n && vm->inst[k]->dead != 1) k++;
        if (k < n) {
            moved(k); memset(inst_q.bok + k / 16, 0, (size_t)(n / 16 - k / 16) + 1); for (int i = k; i < n; i++) { Obj *o = vm->inst[i]; if (o->dead == 1) { vm->byid[o->iid - ID0] = 0; o->gc.still = 0; if (o->body) phys_drop(vm, o); } else { vm->inst[k] = o; o->pos = k; inst_q.q[k] = inst_q.q[i]; inst_q.box[k] = inst_q.box[i]; inst_q.ext[k] = inst_q.ext[i]; inst_q.see[k] = inst_q.see[i]; inst_q.ob[k] = inst_q.ob[i]; inst_q.pk[k][0] = inst_q.pk[i][0]; inst_q.pk[k][1] = inst_q.pk[i][1]; k++; } }
            vm->ninst = inst_q.n = k;
        }
    }
    vm->gv[G_instance_count] = v_real(vm->ninst);
}
static void enter_room(Vm *vm, int r, int first) {
    Gm *g = vm->g; if (r < 0 || r >= g->nroom) vm_err(vm, "room %d does not exist", r);
    if (!first) { all(vm, 7, 5); sweep(vm); part_room(vm, 0); if (v_true(vm->gv[G_room_persistent]) && r != vm->room) rooms_leave(vm); for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (R(o, I_persistent) <= (gm_real)0.5) { if (!o->dead) vm_event(vm, o, o, 12, 0, o->obj); o->dead = 1; inst_dying = 1; inst_lowest = 0; } } sweep(vm); }
    Room *R0 = &g->room[r]; vm->room = r; vm->room_next = -1; vm->gv[G_room] = v_real(r); vm->gv[G_room_width] = v_real(R0->w); vm->gv[G_room_height] = v_real(R0->h);
    vm->gv[G_room_speed] = v_real(g->fps > 0 ? g->fps : R0->speed); vm->gv[G_room_persistent] = v_bool(R0->persistent);
    if (vm->phys) phys_room(vm, r);
    if (rooms_back(vm, r)) { vm->gv[G_room_persistent] = v_bool(1); part_room(vm, 1); all(vm, 7, 4); sweep(vm); return; }
    gfx_room(vm); part_room(vm, 1); int n0 = vm->ninst, *map = malloc((R0->ninst + 1) * sizeof(int));
    for (int i = 0; i < R0->ninst; i++) {
        RoomInst *a = &R0->inst[i]; map[i] = -1; if (inst_find(vm, a->id)) continue;       /* a persistent one is already here */
        Obj *o = inst_new(vm, a->obj, a->x, a->y, a->depth, a->id); map[i] = vm->ninst - 1; SETV(image_xscale, a->sx); SETV(image_yscale, a->sy); SETV(image_angle, a->rot); SETV(image_speed, a->ispeed); SETV(image_index, a->iindex); SETV(image_blend, a->color & 0xFFFFFF); SETV(image_alpha, (a->color >> 24) / 255.0); SETV(layer, a->layer);
        if (vm->phys) phys_build(vm, o);
    }
    (void)n0; sweep(vm);
    for (int i = 0; i < R0->ninst; i++) if (map[i] >= 0) { Obj *o = inst_find(vm, R0->inst[i].id); if (o) vm_create(vm, o, R0->inst[i].pcode, R0->inst[i].ccode); }
    free(map);
    if (first) all(vm, 7, 2);
    if (R0->ccode >= 0) vm_exec(vm, R0->ccode, 0, vm->global, vm->global, 0, 0);
    all(vm, 7, 4); sweep(vm);
}
/* ---------- things that left the place for good ---------- */
/* Some games never remove a shot that hits nothing: it flies on for ever, and with it its smoke and its search for walls. vm_stray names such objects and
 * the one that holds the borders: "object,holder,left,top,right,bottom,width,height,margin", where width and height are added to the right and bottom ones
 * (0 when the borders are those of the place, one screen when they are the camera's). Once outside by more than the margin they go, without a destroy event. */
static struct { int obj, by, v[4]; gm_real w, h, m; } stray = { .obj = -1 };
void vm_stray(Vm *vm, const char *s) {
    char w[9][64]; int n = 0; stray.obj = -1; if (!s) return;
    for (; n < 9; n++) { size_t k = strcspn(s, ","); if (!k || k > 63) return; memcpy(w[n], s, k); w[n][k] = 0; s += k; if (*s) s++; else { n++; break; } } if (n < 9) return;
    int ob = -1; stray.by = -1; for (int i = 0; i < vm->g->nobj; i++) { const char *q = vm->g->obj[i].name; if (!q) continue; if (!strcmp(q, w[0])) ob = i; if (!strcmp(q, w[1])) stray.by = i; } if (ob < 0 || stray.by < 0) return;
    for (int i = 0; i < 4; i++) stray.v[i] = name_id(vm, w[2 + i]);
    stray.w = (gm_real)atof(w[6]); stray.h = (gm_real)atof(w[7]); stray.m = (gm_real)atof(w[8]); stray.obj = ob;
}
static __attribute__((noinline)) void strays(Vm *vm) {
    if (!inst_find(vm, stray.obj)) return; Obj *c = inst_find(vm, stray.by); if (!c) return; gm_real b[4];
    for (int i = 0; i < 4; i++) { const Val *v = map_get(&c->m, stray.v[i]); if (!v || (v->t != V_REAL && v->t != V_I32)) return; b[i] = v->t == V_REAL ? v->u.r : (gm_real)v->u.i; } if (!(b[2] >= b[0] && b[3] >= b[1])) return;
    for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (o->dead || !obj_is(vm->g, o->obj, stray.obj)) continue; gm_real x = R(o, I_x), y = R(o, I_y);
        if (x < b[0] - stray.m || x > b[2] + stray.w + stray.m || y < b[1] - stray.m || y > b[3] + stray.h + stray.m) inst_destroy(vm, o, 0); }
}
/* ---------- keyboard and mouse events ---------- */
static void input_events(Vm *vm) {
    Input *in = &vm->in; int any[3] = {0}; const uint8_t *k[3] = { in->held, in->pressed, in->released }; static const int ty[3] = { 5, 9, 10 };
    typedef uint32_t __attribute__((may_alias)) W4;             /* the three lists are aligned (gm.h); mostly nothing is pressed */
    for (int j = 0; j < 256; j += 4) if (*(const W4 *)(const void *)(k[0] + j) | *(const W4 *)(const void *)(k[1] + j) | *(const W4 *)(const void *)(k[2] + j)) for (int i = j < 2 ? 2 : j; i < j + 4; i++) for (int t = 0; t < 3; t++) if (k[t][i]) { any[t] = 1; all(vm, ty[t], i); }
    for (int t = 0; t < 3; t++) all(vm, ty[t], any[t] ? 1 : 0);
    for (int b = 0; b < 3; b++) { if (in->mheld >> b & 1) all(vm, 6, 50 + b); if (in->mpressed >> b & 1) all(vm, 6, 53 + b); if (in->mreleased >> b & 1) all(vm, 6, 56 + b); }
    int local = 0; for (int s = 0; s < 12; s++) local |= vm->has_ev[6][s]; if (!local) return;
    double x = v_num(vm, vm->gv[G_mouse_x]), y = v_num(vm, vm->gv[G_mouse_y]); int n = vm->ninst;
    for (int i = 0; i < n; i++) {
        Obj *o = vm->inst[i]; if (o->dead) continue; double b[4]; inst_bbox(vm, o, b); int inside = x >= b[0] && x < b[2] + 1 && y >= b[1] && y < b[3] + 1;
        if (inside != o->hover) { o->hover = (uint8_t)inside; vm_event(vm, o, o, 6, inside ? 10 : 11, o->obj); } if (!inside) continue;
        for (int m = 0; m < 3 && !o->dead; m++) { if (in->mheld >> m & 1) vm_event(vm, o, o, 6, m, o->obj); if (in->mpressed >> m & 1) vm_event(vm, o, o, 6, 4 + m, o->obj); if (in->mreleased >> m & 1) vm_event(vm, o, o, 6, 7 + m, o->obj); } if (!in->mheld && !o->dead) vm_event(vm, o, o, 6, 3, o->obj);
    }
}

static __attribute__((noinline)) int start(Vm *vm) {
    Gm *g = vm->g; if (!g->norder) vm_err(vm, "the game has no rooms");
    for (int i = 0; i < g->nglob; i++) if (g->glob[i] >= 0) vm_exec(vm, g->glob[i], 0, vm->global, vm->global, 0, 0);
    vm->gv[G_room_first] = v_real(g->order[0]); vm->gv[G_room_last] = v_real(g->order[g->norder-1]);
    enter_room(vm, g->order[0], 1); return 0;
}
static int has_alarm(Vm *vm, Obj *o, int a) { int s = vm->evslot[2][a]; return o->obj >= 0 && s >= 0 && vm->evtab[(size_t)o->obj * vm->nslot + s].owner >= 0; }      /* an alarm without an event stands still: games count such ones down themselves */
static __attribute__((noinline)) int frame(Vm *vm) {
    Gm *g = vm->g; vm->sp = 0; vm->depth = 0; vm->top = 0; vm->cur_self = vm->cur_other = 0; gfx_mouse(vm);
    if (vm->in.lastkey) { vm->gv[G_keyboard_lastkey] = v_real(vm->in.lastkey); } vm->gv[G_keyboard_key] = v_real(0); for (int i = 255; i >= 2; i--) if (vm->in.held[i]) { vm->gv[G_keyboard_key] = v_real(i); break; } vm->gv[G_mouse_button] = v_real(vm->in.mheld & 1 ? 1 : vm->in.mheld & 2 ? 2 : vm->in.mheld ? 3 : 0);
    gm_real fps = v_num(vm, vm->gv[G_room_speed]); if (fps < 1) fps = 60;
    if (fps != wk.fps) { wk.fps = fps; inst_forget(vm); }
    int s77 = vm->has_ev[7][7] ? vm->evslot[7][7] : -1; inst_order(vm);
    for (int i = -1; (i = without(i + 1, vm->ninst, Q_ANIM | Q_PREV)) < vm->ninst;) {
        Obj *o = vm->inst[i]; if (o->dead) continue; Val *v = o->bv; if (!(inst_q.q[i] & Q_PREV)) { v[I_xprevious] = v[I_x]; v[I_yprevious] = v[I_y]; quiet(o, i, Q_PREV); } if (inst_q.q[i] & Q_ANIM) continue; Val was = v[I_image_index];
        if (v[I_image_speed].t == V_REAL && v[I_image_speed].u.r == 0 && was.t == V_REAL && was.u.r == 0) { quiet(o, i, Q_ANIM); continue; }      /* stands still on its first picture */
        int si = (int)R(o, I_sprite_index); if (si < 0 || si >= g->nspr || !g->spr[si].nframes) { quiet(o, i, Q_ANIM); continue; }
        Sprite *s = &g->spr[si]; gm_real k = R(o, I_image_index) + R(o, I_image_speed) * (g->major >= 2 ? (s->speed_unit ? s->speed : s->speed / fps) : 1), n = s->nframes;
        if (k >= n || k < 0) {
            if (k >= n && k < 2 * n) k -= n; else k = (gm_real)fmod(k, n); if (k < 0) k += n; v[I_image_index] = v_real(k);
            if (s77 >= 0 && o->obj >= 0 && vm->evtab[(size_t)o->obj * vm->nslot + s77].code >= 0) { vm_event(vm, o, o, 7, 7, o->obj); inst_order(vm); continue; }
        } else v[I_image_index] = v_real(k);
        if (was.t == V_REAL && was.u.l == v[I_image_index].u.l) quiet(o, i, Q_ANIM);        /* and will come out the same next time */
    }
    seq_event(vm, 0); all(vm, 3, 1); tl_frame(vm);
    unsigned due = 0; inst_order(vm);                           /* the alarms that may be running, one bit each */
    for (int i = -1; (i = without(i + 1, vm->ninst, Q_NOALARM)) < vm->ninst;) {
        Obj *o = vm->inst[i]; const Val *p = &o->bv[I_alarm]; unsigned m = 0; if (p->t == V_ARR && o->alarms) { const Val *e = p->u.a->v; int n = p->u.a->n; for (int a = 0; a < 12 && a < n; a++) if (e[a].t != V_REAL || e[a].u.r > 0) m |= 1u << a; }
        if (!m && g->cow) { o->alarms = 0; inst_q.q[i] |= Q_NOALARM; } else if (!o->dead) due |= m;       /* until a script touches its alarms again. Where arrays are shared, that could go unnoticed */
    }
    for (int a = 0, wide = 0; due && a < 12; a++) {
        if (!wide && !(due >> a & 1)) continue; int n = vm->ninst; if (wide) inst_order(vm);      /* until an alarm goes off, nothing can start another */
        for (int i = -1; (i = without(i + 1, n, Q_NOALARM)) < n;) {
            Obj *o = vm->inst[i]; if (!o->alarms || !has_alarm(vm, o, a)) continue; Val *p = &o->bv[I_alarm]; if (o->dead || p->t != V_ARR || p->u.a->n <= a || (p->u.a->v[a].t == V_REAL && !(p->u.a->v[a].u.r > 0))) continue; gm_real t = v_num(vm, p->u.a->v[a]);
            if (t > 0) { t -= 1; p->u.a->v[a] = v_real(t > 0 ? t : 0); if (t <= 0) { wide = 1; vm_event(vm, o, o, 2, a, o->obj); inst_order(vm); p = &o->bv[I_alarm]; if (p->t == V_ARR && p->u.a->n > a && v_num(vm, p->u.a->v[a]) == 0) p->u.a->v[a] = v_real(-1); } }
        }
    }
    input_events(vm); seq_step(vm); all(vm, 3, 0);
    inst_order(vm); for (int i = -1; (i = without(i + 1, vm->ninst, Q_MOVE)) < vm->ninst;) {
        Obj *o = vm->inst[i]; if (o->dead) continue; int path = R(o, I_path_index) >= 0; if (path) { path_step(vm, o); inst_order(vm); } if (o->body && phys_moves(vm, o)) continue;
        gm_real fr = R(o, I_friction), gr = R(o, I_gravity), sp = R(o, I_speed);
        if (!(fr && sp) && !gr && !R(o, I_hspeed) && !R(o, I_vspeed)) { if (!path) quiet(o, i, Q_MOVE); continue; }      /* nothing moves it */
        if (fr && sp) { gm_real a = (sp < 0 ? -sp : sp) - fr; if (fr > 0 && a < 0) a = 0; SETV(speed, sp < 0 ? -a : a); vm_stored(vm, o, I_speed, -1); }
        if (gr) { gm_real d = R(o, I_gravity_direction); SETV(hspeed, R(o, I_hspeed) + gr * vm_cosd(d)); SETV(vspeed, R(o, I_vspeed) - gr * vm_sind(d)); vm_stored(vm, o, I_hspeed, -1); }
        if (R(o, I_hspeed) || R(o, I_vspeed)) { SETV(x, R(o, I_x) + R(o, I_hspeed)); SETV(y, R(o, I_y) + R(o, I_vspeed)); }
    }
    over(vm, 7, 0, outside);
    if (vm->phys) phys_step(vm, fps);
    col_events(vm); seq_event(vm, 2); all(vm, 3, 2); part_frame(vm); if (stray.obj >= 0 && !(vm->frame_no & 7)) strays(vm); sweep(vm);
    snd_frame(vm); vm->frame_no++; if (vm_drawing) vm_drawing(0); gfx_frame(vm); if (vm_drawing) vm_drawing(1); sweep(vm);
    vm->gv[G_current_time] = v_real(v_num(vm, vm->gv[G_current_time]) + (gm_real)(1000 / fps));
    if (vm->restart) { vm->restart = 0; rooms_reset(vm); vm->gv[G_room_persistent] = v_bool(0); vm->room_next = g->order[0]; for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; SETV(persistent, 0); } }
    if (vm->room_next >= 0) enter_room(vm, vm->room_next, 0);
    /* D14: a tick that made very many things (the next room) is long already: clean up after a later one, unless memory grows too much */
    static unsigned made; int many = (unsigned)vm->nalloc - made > 4000; made = (unsigned)vm->nalloc;
    if (vm->bytes > vm->gc_at && (!many || vm->bytes > vm->gc_at + (4u << 20))) vm_gc(vm);
    return vm->quit;
}

/* errors jump back to here */
static int failed(Vm *vm) {                                     /* the game's own handler hears of it first; the message stays the same */
    char msg[sizeof vm->err]; memcpy(msg, vm->err, sizeof msg); Val h = vm->handler; vm->handler = V_U; vm->depth = 0; vm->sp = 0; vm->top = 0;
    if (h.t == V_FUNC && !vm->fatal && !setjmp(vm->jb)) { Val e = vm_caught(vm); vm_call(vm, h.u.f, vm->global, vm->global, 1, &e); }
    memcpy(vm->err, msg, sizeof msg); return -1;
}
int vm_start(Vm *vm) { return setjmp(vm->jb) ? failed(vm) : start(vm); }
int vm_frame(Vm *vm) { return setjmp(vm->jb) ? failed(vm) : frame(vm); }

/* names of functions, scripts and code, to find them without comparing each with each; the first of two equal names counts */
typedef struct { const char *s; int v; } Known;
static uint32_t khash(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return h ^ h >> 15; }
static Known *kat(Known *t, uint32_t mask, const char *s) { uint32_t h = khash(s) & mask; while (t[h].s && strcmp(t[h].s, s)) h = (h + 1) & mask; return &t[h]; }
static void kput(Known *t, uint32_t mask, const char *s, int v) { Known *k = kat(t, mask, s); if (!k->s) *k = (Known){ s, v }; }
int vm_init(Vm *vm, Gm *g) {
    memset(vm, 0, sizeof *vm); vm->g = g; vm->eps = (gm_real)(sizeof(gm_real) == 4 ? 1e-4 : 1e-5); vm->room_next = -1; vm->oplimit = 500000000; vm->rng = 0x9E3779B97F4A7C15u; vm->gc_at = 1 << 20; vm->newlayer = -1;
    quiet_reset(); if (setjmp(vm->jb)) return -1;
    phys_init(vm); vm->st = malloc(VM_STACK * sizeof(Val)); vm->global = obj_new(vm); vm->fobj = calloc(g->nfunc + 1, sizeof(Method *)); vm->missing = calloc(g->nfunc + 1, sizeof(int)); vm->lit = calloc(g->nstr + 1, sizeof(Str *));
    vm->ni = malloc((g->nnames + 1) * sizeof(NameInfo)); vm->nni = g->nnames;
    if (!vm->st || !vm->fobj || !vm->missing || !vm->lit || !vm->ni) vm_err(vm, "out of memory");
    static const char *iv[] = {
#define X(n) #n,
        IBV(X)
#undef X
    }, *gvn[] = {
#define X(n) #n,
        GBV(X)
#undef X
    };
    for (int i = 0; i < g->nnames; i++) {
        NameInfo x = { -1, -1, -1 }; const char *s = g->names[i];
        if (!strcmp(s, "argument")) x.arg = 100;
        else if (!strncmp(s, "argument", 8) && s[8] >= '0' && s[8] <= '9') { int k = atoi(s + 8); if (k < 16) x.arg = k; }
        vm->ni[i] = x;
    }
    for (int k = 0, i; k < vm->nbv; k++) if ((i = gm_find(g, iv[k])) >= 0) vm->ni[i].ibv = k;
    for (int k = 0, i; k < G_COUNT; k++) if ((i = gm_find(g, gvn[k])) >= 0) vm->ni[i].gbv = k;
    for (int i = 0; i < G_COUNT; i++) vm->gv[i] = v_real(0);
    vm->gv[G_undefined] = V_U; vm->gv[G_infinity] = v_real(INFINITY); vm->gv[G_NaN] = v_real(NAN); vm->gv[G_fps] = v_real(60); vm->gv[G_health] = v_real(100); vm->gv[G_delta_time] = v_real(16667); vm->gv[G_fps_real] = v_real(60); vm->gv[G_lives] = v_real(-1); vm->gv[G_os_browser] = v_real(-1); vm->gv[G_async_load] = v_real(-1); vm->gv[G_cursor_sprite] = v_real(-1);
    static const int es[] = { G_keyboard_string, G_keyboard_lastchar, G_room_caption, G_working_directory, G_program_directory, G_temp_directory, G_game_save_id }; for (int i = 0; i < 7; i++) vm->gv[es[i]] = v_str(str_new(vm, "", 0)); vm->gv[G_game_display_name] = vm->gv[G_game_project_name] = v_str(str_new(vm, g->game ? g->game : "", g->game ? strlen(g->game) : 0));
    d8_vm_ready(vm); event_table(vm); if (gfx_init(vm)) vm_err(vm, "out of memory for graphics"); snd_init(vm);
    int nb = 0; for (int t = 0; t < vm_ntables; t++) for (int i = 0; vm_tables[t][i].n; i++) nb++;
    uint32_t m1 = 1023, m2 = 1023; while (m1 < (uint32_t)nb * 2) m1 = m1 * 2 + 1; while (m2 < (uint32_t)(g->nscr + 2 * g->ncode) * 2) m2 = m2 * 2 + 1; Known *kb = calloc((size_t)m1 + 1, sizeof *kb), *kc = calloc((size_t)m2 + 1, sizeof *kc); if (!kb || !kc) { free(kb); free(kc); vm_err(vm, "out of memory"); }
    for (int t = 0; t < vm_ntables; t++) for (int i = 0; vm_tables[t][i].n; i++) kput(kb, m1, vm_tables[t][i].n, t * 4096 + i);
    for (int k = 0; k < g->nscr; k++) if (g->scr[k].code >= 0) kput(kc, m2, g->scr[k].name, g->scr[k].code);
    for (int k = 0; k < g->ncode; k++) { kput(kc, m2, g->code[k].name, k); if (!strncmp(g->code[k].name, "gml_Script_", 11)) kput(kc, m2, g->code[k].name + 11, k); }
    for (int i = 0; i < g->nfunc; i++) {
        Func *f = &g->func[i]; Known *k0 = kat(kb, m1, f->name); f->builtin = k0->s ? k0->v : -1; if (f->builtin >= 0) continue;
        static const char *const tr[] = { "@@try_hook@@", "@@try_unhook@@", "@@finish_catch@@", "@@finish_finally@@" }; if (f->name[0] == '@') for (int k = 0; k < 4; k++) if (!strcmp(f->name, tr[k])) f->code = F_HOOK + k;
        if (f->code < -1) continue;
        if (f->code < 0 && (k0 = kat(kc, m2, f->name))->s) f->code = k0->v;
    }
    free(kb); free(kc); return 0;
}
