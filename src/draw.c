/* Drawing functions scripts can call. */
#include "gfx_int.h"
#define FA(i) ((float)v_num(vm, a[i]))
#define IA(i) ((int)v_int(vm, a[i]))
#define CA(i) ((uint32_t)v_int(vm, a[i]))
#define NUM(x) return v_real((gm_real)(x))
#define G_ Gfx *G = GX; if (!G || !G->tgt) return V_U; vm->ndraw++
void draw_self(Gfx *, Obj *);
static float fr(Vm *vm, Val v) { float f = (float)v_num(vm, v); return f < 0 && vm->cur_self && vm->cur_self->is_inst ? (float)R(vm->cur_self, I_image_index) : f; }
static Sprite *spr(Vm *vm, int i) { return i >= 0 && i < vm->g->nspr && !vm->g->spr[i].gone ? &vm->g->spr[i] : 0; }
FN(d_self) { UNUSED; G_; if (vm->cur_self && vm->cur_self->is_inst) draw_self(G, vm->cur_self); return V_U; }
FN(d_spr) { NEED(4); G_; gx_sprite(G, IA(0), fr(vm, a[1]), FA(2), FA(3), 1, 1, 0, 0xFFFFFF, G->alpha); return V_U; }
/* draw_sprite_ext with plain numbers, as nearly always. The picture may not be shown at all, and most calls are for places off the screen */
static inline float nf(const Val *v) { return __builtin_expect(v->t == V_REAL, 1) ? (float)v->u.r : (float)v->u.i; }
static int quick(Vm *vm, Gfx *G, const Val *a) {
#define T1(i) 1u << a[i].t
    uint32_t m = T1(0) | T1(1) | T1(2) | T1(3) | T1(4) | T1(5) | T1(6) | T1(7) | T1(8); if (m & ~(1u << V_REAL | 1u << V_I32 | 1u << V_BOOL)) return 0; if (gx_skipped(G)) return 1;
    int i = a[0].t == V_REAL ? (int)v_int(vm, a[0]) : a[0].u.i; return gx_outside(G, i, nf(a + 2), nf(a + 3), nf(a + 4), nf(a + 5), nf(a + 6));
}
FN(d_sprext);
void draw_actor(Vm *vm, Obj *o, const Val *index) {     /* draw_sprite_ext(sprite_index, index, x, y, image_xscale, image_yscale, image_angle, image_blend, image_alpha) */
    static const int16_t IV[9] = { I_sprite_index, 0, I_x, I_y, I_image_xscale, I_image_yscale, I_image_angle, I_image_blend, I_image_alpha };
    Gfx *G = GX; const Val *b = o->bv; if (G && G->tgt && !((1u << b[I_sprite_index].t | 1u << index->t | 1u << b[I_x].t | 1u << b[I_y].t | 1u << b[I_image_xscale].t | 1u << b[I_image_yscale].t | 1u << b[I_image_angle].t | 1u << b[I_image_blend].t | 1u << b[I_image_alpha].t) & ~(1u << V_REAL | 1u << V_I32 | 1u << V_BOOL))) {       /* plain numbers: the same without copies */
        vm->ndraw++; if (gx_skipped(G)) return; int i = b[I_sprite_index].t == V_REAL ? (int)v_int(vm, b[I_sprite_index]) : b[I_sprite_index].u.i; float x = nf(b + I_x), y = nf(b + I_y), xs = nf(b + I_image_xscale), ys = nf(b + I_image_yscale), rot = nf(b + I_image_angle);
        if (index->t == V_REAL && index->u.r >= 0 && b[I_image_blend].t == V_REAL && b[I_image_blend].u.r == 16777215 && gx_stamp(G, i, (float)index->u.r, x, y, xs, ys, rot, 0xFFFFFF, nf(b + I_image_alpha))) return;
        if (gx_outside(G, i, x, y, xs, ys, rot)) return;
        Obj *s = vm->cur_self; vm->cur_self = o; gx_sprite_in(G, i, fr(vm, *index), x, y, xs, ys, rot, (uint32_t)v_int(vm, b[I_image_blend]), nf(b + I_image_alpha)); vm->cur_self = s; return;
    }
    Val a[9]; for (int k = 0; k < 9; k++) a[k] = k == 1 ? *index : o->bv[IV[k]]; Obj *s = vm->cur_self; vm->cur_self = o; d_sprext(vm, 9, a); vm->cur_self = s;
}
FN(d_sprext) { NEED(9); G_; if (quick(vm, G, a) || gx_skipped(G)) return V_U; gx_sprite_in(G, IA(0), fr(vm, a[1]), FA(2), FA(3), FA(4), FA(5), FA(6), CA(7), FA(8)); return V_U; }
FN(d_part) { NEED(8); G_; float r[4] = { FA(2), FA(3), FA(4), FA(5) }; gx_tp(G, gx_frame(G, IA(0), fr(vm, a[1])), 0, 0, FA(6), FA(7), 1, 1, 0, 0xFFFFFF, G->alpha, r); return V_U; }
FN(d_partext) { NEED(12); G_; float r[4] = { FA(2), FA(3), FA(4), FA(5) }; gx_tp(G, gx_frame(G, IA(0), fr(vm, a[1])), 0, 0, FA(6), FA(7), FA(8), FA(9), 0, CA(10), FA(11), r); return V_U; }
FN(d_general) { NEED(16); G_; float r[4] = { FA(2), FA(3), FA(4), FA(5) }; gx_tp(G, gx_frame(G, IA(0), fr(vm, a[1])), 0, 0, FA(6), FA(7), FA(8), FA(9), FA(10), CA(11), FA(15), r); return V_U; }        /* the four corner colours become the first one */
FN(d_stretch) { NEED(6); G_; Sprite *s = spr(vm, IA(0)); if (s && s->w && s->h) gx_tp(G, gx_frame(G, IA(0), fr(vm, a[1])), 0, 0, FA(2), FA(3), FA(4) / s->w, FA(5) / s->h, 0, c > 6 ? CA(6) : 0xFFFFFF, c > 7 ? FA(7) : G->alpha, 0); return V_U; }
static void tile(Gfx *G, uint32_t tp, float ox, float oy, float w, float h, float x, float y, float xs, float ys, uint32_t col, float al) {
    w = fabsf(w * xs); h = fabsf(h * ys); if (!(w >= 1) || !(h >= 1)) return; Xf *f = &G->xf; float l = -f->dx / f->sx, t = -f->dy / f->sy, r = l + G->tgt->w / f->sx + ox * fabsf(xs), b = t + G->tgt->h / f->sy + oy * fabsf(ys);
    float x0 = x + floorf((l - x) / w) * w, y0 = y + floorf((t - y) / h) * h; int nx = (int)fminf((r - x0) / w, 5000), ny = (int)fminf((b - y0) / h, 5000);
    for (int j = 0; j <= ny; j++) for (int i = 0; i <= nx; i++) gx_tp(G, tp, ox, oy, x0 + i * w, y0 + j * h, xs, ys, 0, col, al, 0);
}
FN(d_tiled) { NEED(4); G_; Sprite *s = spr(vm, IA(0)); if (s) tile(G, gx_frame(G, IA(0), fr(vm, a[1])), (float)s->ox, (float)s->oy, (float)s->w, (float)s->h, FA(2), FA(3), c > 5 ? FA(4) : 1, c > 5 ? FA(5) : 1, c > 6 ? CA(6) : 0xFFFFFF, c > 7 ? FA(7) : G->alpha); return V_U; }
#define BW(t) (float)rd16(vm->g, (t) + 16)
#define BH(t) (float)rd16(vm->g, (t) + 18)
FN(d_bg) { NEED(3); G_; gx_tp(G, gx_back(G, IA(0)), 0, 0, FA(1), FA(2), 1, 1, 0, 0xFFFFFF, G->alpha, 0); return V_U; }
FN(d_bgext) { NEED(8); G_; gx_tp(G, gx_back(G, IA(0)), 0, 0, FA(1), FA(2), FA(3), FA(4), FA(5), CA(6), FA(7), 0); return V_U; }
FN(d_bgstretch) { NEED(5); G_; uint32_t t = gx_back(G, IA(0)); if (t && BW(t) > 0 && BH(t) > 0) gx_tp(G, t, 0, 0, FA(1), FA(2), FA(3) / BW(t), FA(4) / BH(t), 0, c > 5 ? CA(5) : 0xFFFFFF, c > 6 ? FA(6) : G->alpha, 0); return V_U; }
FN(d_bgpart) { NEED(7); G_; float r[4] = { FA(1), FA(2), FA(3), FA(4) }; gx_tp(G, gx_back(G, IA(0)), 0, 0, FA(5), FA(6), c > 8 ? FA(7) : 1, c > 8 ? FA(8) : 1, 0, c > 9 ? CA(9) : 0xFFFFFF, c > 10 ? FA(10) : G->alpha, r); return V_U; }
FN(d_bgtiled) { NEED(3); G_; uint32_t t = gx_back(G, IA(0)); if (t) tile(G, t, 0, 0, BW(t), BH(t), FA(1), FA(2), c > 4 ? FA(3) : 1, c > 4 ? FA(4) : 1, c > 5 ? CA(5) : 0xFFFFFF, c > 6 ? FA(6) : G->alpha); return V_U; }
FN(bg_w) { NEED(1); uint32_t t = gx_back(GX, IA(0)); NUM(t ? BW(t) : 0); } FN(bg_h) { NEED(1); uint32_t t = gx_back(GX, IA(0)); NUM(t ? BH(t) : 0); }

/* text */
#define ST(i) v_string(vm, a[i]).u.s->s
FN(d_text) { NEED(3); G_; gx_text(G, FA(0), FA(1), ST(2), -1, -1, 1, 1, 0, G->col, G->alpha); return V_U; }
FN(d_textcol) { NEED(8); G_; gx_text(G, FA(0), FA(1), ST(2), -1, -1, 1, 1, 0, CA(3), FA(7)); return V_U; }
FN(d_textext) { NEED(5); G_; gx_text(G, FA(0), FA(1), ST(2), FA(3), FA(4), 1, 1, 0, c > 5 ? CA(5) : G->col, c > 9 ? FA(9) : G->alpha); return V_U; }
FN(d_texttr) { NEED(6); G_; gx_text(G, FA(0), FA(1), ST(2), -1, -1, FA(3), FA(4), FA(5), c > 6 ? CA(6) : G->col, c > 10 ? FA(10) : G->alpha); return V_U; }
FN(d_textexttr) { NEED(8); G_; gx_text(G, FA(0), FA(1), ST(2), FA(3), FA(4), FA(5), FA(6), FA(7), c > 8 ? CA(8) : G->col, c > 12 ? FA(12) : G->alpha); return V_U; }
FN(s_w) { NEED(1); float w, h; gx_textsize(GX, ST(0), -1, -1, &w, &h); NUM(w); } FN(s_h) { NEED(1); float w, h; gx_textsize(GX, ST(0), -1, -1, &w, &h); NUM(h); }
FN(s_wext) { NEED(3); float w, h; gx_textsize(GX, ST(0), FA(1), FA(2), &w, &h); NUM(w); } FN(s_hext) { NEED(3); float w, h; gx_textsize(GX, ST(0), FA(1), FA(2), &w, &h); NUM(h); }
static Val sprfont(Vm *vm, int sp, uint32_t first, const char *map, int prop, int sep) {
    Gfx *G = GX; Sprite *s = spr(vm, sp); if (!s) vm_err(vm, "sprite %d does not exist", sp); G->font = realloc(G->font, (G->nfont + 1) * sizeof(Font)); Font *f = &G->font[G->nfont]; memset(f, 0, sizeof *f); f->sprite = sp; f->height = s->h; f->name = "sprite font"; f->g = calloc(s->nframes + 2, sizeof(Glyph)); const unsigned char *p = (const unsigned char *)map;
    for (int i = 0; i < s->nframes; i++) {
        uint32_t ch = first + i; if (map) { if (!*p) break; ch = *p++; int n = ch >= 0xF0 ? 3 : ch >= 0xE0 ? 2 : ch >= 0xC0 ? 1 : 0; if (n) ch &= 0x3F >> n; while (n-- && *p) ch = ch << 6 | (*p++ & 0x3F); }
        uint32_t t = gx_frame(G, sp, (float)i); int l = t ? rd16(vm->g, t + 8) : 0, w = t ? rd16(vm->g, t + 12) : 0; Glyph g = { ch, 0, 0, 0, (int16_t)s->w, (int16_t)s->h, (int16_t)((prop && w ? w : s->w) + sep), (int16_t)(prop ? -l : 0), i }; if (prop && ch == ' ' && w <= 1) g.shift = (int16_t)(s->w + sep);
        int k = f->n++; while (k > 0 && f->g[k-1].ch > ch) { f->g[k] = f->g[k-1]; k--; } f->g[k] = g;
    }
    return v_real(G->nfont++);
}
FN(f_addspr) { NEED(4); return sprfont(vm, IA(0), CA(1), 0, v_true(a[2]), IA(3)); } FN(f_addsprext) { NEED(4); return sprfont(vm, IA(0), 0, ST(1), v_true(a[2]), IA(3)); }
FN(f_exists) { NEED(1); return v_bool(IA(0) >= 0 && IA(0) < GX->nfont); } FN(f_name) { NEED(1); int i = IA(0); const char *s = i >= 0 && i < GX->nfont ? GX->font[i].name : ""; return v_str(str_new(vm, s, strlen(s))); }

/* shapes. GameMaker includes the right and bottom edge. */
static void box(Gfx *G, float x0, float y0, float x1, float y1, int out, uint32_t k, float al) {
    float t; if (x0 > x1) { t = x0; x0 = x1; x1 = t; } if (y0 > y1) { t = y0; y0 = y1; y1 = t; } if (!out) { gx_rect(G, x0, y0, x1 + 1, y1 + 1, k, al); return; }
    gx_rect(G, x0, y0, x1 + 1, y0 + 1, k, al); if (y1 >= y0 + 1) gx_rect(G, x0, y1, x1 + 1, y1 + 1, k, al); gx_rect(G, x0, y0 + 1, x0 + 1, y1, k, al); if (x1 >= x0 + 1) gx_rect(G, x1, y0 + 1, x1 + 1, y1, k, al);
}
static uint32_t avg(uint32_t a, uint32_t b) { return ((a ^ b) & 0xFEFEFE) / 2 + (a & b & 0xFFFFFF); }
static uint32_t lerpc(uint32_t a, uint32_t b, float t) { uint32_t r = 0; for (int k = 0; k < 24; k += 8) { float x = (float)(a >> k & 255), y = (float)(b >> k & 255); r |= (uint32_t)(x + (y - x) * t + 0.5f) << k; } return r; }
FN(d_rect) { NEED(5); G_; box(G, FA(0), FA(1), FA(2), FA(3), v_true(a[4]), G->col, G->alpha); return V_U; }
FN(d_rectcol) {                     /* gradients in one direction are done in steps; other colour sets use the average */
    NEED(9); G_; float x0 = FA(0), y0 = FA(1), x1 = FA(2), y1 = FA(3); uint32_t p = CA(4), q = CA(5), r = CA(6), s = CA(7); int out = v_true(a[8]); if (out || (p == q && q == r && r == s)) { box(G, x0, y0, x1, y1, out, p, G->alpha); return V_U; }
    int vert = p == q && r == s; if (!vert && !(p == s && q == r)) { box(G, x0, y0, x1, y1, 0, avg(avg(p, q), avg(r, s)), G->alpha); return V_U; }
    float a0 = vert ? y0 : x0, a1 = (vert ? y1 : x1) + 1, st = 1 / (vert ? G->xf.sy : G->xf.sx); uint32_t e = vert ? s : q; if (!(st > 0) || !(fabsf(a0) < 1e6f) || !(a1 > a0) || (a1 - a0) / st > 5000) return V_U;
    for (float t = a0; t < a1; t += st) { uint32_t k = lerpc(p, e, (t - a0) / (a1 - a0)); float n = fminf(t + st, a1); if (vert) gx_rect(G, x0, t, x1 + 1, n, k, G->alpha); else gx_rect(G, t, y0, n, y1 + 1, k, G->alpha); }
    return V_U;
}
FN(d_line) { NEED(4); G_; gx_line(G, FA(0), FA(1), FA(2), FA(3), 1, c > 4 ? CA(4) : G->col, G->alpha); return V_U; }
FN(d_linew) { NEED(5); G_; gx_line(G, FA(0), FA(1), FA(2), FA(3), FA(4), c > 5 ? CA(5) : G->col, G->alpha); return V_U; }
FN(d_point) { NEED(2); G_; float x = floorf(FA(0)), y = floorf(FA(1)); gx_rect(G, x, y, x + 1, y + 1, c > 2 ? CA(2) : G->col, G->alpha); return V_U; }
static void oval(Gfx *G, float x, float y, float rx, float ry, int out, uint32_t k, float al) {
    if (!(rx > 0) || !(ry > 0) || rx > 20000 || ry > 20000 || !(fabsf(y) < 1e6f)) return; float st = 1 / G->xf.sy; if (!(st > 0) || ry / st > 20000) return;
    if (out) { int n = (int)fminf(64, 12 + (rx + ry) / 4); float px = x + rx, py = y; for (int i = 1; i <= n; i++) { float t = i * 6.2831853f / n, qx = x + rx * cosf(t), qy = y + ry * sinf(t); gx_line(G, px, py, qx, qy, 1, k, al); px = qx; py = qy; } return; }
    float y0 = (floorf((y - ry) * G->xf.sy + G->xf.dy) - G->xf.dy) / G->xf.sy; for (float Y = y0; Y < y + ry; Y += st) { float d = (Y + st / 2 - y) / ry; if (d <= -1 || d >= 1) continue; float w = rx * sqrtf(1 - d * d); gx_rect(G, x - w, Y, x + w, Y + st, k, al); }
}
FN(d_circle) { NEED(4); G_; int col = c >= 6; oval(G, FA(0), FA(1), FA(2), FA(2), v_true(a[col ? 5 : 3]), col ? CA(3) : G->col, G->alpha); return V_U; }
FN(d_ellipse) { NEED(5); G_; int col = c >= 7; float x0 = FA(0), y0 = FA(1), x1 = FA(2), y1 = FA(3); oval(G, (x0 + x1) / 2, (y0 + y1) / 2, fabsf(x1 - x0) / 2, fabsf(y1 - y0) / 2, v_true(a[col ? 6 : 4]), col ? CA(4) : G->col, G->alpha); return V_U; }
FN(d_tri) { NEED(7); G_; int col = c >= 10; float p[3][2] = {{FA(0),FA(1)},{FA(2),FA(3)},{FA(4),FA(5)}}; uint32_t k = col ? CA(6) : G->col; if (v_true(a[col ? 9 : 6])) for (int i = 0; i < 3; i++) gx_line(G, p[i][0], p[i][1], p[(i+1)%3][0], p[(i+1)%3][1], 1, k, G->alpha); else gx_tri(G, p, k, G->alpha); return V_U; }
FN(d_rrect) { NEED(5); G_; int ext = c >= 7; box(G, FA(0), FA(1), FA(2), FA(3), v_true(a[ext ? 6 : 4]), G->col, G->alpha); return V_U; }        /* corners are square */
FN(d_health) { NEED(11); G_; float x0 = FA(0), y0 = FA(1), x1 = FA(2), y1 = FA(3), h = fmaxf(0, fminf(100, FA(4))) / 100; if (v_true(a[9])) box(G, x0, y0, x1, y1, 0, CA(5), G->alpha); uint32_t k = lerpc(CA(6), CA(7), h); int d = IA(8); float w = (x1 - x0) * h, v = (y1 - y0) * h; if (h > 0) box(G, d == 1 ? x1 - w : x0, d == 3 ? y1 - v : y0, d == 0 ? x0 + w : x1, d == 2 ? y0 + v : y1, 0, k, G->alpha); if (v_true(a[10])) box(G, x0, y0, x1, y1, 1, 0, G->alpha); return V_U; }
FN(d_clear) { NEED(1); G_; gx_clear(G, CA(0), c > 1 ? (int)(fmaxf(0, fminf(1, FA(1))) * 255) : 255); return V_U; }
FN(p_begin) { NEED(1); Gfx *G = GX; G->pk = IA(0); G->pn = 0; return V_U; }              /* 1 points, 2 lines, 3 line strip, 4 triangles, 5 strip, 6 fan */
FN(p_vertex) {
    NEED(2); G_; int tex = c == 4 || c == 6, kc = c >= 6 ? 4 : 2, col = c == 4 && !tex ? 1 : c >= 6; (void)kc; int n = G->pn++, i = G->pk == 6 ? (n == 0 ? 0 : 1 + (n - 1) % 2) : G->pk == 2 ? n % 2 : G->pk == 3 ? n % 2 : n % 3; G->pv[i][0] = FA(0); G->pv[i][1] = FA(1); G->pc[i] = col ? CA(c == 6 ? 4 : 2) : G->col; G->pa[i] = col ? FA(c == 6 ? 5 : 3) : G->alpha;
    if (G->pk == 1) gx_rect(G, floorf(FA(0)), floorf(FA(1)), floorf(FA(0)) + 1, floorf(FA(1)) + 1, G->pc[i], G->pa[i]);
    else if ((G->pk == 2 && n % 2) || (G->pk == 3 && n)) gx_line(G, G->pv[0][0], G->pv[0][1], G->pv[1][0], G->pv[1][1], 1, G->pc[i], G->pa[i]);
    else if ((G->pk == 4 && n % 3 == 2) || (G->pk >= 5 && n >= 2)) gx_tri(G, G->pv, avg(G->pc[i], avg(G->pc[0], G->pc[1])), G->pa[i]);
    return V_U;
}
FN(p_vertexcol) { NEED(4); Gfx *G = GX; uint32_t k = G->col; float al = G->alpha; G->col = CA(2); G->alpha = FA(3); p_vertex(vm, 2, a); G->col = k; G->alpha = al; return V_U; }
FN(p_vertextex) { NEED(4); return p_vertex(vm, 2, a); }                     /* textures on free shapes are not drawn */

/* state */
FN(set_col) { NEED(1); GX->col = CA(0) & 0xFFFFFF; return V_U; } FN(get_col) { UNUSED; NUM(GX->col); } FN(set_al) { NEED(1); GX->alpha = FA(0); return V_U; } FN(get_al) { UNUSED; NUM(GX->alpha); }
FN(set_font) { NEED(1); GX->fnt = IA(0); return V_U; } FN(get_font) { UNUSED; NUM(GX->fnt); } FN(set_hal) { NEED(1); GX->hal = IA(0); return V_U; } FN(get_hal) { UNUSED; NUM(GX->hal); } FN(set_val) { NEED(1); GX->val = IA(0); return V_U; } FN(get_val) { UNUSED; NUM(GX->val); }
FN(set_mode) { NEED(1); static const uint8_t m[4] = { MODE_NORMAL, MODE_ADD, MODE_ADD, MODE_SUB }; int i = IA(0); GX->mode = i >= 0 && i < 4 ? m[i] : 0; return V_U; }
FN(set_modeext) { NEED(1); int s, d; if (a[0].t == V_ARR && a[0].u.a->n >= 2) { s = (int)v_int(vm, a[0].u.a->v[0]); d = (int)v_int(vm, a[0].u.a->v[1]); } else { NEED(2); s = IA(0); d = IA(1); } GX->mode = d == 2 && s != 1 ? MODE_ADD : (s == 9 && d == 1) || (s == 1 && d == 3) ? MODE_MUL : s == 1 && d == 4 ? MODE_SUB : MODE_NORMAL; return V_U; }
FN(set_fog) { NEED(1); Gfx *G = GX; Val *p = a; int n = c; if (a[0].t == V_ARR) { p = a[0].u.a->v; n = a[0].u.a->n; } if (n < 2) { G->fog = 0; return V_U; } G->fog = v_true(p[0]); G->fogcol = (uint32_t)v_int(vm, p[1]); G->ctab = 0; return V_U; }

/* surfaces */
static Surf *sf(Vm *vm, Val v) { gx_fold(); int i = v.t == V_UNDEF ? -1 : (int)v_int(vm, v); return GX && i >= 0 && i < GX->nsurf && GX->surf[i].px ? &GX->surf[i] : 0; }
FN(s_create) { NEED(2); NUM(gx_surf_new(GX, IA(0), IA(1), 1)); } FN(s_exists) { NEED(1); return v_bool(sf(vm, a[0]) != 0); }
FN(s_free) { NEED(1); Surf *s = sf(vm, a[0]); Gfx *G = GX; if (!s || s == G->surf) return V_U; if (G->tgt == s) gx_untarget(G); gx_resized(s); free(s->px); free(s->al); s->px = 0; s->al = 0; return V_U; }
FN(s_target) { NEED(1); gx_target(GX, IA(0)); return V_U; } FN(s_untarget) { UNUSED; return v_bool(gx_untarget(GX)); } FN(s_gettarget) { UNUSED; Gfx *G = GX; NUM(G->tgt == &G->sub ? 0 : G->tgt && G->tgt != &G->back ? G->tgt - G->surf : -1); }
FN(s_width) { NEED(1); Surf *s = sf(vm, a[0]); NUM(s ? s->lw : IA(0) == 0 && GX->portw ? GX->portw : 0); } FN(s_height) { NEED(1); Surf *s = sf(vm, a[0]); NUM(s ? s->lh : IA(0) == 0 && GX->porth ? GX->porth : 0); }
FN(s_resize) { NEED(3); Gfx *G = GX; int w = IA(1), h = IA(2); if (w < 1 || h < 1 || w > 8192 || h > 8192) return V_U; if (!IA(0)) { G->appw = w; G->apph = h; return V_U; } Surf *s = sf(vm, a[0]); if (s && s != G->tgt) { uint16_t *p = calloc((size_t)w * h, 2); uint8_t *q = calloc((size_t)w * h, 1); if (!p || !q) { free(p); free(q); vm_err(vm, "out of memory for a surface"); } gx_resized(s); free(s->px); free(s->al); *s = (Surf){ w, h, w, h, p, q, 0 }; } return V_U; }
FN(d_surf) { NEED(3); G_; Surf *s = sf(vm, a[0]); if (s) gx_surf(G, IA(0), 0, 0, (float)s->lw, (float)s->lh, FA(1), FA(2), 1, 1, 0, 0xFFFFFF, G->alpha); return V_U; }
FN(d_surfext) { NEED(8); G_; Surf *s = sf(vm, a[0]); if (s) gx_surf(G, IA(0), 0, 0, (float)s->lw, (float)s->lh, FA(1), FA(2), FA(3), FA(4), FA(5), CA(6), FA(7)); return V_U; }
FN(d_surfstretch) { NEED(5); G_; Surf *s = sf(vm, a[0]); if (s) gx_surf(G, IA(0), 0, 0, (float)s->lw, (float)s->lh, FA(1), FA(2), FA(3) / s->lw, FA(4) / s->lh, 0, c > 5 ? CA(5) : 0xFFFFFF, c > 6 ? FA(6) : G->alpha); return V_U; }
FN(d_surfpart) { NEED(7); G_; if (sf(vm, a[0])) gx_surf(G, IA(0), FA(1), FA(2), FA(3), FA(4), FA(5), FA(6), c > 8 ? FA(7) : 1, c > 8 ? FA(8) : 1, 0, c > 9 ? CA(9) : 0xFFFFFF, c > 10 ? FA(10) : G->alpha); return V_U; }
FN(s_getpx) { NEED(3); Surf *s = sf(vm, a[0]); int x = IA(1), y = IA(2); if (!s || x < 0 || y < 0 || x >= s->lw || y >= s->lh) NUM(0); gx_plain(s); uint32_t p = s->px[(size_t)(y * s->h / s->lh) * ROW(s) + x * s->w / s->lw]; NUM((p >> 11) * 255 / 31 | (p >> 5 & 63) * 255 / 63 << 8 | (p & 31) * 255 / 31 << 16); }
FN(s_copy) { NEED(4); Gfx *G = GX; Surf *s = sf(vm, a[3]), *d = sf(vm, a[0]); if (!s || !d || s == d) return V_U; float al = G->alpha; int m = G->mode, f = G->fog; void *sh = G->shd; G->shd = 0; G->run = 0; gx_target(G, IA(0)); G->alpha = 1; G->mode = 0; G->fog = 0; gx_surf(G, IA(3), 0, 0, (float)s->lw, (float)s->lh, FA(1), FA(2), 1, 1, 0, 0xFFFFFF, 1); gx_untarget(G); G->alpha = al; G->mode = m; G->fog = f; G->shd = sh; return V_U; }

/* asset information */
#define SG(n, e) FN(n) { NEED(1); Sprite *s = spr(vm, IA(0)); NUM(s ? e : 0); }
SG(sp_w, s->w) SG(sp_h, s->h) SG(sp_n, s->nframes) SG(sp_ox, s->ox) SG(sp_oy, s->oy) SG(sp_l, s->l) SG(sp_r, s->r) SG(sp_t, s->t) SG(sp_b, s->b) SG(sp_sp, s->speed) SG(sp_su, s->speed_unit)
FN(sp_exists) { NEED(1); return v_bool(a[0].t != V_UNDEF && spr(vm, IA(0)) != 0); }
FN(sp_setoff) { NEED(3); Sprite *s = spr(vm, IA(0)); if (s) { s->ox = IA(1); s->oy = IA(2); inst_forget(vm); } return V_U; } FN(sp_setsp) { NEED(3); Sprite *s = spr(vm, IA(0)); if (s) { s->speed = FA(1); s->speed_unit = IA(2); inst_forget(vm); } return V_U; }
static Val nm(Vm *vm, const char *s) { return v_str(str_new(vm, s, strlen(s))); }
FN(n_spr) { NEED(1); int i = IA(0); return nm(vm, i >= 0 && i < vm->g->nspr ? vm->g->spr[i].name : "<undefined>"); } FN(n_obj) { NEED(1); int i = IA(0); return nm(vm, i >= 0 && i < vm->g->nobj ? vm->g->obj[i].name : "<undefined>"); } FN(n_room) { NEED(1); int i = IA(0); return nm(vm, i >= 0 && i < vm->g->nroom ? vm->g->room[i].name : "<undefined>"); } FN(n_scr) { NEED(1); int i = IA(0); return nm(vm, i >= 0 && i < vm->g->nscr ? vm->g->scr[i].name : "<undefined>"); }
FN(o_exists) { NEED(1); int i = IA(0); return v_bool(i >= 0 && i < vm->g->nobj); } FN(r_exists) { NEED(1); int i = IA(0); return v_bool(i >= 0 && i < vm->g->nroom); }
FN(o_parent) { NEED(1); int i = IA(0), p = i >= 0 && i < vm->g->nobj ? vm->g->obj[i].parent : -100; NUM(p < 0 ? -100 : p); } FN(o_sprite) { NEED(1); int i = IA(0); NUM(i >= 0 && i < vm->g->nobj ? vm->g->obj[i].sprite : -1); }
FN(o_isanc) { NEED(2); int i = IA(0); return v_bool(i >= 0 && i < vm->g->nobj && i != IA(1) && obj_is(vm->g, i, IA(1))); }
FN(asset_scan);
/* D12: the names of the file in a table. Only what the file has: sprites made during play are looked through as before, in their place in the order */
static struct { const Gm *g; int nspr; uint32_t mask; struct { const char *s; double v; uint8_t early; } *t; } names;
static uint32_t name_hash(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return h ^ h >> 15; }
static void name_add(const char *s, double v, int early) { if (!s) return; uint32_t h = name_hash(s) & names.mask; while (names.t[h].s) { if (!strcmp(names.t[h].s, s)) return; h = (h + 1) & names.mask; } names.t[h].s = s; names.t[h].v = v; names.t[h].early = (uint8_t)early; }
FN(asset_index) {
    NEED(1); const char *s = ST(0); Gm *g = vm->g;
    static const char *ch[] = { "SOND", "BGND", "PATH", "FONT", "SHDR" };
    if (names.g != g) {
        free(names.t); names.t = 0; names.g = g; names.nspr = GX->capspr ? GX->spr0 : g->nspr; uint32_t n = (uint32_t)(g->nobj + names.nspr + g->nroom + g->nscr), z = 64;
        for (int k = 0; k < 5; k++) { const Chunk *q = gm_chunk(g, ch[k]); uint32_t m = q && q->len >= 4 ? gm_u32(g, q->off) : 0; if (q && m > q->len / 4) m = 0; n += m; }
        while (z < n * 2) z *= 2; names.mask = z - 1;
        if ((names.t = calloc(z, sizeof *names.t))) {
            for (int i = 0; i < g->nobj; i++) name_add(g->obj[i].name, i, 1); for (int i = 0; i < names.nspr; i++) name_add(g->spr[i].name, i, 2); for (int i = 0; i < g->nroom; i++) name_add(g->room[i].name, i, 0); for (int i = 0; i < g->nscr; i++) name_add(g->scr[i].name, g->v23 ? i + 100000 : i, 0);
            for (int k = 0; k < 5; k++) { const Chunk *q = gm_chunk(g, ch[k]); uint32_t at = q ? q->off : 0, m = q && q->len >= 4 ? gm_u32(g, at) : 0; if (q && m > q->len / 4) m = 0; for (uint32_t i = 0; i < m; i++) { uint32_t e = gm_u32(g, at + 4 + 4*i); if (e) name_add(gm_strptr(g, gm_u32(g, e)), i, 0); } }
        }
    }
    if (!names.t) return asset_scan(vm, c, a);
    uint32_t h = name_hash(s) & names.mask; while (names.t[h].s && strcmp(names.t[h].s, s)) h = (h + 1) & names.mask;
    if (!*s || *s == '<' || (names.t[h].s && names.t[h].early == 2 && strcmp(g->spr[(int)names.t[h].v].name, s))) return asset_scan(vm, c, a);      /* a sprite that was removed, or its name */
    if (names.t[h].early) NUM(names.t[h].v);
    for (int i = names.nspr; i < g->nspr; i++) if (*g->spr[i].name == *s && !strcmp(g->spr[i].name, s)) NUM(i);
    NUM(names.t[h].s ? names.t[h].v : -1);
}
FN(asset_scan) {
    NEED(1); const char *s = ST(0); Gm *g = vm->g; for (int i = 0; i < g->nobj; i++) if (!strcmp(g->obj[i].name, s)) NUM(i); for (int i = 0; i < g->nspr; i++) if (!strcmp(g->spr[i].name, s)) NUM(i); for (int i = 0; i < g->nroom; i++) if (!strcmp(g->room[i].name, s)) NUM(i); for (int i = 0; i < g->nscr; i++) if (!strcmp(g->scr[i].name, s)) NUM(g->v23 ? i + 100000 : i);
    static const char *ch[] = { "SOND", "BGND", "PATH", "FONT", "SHDR" }; for (int k = 0; k < 5; k++) { const Chunk *q = gm_chunk(g, ch[k]); uint32_t at = q ? q->off + (k == 2 && 0) : 0, n = q && q->len >= 4 ? gm_u32(g, at) : 0; if (q && n > q->len / 4) n = 0; for (uint32_t i = 0; i < n; i++) { uint32_t e = gm_u32(g, at + 4 + 4*i); if (e && !strcmp(gm_strptr(g, gm_u32(g, e)), s)) NUM(i); } } NUM(-1);
}
FN(d_arrow) {                               /* x1, y1, x2, y2, size of the head */
    NEED(5); G_; float x0 = FA(0), y0 = FA(1), x1 = FA(2), y1 = FA(3), n = hypotf(x1 - x0, y1 - y0), k = fminf(FA(4), n); if (!(n > 0) || !(n < 1e6f)) return V_U; float ux = (x1 - x0) / n, uy = (y1 - y0) / n, bx = x1 - ux * k, by = y1 - uy * k, p[3][2] = {{x1,y1},{bx - uy * k / 3, by + ux * k / 3},{bx + uy * k / 3, by - ux * k / 3}};
    gx_line(G, x0, y0, x1, y1, 1, G->col, G->alpha); if (k > 0) gx_tri(G, p, G->col, G->alpha); return V_U;
}
FN(d_rrectcol) { NEED(7); G_; int e = c >= 9; box(G, FA(0), FA(1), FA(2), FA(3), v_true(a[e ? 8 : 6]), CA(e ? 6 : 4), G->alpha); return V_U; }     /* the colour of the middle fills it all */
FN(d_button) { NEED(5); G_; float x0 = FA(0), y0 = FA(1), x1 = FA(2), y1 = FA(3); int up = v_true(a[4]); box(G, x0, y0, x1, y1, 0, G->col, G->alpha); uint32_t hi = lerpc(G->col, 0xFFFFFF, 0.5f), lo = lerpc(G->col, 0, 0.5f); gx_rect(G, x0, y0, x1 + 1, y0 + 1, up ? hi : lo, G->alpha); gx_rect(G, x0, y0, x0 + 1, y1 + 1, up ? hi : lo, G->alpha); gx_rect(G, x0, y1, x1 + 1, y1 + 1, up ? lo : hi, G->alpha); gx_rect(G, x1, y0, x1 + 1, y1 + 1, up ? lo : hi, G->alpha); return V_U; }
static uint32_t pixel(Surf *s, int x, int y, int *al) {
    *al = 0; if (!s || !s->px || x < 0 || y < 0 || x >= s->lw || y >= s->lh) return 0; gx_plain(s); int X = x * s->w / s->lw, Y = y * s->h / s->lh; uint32_t p = s->px[(size_t)Y * ROW(s) + X]; *al = s->al ? s->al[(size_t)Y * s->w + X] : 255;
    return (p >> 11) * 255 / 31 | (p >> 5 & 63) * 255 / 63 << 8 | (p & 31) * 255 / 31 << 16;
}
FN(d_getpx) { NEED(2); int al; NUM(pixel(GX ? GX->tgt : 0, IA(0), IA(1), &al)); }
static Val pxalpha(uint32_t k, int al) { return v_i64((int64_t)al << 24 | k); }
FN(d_getpxext) { NEED(2); int al; uint32_t k = pixel(GX ? GX->tgt : 0, IA(0), IA(1), &al); return pxalpha(k, al); }
FN(s_getpxext) { NEED(3); int al; uint32_t k = pixel(sf(vm, a[0]), IA(1), IA(2), &al); return pxalpha(k, al); }
FN(d_sprpos) {                              /* sprite, image, four corners from top left clockwise, alpha: cut in two halves would need textured triangles, so the shape is made a parallelogram */
    NEED(11); G_; Sprite *s = spr(vm, IA(0)); if (!s || !s->w || !s->h) return V_U; float x0 = FA(2), y0 = FA(3), x1 = FA(4), y1 = FA(5), x2 = FA(6), y2 = FA(7), x3 = FA(8), y3 = FA(9), ax = (x1 - x0 + x2 - x3) / 2, ay = (y1 - y0 + y2 - y3) / 2, bx = (x3 - x0 + x2 - x1) / 2, by = (y3 - y0 + y2 - y1) / 2, w = hypotf(ax, ay), h = hypotf(bx, by); if (!(w > 0) || !(h > 0)) return V_U;
    float cx = (x0 + x1 + x2 + x3) / 4 - (ax + bx) / 2, cy = (y0 + y1 + y2 + y3) / 4 - (ay + by) / 2; gx_tp(G, gx_frame(G, IA(0), fr(vm, a[1])), 0, 0, cx, cy, w / s->w, (ax * by - ay * bx < 0 ? -h : h) / s->h, atan2f(-ay, ax) / (float)DEG, 0xFFFFFF, FA(10), 0); return V_U;
}
FN(d_surftiled) {
    NEED(3); G_; Surf *s = sf(vm, a[0]); if (!s || s == G->tgt) return V_U; float xs = c > 4 ? FA(3) : 1, ys = c > 4 ? FA(4) : 1, w = s->lw * fabsf(xs), h = s->lh * fabsf(ys); if (!(w >= 1) || !(h >= 1)) return V_U;
    Xf *f = &G->xf; float l = -f->dx / f->sx, t = -f->dy / f->sy, r = l + G->tgt->w / f->sx, b = t + G->tgt->h / f->sy, x0 = FA(1) + floorf((l - FA(1)) / w) * w, y0 = FA(2) + floorf((t - FA(2)) / h) * h; int nx = (int)fminf((r - x0) / w, 1000), ny = (int)fminf((b - y0) / h, 1000);
    for (int j = 0; j <= ny; j++) for (int i = 0; i <= nx; i++) gx_surf(G, IA(0), 0, 0, (float)s->lw, (float)s->lh, x0 + i * w, y0 + j * h, xs, ys, 0, c > 5 ? CA(5) : 0xFFFFFF, c > 6 ? FA(6) : G->alpha);
    return V_U;
}
FN(d_surfgen) { NEED(15); G_; if (sf(vm, a[0])) gx_surf(G, IA(0), FA(1), FA(2), FA(3), FA(4), FA(5), FA(6), FA(7), FA(8), FA(9), CA(10), FA(14)); return V_U; }      /* one colour, as in draw_sprite_general */
FN(s_copypart) { NEED(8); Gfx *G = GX; Surf *s = sf(vm, a[3]), *d = sf(vm, a[0]); if (!s || !d || s == d) return V_U; float al = G->alpha; int m = G->mode, f = G->fog; gx_target(G, IA(0)); G->alpha = 1; G->mode = 0; G->fog = 0; gx_surf(G, IA(3), FA(4), FA(5), FA(6), FA(7), FA(1), FA(2), 1, 1, 0, 0xFFFFFF, 1); gx_untarget(G); G->alpha = al; G->mode = m; G->fog = f; return V_U; }
FN(g_push) { UNUSED; Gfx *G = GX; if (G && G->ngst < 16) { G->gst[G->ngst].mode = G->mode; G->gst[G->ngst].fog = G->fog; G->gst[G->ngst++].fogcol = G->fogcol; } return V_U; }
FN(g_pop) { UNUSED; Gfx *G = GX; if (G && G->ngst) { G->mode = G->gst[--G->ngst].mode; G->fog = G->gst[G->ngst].fog; G->fogcol = G->gst[G->ngst].fogcol; G->ctab = 0; } return V_U; }
FN(g_mode) { UNUSED; int m = GX ? GX->mode : 0; NUM(m == MODE_ADD ? 1 : m == MODE_SUB ? 3 : 0); }
static Object *ob(Vm *vm, Val v) { int64_t i = v_int(vm, v); return i >= 0 && i < vm->g->nobj ? &vm->g->obj[i] : 0; }
#define OG(n, e, no) FN(n) { NEED(1); Object *o = ob(vm, a[0]); NUM(o ? e : no); }
OG(o_gvis, o->visible, 0) OG(o_gsol, o->solid, 0) OG(o_gper, o->persistent, 0) OG(o_gmask, o->mask, -1)
#define OS(n, f, e) FN(n) { NEED(2); Object *o = ob(vm, a[0]); if (o) o->f = e; return V_U; }      /* for instances made later */
OS(o_svis, visible, v_true(a[1])) OS(o_ssol, solid, v_true(a[1])) OS(o_sper, persistent, v_true(a[1])) OS(o_smask, mask, IA(1)) OS(o_sspr, sprite, IA(1))
FN(sp_setbox) { NEED(6); Sprite *s = spr(vm, IA(0)); if (s) { int v[4]; for (int i = 0; i < 4; i++) { int64_t k = v_int(vm, a[2+i]); v[i] = k < -30000 ? -30000 : k > 30000 ? 30000 : (int)k; } s->l = v[0]; s->t = v[1]; s->r = v[2]; s->b = v[3]; inst_forget(vm); } return V_U; }
/* resources read straight from their lists in the file */
static uint32_t entry(Vm *vm, const char *ch, int64_t i) { const Chunk *q = gm_chunk(vm->g, ch); if (!q || q->len < 4 || i < 0 || i >= gm_u32(vm->g, q->off) || i >= q->len / 4) return 0; return gm_u32(vm->g, q->off + 4 + 4*(uint32_t)i); }
static Val resname(Vm *vm, const char *ch, int64_t i) { uint32_t e = entry(vm, ch, i); return nm(vm, e ? gm_strptr(vm->g, gm_u32(vm->g, e)) : "<undefined>"); }
static Bk *bk(Vm *vm, int i) { return GX && i >= 0 && i < GX->nbk && GX->bk[i].over ? &GX->bk[i] : 0; }        /* made or changed during play */
FN(b_name) { NEED(1); Bk *k = bk(vm, IA(0)); if (k) return nm(vm, k->own ? k->own->name : k->tp ? "__newbackground" : "<undefined>"); return resname(vm, "BGND", IA(0)); } FN(b_exists) { NEED(1); Bk *k = bk(vm, IA(0)); return v_bool(k ? k->tp != 0 : entry(vm, "BGND", IA(0)) != 0); }
FN(f_size) { NEED(1); uint32_t e = entry(vm, "FONT", IA(0)), v = e ? gm_u32(vm->g, e + 8) : 0; NUM(v > 1000000 ? fabsf(rdf(vm->g, e + 8)) : (float)v); }     /* newer files hold a float here */
FN(f_bold) { NEED(1); uint32_t e = entry(vm, "FONT", IA(0)); return v_bool(e && gm_u32(vm->g, e + 12)); } FN(f_italic) { NEED(1); uint32_t e = entry(vm, "FONT", IA(0)); return v_bool(e && gm_u32(vm->g, e + 16)); }
FN(f_first) { NEED(1); uint32_t e = entry(vm, "FONT", IA(0)); NUM(e ? rd16(vm->g, e + 20) : 0); } FN(f_last) { NEED(1); uint32_t e = entry(vm, "FONT", IA(0)); NUM(e ? gm_u32(vm->g, e + 24) : 0); }
FN(f_face) { NEED(1); uint32_t e = entry(vm, "FONT", IA(0)); return nm(vm, e ? gm_strptr(vm->g, gm_u32(vm->g, e + 4)) : ""); }
FN(asset_type) {                            /* the asset_ constants */
    NEED(1); const char *s = ST(0); Gm *g = vm->g; for (int i = 0; i < g->nobj; i++) if (!strcmp(g->obj[i].name, s)) NUM(0); for (int i = 0; i < g->nspr; i++) if (!strcmp(g->spr[i].name, s)) NUM(1); for (int i = 0; i < g->nroom; i++) if (!strcmp(g->room[i].name, s)) NUM(3); for (int i = 0; i < g->nscr; i++) if (!strcmp(g->scr[i].name, s)) NUM(6);
    static const struct { char n[5]; int k; } ch[] = { {"SOND",2},{"BGND",4},{"PATH",5},{"FONT",7},{"TMLN",8},{"SHDR",10} };
    for (int k = 0; k < 6; k++) { uint32_t e; for (int64_t i = 0; (e = entry(vm, ch[k].n, i)); i++) if (!strcmp(gm_strptr(g, gm_u32(g, e)), s)) NUM(ch[k].k); } NUM(-1);
}
FN(zero) { UNUSED; return v_real(0); } FN(yes) { UNUSED; return v_bool(1); }

const Builtin bi_draw[] = {
    {"draw_self",d_self},{"draw_sprite",d_spr},{"draw_sprite_ext",d_sprext},{"draw_sprite_part",d_part},{"draw_sprite_part_ext",d_partext},{"draw_sprite_general",d_general},{"draw_sprite_stretched",d_stretch},{"draw_sprite_stretched_ext",d_stretch},{"draw_sprite_tiled",d_tiled},{"draw_sprite_tiled_ext",d_tiled},
    {"draw_background",d_bg},{"draw_background_ext",d_bgext},{"draw_background_stretched",d_bgstretch},{"draw_background_stretched_ext",d_bgstretch},{"draw_background_part",d_bgpart},{"draw_background_part_ext",d_bgpart},{"draw_background_tiled",d_bgtiled},{"draw_background_tiled_ext",d_bgtiled},{"background_get_width",bg_w},{"background_get_height",bg_h},
    {"draw_text",d_text},{"draw_text_color",d_textcol},{"draw_text_colour",d_textcol},{"draw_text_ext",d_textext},{"draw_text_ext_color",d_textext},{"draw_text_ext_colour",d_textext},{"draw_text_transformed",d_texttr},{"draw_text_transformed_color",d_texttr},{"draw_text_transformed_colour",d_texttr},{"draw_text_ext_transformed",d_textexttr},{"draw_text_ext_transformed_color",d_textexttr},{"draw_text_ext_transformed_colour",d_textexttr},
    {"string_width",s_w},{"string_height",s_h},{"string_width_ext",s_wext},{"string_height_ext",s_hext},{"font_add_sprite",f_addspr},{"font_add_sprite_ext",f_addsprext},{"font_exists",f_exists},{"font_get_name",f_name},
    {"draw_rectangle",d_rect},{"draw_rectangle_color",d_rectcol},{"draw_rectangle_colour",d_rectcol},{"draw_line",d_line},{"draw_line_color",d_line},{"draw_line_colour",d_line},{"draw_line_width",d_linew},{"draw_line_width_color",d_linew},{"draw_line_width_colour",d_linew},{"draw_point",d_point},{"draw_point_color",d_point},{"draw_point_colour",d_point},{"draw_circle",d_circle},{"draw_circle_color",d_circle},{"draw_circle_colour",d_circle},{"draw_ellipse",d_ellipse},{"draw_ellipse_color",d_ellipse},{"draw_ellipse_colour",d_ellipse},{"draw_triangle",d_tri},{"draw_triangle_color",d_tri},{"draw_triangle_colour",d_tri},{"draw_roundrect",d_rrect},{"draw_roundrect_ext",d_rrect},{"draw_healthbar",d_health},{"draw_clear",d_clear},{"draw_clear_alpha",d_clear},
    {"draw_primitive_begin",p_begin},{"draw_primitive_begin_texture",p_begin},{"draw_primitive_end",zero},{"draw_vertex",p_vertex},{"draw_vertex_color",p_vertexcol},{"draw_vertex_colour",p_vertexcol},{"draw_vertex_texture",p_vertextex},{"draw_vertex_texture_color",p_vertextex},{"draw_vertex_texture_colour",p_vertextex},{"draw_set_circle_precision",zero},
    {"draw_set_color",set_col},{"draw_set_colour",set_col},{"draw_get_color",get_col},{"draw_get_colour",get_col},{"draw_set_alpha",set_al},{"draw_get_alpha",get_al},{"draw_set_font",set_font},{"draw_get_font",get_font},{"draw_set_halign",set_hal},{"draw_get_halign",get_hal},{"draw_set_valign",set_val},{"draw_get_valign",get_val},
    {"gpu_set_blendmode",set_mode},{"draw_set_blend_mode",set_mode},{"gpu_set_blendmode_ext",set_modeext},{"draw_set_blend_mode_ext",set_modeext},{"gpu_set_blendmode_ext_sepalpha",set_modeext},{"gpu_set_fog",set_fog},{"d3d_set_fog",set_fog},{"gpu_set_blendenable",zero},{"gpu_get_blendenable",yes},{"gpu_set_alphatestenable",zero},{"gpu_set_alphatestref",zero},{"gpu_set_colorwriteenable",zero},{"gpu_set_colourwriteenable",zero},{"draw_set_colour_write_enable",zero},{"draw_set_color_write_enable",zero},{"gpu_set_texfilter",zero},{"gpu_set_texfilter_ext",zero},{"gpu_set_texrepeat",zero},{"gpu_set_ztestenable",zero},{"gpu_set_zwriteenable",zero},{"gpu_push_state",g_push},{"gpu_pop_state",g_pop},{"texture_set_interpolation",zero},{"draw_enable_drawevent",zero},{"draw_flush",zero},{"draw_texture_flush",zero},{"texture_prefetch",zero},{"texture_flush",zero},{"texturegroup_load",zero},{"texturegroup_unload",zero},{"sprite_prefetch",zero},{"sprite_flush",zero},
    {"draw_arrow",d_arrow},{"draw_roundrect_color",d_rrectcol},{"draw_roundrect_colour",d_rrectcol},{"draw_roundrect_color_ext",d_rrectcol},{"draw_roundrect_colour_ext",d_rrectcol},{"draw_button",d_button},{"draw_getpixel",d_getpx},{"draw_getpixel_ext",d_getpxext},{"surface_getpixel_ext",s_getpxext},{"draw_sprite_pos",d_sprpos},{"draw_surface_tiled",d_surftiled},{"draw_surface_tiled_ext",d_surftiled},{"draw_surface_general",d_surfgen},{"surface_copy_part",s_copypart},
    {"gpu_get_blendmode",g_mode},{"gpu_get_fog",zero},{"gpu_get_alphatestenable",zero},{"gpu_get_alphatestref",zero},{"gpu_get_texfilter",zero},{"gpu_get_texrepeat",zero},{"gpu_get_ztestenable",zero},{"gpu_get_zwriteenable",zero},{"gpu_get_cullmode",zero},{"gpu_set_cullmode",zero},{"gpu_set_zfunc",zero},{"gpu_set_depth",zero},{"gpu_set_alphatestfunc",zero},{"gpu_set_tex_filter",zero},{"gpu_set_tex_filter_ext",zero},{"gpu_set_tex_repeat",zero},{"gpu_set_tex_repeat_ext",zero},{"gpu_set_texrepeat_ext",zero},{"gpu_set_blendequation",zero},{"gpu_set_blendequation_sepalpha",zero},{"draw_enable_alphablend",zero},{"draw_set_alpha_test",zero},{"draw_set_alpha_test_ref_value",zero},{"draw_get_alpha_test",zero},{"draw_enable_swf_aa",zero},{"texture_global_scale",zero},{"texture_is_ready",yes},{"texture_preload",zero},{"texture_set_priority",zero},{"texture_set_repeat",zero},
    {"object_get_visible",o_gvis},{"object_get_solid",o_gsol},{"object_get_persistent",o_gper},{"object_get_mask",o_gmask},{"object_get_physics",zero},{"object_set_visible",o_svis},{"object_set_solid",o_ssol},{"object_set_persistent",o_sper},{"object_set_mask",o_smask},{"object_set_sprite",o_sspr},{"sprite_set_bbox",sp_setbox},
    {"background_get_name",b_name},{"background_exists",b_exists},{"tileset_get_name",b_name},{"font_get_size",f_size},{"font_get_bold",f_bold},{"font_get_italic",f_italic},{"font_get_first",f_first},{"font_get_last",f_last},{"font_get_fontname",f_face},{"asset_get_type",asset_type},
    {"surface_create",s_create},{"surface_exists",s_exists},{"surface_free",s_free},{"surface_set_target",s_target},{"surface_reset_target",s_untarget},{"surface_get_target",s_gettarget},{"surface_get_width",s_width},{"surface_get_height",s_height},{"surface_resize",s_resize},{"draw_surface",d_surf},{"draw_surface_ext",d_surfext},{"draw_surface_stretched",d_surfstretch},{"draw_surface_stretched_ext",d_surfstretch},{"draw_surface_part",d_surfpart},{"draw_surface_part_ext",d_surfpart},{"surface_getpixel",s_getpx},{"surface_copy",s_copy},
    {"sprite_get_width",sp_w},{"sprite_get_height",sp_h},{"sprite_get_number",sp_n},{"sprite_get_xoffset",sp_ox},{"sprite_get_yoffset",sp_oy},{"sprite_get_bbox_left",sp_l},{"sprite_get_bbox_right",sp_r},{"sprite_get_bbox_top",sp_t},{"sprite_get_bbox_bottom",sp_b},{"sprite_get_speed",sp_sp},{"sprite_get_speed_type",sp_su},{"sprite_exists",sp_exists},{"sprite_set_offset",sp_setoff},{"sprite_set_speed",sp_setsp},
    {"sprite_get_name",n_spr},{"object_get_name",n_obj},{"room_get_name",n_room},{"script_get_name",n_scr},{"object_exists",o_exists},{"room_exists",r_exists},{"object_get_parent",o_parent},{"object_get_sprite",o_sprite},{"object_is_ancestor",o_isanc},{"asset_get_index",asset_index},
    {0,0}
};
