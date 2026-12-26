/* Physics for scripts: worlds of rooms, bodies of instances, fixtures, joints and the phy_ variables. The engine is phys.c; choices are in docs/physics-notes.md. */
#include "gfx_int.h"
#include "phys.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define D2R K(0.017453292519943295)
#define R2D K(57.29577951308232)
#define HALF K(0.5)
#define N(i) sane(v_num(vm, a[i]))
#define RET(x) return v_real((gm_real)(x))
#ifdef GM_REAL32
#define MF(x) x##f
#else
#define MF(x) x
#endif
enum { S_NONE, S_CIRCLE, S_POLY, S_EDGE, S_CHAIN };
typedef struct { int used, kind, loop, n, cap; V2 *p; num rad, ld, ad; uint8_t awake, kinematic; Fix f; } Mould;       /* physics_fixture_create: what bind makes copies of */
typedef struct { int32_t a, b; const Fix *fa, *fb; int n; V2 at[8], nr; } Hit;       /* instances, not bodies: events may remove those */
typedef struct Away { struct Away *next; int room; World *w; } Away;
typedef struct { World *w; Away *away; Body *carry; Mould *m; int nm, capm; Hit *h; int nh, caph, many, full, nextj; const Hit *now; uint8_t *use; } Phys;
#define PH ((Phys *)vm->phys)
static num sane(num x) { return x > K(-1e9) && x < K(1e9) ? x : 0; }
static num floor0(num x) { return x > 0 ? x : 0; }
static V2 vec(num x, num y) { return (V2){ x, y }; }
static __attribute__((noreturn)) void nomem(Vm *vm) { vm_err(vm, "out of memory for physics"); }

static uint32_t roomdata(Gm *g, int r) { uint32_t p = g->room[r].off; return p ? p + 56 + (gm_u32(g, p + 36) & 0x40000 ? 4 : 0) : 0; }
static num fl(Gm *g, uint32_t o) { union { uint32_t u; float f; } x = { gm_u32(g, o) }; return sane(x.f); }
void phys_init(Vm *vm) {                        /* only for games that use physics: everything else costs them a test of vm->phys */
    Gm *g = vm->g; int use = 0; vm->nbv = I_phy_active;
    for (int i = 0; i < g->nfunc && !use; i++) use = !strncmp(g->func[i].name, "physics_", 8);
    for (int i = 0; i < g->nroom && !use; i++) { uint32_t p = roomdata(g, i); use = p && gm_u32(g, p) == 1; }
    if (!use) return; if (!(vm->phys = calloc(1, sizeof(Phys)))) nomem(vm); vm->nbv = I_COUNT; PH->nextj = 1;
}
static Body *body(Vm *vm, const Obj *o) { if (!o || !o->is_inst || !o->body || !vm->phys || !PH->w || o->body > PH->w->nb) return 0; Body *b = PH->w->b[o->body - 1]; return b->o == o ? b : 0; }
static World *need(Vm *vm) { if (!PH->w) vm_err(vm, "this room has no physics world"); return PH->w; }
static V2 metres(Vm *vm, num x, num y) { num s = PH->w->scale; return vec(x * s, y * s); }

static int may(void *ctx, Shape *a, Shape *b) {                 /* groups first, then whether a collision event asks for the pair */
    Vm *vm = ctx; int g = a->f->group; if (g && g == b->f->group) return g > 0;
    int x = a->b->o->obj, y = b->b->o->obj; return col_answer(vm, x, y) >= 0 || col_answer(vm, y, x) >= 0;
}
static void hit(void *ctx, Contact *c, int begins) {
    Vm *vm = ctx; (void)begins; Obj *a = c->a->b->o, *b = c->b->b->o; if (col_answer(vm, a->obj, b->obj) < 0 && col_answer(vm, b->obj, a->obj) < 0) return;
    const Fix *fa = c->a->f, *fb = c->b->f; Hit *h = 0;
    if (PH->many || fa->nsh > 1 || fb->nsh > 1) for (int i = 0; i < PH->nh; i++) { Hit *q = &PH->h[i]; if ((q->fa == fa && q->fb == fb) || (q->fa == fb && q->fb == fa)) { h = q; break; } }
    if (!h) {
        if (PH->nh == PH->caph) { int k = PH->caph ? PH->caph * 2 : 32; Hit *q = realloc(PH->h, k * sizeof *q); if (!q) { PH->full = 1; return; } PH->h = q; PH->caph = k; }
        h = &PH->h[PH->nh++]; *h = (Hit){ .a = a->iid, .b = b->iid, .fa = fa, .fb = fb, .nr = c->n };
    } else if (PH->many && c->a->f->nsh == 1 && c->b->f->nsh == 1) h->n = 0;     /* the newest of several steps */
    num s = 1 / PH->w->scale; for (int i = 0; i < c->np && h->n < 8; i++) h->at[h->n++] = vec(c->p[i].at.x * s, c->p[i].at.y * s);
}
static World *world(Vm *vm, num scale) { World *w = w_new(scale > K(1e-6) ? scale : K(0.1)); if (!w) nomem(vm); w->may = may; w->hit = hit; w->ctx = vm; return w; }

/* ---------- bodies of instances ---------- */
static void show(World *w, Body *b) { num s = 1 / w->scale; b->px = b->p.x * s; b->py = b->p.y * s; b->deg = b->a * R2D; }
static void sync(Body *b) { Obj *o = b->o; if (R(o, I_x) != b->px) SETV(x, b->px); if (R(o, I_y) != b->py) SETV(y, b->py); if (R(o, I_image_angle) != -b->deg) SETV(image_angle, -b->deg); }
static void enter(Vm *vm, Body *b) { if (!w_add(PH->w, b)) { b_free(b); nomem(vm); } }
static Body *make(Vm *vm, Obj *o, const Mould *m) {
    num x = sane(R(o, I_x)), y = sane(R(o, I_y)), d = -sane(R(o, I_image_angle)); Body *b = b_new(m->f.density > 0 ? B_DYNAMIC : m->kinematic ? B_KINEMATIC : B_STATIC, metres(vm, x, y), d * D2R); if (!b) nomem(vm);
    b->o = o; b->ld = m->ld; b->ad = m->ad; b->asleep = !m->awake && b->type != B_STATIC; b->px = b->prevx = x; b->py = b->prevy = y; b->deg = d; enter(vm, b); return b;
}
static int count(Body *b) { int n = 0; for (int i = 0; i < b->nfx; i++) n += b->fx[i] != 0; return n; }
static int bind(Vm *vm, Obj *o, const Mould *m, V2 off) {
    World *w = PH->w; Body *b = body(vm, o); int fresh = !b; if (!b) b = make(vm, o, m); else if (!count(b)) { b_type(w, b, m->f.density > 0 ? B_DYNAMIC : m->kinematic ? B_KINEMATIC : B_STATIC); b->ld = m->ld; b->ad = m->ad; }
    V2 one = { 0, 0 }; int i = b_fix(b, m->kind == S_CIRCLE && !m->n ? &one : m->p, m->kind == S_CIRCLE ? 1 : m->n, m->kind == S_CIRCLE ? m->rad : 0, m->loop, m->kind == S_EDGE || m->kind == S_CHAIN, off, &m->f);
    if (i == -2) nomem(vm); if (i < 0) { if (fresh) { w_take(w, b); b_free(b); } return -1; }
    int nap = b->asleep; w->dirty |= b->type == B_STATIC && !b->mover ? 2 : 1; b_wake(b); if (fresh && nap) b->asleep = 1; return i;
}
void phys_build(Vm *vm, Obj *o) {               /* from the settings of its object */
    Gm *g = vm->g; uint32_t q = g->obj[o->obj].phys; if (!q || !PH->w || o->body) return;
    uint32_t nv = gm_u32(g, q + 32), k = gm_u32(g, q + 8); if (nv > 64) nv = 64; num xs = sane(R(o, I_image_xscale)), ys = sane(R(o, I_image_yscale)), s = PH->w->scale; V2 p[64];
    Mould m = { .used = 1, .p = p, .ld = floor0(fl(g, q + 24)), .ad = floor0(fl(g, q + 28)), .awake = gm_u32(g, q + 40) != 0, .kinematic = gm_u32(g, q + 44) != 0,
        .f = { .group = (int)gm_u32(g, q + 20), .sensor = gm_u32(g, q + 4) != 0, .density = floor0(fl(g, q + 12)), .bounce = floor0(fl(g, q + 16)), .friction = floor0(fl(g, q + 36)) } };
    for (uint32_t i = 0; i < nv; i++) p[i] = vec(fl(g, q + 48 + 8*i) * xs * s, fl(g, q + 52 + 8*i) * ys * s);
    if (k == 0) { if (nv < 2) return; m.kind = S_CIRCLE; m.n = 1; m.rad = fl(g, q + 56) * (xs < 0 ? -xs : xs) * s; } else { m.kind = S_POLY; m.n = (int)nv; if (nv < 3) return; }
    bind(vm, o, &m, vec(0, 0));
}
void phys_drop(Vm *vm, Obj *o) { Body *b = body(vm, o); if (b) { w_take(PH->w, b); b_free(b); } o->body = 0; }
static void motion(Body *b, const Body *s) { if (b->type != B_STATIC && s->type != B_STATIC) { b->v = s->v; b->w = b->fixed ? 0 : s->w; } }
void phys_change(Vm *vm, Obj *o) {              /* the instance has another object now */
    Body *b = body(vm, o); if (!b) { phys_build(vm, o); return; }
    w_take(PH->w, b); b->next = PH->carry; PH->carry = b; phys_build(vm, o); Body *q = body(vm, o); if (q) motion(q, b); PH->carry = b->next; b_free(b);
}
void phys_copy(Vm *vm, Obj *o, const Obj *from) {
    Body *s = body(vm, from); if (!s) return; Mould m = { .awake = 1, .f = { .density = s->type == B_DYNAMIC }, .kinematic = s->type == B_KINEMATIC, .ld = s->ld, .ad = s->ad }; Body *b = make(vm, o, &m);
    for (int i = 0; i < s->nfx; i++) if (s->fx[i]) { Fix *f = fix_copy(s->fx[i]); if (!f || b_put(b, f) < 0) nomem(vm); }
    b->fixed = s->fixed; b->bullet = s->bullet; b->inactive = s->inactive; b_mass(b); motion(b, s); PH->w->dirty |= 3;
}

/* ---------- rooms ---------- */
static void carry(Vm *vm) {                     /* the bodies of persistent instances move on; vm->inst holds only those now */
    World *w = PH->w; if (w) for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; Body *b = body(vm, o); if (b && !o->dead) { w_take(w, b); b_scale(b, 1 / w->scale); b->next = PH->carry; PH->carry = b; } }       /* in pixels until the next world is there */
}
void phys_leave(Vm *vm) { if (!PH->w) return; Away *s = malloc(sizeof *s); if (!s) nomem(vm); carry(vm); *s = (Away){ PH->away, vm->room, PH->w }; PH->away = s; PH->w = 0; }
void phys_room(Vm *vm, int r) {                 /* a room begins */
    if (PH->w) { carry(vm); w_free(PH->w); PH->w = 0; }
    Away **p = &PH->away; while (*p && (*p)->room != r) p = &(*p)->next;
    if (*p) { Away *s = *p; PH->w = s->w; *p = s->next; free(s); }
    else { Gm *g = vm->g; uint32_t q = roomdata(g, r); if (q && gm_u32(g, q) == 1) { World *w = PH->w = world(vm, fl(g, q + 28)); w->g = vec(fl(g, q + 20), fl(g, q + 24)); num f = v_num(vm, vm->gv[G_room_speed]); w->rate = f >= 1 && f < 10000 ? (int)f : 60; } }
    for (Body *b; (b = PH->carry); ) { PH->carry = b->next; b->o->body = 0; if (!PH->w) { b_free(b); continue; } b_scale(b, PH->w->scale); b->mover = 0; enter(vm, b); }
    if (PH->w) for (int i = 0; i < vm->ninst; i++) if (!vm->inst[i]->dead) phys_build(vm, vm->inst[i]);
}
void phys_forget(Vm *vm) { for (Away *s = PH->away, *n; s; s = n) { n = s->next; w_free(s->w); free(s); } PH->away = 0; }

/* ---------- one frame ---------- */
void phys_step(Vm *vm, num fps) {
    World *w = PH->w; if (!w || fps < 1) return;
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; if (b->type != B_DYNAMIC && R(b->o, I_path_index) >= 0 && !b->o->dead) { V2 p = metres(vm, sane(R(b->o, I_x)), sane(R(b->o, I_y))); if (p.x != b->p.x || p.y != b->p.y) { b_place(w, b, p, b->a); show(w, b); } } }
    if (w->paused) return;
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; b->prevx = b->px; b->prevy = b->py; }
    PH->nh = 0; num left = (num)w->rate / fps, h = K(1) / (num)w->rate; PH->many = left > K(1.001); int n = 0;
    for (; left > K(0.001) && n < 200; left -= 1, n++) if (w_step(w, left < 1 ? h * left : h)) nomem(vm);
    if (PH->full) nomem(vm);
    for (int i = 0; i < w->nb; i++) { Body *b = w->b[i]; b->f = vec(0, 0); b->t = 0; if (b->off) continue; if (b->type != B_STATIC && !b->asleep) show(w, b); else if (b->type != B_STATIC && b->still != 0) { show(w, b); b->still = 0; } sync(b); }
    int nh = PH->nh; for (int i = 0; i < nh; i++) {                  /* the list cannot change: only this function and w_step fill it */
        Hit k = PH->h[i]; Obj *a = inst_find(vm, k.a), *b = inst_find(vm, k.b); if (!a || !b) continue; PH->now = &k;
        int ea = col_answer(vm, a->obj, b->obj), eb = col_answer(vm, b->obj, a->obj); if (ea >= 0) vm_event(vm, a, b, 4, ea, a->obj); if (eb >= 0 && !b->dead) vm_event(vm, b, a, 4, eb, b->obj); PH->now = 0;
        if (PH->w != w) return;
    }
}
int phys_moves(Vm *vm, const Obj *o) { return body(vm, o) != 0; }

/* ---------- variables ---------- */
static num out(Vm *vm, num m) { return m / PH->w->scale; }
Val phys_get(Vm *vm, Obj *o, int i) {
    const Hit *k = PH->now;
    switch (i) {
    case I_phy_collision_points: RET(k ? k->n : 0); case I_phy_collision_x: RET(k && k->n ? k->at[0].x : 0); case I_phy_collision_y: RET(k && k->n ? k->at[0].y : 0); case I_phy_col_normal_x: RET(k ? k->nr.x : 0); case I_phy_col_normal_y: RET(k ? k->nr.y : 0);
    }
    Body *b = body(vm, o); if (!b) RET(0); num f = v_num(vm, vm->gv[G_room_speed]); if (f < 1) f = 60;
    switch (i) {
    case I_phy_active: return v_bool(!b->inactive); case I_phy_angular_velocity: RET(b->w * R2D); case I_phy_angular_damping: RET(b->ad); case I_phy_linear_damping: RET(b->ld);
    case I_phy_linear_velocity_x: RET(out(vm, b->v.x)); case I_phy_linear_velocity_y: RET(out(vm, b->v.y)); case I_phy_speed_x: RET(out(vm, b->v.x) / f); case I_phy_speed_y: RET(out(vm, b->v.y) / f);
    case I_phy_speed: RET(out(vm, MF(sqrt)(b->v.x * b->v.x + b->v.y * b->v.y)) / f);
    case I_phy_position_x: RET(b->px); case I_phy_position_y: RET(b->py); case I_phy_position_xprevious: RET(b->prevx); case I_phy_position_yprevious: RET(b->prevy); case I_phy_rotation: RET(b->deg);
    case I_phy_fixed_rotation: return v_bool(b->fixed); case I_phy_bullet: return v_bool(b->bullet); case I_phy_com_x: RET(out(vm, b->c.x)); case I_phy_com_y: RET(out(vm, b->c.y)); case I_phy_mass: RET(b->type == B_DYNAMIC ? b->m : 0); case I_phy_inertia: RET(b->type == B_DYNAMIC ? b->I : 0);
    case I_phy_dynamic: return v_bool(b->type == B_DYNAMIC); case I_phy_kinematic: return v_bool(b->type == B_KINEMATIC); case I_phy_sleeping: return v_bool(b->asleep);
    }
    RET(0);
}
Val phys_list(Vm *vm, int i) {                  /* phy_collision_x[n] and its three friends */
    const Hit *k = PH->now; Arr *r = arr_new(vm, k ? k->n : 0);
    for (int j = 0; j < r->n; j++) r->v[j] = v_real(i == I_phy_collision_x ? k->at[j].x : i == I_phy_collision_y ? k->at[j].y : i == I_phy_col_normal_x ? k->nr.x : k->nr.y);
    return v_arr(r);
}
void phys_set(Vm *vm, Obj *o, int i) {
    Body *b = body(vm, o); if (!b) return; World *w = PH->w; num x = sane(v_num(vm, o->bv[i])), f = v_num(vm, vm->gv[G_room_speed]); if (f < 1) f = 60; int on = x > HALF; V2 v = b->v;
    switch (i) {
    case I_phy_active: b->inactive = !on; break; case I_phy_angular_damping: b->ad = floor0(x); break; case I_phy_linear_damping: b->ld = floor0(x); break;
    case I_phy_angular_velocity: if (b->type != B_STATIC && !b->fixed) { b->w = x * D2R; b_wake(b); } break;
    case I_phy_linear_velocity_x: v.x = x * w->scale; goto speed; case I_phy_linear_velocity_y: v.y = x * w->scale; goto speed; case I_phy_speed_x: v.x = x * w->scale * f; goto speed; case I_phy_speed_y: v.y = x * w->scale * f; goto speed;
    speed: if (b->type != B_STATIC) { b->v = v; b_wake(b); } break;
    case I_phy_position_x: b_place(w, b, vec(x * w->scale, b->p.y), b->a); b->px = x; sync(b); break;
    case I_phy_position_y: b_place(w, b, vec(b->p.x, x * w->scale), b->a); b->py = x; sync(b); break;
    case I_phy_rotation: b_place(w, b, b->p, x * D2R); b->deg = x; sync(b); break;
    case I_phy_fixed_rotation: b->fixed = (uint8_t)on; b_mass(b); b_wake(b); break; case I_phy_bullet: b->bullet = (uint8_t)on; break;
    case I_phy_kinematic: if (on) b_type(w, b, B_KINEMATIC); break; case I_phy_dynamic: if (on) b_type(w, b, B_DYNAMIC); break;
    }
}

/* ---------- functions: world ---------- */
FN(w_create) { NEED(1); num s = N(0); if (!PH->w) PH->w = world(vm, s); else if (s > K(1e-6)) w_scale(PH->w, s); num f = v_num(vm, vm->gv[G_room_speed]); PH->w->rate = f >= 1 && f < 10000 ? (int)f : 60; return V_U; }
FN(w_gravity) { NEED(2); World *w = need(vm); w->g = vec(N(0), N(1)); if (w->g.x != 0 || w->g.y != 0) for (int i = 0; i < w->nb; i++) b_wake(w->b[i]); return V_U; }
FN(w_rate) { NEED(1); World *w = need(vm); num r = N(0); w->rate = r < 1 ? 1 : r > 10000 ? 10000 : (int)r; return V_U; }
FN(w_iter) { NEED(1); World *w = need(vm); num r = N(0); w->iter = r < 1 ? 1 : r > 100 ? 100 : (int)r; return V_U; }
FN(w_pause) { NEED(1); if (PH->w) PH->w->paused = v_true(a[0]); return V_U; }
static void line(Vm *vm, V2 p, V2 q, uint32_t col) { gx_line(GX, (float)out(vm, p.x), (float)out(vm, p.y), (float)out(vm, q.x), (float)out(vm, q.y), 1, col, 1); }
static void outline(Vm *vm, Body *b, int flags) {
    uint32_t col = b->off ? 0x808080 : b->type == B_STATIC ? 0x80E080 : b->type == B_KINEMATIC ? 0xE08080 : b->asleep ? 0x999999 : 0xB0B0E0;
    for (int i = 0; i < b->nfx; i++) if (b->fx[i]) for (int k = 0; k < b->fx[i]->nsh; k++) {
        const Shape *s = &b->fx[i]->sh[k];
        if (flags & 1) { if (s->n == 1) { V2 c = s->wv[0], p = vec(c.x + s->rad, c.y); for (int j = 1; j <= 16; j++) { V2 q = vec(c.x + s->rad * vm_cosd(j * K(22.5)), c.y + s->rad * vm_sind(j * K(22.5))); line(vm, p, q, col); p = q; } line(vm, c, vec(c.x + s->rad * b->co, c.y + s->rad * b->s), col); } else for (int j = 0; j < (s->n == 2 ? 1 : s->n); j++) line(vm, s->wv[j], s->wv[(j + 1) % s->n], col); }
        if (flags & 8) { Box q = s->box; line(vm, vec(q.l, q.t), vec(q.r, q.t), 0xE04DE0); line(vm, vec(q.r, q.t), vec(q.r, q.b), 0xE04DE0); line(vm, vec(q.r, q.b), vec(q.l, q.b), 0xE04DE0); line(vm, vec(q.l, q.b), vec(q.l, q.t), 0xE04DE0); }
    }
    if (flags & 64) { num d = 3 * PH->w->scale; line(vm, vec(b->c.x - d, b->c.y), vec(b->c.x + d, b->c.y), 0x3030FF); line(vm, vec(b->c.x, b->c.y - d), vec(b->c.x, b->c.y + d), 0x3030FF); }
}
FN(w_debug) { NEED(1); World *w = PH->w; if (!w || !GX) return V_U; int f = (int)N(0); for (int i = 0; i < w->nb; i++) outline(vm, w->b[i], f); if (f & 2) for (int i = 0; i < w->nj; i++) { Joint *j = w->j[i]; if (j->type != J_GEAR) line(vm, b_world(j->b[0], j->la), b_world(j->b[1], j->lb), 0xCCCC80); } if (f & 32) for (int i = 0; i < w->nc; i++) line(vm, w->c[i].a->b->c, w->c[i].b->b->c, 0x40C0C0); return V_U; }
FN(b_debug) { UNUSED; Body *b = body(vm, vm->cur_self); if (b && GX) outline(vm, b, 1); return V_U; }

/* ---------- functions: fixtures ---------- */
static Mould *mould(Vm *vm, Val v) { num i = v.t == V_UNDEF ? -1 : v_num(vm, v); if (!(i >= 0 && i < (num)PH->nm) || !PH->m[(int)i].used) vm_err(vm, "this physics fixture does not exist"); return &PH->m[(int)i]; }
FN(f_create) {
    UNUSED; int i = 0; while (i < PH->nm && PH->m[i].used) i++;
    if (i == PH->nm) { if (i >= 100000) vm_err(vm, "too many physics fixtures"); if (i == PH->capm) { int k = i ? i * 2 : 8; Mould *q = realloc(PH->m, k * sizeof *q); if (!q) nomem(vm); PH->m = q; PH->capm = k; } PH->nm++; }
    PH->m[i] = (Mould){ .used = 1, .awake = 1, .f = { .friction = K(0.2) } }; RET(i);
}
FN(f_delete) { NEED(1); Mould *m = mould(vm, a[0]); free(m->p); *m = (Mould){0}; return V_U; }
static void point(Vm *vm, Mould *m, num x, num y) {     /* pixels here: the world may not be there yet. metres when bound */
    if (m->n >= 5000) vm_err(vm, "a physics fixture has too many points"); if (m->n == m->cap) { int k = m->cap ? m->cap * 2 : 8; V2 *q = realloc(m->p, k * sizeof *q); if (!q) nomem(vm); m->p = q; m->cap = k; } m->p[m->n++] = vec(x, y);
}
static Mould *start(Vm *vm, Val v, int kind) { Mould *m = mould(vm, v); m->kind = kind; m->n = 0; m->loop = 0; return m; }
FN(f_circle) { NEED(2); Mould *m = start(vm, a[0], S_CIRCLE); m->rad = N(1); return V_U; }
FN(f_box) { NEED(3); Mould *m = start(vm, a[0], S_POLY); num x = N(1), y = N(2); point(vm, m, -x, -y); point(vm, m, x, -y); point(vm, m, x, y); point(vm, m, -x, y); return V_U; }
FN(f_edge) { NEED(5); Mould *m = start(vm, a[0], S_EDGE); point(vm, m, N(1), N(2)); point(vm, m, N(3), N(4)); return V_U; }
FN(f_poly) { NEED(1); start(vm, a[0], S_POLY); return V_U; } FN(f_chain) { NEED(1); start(vm, a[0], S_CHAIN)->loop = c > 1 && v_true(a[1]); return V_U; }
FN(f_point) { NEED(3); Mould *m = mould(vm, a[0]); if (m->kind != S_POLY && m->kind != S_CHAIN) vm_err(vm, "physics_fixture_add_point needs a polygon or chain shape"); point(vm, m, N(1), N(2)); return V_U; }
#define SETF(name, what) FN(name) { NEED(2); Mould *m = mould(vm, a[0]); num x = N(1); what; return V_U; }
SETF(f_kin, m->kinematic = c < 2 || x > HALF) SETF(f_dens, m->f.density = floor0(x)) SETF(f_awake, m->awake = x > HALF) SETF(f_rest, m->f.bounce = floor0(x)) SETF(f_fric, m->f.friction = floor0(x)) SETF(f_group, m->f.group = (int)x) SETF(f_sens, m->f.sensor = x > HALF) SETF(f_ld, m->ld = floor0(x)) SETF(f_ad, m->ad = floor0(x))
FN(f_kinset) { NEED(1); if (c > 1) return f_kin(vm, c, a); mould(vm, a[0])->kinematic = 1; return V_U; }
static Arr *these(Vm *vm, Val v) {              /* instance ids for an instance, an object, all, self, other or an array of those */
    if (v.t == V_ARR) { Arr *r = arr_new(vm, 0); for (int i = 0; i < v.u.a->n && i < 10000; i++) if (v.u.a->v[i].t != V_ARR) { Arr *q = these(vm, v.u.a->v[i]); for (int k = 0; k < q->n; k++) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = q->v[k]; } } return r; }
    int64_t n; if (v.t == V_OBJ) n = v.u.o->is_inst ? v.u.o->iid : -4; else if (v.t == V_UNDEF) n = -4; else n = v_int(vm, v);
    if (n == -1) n = vm->cur_self && vm->cur_self->is_inst ? vm->cur_self->iid : -4; else if (n == -2) n = vm->cur_other && vm->cur_other->is_inst ? vm->cur_other->iid : -4;
    Arr *r = arr_new(vm, 0); if (n >= ID0) { if (inst_find(vm, n)) { arr_grow(vm, r, 1); r->v[0] = v_i32((int32_t)n); } return r; }
    if (n != -3 && (n < 0 || n >= vm->g->nobj)) return r;
    for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (!o->dead && (n == -3 || obj_is(vm->g, o->obj, (int)n))) { arr_grow(vm, r, r->n + 1); r->v[r->n-1] = v_i32(o->iid); } }
    return r;
}
static Val bindall(Vm *vm, Val fix, Val who, num x, num y) {
    need(vm); Mould *m = mould(vm, fix), t = *m; num s = PH->w->scale; if (t.kind == S_NONE || (t.kind == S_POLY && t.n < 3) || (t.kind == S_CHAIN && t.n < (t.loop ? 3 : 2))) return V_U;
    Arr *l = these(vm, who); if (!l->n) RET(-1); t.p = malloc((t.n + 1) * sizeof(V2)); if (!t.p) nomem(vm); for (int i = 0; i < t.n; i++) t.p[i] = vec(m->p[i].x * s, m->p[i].y * s); t.rad *= s;
    int r = -1; for (int i = 0; i < l->n; i++) r = bind(vm, inst_find(vm, l->v[i].u.i), &t, vec(x * s, y * s)); free(t.p); if (r < 0) return V_U; RET(r);
}
FN(f_bind) { NEED(2); return bindall(vm, a[0], a[1], 0, 0); } FN(f_bindext) { NEED(4); return bindall(vm, a[0], a[1], N(2), N(3)); }
static Obj *inst(Vm *vm, Val v) { Arr *l = these(vm, v); return l->n ? inst_find(vm, l->v[0].u.i) : 0; }
FN(f_remove) { NEED(2); Body *b = body(vm, inst(vm, a[0])); if (b) b_unfix(PH->w, b, (int)N(1)); return V_U; }
static Fix *fixof(Vm *vm, Val v) { Body *b = body(vm, vm->cur_self); int i = (int)sane(v_num(vm, v)); return b && i >= 0 && i < b->nfx ? b->fx[i] : 0; }
static void again(Vm *vm, const Fix *f) { World *w = PH->w; for (int i = 0; i < w->nc; i++) { Contact *k = &w->c[i]; const Fix *x = k->a->f, *y = k->b->f; if (x == f || y == f) { k->mu = MF(sqrt)(floor0(x->friction * y->friction)); k->e = x->bounce > y->bounce ? x->bounce : y->bounce; } } }
FN(f_getf) { NEED(1); Fix *f = fixof(vm, a[0]); RET(f ? f->friction : 0); } FN(f_getd) { NEED(1); Fix *f = fixof(vm, a[0]); RET(f ? f->density : 0); } FN(f_getr) { NEED(1); Fix *f = fixof(vm, a[0]); RET(f ? f->bounce : 0); }
FN(f_setf) { NEED(2); Fix *f = fixof(vm, a[0]); if (f) { f->friction = floor0(N(1)); again(vm, f); } return V_U; } FN(f_setr) { NEED(2); Fix *f = fixof(vm, a[0]); if (f) { f->bounce = floor0(N(1)); again(vm, f); } return V_U; }
FN(f_setd) { NEED(2); Fix *f = fixof(vm, a[0]); if (f) { f->density = floor0(N(1)); b_mass(body(vm, vm->cur_self)); } return V_U; }

/* ---------- functions: forces ---------- */
#define ME Body *b = body(vm, vm->cur_self); if (!b) return V_U
FN(p_force) { NEED(4); ME; b_force(b, vec(N(2), N(3)), metres(vm, N(0), N(1))); return V_U; } FN(p_impulse) { NEED(4); ME; b_impulse(b, vec(N(2), N(3)), metres(vm, N(0), N(1))); return V_U; }
FN(p_lforce) { NEED(4); ME; b_force(b, b_turn(b, vec(N(2), N(3))), b_world(b, metres(vm, N(0), N(1)))); return V_U; } FN(p_limpulse) { NEED(4); ME; b_impulse(b, b_turn(b, vec(N(2), N(3))), b_world(b, metres(vm, N(0), N(1)))); return V_U; }
FN(p_torque) { NEED(1); ME; if (b->type == B_DYNAMIC) { b_wake(b); b->t += N(0); } return V_U; } FN(p_spin) { NEED(1); ME; if (b->type == B_DYNAMIC) { b_wake(b); b->w += b->iI * N(0); } return V_U; }
FN(p_mass) { NEED(4); ME; num m = N(0), i = N(3); if (m < 0 || i < 0) vm_err(vm, "physics_mass_properties needs a mass and an inertia of 0 or more"); b->ownmass = 1; b->m = m > 0 ? m : 1; b->lc = metres(vm, N(1), N(2)); b->I = i + b->m * (b->lc.x * b->lc.x + b->lc.y * b->lc.y); b_mass(b); b_wake(b); return V_U; }
FN(p_overlap) {
    NEED(4); Body *b = body(vm, vm->cur_self); if (!b) return v_bool(0); Arr *l = these(vm, a[3]); V2 p = b->p; num an = b->a, s = b->s, co = b->co; int r = 0;
    b->p = metres(vm, N(0), N(1)); b->a = N(2) * D2R; b->s = vm_sind(N(2)); b->co = vm_cosd(N(2)); b_shapes(b);
    for (int i = 0; i < l->n && !r; i++) { Body *q = body(vm, inst_find(vm, l->v[i].u.i)); if (!q || q == b || q->inactive) continue; for (int f = 0; f < b->nfx && !r; f++) if (b->fx[f]) for (int k = 0; k < b->fx[f]->nsh && !r; k++) for (int g = 0; g < q->nfx && !r; g++) if (q->fx[g]) for (int h = 0; h < q->fx[g]->nsh && !r; h++) r = s_overlap(&b->fx[f]->sh[k], &q->fx[g]->sh[h]); }
    b->p = p; b->a = an; b->s = s; b->co = co; b_shapes(b); return v_bool(r);
}
FN(p_ray) {                                     /* x1, y1, x2, y2, instances, every hit?, how much of the line */
    NEED(5); need(vm); V2 p = metres(vm, N(0), N(1)), q = metres(vm, N(2), N(3)), d = vec(q.x - p.x, q.y - p.y); int all = c > 5 && a[5].t != V_UNDEF && v_true(a[5]); num most = c > 6 && a[6].t != V_UNDEF ? N(6) : 1; Arr *l = these(vm, a[4]), *r = arr_new(vm, 0);
    static const char *const nm[] = { "instance", "hitpointX", "hitpointY", "normalX", "normalY", "fraction" }; int id[6]; for (int i = 0; i < 6; i++) id[i] = name_id(vm, nm[i]); num ts[64];
    for (int i = 0; i < l->n; i++) {
        Body *b = body(vm, inst_find(vm, l->v[i].u.i)); if (!b || b->inactive) continue; num t = 2, u; V2 n = { 0, 0 }, k; for (int f = 0; f < b->nfx; f++) if (b->fx[f]) for (int h = 0; h < b->fx[f]->nsh; h++) if (s_ray(&b->fx[f]->sh[h], p, d, &u, &k) && u < t) { t = u; n = k; }
        if (t > most) continue; int at = r->n; while (at > 0 && ts[at-1] > t) at--; if (at >= (all ? 64 : 1)) continue;
        if (r->n < (all ? 64 : 1)) arr_grow(vm, r, r->n + 1); for (int j = r->n - 1; j > at; j--) { r->v[j] = r->v[j-1]; ts[j] = ts[j-1]; } ts[at] = t;
        Obj *o = obj_new(vm); r->v[at] = v_obj(o); num x[6] = { b->o->iid, out(vm, p.x + d.x * t), out(vm, p.y + d.y * t), n.x, n.y, t }; for (int j = 0; j < 6; j++) *map_put(&o->m, id[j]) = v_real(x[j]);
    }
    if (!r->n) return V_U; return v_arr(r);
}

/* ---------- functions: joints ---------- */
static Joint *jnew(Vm *vm, int type, Val a, Val b) {    /* 0 = one of the two has no body */
    need(vm); Body *p = body(vm, inst(vm, a)), *q = body(vm, inst(vm, b)); if (!p || !q || p == q) return 0; Joint *j = calloc(1, sizeof *j); if (!j) nomem(vm); j->type = type; j->nb = 2; j->b[0] = p; j->b[1] = q; j->ratio = 1; j->ref = q->a - p->a; return j;
}
static Val jdone(Vm *vm, Joint *j, V2 at, V2 bt, int collide) { j->la = b_local(j->b[0], at); j->lb = b_local(j->b[1], bt); j->collide = collide; j->id = PH->nextj++; if (!w_join(PH->w, j)) { free(j); nomem(vm); } RET(j->id); }
static num far(V2 a, V2 b) { return MF(sqrt)((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y)); }
static V2 unit(num x, num y) { num l = MF(sqrt)(x * x + y * y); return l > K(1e-6) ? vec(x / l, y / l) : vec(1, 0); }
#define T(i) v_true(a[i])
/* the numbers are all read before jnew takes memory, because a value of the wrong kind ends the script */
FN(j_dist) { NEED(7); need(vm); V2 p = metres(vm, N(2), N(3)), q = metres(vm, N(4), N(5)); Joint *j = jnew(vm, J_DISTANCE, a[0], a[1]); if (!j) RET(-1); j->len = far(p, q); return jdone(vm, j, p, q, T(6)); }
FN(j_rope) { NEED(8); need(vm); V2 p = metres(vm, N(2), N(3)), q = metres(vm, N(4), N(5)); num l = floor0(N(6)) * PH->w->scale; Joint *j = jnew(vm, J_ROPE, a[0], a[1]); if (!j) RET(-1); j->len = l; return jdone(vm, j, p, q, T(7)); }
FN(j_rev) { NEED(11); need(vm); V2 p = metres(vm, N(2), N(3)); num lo = N(4) * D2R, hi = N(5) * D2R, t = floor0(N(7)), s = N(8); Joint *j = jnew(vm, J_REVOLUTE, a[0], a[1]); if (!j) RET(-1); j->lo = lo; j->hi = hi; j->limit = T(6); j->maxm = t; j->speed = s; j->motor = T(9); return jdone(vm, j, p, p, T(10)); }
FN(j_pris) { NEED(13); need(vm); V2 p = metres(vm, N(2), N(3)), x = unit(N(4), N(5)), l = metres(vm, N(6), N(7)); num f = floor0(N(9)), s = N(10); Joint *j = jnew(vm, J_PRISMATIC, a[0], a[1]); if (!j) RET(-1); j->ax = b_back(j->b[0], x); j->lo = l.x; j->hi = l.y; j->limit = T(8); j->maxf = f; j->speed = s; j->motor = T(11); return jdone(vm, j, p, p, T(12)); }
FN(j_pull) {
    NEED(12); need(vm); V2 g = metres(vm, N(2), N(3)), h = metres(vm, N(4), N(5)), p = metres(vm, N(6), N(7)), q = metres(vm, N(8), N(9)); num r = N(10); Joint *j = jnew(vm, J_PULLEY, a[0], a[1]); if (!j) RET(-1);
    p = b_world(j->b[0], p); q = b_world(j->b[1], q); j->ga = g; j->gb = h; j->ratio = r > 0 ? r : 1; j->len = far(p, g) + j->ratio * far(q, h); return jdone(vm, j, p, q, T(11));
}
FN(j_wheel) { NEED(12); need(vm); V2 p = metres(vm, N(2), N(3)), x = unit(N(4), N(5)); num t = floor0(N(7)), s = N(8), f = floor0(N(9)), d = floor0(N(10)); Joint *j = jnew(vm, J_WHEEL, a[0], a[1]); if (!j) RET(-1); j->ax = b_back(j->b[0], x); j->motor = T(6); j->maxm = t; j->speed = s; j->freq = f; j->damp = d; return jdone(vm, j, p, p, T(11)); }
FN(j_weld) { NEED(8); need(vm); V2 p = metres(vm, N(2), N(3)); num r = -N(4) * D2R, f = floor0(N(5)), d = floor0(N(6)); Joint *j = jnew(vm, J_WELD, a[0], a[1]); if (!j) RET(-1); j->ref = r; j->freq = f; j->damp = d; return jdone(vm, j, p, p, T(7)); }
FN(j_fric) { NEED(7); need(vm); V2 p = metres(vm, N(2), N(3)); num f = floor0(N(4)), t = floor0(N(5)); Joint *j = jnew(vm, J_FRICTION, a[0], a[1]); if (!j) RET(-1); j->maxf = f; j->maxm = t; return jdone(vm, j, p, p, T(6)); }
static Joint *jfind(Vm *vm, Val v) { if (!PH->w || v.t == V_UNDEF) return 0; num id = v_num(vm, v); for (int i = 0; i < PH->w->nj; i++) if ((num)PH->w->j[i]->id == id) return PH->w->j[i]; return 0; }
FN(j_gear) {                                    /* joins two joints; the bodies are theirs */
    NEED(5); need(vm); num r = N(4); Joint *x = jfind(vm, a[2]), *y = jfind(vm, a[3]); if (!x || !y || x == y || (x->type != J_REVOLUTE && x->type != J_PRISMATIC) || (y->type != J_REVOLUTE && y->type != J_PRISMATIC)) RET(-1);
    Joint *j = calloc(1, sizeof *j); if (!j) nomem(vm); j->type = J_GEAR; j->nb = 4; j->j1 = x; j->j2 = y; j->ratio = r; j->b[0] = x->b[0]; j->b[1] = x->b[1]; j->b[2] = y->b[0]; j->b[3] = y->b[1]; j->collide = 1; j->id = PH->nextj++; if (!w_join(PH->w, j)) { free(j); nomem(vm); } RET(j->id);
}
FN(j_motor) { NEED(2); Joint *j = jfind(vm, a[0]); if (j && (j->type == J_REVOLUTE || j->type == J_PRISMATIC || j->type == J_WHEEL)) { j->motor = T(1); b_wake(j->b[0]); b_wake(j->b[1]); } return V_U; }
FN(j_delete) { NEED(1); Joint *j = jfind(vm, a[0]); if (j) w_unjoin(PH->w, j); return V_U; }
FN(j_get) {
    NEED(2); Joint *j = jfind(vm, a[0]); if (!j || j->type == J_GEAR) RET(0); int k = (int)N(1), t = j->type; num ih = 1 / PH->w->h, s = 1 / PH->w->scale; Body *p = j->b[0], *q = j->b[1]; V2 at = b_world(p, j->la), bt = b_world(q, j->lb), F = { 0, 0 }; num M = 0;
    for (int i = 0; i < 5; i++) if (j->r[i].kind) { F.x += j->r[i].n[1].x * j->r[i].P; F.y += j->r[i].n[1].y * j->r[i].P; if (j->r[i].n[1].x == 0 && j->r[i].n[1].y == 0) M += j->r[i].a[1] * j->r[i].P; }
    switch (k) {
    case 0: RET(at.x * s); case 1: RET(at.y * s); case 2: RET(bt.x * s); case 3: RET(bt.y * s); case 4: RET(F.x * ih); case 5: RET(F.y * ih); case 6: RET(M * ih); case 7: RET(j->speed); case 8: RET(t == J_REVOLUTE ? j_angle(j) : 0);
    case 9: RET(j->r[4].kind ? j->r[4].P * ih * (t != J_PRISMATIC) : 0); case 10: RET(t == J_FRICTION ? 0 : j->maxm); case 11: RET(t == J_PRISMATIC || t == J_WHEEL ? j_slide(j) * s : 0);
    case 12: if (t == J_PRISMATIC) { V2 x = b_turn(p, j->ax); RET((q->v.x - p->v.x) * x.x + (q->v.y - p->v.y) * x.y); } RET(q->w - p->w);
    case 13: RET(j->r[4].kind && t == J_PRISMATIC ? j->r[4].P * ih : 0); case 14: RET(t == J_PRISMATIC ? j->maxf : 0); case 15: RET(t == J_DISTANCE ? j->len * s : t == J_PULLEY ? far(at, j->ga) * s : 0); case 16: RET(t == J_PULLEY ? far(bt, j->gb) * s : 0);
    case 17: RET(j->damp); case 18: RET(j->freq); case 19: RET(t == J_PRISMATIC ? j->lo * s : j->lo * R2D); case 20: RET(t == J_PRISMATIC ? j->hi * s : j->hi * R2D); case 21: return v_bool(j->limit); case 22: RET(t == J_ROPE ? j->len * s : 0); case 23: RET(t == J_FRICTION ? j->maxm : 0); case 24: RET(t == J_FRICTION ? j->maxf : 0);
    }
    RET(0);
}
FN(j_set) {
    NEED(3); num x = N(2); Joint *j = jfind(vm, a[0]); if (!j) return V_U; int t = j->type; num s = PH->w->scale, lim = t == J_PRISMATIC ? x * s : x * D2R;
    switch ((int)N(1)) {
    case 7: j->speed = x; break; case 10: if (t != J_FRICTION) j->maxm = floor0(x); break; case 14: if (t == J_PRISMATIC) j->maxf = floor0(x); break; case 15: if (t == J_DISTANCE) j->len = floor0(x) * s; break; case 17: j->damp = floor0(x); break; case 18: j->freq = floor0(x); break;
    case 19: j->lo = lim; break; case 20: j->hi = lim; break; case 21: j->limit = x > HALF; break; case 22: if (t == J_ROPE) j->len = floor0(x) * s; break; case 23: if (t == J_FRICTION) j->maxm = floor0(x); break; case 24: if (t == J_FRICTION) j->maxf = floor0(x); break; default: return V_U;
    }
    for (int i = 0; i < j->nb; i++) b_wake(j->b[i]); return V_U;
}
static __attribute__((noreturn)) void liquid(Vm *vm) { vm_err(vm, "physics particles (liquids and soft bodies) are not supported"); }
FN(l_no) { UNUSED; liquid(vm); }

const Builtin bi_phys[] = {
    {"physics_world_create",w_create},{"physics_world_gravity",w_gravity},{"physics_world_update_speed",w_rate},{"physics_world_update_iterations",w_iter},{"physics_pause_enable",w_pause},{"physics_world_draw_debug",w_debug},{"physics_draw_debug",b_debug},
    {"physics_fixture_create",f_create},{"physics_fixture_delete",f_delete},{"physics_fixture_set_circle_shape",f_circle},{"physics_fixture_set_box_shape",f_box},{"physics_fixture_set_edge_shape",f_edge},{"physics_fixture_set_polygon_shape",f_poly},{"physics_fixture_set_chain_shape",f_chain},{"physics_fixture_add_point",f_point},
    {"physics_fixture_set_kinematic",f_kinset},{"physics_fixture_set_density",f_dens},{"physics_fixture_set_awake",f_awake},{"physics_fixture_set_restitution",f_rest},{"physics_fixture_set_friction",f_fric},{"physics_fixture_set_collision_group",f_group},{"physics_fixture_set_sensor",f_sens},{"physics_fixture_set_linear_damping",f_ld},{"physics_fixture_set_angular_damping",f_ad},
    {"physics_fixture_bind",f_bind},{"physics_fixture_bind_ext",f_bindext},{"physics_remove_fixture",f_remove},{"physics_get_friction",f_getf},{"physics_get_density",f_getd},{"physics_get_restitution",f_getr},{"physics_set_friction",f_setf},{"physics_set_density",f_setd},{"physics_set_restitution",f_setr},
    {"physics_apply_force",p_force},{"physics_apply_impulse",p_impulse},{"physics_apply_local_force",p_lforce},{"physics_apply_local_impulse",p_limpulse},{"physics_apply_torque",p_torque},{"physics_apply_angular_impulse",p_spin},{"physics_mass_properties",p_mass},{"physics_test_overlap",p_overlap},{"physics_raycast",p_ray},
    {"physics_joint_distance_create",j_dist},{"physics_joint_rope_create",j_rope},{"physics_joint_revolute_create",j_rev},{"physics_joint_prismatic_create",j_pris},{"physics_joint_pulley_create",j_pull},{"physics_joint_wheel_create",j_wheel},{"physics_joint_weld_create",j_weld},{"physics_joint_friction_create",j_fric},{"physics_joint_gear_create",j_gear},{"physics_joint_enable_motor",j_motor},{"physics_joint_delete",j_delete},{"physics_joint_get_value",j_get},{"physics_joint_set_value",j_set},
#define L(n) {"physics_particle_" n, l_no}
    L("create"),L("delete"),L("count"),L("get_data"),L("get_data_particle"),L("get_density"),L("get_damping"),L("get_gravity_scale"),L("get_max_count"),L("get_radius"),L("set_flags"),L("set_category_flags"),L("set_density"),L("set_damping"),L("set_gravity_scale"),L("set_max_count"),L("set_radius"),L("delete_region_box"),L("delete_region_circle"),L("delete_region_poly"),L("draw"),L("draw_ext"),
    L("group_begin"),L("group_end"),L("group_circle"),L("group_box"),L("group_polygon"),L("group_add_point"),L("group_count"),L("group_join"),L("group_delete"),L("group_get_data"),L("group_get_mass"),L("group_get_inertia"),L("group_get_centre_x"),L("group_get_centre_y"),L("group_get_vel_x"),L("group_get_vel_y"),L("group_get_ang_vel"),L("group_get_x"),L("group_get_y"),L("group_get_angle"),
    {0,0}
};
