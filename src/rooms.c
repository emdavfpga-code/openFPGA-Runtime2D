/* Persistent rooms, timelines (TMLN chunk) and throwing exceptions. */
#include "gfx_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* ---------- persistent rooms: instances and layers wait here while another room runs ---------- */
typedef struct Saved { struct Saved *next; int room, n; void *gfx; Obj **inst; } Saved;
void rooms_leave(Vm *vm) {                      /* everything that is not itself persistent stays behind in the room */
    Saved *s = calloc(1, sizeof *s); if (!s || !(s->inst = malloc((vm->ninst + 1) * sizeof(Obj *)))) { free(s); vm_err(vm, "out of memory"); }
    int k = 0; for (int i = 0; i < vm->ninst; i++) { Obj *o = vm->inst[i]; if (R(o, I_persistent) > (gm_real)0.5) vm->inst[k++] = o; else { o->gc.still = 0; s->inst[s->n++] = o; vm->byid[o->iid - ID0] = 0; } }
    vm->ninst = k; s->room = vm->room; s->gfx = gfx_stash(vm); s->next = vm->rooms; vm->rooms = s; inst_changed(vm); if (vm->phys) phys_leave(vm);
}
int rooms_back(Vm *vm, int room) {              /* 1 = the room was waiting and is back */
    Saved **p = (Saved **)&vm->rooms; while (*p && (*p)->room != room) p = &(*p)->next; Saved *s = *p; if (!s) return 0;
    int n = vm->ninst + s->n; if (n > vm->capinst) { Obj **q = realloc(vm->inst, n * sizeof(Obj *)); if (!q) vm_err(vm, "out of memory"); vm->inst = q; vm->capinst = n; }
    memmove(vm->inst + s->n, vm->inst, vm->ninst * sizeof(Obj *)); memcpy(vm->inst, s->inst, s->n * sizeof(Obj *)); vm->ninst = n;
    for (int i = 0; i < s->n; i++) vm->byid[s->inst[i]->iid - ID0] = s->inst[i];
    *p = s->next; gfx_unstash(vm, s->gfx); free(s->inst); free(s); inst_changed(vm); inst_off = 1; return 1;
}
void rooms_reset(Vm *vm) { for (Saved *s = vm->rooms, *n; s; s = n) { n = s->next; gfx_forget(s->gfx); free(s->inst); free(s); } vm->rooms = 0; seq_away(vm, -1, 0); if (vm->phys) phys_forget(vm); }
FN(b_setpers) { NEED(2); Gm *g = vm->g; int64_t r = v_int(vm, a[0]); if (r >= 0 && r < g->nroom) { g->room[r].persistent = v_true(a[1]); if (r == vm->room) vm->gv[G_room_persistent] = v_bool(v_true(a[1])); } return V_U; }

/* ---------- timelines ---------- */
typedef struct { int step, code; } Moment;
typedef struct { const char *name; Moment *m; int n, cap, used; } Line;
typedef struct { Line *l; int n; } Lines;
static void moment(Vm *vm, Line *l, int step, int code) {       /* kept in order of step, then of adding */
    if (l->n >= 100000) vm_err(vm, "a timeline has too many moments");
    if (l->n == l->cap) { int c = l->cap ? l->cap * 2 : 8; Moment *m = realloc(l->m, c * sizeof *m); if (!m) vm_err(vm, "out of memory"); l->m = m; l->cap = c; }
    int i = l->n++; while (i > 0 && l->m[i-1].step > step) { l->m[i] = l->m[i-1]; i--; } l->m[i] = (Moment){ step, code };
}
static Lines *lines(Vm *vm) {
    Lines *L = vm->tl; if (L) return L; L = calloc(1, sizeof *L); if (!L) vm_err(vm, "out of memory"); vm->tl = L;
    Gm *g = vm->g; const Chunk *c = gm_chunk(g, "TMLN"); uint32_t n = c && c->len >= 4 ? gm_u32(g, c->off) : 0; if (n > (c ? c->len / 4 : 0)) n = 0;
    if (n && !(L->l = calloc(n, sizeof(Line)))) vm_err(vm, "out of memory");
    for (uint32_t i = 0; i < n; i++) {
        Line *l = &L->l[L->n++]; uint32_t p = gm_u32(g, c->off + 4 + 4*i); l->name = ""; l->used = 1; if (!p) continue;
        l->name = gm_strptr(g, gm_u32(g, p)); uint32_t m = gm_u32(g, p + 4); if (m > c->len / 8) continue;
        for (uint32_t k = 0; k < m && !g->bad; k++) {           /* step, list of actions; the code number is at 32 in an action, as in objects */
            int step = (int)gm_u32(g, p + 8 + 8*k); uint32_t q = gm_u32(g, p + 12 + 8*k), na = q ? gm_u32(g, q) : 0; if (na > 64) na = 0;
            for (uint32_t j = 0; j < na; j++) { uint32_t e = gm_u32(g, q + 4 + 4*j); int code = e ? (int)gm_u32(g, e + 32) : -1; if (code >= 0 && code < g->ncode) moment(vm, l, step, code); }
        }
    }
    return L;
}
static Line *line(Vm *vm, Val v) { Lines *L = lines(vm); int64_t i = v.t == V_UNDEF ? -1 : v_int(vm, v); return i >= 0 && i < L->n && L->l[i].used ? &L->l[i] : 0; }
static int from(Line *l, gm_real s) { int a = 0, b = l->n; while (a < b) { int m = (a + b) / 2; if (l->m[m].step < s) a = m + 1; else b = m; } return a; }     /* first moment at step s or later */
void tl_frame(Vm *vm) {                         /* a moment runs when the position reaches or passes its step */
    if (!lines(vm)->n) return;
    int n = vm->ninst; for (int i = 0; i < n; i++) {
        Obj *o = vm->inst[i]; if (o->dead || !(R(o, I_timeline_running) > (gm_real)0.5)) continue; Line *l = line(vm, o->bv[I_timeline_index]); if (!l || !l->n) continue;
        gm_real p = R(o, I_timeline_position), sp = R(o, I_timeline_speed), q = p + sp, last = l->m[l->n-1].step; if (!sp || !(q == q)) continue;
        int idx = (int)R(o, I_timeline_index), loop = R(o, I_timeline_loop) > (gm_real)0.5; SETV(timeline_position, q);
#define GO(k) { int code = l->m[k].code; vm_exec(vm, code, 0, o, o, 0, 0); l = line(vm, o->bv[I_timeline_index]); if (o->dead || !l || (int)R(o, I_timeline_index) != idx || R(o, I_timeline_position) != q) goto next; }
        if (sp > 0) { for (int k = from(l, p); k < l->n && l->m[k].step < q; k++) GO(k) if (q > last && loop) SETV(timeline_position, 0); }
        else { for (int k = from(l, p) - (from(l, p) == l->n || l->m[from(l, p)].step > p); k >= 0 && k < l->n && l->m[k].step > q; k--) GO(k) if (q < 0 && loop) SETV(timeline_position, last); }
        next:;
    }
}
FN(t_exists) { NEED(1); return v_bool(line(vm, a[0]) != 0); }
FN(t_name) { NEED(1); Line *l = line(vm, a[0]); const char *s = l ? l->name : "<undefined>"; return v_str(str_new(vm, s, strlen(s))); }
FN(t_size) { NEED(1); Line *l = line(vm, a[0]); int k = 0; for (int i = 0; l && i < l->n; i++) k += !i || l->m[i].step != l->m[i-1].step; return v_real(k); }
FN(t_max) { NEED(1); Line *l = line(vm, a[0]); return v_real(l && l->n ? l->m[l->n-1].step : 0); }
FN(t_add) { UNUSED; Lines *L = lines(vm); if (L->n >= 100000) vm_err(vm, "too many timelines"); Line *q = realloc(L->l, (L->n + 1) * sizeof(Line)); if (!q) vm_err(vm, "out of memory"); L->l = q; q[L->n] = (Line){ "timeline", 0, 0, 0, 1 }; return v_real(L->n++); }
FN(t_clear) { NEED(1); Line *l = line(vm, a[0]); if (l) l->n = 0; return V_U; }
FN(t_delete) { NEED(1); Line *l = line(vm, a[0]); if (l) { free(l->m); *l = (Line){ "", 0, 0, 0, 0 }; } return V_U; }
FN(t_mclear) { NEED(2); Line *l = line(vm, a[0]); gm_real s = v_num(vm, a[1]); int k = 0; for (int i = 0; l && i < l->n; i++) if (l->m[i].step != s) l->m[k++] = l->m[i]; if (l) l->n = k; return V_U; }
FN(t_madd) {
    NEED(3); Line *l = line(vm, a[0]); int64_t s = v_int(vm, a[1]); int code = -1; if (a[2].t == V_FUNC) code = a[2].u.f->code; else { int64_t k = v_int(vm, a[2]); if (k >= ID0) k -= ID0; if (k >= 0 && k < vm->g->nscr) code = vm->g->scr[k].code; }
    if (l && code >= 0 && s >= 0 && s < 1 << 24) moment(vm, l, (int)s, code); return V_U;
}

/* ---------- exceptions ---------- */
FN(b_throw) {
    NEED(1); Val m = a[0]; if (m.t == V_OBJ) { Val *p = map_get(&m.u.o->m, name_id(vm, "message")); if (p) m = *p; }
    const char *s = m.t == V_OBJ || m.t == V_ARR || m.t == V_FUNC ? vm_typename(m) : v_string(vm, m).u.s->s; vm->thrown = a[0]; vm->throwing = 1; vm_err(vm, "an exception was not caught: %.200s", s);
}
FN(b_handler) { NEED(1); Val old = vm->handler; vm->handler = a[0].t == V_FUNC ? a[0] : V_U; return old; }     /* called once by vm_frame before the game stops */

void rooms_mark(Vm *vm) { for (Saved *s = vm->rooms; s; s = s->next) { for (int i = 0; i < s->n; i++) { Val v = v_obj(s->inst[i]); vm_markv(&v); } if (s->gfx) { int n = *(int *)s->gfx; Val *v = (Val *)s->gfx + 1; for (int i = 0; i < n; i++) vm_markv(&v[i]); } } vm_markv(&vm->thrown); vm_markv(&vm->handler); }
const Builtin bi_rooms[] = {
    {"room_set_persistent",b_setpers},{"@@throw@@",b_throw},{"exception_unhandled_handler",b_handler},
    {"timeline_exists",t_exists},{"timeline_get_name",t_name},{"timeline_size",t_size},{"timeline_max_moment",t_max},{"timeline_add",t_add},{"timeline_clear",t_clear},{"timeline_delete",t_delete},{"timeline_moment_clear",t_mclear},{"timeline_moment_add_script",t_madd},
    {0,0}
};
