/* Motion planning grids: mp_grid_*.
 * Paths are found with A* on whole numbers: a straight step costs 5, a diagonal one 7. The cost still to come is never guessed too
 * high, and a step raises the total by at most 14, so 16 lists, one for each total, replace a sorted queue. */
#include "gfx_int.h"
#define FA(i) ((float)v_num(vm, a[i]))
#define RET(x) return v_real((gm_real)(x))
typedef struct { MpGrid **g; int n, cap; int32_t *cost, *next, *prev; uint32_t *seen, stamp; uint8_t *from; } Grids;      /* working memory for the search is shared and kept */
static Grids *GS(Vm *vm) { if (!vm->grid && !(vm->grid = calloc(1, sizeof(Grids)))) vm_err(vm, "out of memory"); return vm->grid; }
static void *mem(Vm *vm, void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) vm_err(vm, "out of memory"); return p; }
static MpGrid *grid(Vm *vm, Val v) { Grids *s = GS(vm); if (v.t == V_UNDEF) return 0; int64_t i = v_int(vm, v); return i >= 0 && i < s->n ? s->g[i] : 0; }
static int cellno(gm_real d, gm_real size) { d /= size; if (!(d >= 0)) return -1; return d < 1e8f ? (int)d : 100000000; }        /* also -1 for NaN */
#define GRID NEED(1); MpGrid *g = grid(vm, a[0]); if (!g) return V_U

FN(g_create) {
    NEED(6); Grids *s = GS(vm); int64_t w = v_int(vm, a[2]), h = v_int(vm, a[3]); gm_real l = v_num(vm, a[0]), t = v_num(vm, a[1]), cw = v_num(vm, a[4]), ch = v_num(vm, a[5]);
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    if (w > 4000000 || h > 4000000 || w * h > 4000000 || !(cw > 0) || !(ch > 0) || !(cw < 1e9f) || !(ch < 1e9f) || !(fabsf((float)l) < 1e9f) || !(fabsf((float)t) < 1e9f)) vm_err(vm, "mp_grid_create: a grid of %lld x %lld cells is not possible", (long long)w, (long long)h);
    int i = 0; while (i < s->n && s->g[i]) i++;
    if (i == s->n) { s->g = mem(vm, s->g, (i + 1) * sizeof *s->g); s->g[i] = 0; s->n++; }
    MpGrid *g = calloc(1, sizeof *g + (size_t)(w * h)); if (!g) vm_err(vm, "out of memory"); *g = (MpGrid){ l, t, cw, ch, (int)w, (int)h, (uint8_t *)(g + 1) }; s->g[i] = g; RET(i);
}
FN(g_destroy) { GRID; GS(vm)->g[v_int(vm, a[0])] = 0; free(g); return V_U; }
FN(g_clear) { GRID; memset(g->c, 0, (size_t)g->hc * g->vc); return V_U; }
static Val one(Vm *vm, int c, Val *a, int to) { NEED(3); GRID; int64_t x = v_int(vm, a[1]), y = v_int(vm, a[2]); if (x >= 0 && y >= 0 && x < g->hc && y < g->vc) g->c[x + y * g->hc] = (uint8_t)to; return V_U; }
FN(g_add) { return one(vm, c, a, 1); } FN(g_del) { return one(vm, c, a, 0); }
FN(g_get) { NEED(3); GRID; int64_t x = v_int(vm, a[1]), y = v_int(vm, a[2]); RET(x < 0 || y < 0 || x >= g->hc || y >= g->vc || g->c[x + y * g->hc] ? -1 : 0); }
static Val rect(Vm *vm, int c, Val *a, int to) {                /* every cell the rectangle touches */
    NEED(5); GRID; gm_real x0 = v_num(vm, a[1]), y0 = v_num(vm, a[2]), x1 = v_num(vm, a[3]), y1 = v_num(vm, a[4]), k; if (x0 > x1) { k = x0; x0 = x1; x1 = k; } if (y0 > y1) { k = y0; y0 = y1; y1 = k; }
    if (x0 != x0 || x1 != x1 || y0 != y0 || y1 != y1) return V_U;
    int l = cellno(x0 - g->left, g->cw), t = cellno(y0 - g->top, g->ch), r = cellno(x1 - g->left, g->cw), b = cellno(y1 - g->top, g->ch); if (l < 0) l = 0; if (t < 0) t = 0; if (r >= g->hc) r = g->hc - 1; if (b >= g->vc) b = g->vc - 1;
    if (l <= r) for (int y = t; y <= b; y++) memset(g->c + (size_t)y * g->hc + l, to, r - l + 1);
    return V_U;
}
FN(g_addr) { return rect(vm, c, a, 1); } FN(g_delr) { return rect(vm, c, a, 0); }
FN(g_inst) { NEED(3); GRID; col_cells(vm, a[1], v_true(a[2]), g); return V_U; }

static void put(Grids *s, int32_t *head, int f, int i) { f &= 15; s->prev[i] = -1; s->next[i] = head[f]; if (head[f] >= 0) s->prev[head[f]] = i; head[f] = i; }
static void take(Grids *s, int32_t *head, int f, int i) { if (s->prev[i] >= 0) s->next[s->prev[i]] = s->next[i]; else head[f & 15] = s->next[i]; if (s->next[i] >= 0) s->prev[s->next[i]] = s->prev[i]; }
static int rest(int dx, int dy, int diag) { if (dx < 0) dx = -dx; if (dy < 0) dy = -dy; return !diag ? 5 * (dx + dy) : dx > dy ? 5 * dx + 2 * dy : 5 * dy + 2 * dx; }
#define DONE 16
static int search(Vm *vm, MpGrid *g, int from, int to, int diag) {       /* 1 = found; then Grids.from holds the direction in which each cell was entered */
    static const int8_t dx[8] = { 1, 0, -1, 0, 1, -1, -1, 1 }, dy[8] = { 0, -1, 0, 1, -1, -1, 1, 1 };
    Grids *s = GS(vm); int n = g->hc * g->vc, w = g->hc, tx = to % w, ty = to / w;
    if (n > s->cap) { s->cost = mem(vm, s->cost, n * 4u); s->next = mem(vm, s->next, n * 4u); s->prev = mem(vm, s->prev, n * 4u); s->from = mem(vm, s->from, n); s->seen = mem(vm, s->seen, n * 4u); memset(s->seen, 0, n * 4u); s->cap = n; s->stamp = 0; }
    if (!++s->stamp) { memset(s->seen, 0, s->cap * 4u); s->stamp = 1; }
    int32_t head[16]; for (int i = 0; i < 16; i++) head[i] = -1;
    int f = rest(from % w - tx, from / w - ty, diag), left = 1; s->seen[from] = s->stamp; s->cost[from] = 0; s->from[from] = 8; put(s, head, f, from);
    while (left) {
        int i = head[f & 15]; if (i < 0) { f++; continue; }
        take(s, head, f, i); left--; if (i == to) return 1;
        s->from[i] |= DONE; int x = i % w, y = i / w;
        for (int d = 0; d < (diag ? 8 : 4); d++) {
            int X = x + dx[d], Y = y + dy[d], j = i + dx[d] + dy[d] * w; if (X < 0 || Y < 0 || X >= w || Y >= g->vc || g->c[j]) continue;
            if (d > 3 && (g->c[i + dx[d]] || g->c[i + dy[d] * w])) continue;      /* a diagonal step must not cut a blocked corner */
            int k = s->cost[i] + (d > 3 ? 7 : 5), h = rest(X - tx, Y - ty, diag);
            if (s->seen[j] == s->stamp) { if (s->from[j] & DONE || s->cost[j] <= k) continue; take(s, head, s->cost[j] + h, j); left--; }
            s->seen[j] = s->stamp; s->cost[j] = k; s->from[j] = (uint8_t)d; put(s, head, k + h, j); left++;
        }
    }
    return 0;
}
FN(g_path) {                                /* grid, path, xstart, ystart, xgoal, ygoal, allowdiag */
    static const int8_t dx[8] = { 1, 0, -1, 0, 1, -1, -1, 1 }, dy[8] = { 0, -1, 0, 1, -1, -1, 1, 1 };
    NEED(7); MpGrid *g = grid(vm, a[0]); if (!g) return v_bool(0);
    int x0 = cellno(v_num(vm, a[2]) - g->left, g->cw), y0 = cellno(v_num(vm, a[3]) - g->top, g->ch), x1 = cellno(v_num(vm, a[4]) - g->left, g->cw), y1 = cellno(v_num(vm, a[5]) - g->top, g->ch), w = g->hc;
    if (x0 < 0 || y0 < 0 || x1 < 0 || y1 < 0 || x0 >= w || x1 >= w || y0 >= g->vc || y1 >= g->vc) return v_bool(0);
    int from = x0 + y0 * w, to = x1 + y1 * w; if (g->c[from] || g->c[to] || !search(vm, g, from, to, v_true(a[6]))) return v_bool(0);
    Grids *s = GS(vm); int n = 2; for (int i = to; i != from; ) { int d = s->from[i] & 7; i -= dx[d] + dy[d] * w; if (i != from) n++; }
    float *p = mem(vm, 0, (size_t)n * 2 * sizeof *p); int k = n - 1; p[0] = FA(2); p[1] = FA(3); p[2*k] = FA(4); p[2*k+1] = FA(5);
    for (int i = to; i != from; ) { int d = s->from[i] & 7; i -= dx[d] + dy[d] * w; if (i != from) { k--; p[2*k] = (float)(g->left + (i % w + (gm_real)0.5) * g->cw); p[2*k+1] = (float)(g->top + (i / w + (gm_real)0.5) * g->ch); } }
    int ok = path_fill(vm, a[1], p, n); free(p); return v_bool(ok);
}
FN(g_draw) {                                /* green = free, red = blocked, with the drawing alpha */
    GRID; Gfx *G = GX; if (!G || !G->tgt) return V_U;
    vm->ndraw++; Xf *f = &G->xf; float l = -f->dx / f->sx, t = -f->dy / f->sy, r = l + G->tgt->w / f->sx, b = t + G->tgt->h / f->sy;      /* only what is in the picture */
    int x0 = cellno((gm_real)l - g->left, g->cw), x1 = cellno((gm_real)r - g->left, g->cw), y0 = cellno((gm_real)t - g->top, g->ch), y1 = cellno((gm_real)b - g->top, g->ch); if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 >= g->hc) x1 = g->hc - 1; if (y1 >= g->vc) y1 = g->vc - 1;
    for (int y = y0; y <= y1; y++) for (int x = x0, e; x <= x1; x = e) { const uint8_t *q = g->c + (size_t)y * g->hc; for (e = x + 1; e <= x1 && q[e] == q[x];) e++; gx_rect(G, (float)(g->left + x * g->cw), (float)(g->top + y * g->ch), (float)(g->left + e * g->cw), (float)(g->top + (y + 1) * g->ch), q[x] ? 0x0000FF : 0x008000, G->alpha); }
    return V_U;
}
FN(g_tods) {
    NEED(2); MpGrid *g = grid(vm, a[0]); int w, h; Val *v = data_grid(vm, a[1], &w, &h); if (!g) return v_bool(0); if (w != g->hc || h != g->vc) vm_err(vm, "mp_grid_to_ds_grid: grid sizes do not match");
    for (int i = 0; i < w * h; i++) v[i] = v_real(g->c[i] ? -1 : 0); return v_bool(1);
}
FN(g_fromds) {                              /* [function(value, x, y)]: what counts as blocked; without it every value except 0 */
    NEED(2); MpGrid *g = grid(vm, a[1]); int w, h; Val *v = data_grid(vm, a[0], &w, &h); if (!g) return v_bool(0); if (w != g->hc || h != g->vc) vm_err(vm, "ds_grid_to_mp_grid: grid sizes do not match");
    Method *m = c > 2 && a[2].t != V_UNDEF ? misc_fn(vm, a[2]) : 0;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int on; if (m) { Val p[3]; int W, H; v = data_grid(vm, a[0], &W, &H); if (W != w || H != h) return v_bool(0); p[0] = v[x + y * w]; p[1] = v_real(x); p[2] = v_real(y); on = v_true(vm_call(vm, m, vm->cur_self, vm->cur_other, 3, p)); if (grid(vm, a[1]) != g || g->hc != w || g->vc != h) return v_bool(0); }       /* the function may change either grid */
        else { Val q = v[x + y * w]; on = q.t == V_REAL ? q.u.r != 0 : v_true(q) || q.t == V_I64; }
        g->c[x + y * w] = (uint8_t)on;
    }
    return v_bool(1);
}
const Builtin bi_grid[] = {
    {"mp_grid_create",g_create},{"mp_grid_destroy",g_destroy},{"mp_grid_clear_all",g_clear},{"mp_grid_clear_cell",g_del},{"mp_grid_clear_rectangle",g_delr},{"mp_grid_add_cell",g_add},{"mp_grid_add_rectangle",g_addr},{"mp_grid_add_instances",g_inst},{"mp_grid_get_cell",g_get},{"mp_grid_path",g_path},{"mp_grid_draw",g_draw},{"mp_grid_to_ds_grid",g_tods},{"ds_grid_to_mp_grid",g_fromds},
    {0,0}
};
