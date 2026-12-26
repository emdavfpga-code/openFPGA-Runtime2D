/* Paths (PATH chunk): name, smooth, closed, precision, then points of three floats: x, y, speed %.
 * c = the points as given, p = the line that is followed, made when it is first needed after a change. */
#include "gfx_int.h"
typedef struct { float x, y, sp, at; } Pt;
typedef struct { const char *name; Pt *c, *p; int nc, cap, n, smooth, closed, prec, fresh, dead; float len; } Path;        /* fresh: p belongs to c */
typedef struct { Path *p; int n, file; } Paths;                 /* the first "file" paths come from the game file */
static void *mem(Vm *vm, void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) vm_err(vm, "out of memory"); return p; }
static void points(Vm *vm, Path *q, int n) { if (n > 1000000) vm_err(vm, "a path has too many points"); if (n > q->cap) { int k = q->cap ? q->cap * 2 : 8; while (k < n) k *= 2; q->c = mem(vm, q->c, k * sizeof(Pt)); q->cap = k; } q->fresh = 0; }
static void put(Vm *vm, Path *q, int i, Pt p) { if (i < 0) i = 0; if (i > q->nc) i = q->nc; points(vm, q, q->nc + 1); memmove(q->c + i + 1, q->c + i, (q->nc - i) * sizeof(Pt)); q->c[i] = p; q->nc++; }
static Paths *paths(Vm *vm) {
    Paths *P = vm->path; if (P) return P; P = calloc(1, sizeof *P); vm->path = P; if (!P) vm_err(vm, "out of memory"); Gm *g = vm->g; const Chunk *c = gm_chunk(g, "PATH"); if (!c || c->len < 4) return P; uint32_t n = gm_u32(g, c->off); if (n > c->len / 4) return P; P->p = calloc(n + 1, sizeof(Path)); if (!P->p) vm_err(vm, "out of memory"); P->n = P->file = (int)n;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e = gm_u32(g, c->off + 4 + 4*i); Path *q = &P->p[i]; q->name = ""; q->prec = 4; if (!e) continue; q->name = gm_strptr(g, gm_u32(g, e)); q->smooth = gm_u32(g, e+4) != 0; q->closed = gm_u32(g, e+8) != 0; q->prec = (int)gm_u32(g, e+12); uint32_t m = gm_u32(g, e+16); if (m > c->len / 12) continue;
        points(vm, q, (int)m); for (uint32_t k = 0; k < m; k++) q->c[k] = (Pt){ rdf(g, e + 20 + 12*k), rdf(g, e + 24 + 12*k), rdf(g, e + 28 + 12*k), 0 }; q->nc = (int)m;
    }
    return P;
}
static void flatten(Vm *vm, Path *q) {
    int m = q->nc, steps = q->smooth && m > 2 ? 16 : 1; q->p = mem(vm, q->p, ((size_t)(m + 2) * steps + 2) * sizeof(Pt)); q->n = 0; q->len = 0;
    if (steps == 1) { for (int k = 0; k < m; k++) q->p[q->n++] = q->c[k]; if (q->closed && m) q->p[q->n++] = q->c[0]; }
    else for (int k = q->closed ? 0 : 1; k < (q->closed ? m : m - 1); k++) {      /* curve through the middles of the lines, with each point as control */
        Pt a = q->c[(k + m - 1) % m], b = q->c[k], d = q->c[(k + 1) % m], s = a, t = d; if (q->closed || k > 1) s = (Pt){ (a.x+b.x)/2, (a.y+b.y)/2, (a.sp+b.sp)/2, 0 }; if (q->closed || k < m - 2) t = (Pt){ (b.x+d.x)/2, (b.y+d.y)/2, (b.sp+d.sp)/2, 0 };
        for (int j = q->n ? 1 : 0; j <= steps; j++) { float u = j / 16.0f, v = 1 - u; q->p[q->n++] = (Pt){ v*v*s.x + 2*u*v*b.x + u*u*t.x, v*v*s.y + 2*u*v*b.y + u*u*t.y, v*v*s.sp + 2*u*v*b.sp + u*u*t.sp, 0 }; }
    }
    if (q->n) q->p[0].at = 0;
    for (int k = 1; k < q->n; k++) { q->len += hypotf(q->p[k].x - q->p[k-1].x, q->p[k].y - q->p[k-1].y); q->p[k].at = q->len; }
    q->fresh = 1;
}
static Path *any(Vm *vm, int64_t i) { Paths *P = paths(vm); return i >= 0 && i < P->n && !P->p[i].dead ? &P->p[i] : 0; }
static Path *get(Vm *vm, int i) { Path *q = any(vm, i); if (!q || !q->nc) return 0; if (!q->fresh) flatten(vm, q); return q; }
int path_fill(Vm *vm, Val v, const float *xy, int n) {
    Path *q = v.t == V_UNDEF ? 0 : any(vm, v_int(vm, v)); if (!q) return 0;
    q->nc = 0; points(vm, q, n); for (int i = 0; i < n; i++) q->c[i] = (Pt){ xy[2*i], xy[2*i+1], 100, 0 }; q->nc = n; q->smooth = q->closed = 0; return 1;
}
static Pt at(Path *p, float t) { float d = fmaxf(0, fminf(1, t)) * p->len; int k = 1; while (k < p->n - 1 && p->p[k].at < d) k++; if (p->n < 2) return p->p[0]; Pt a = p->p[k-1], b = p->p[k]; float u = b.at > a.at ? (d - a.at) / (b.at - a.at) : 0; return (Pt){ a.x + (b.x-a.x)*u, a.y + (b.y-a.y)*u, a.sp + (b.sp-a.sp)*u, 0 }; }
static void place(Obj *o, Path *p, float t, float *x, float *y) { Pt a = at(p, t); float s = (float)R(o, I_path_scale), r = (float)(R(o, I_path_orientation) * (gm_real)DEG), dx = (a.x - p->p[0].x) * s, dy = (a.y - p->p[0].y) * s, cs = cosf(r), sn = sinf(r); *x = cs * dx + sn * dy; *y = -sn * dx + cs * dy; }
void path_step(Vm *vm, Obj *o) {
    Path *p = get(vm, (int)R(o, I_path_index)); if (!p || !(p->len > 0)) return; float t0 = (float)R(o, I_path_position), sp = (float)R(o, I_path_speed), sc = (float)R(o, I_path_scale), t = t0 + sp * at(p, t0).sp / 100 / (p->len * (sc ? sc : 1)), x0, y0, x, y; int act = (int)R(o, I_path_endaction), end = t >= 1 || (t < 0 && sp < 0) || (t <= 0 && sp < 0);
    float ex = 0, ey = 0; place(o, p, t0, &x0, &y0);
    if (end) { if (act == 0) t = sp < 0 ? 0 : 1; else if (act == 3) { t = sp < 0 ? -t : 2 - t; SETV(path_speed, -sp); } else { float a, b, c, d; place(o, p, 1, &a, &b); place(o, p, 0, &c, &d); if (act == 2) { ex = sp < 0 ? c - a : a - c; ey = sp < 0 ? d - b : b - d; } t -= floorf(t); } t = fmaxf(0, fminf(1, t)); }
    place(o, p, t, &x, &y); float dx = x - x0 + ex, dy = y - y0 + ey; SETV(path_positionprevious, t0); SETV(path_position, t); SETV(x, R(o, I_x) + dx); SETV(y, R(o, I_y) + dy); if (dx || dy) { float d = atan2f(-dy, dx) / (float)DEG; SETV(direction, d < 0 ? d + 360 : d); }
    if (end) { if (act == 0) SETV(path_index, -1); vm_event(vm, o, o, 7, 8, o->obj); }
}
#define FA(i) ((float)v_num(vm, a[i]))
#define IA(i) ((int)v_int(vm, a[i]))
#define NUM(x) return v_real((gm_real)(x))
FN(p_start) { NEED(4); Obj *o = vm->cur_self; Path *p = get(vm, IA(0)); if (!o || !o->is_inst || !p) return V_U; float sp = FA(1); SETV(path_index, IA(0)); SETV(path_speed, sp); SETV(path_endaction, IA(2)); SETV(path_position, sp < 0 ? 1 : 0); SETV(path_scale, 1); SETV(path_orientation, 0); if (v_true(a[3])) { Pt q = at(p, sp < 0 ? 1 : 0); SETV(x, q.x); SETV(y, q.y); } return V_U; }
FN(p_end) { UNUSED; Obj *o = vm->cur_self; if (o && o->is_inst) SETV(path_index, -1); return V_U; }
FN(p_x) { NEED(2); Path *p = get(vm, IA(0)); NUM(p ? at(p, FA(1)).x : 0); } FN(p_y) { NEED(2); Path *p = get(vm, IA(0)); NUM(p ? at(p, FA(1)).y : 0); } FN(p_sp) { NEED(2); Path *p = get(vm, IA(0)); NUM(p ? at(p, FA(1)).sp : 0); }
FN(p_len) { NEED(1); Path *p = get(vm, IA(0)); NUM(p ? p->len : 0); }
#define ANY NEED(1); Path *p = any(vm, v_int(vm, a[0]))
FN(p_exists) { NEED(1); return v_bool(a[0].t != V_UNDEF && any(vm, v_int(vm, a[0])) != 0); }
FN(p_name) { ANY; const char *s = p ? p->name : "<undefined>"; return v_str(str_new(vm, s, strlen(s))); }
FN(p_num) { ANY; NUM(p ? p->nc : 0); } FN(p_getclosed) { ANY; return v_bool(p && p->closed); } FN(p_getkind) { ANY; NUM(p ? p->smooth : 0); } FN(p_getprec) { ANY; NUM(p ? p->prec : 0); }
FN(p_closed) { NEED(2); ANY; if (p) { p->closed = v_true(a[1]); p->fresh = 0; } return V_U; } FN(p_kind) { NEED(2); ANY; if (p) { p->smooth = v_true(a[1]); p->fresh = 0; } return V_U; } FN(p_prec) { NEED(2); ANY; if (p) p->prec = IA(1); return V_U; }     /* curves are always drawn in 16 steps */
static Pt *pt(Vm *vm, Val *a) { Path *p = any(vm, v_int(vm, a[0])); int64_t i = v_int(vm, a[1]); return p && i >= 0 && i < p->nc ? &p->c[i] : 0; }
FN(p_ptx) { NEED(2); Pt *q = pt(vm, a); NUM(q ? q->x : 0); } FN(p_pty) { NEED(2); Pt *q = pt(vm, a); NUM(q ? q->y : 0); } FN(p_ptsp) { NEED(2); Pt *q = pt(vm, a); NUM(q ? q->sp : 0); }
static int fresh(Vm *vm) {                  /* a new, empty path; deleted ones are used again */
    Paths *P = paths(vm); int i = P->file; while (i < P->n && !P->p[i].dead) i++;
    if (i == P->n) { P->p = mem(vm, P->p, (P->n + 1) * sizeof(Path)); P->n++; }
    P->p[i] = (Path){ .name = "path", .prec = 4 }; return i;
}
FN(p_add) { UNUSED; NUM(fresh(vm)); }
FN(p_delete) { ANY; if (p) { free(p->c); free(p->p); *p = (Path){ .name = "", .dead = 1 }; } return V_U; }
FN(p_addpt) { NEED(4); ANY; if (p) put(vm, p, p->nc, (Pt){ FA(1), FA(2), FA(3), 0 }); return V_U; }
FN(p_insert) { NEED(5); ANY; if (p) put(vm, p, IA(1), (Pt){ FA(2), FA(3), FA(4), 0 }); return V_U; }
FN(p_change) { NEED(5); ANY; Pt *q = pt(vm, a); if (q) { *q = (Pt){ FA(2), FA(3), FA(4), 0 }; p->fresh = 0; } return V_U; }
FN(p_delpt) { NEED(2); ANY; Pt *q = pt(vm, a); if (q) { memmove(q, q + 1, (p->c + p->nc - (q + 1)) * sizeof(Pt)); p->nc--; p->fresh = 0; } return V_U; }
FN(p_clear) { ANY; if (p) { p->nc = 0; p->fresh = 0; } return V_U; }
static void assign(Vm *vm, Path *d, Path *s) { if (d == s) return; d->nc = 0; points(vm, d, s->nc); if (s->nc) memcpy(d->c, s->c, s->nc * sizeof(Pt)); d->nc = s->nc; d->smooth = s->smooth; d->closed = s->closed; d->prec = s->prec; }
FN(p_assign) { NEED(2); ANY; Path *s = any(vm, v_int(vm, a[1])); if (p && s) assign(vm, p, s); return V_U; }
FN(p_dup) { NEED(1); if (!any(vm, v_int(vm, a[0]))) NUM(-1); int i = fresh(vm); assign(vm, any(vm, i), any(vm, v_int(vm, a[0]))); NUM(i); }
FN(p_append) { NEED(2); ANY; Path *s = any(vm, v_int(vm, a[1])); if (p && s) { int n = s->nc; points(vm, p, p->nc + n); if (n) memmove(p->c + p->nc, s->c, n * sizeof(Pt)); p->nc += n; } return V_U; }
FN(p_reverse) { ANY; if (p) { for (int i = 0, j = p->nc - 1; i < j; i++, j--) { Pt t = p->c[i]; p->c[i] = p->c[j]; p->c[j] = t; } p->fresh = 0; } return V_U; }
static void turn(Path *p, float a, float b, float c, float d) { /* x' = a x + b y, y' = c x + d y, about the middle of the path */
    if (!p || !p->nc) return; float l = p->c[0].x, r = l, t = p->c[0].y, u = t; for (int i = 1; i < p->nc; i++) { l = fminf(l, p->c[i].x); r = fmaxf(r, p->c[i].x); t = fminf(t, p->c[i].y); u = fmaxf(u, p->c[i].y); }
    float cx = (l + r) / 2, cy = (t + u) / 2; for (int i = 0; i < p->nc; i++) { float x = p->c[i].x - cx, y = p->c[i].y - cy; p->c[i].x = cx + a * x + b * y; p->c[i].y = cy + c * x + d * y; } p->fresh = 0;
}
FN(p_mirror) { ANY; turn(p, -1, 0, 0, 1); return V_U; } FN(p_flip) { ANY; turn(p, 1, 0, 0, -1); return V_U; } FN(p_rescale) { NEED(3); ANY; turn(p, FA(1), 0, 0, FA(2)); return V_U; }
FN(p_rotate) { NEED(2); ANY; gm_real d = v_num(vm, a[1]); float k = (float)vm_cosd(d), s = (float)vm_sind(d); turn(p, k, s, -s, k); return V_U; }
FN(p_shift) { NEED(3); ANY; if (p) { float x = FA(1), y = FA(2); for (int i = 0; i < p->nc; i++) { p->c[i].x += x; p->c[i].y += y; } p->fresh = 0; } return V_U; }
FN(p_draw) {                                /* path, x, y, absolute: where it lies in the room, or starting at x, y */
    NEED(4); Gfx *G = GX; Path *p = get(vm, IA(0)); if (!G || !G->tgt || !p) return V_U; vm->ndraw++; float x = 0, y = 0; if (!v_true(a[3])) { x = FA(1) - p->p[0].x; y = FA(2) - p->p[0].y; }
    for (int i = 1; i < p->n; i++) gx_line(G, x + p->p[i-1].x, y + p->p[i-1].y, x + p->p[i].x, y + p->p[i].y, 1, G->col, G->alpha); return V_U;
}
const Builtin bi_path[] = {
    {"path_start",p_start},{"path_end",p_end},{"path_get_x",p_x},{"path_get_y",p_y},{"path_get_speed",p_sp},{"path_get_length",p_len},{"path_exists",p_exists},{"path_get_name",p_name},{"path_add",p_add},{"path_delete",p_delete},{"path_duplicate",p_dup},{"path_assign",p_assign},{"path_append",p_append},
    {"path_add_point",p_addpt},{"path_insert_point",p_insert},{"path_change_point",p_change},{"path_delete_point",p_delpt},{"path_clear_points",p_clear},{"path_get_number",p_num},{"path_get_point_x",p_ptx},{"path_get_point_y",p_pty},{"path_get_point_speed",p_ptsp},
    {"path_set_closed",p_closed},{"path_get_closed",p_getclosed},{"path_set_kind",p_kind},{"path_get_kind",p_getkind},{"path_set_precision",p_prec},{"path_get_precision",p_getprec},
    {"path_reverse",p_reverse},{"path_mirror",p_mirror},{"path_flip",p_flip},{"path_rotate",p_rotate},{"path_rescale",p_rescale},{"path_shift",p_shift},{"draw_path",p_draw},
    {0,0}
};
