/* data.win loader. Section numbers refer to docs/format-notes.md. */
#include "gm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static void fail(Gm *g, const char *f, ...) {
    if (g->bad) return;
    va_list a; va_start(a, f); vsnprintf(g->err, sizeof g->err, f, a); va_end(a); g->bad = 1;
}
int gm_read(Gm *g, uint32_t o, void *p, uint32_t n) {
    if (gm_in(g, o, n)) { memcpy(p, gm_at(g, o), n); return 1; }
    return g->rd && o <= g->total && n <= g->total - o && !g->rd(g->rdctx, o, p, n);
}
static int room_block(Gm *g, uint32_t o) {          /* read the whole room that o belongs to; it stays until another one is needed */
    if (o < g->hat || o - g->hat >= g->hlen || g->hlen < 8) return 0;
    uint32_t end = g->hat + g->hlen, lo = g->hat, hi = end, at = g->hat + 4, n = 0; uint8_t b[1024]; if (g->rd(g->rdctx, g->hat, b, 4)) return 0; n = b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; if (n > g->hlen / 4 - 1) return 0;
    for (uint32_t i = 0; i < n; ) { uint32_t k = n - i < 256 ? n - i : 256; if (g->rd(g->rdctx, at + 4*i, b, 4*k)) return 0; for (uint32_t j = 0; j < k; j++) { uint32_t p = b[4*j] | b[4*j+1] << 8 | b[4*j+2] << 16 | (uint32_t)b[4*j+3] << 24; if (p >= end) continue; if (p <= o && p > lo) lo = p; if (p > o && p < hi) hi = p; } i += k; }
    uint32_t want = hi - lo; if (want > g->rmcap) { free(g->rm); g->rmlen = 0; g->rmcap = 0; if (!(g->rm = malloc(want))) return 0; g->rmcap = want; }
    g->rmlen = 0; if (g->rd(g->rdctx, lo, g->rm, want)) return 0; g->rmat = lo; g->rmlen = want; return 1;
}
static uint32_t far(Gm *g, uint32_t o) {            /* a number outside the part that is in memory */
    if (g->rd && g->hlen) for (int k = 0; k < 2; k++) { if (o >= g->rmat && o - g->rmat < g->rmlen && g->rmlen - (o - g->rmat) >= 4) { const uint8_t *q = g->rm + (o - g->rmat); return q[0] | q[1] << 8 | q[2] << 16 | (uint32_t)q[3] << 24; } if (k || !room_block(g, o)) break; }
    if (!g->rd || o > g->total || g->total - o < 4) { fail(g, "read past end of file at 0x%x", o); return 0; }
    if (!g->winok || o < g->winat || o - g->winat > sizeof g->win - 4) {
        g->winat = g->total >= sizeof g->win && o > g->total - sizeof g->win ? g->total - sizeof g->win : o; uint32_t k = g->total - g->winat; if (k > sizeof g->win) k = sizeof g->win;
        g->winok = gm_read(g, g->winat, g->win, k); if (!g->winok) { fail(g, "the game file could not be read at 0x%x", o); return 0; }
    }
    const uint8_t *q = g->win + (o - g->winat); return q[0] | q[1] << 8 | q[2] << 16 | (uint32_t)q[3] << 24;
}
uint32_t gm_u32(Gm *g, uint32_t o) {
    if (!gm_in(g, o, 4)) return far(g, o);
    const uint8_t *q = gm_at(g, o); return q[0] | q[1] << 8 | q[2] << 16 | (uint32_t)q[3] << 24;
}
#define U(o) gm_u32(g, (o))
#define I(o) ((int32_t)gm_u32(g, (o)))
static float F(Gm *g, uint32_t o) { uint32_t u = U(o); float f; memcpy(&f, &u, 4); return f; }
static void put(Gm *g, uint32_t o, uint32_t v) {
    if (!gm_in(g, o, 4)) { fail(g, "write past end at 0x%x", o); return; }
    uint8_t *q = gm_at(g, o); for (int i = 0; i < 4; i++) q[i] = v >> (8*i);
}
static void *mem(Gm *g, size_t n, size_t sz) {
    /* every record needs at least one byte of file, so a larger count is corrupt */
    if (n > g->n) { fail(g, "impossible count %zu", n); n = 0; }
    void *p = calloc(n ? n : 1, sz); if (!p) { fail(g, "out of memory"); exit(3); } return p;
}
const char *gm_strptr(Gm *g, uint32_t p) {          /* 1.4 */
    if (!p) return "";
    uint32_t len = U(p - 4);
    if (g->bad) return "";
    if (p >= g->n || len >= g->n - p || !gm_in(g, p, len + 1) || gm_at(g, p)[len]) { fail(g, "bad string pointer 0x%x", p); return ""; }
    return (const char *)gm_at(g, p);
}
const Chunk *gm_chunk(const Gm *g, const char *n) {
    for (int i = 0; i < g->nchunk; i++) if (!strcmp(g->chunk[i].name, n)) return &g->chunk[i].c;
    return 0;
}
static uint32_t hashs(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return h; }
int gm_find(const Gm *g, const char *s) { if (!g->nhashcap) return -1; for (uint32_t h = hashs(s); ; h++) { int k = g->nhash[h & (g->nhashcap-1)]; if (k < 0 || !strcmp(g->names[k], s)) return k < 0 ? -1 : k; } }
int gm_intern(Gm *g, const char *s) {
    if (g->nnames * 2 >= g->nhashcap) {
        g->nhashcap = g->nhashcap ? g->nhashcap * 2 : 1024;
        g->nhash = realloc(g->nhash, g->nhashcap * sizeof(int)); memset(g->nhash, -1, g->nhashcap * sizeof(int));
        for (int i = 0; i < g->nnames; i++) { uint32_t h = hashs(g->names[i]); while (g->nhash[h & (g->nhashcap-1)] >= 0) h++; g->nhash[h & (g->nhashcap-1)] = i; }
    }
    uint32_t h = hashs(s);
    for (;; h++) { int k = g->nhash[h & (g->nhashcap-1)]; if (k < 0) break; if (!strcmp(g->names[k], s)) return k; }
    if (g->nnames == g->capnames) { g->capnames = g->capnames ? g->capnames * 2 : 512; g->names = realloc(g->names, g->capnames * sizeof(char *)); }
    g->names[g->nnames] = s; g->nhash[h & (g->nhashcap-1)] = g->nnames; return g->nnames++;
}
static uint32_t plist(Gm *g, const char *n, uint32_t *cnt) {   /* 1.3: returns offset of first pointer */
    const Chunk *c = gm_chunk(g, n); *cnt = 0;
    if (!c || c->len < 4) return 0;
    *cnt = U(c->off);
    if (*cnt > (c->len - 4) / 4) { fail(g, "%s: impossible count %u", n, *cnt); *cnt = 0; }
    return c->off + 4;
}

/* ---- objects: events sit after a variable part, and one version has an extra field (section 4) ---- */
static int events_ok(Gm *g, uint32_t p, uint32_t lo, uint32_t hi) {
    if (p + 4 > hi) return 0;
    uint32_t n = U(p); if (n < 8 || n > 32 || p + 4 + 4*n > hi) return 0;
    for (uint32_t i = 0; i < n; i++) { uint32_t q = U(p + 4 + 4*i); if (q < lo || q + 4 > hi) return 0; }
    return 1;
}
static uint32_t obj_events(Gm *g, uint32_t p, int m) { p += m ? 4 : 0; uint32_t v = U(p + 64); if (v > 65536) return 0xFFFFFFF0u; return p + 80 + 8*v; }
static void load_objects(Gm *g) {
    uint32_t n, t = plist(g, "OBJT", &n); if (!n) return;
    const Chunk *c = gm_chunk(g, "OBJT"); uint32_t lo = c->off, hi = c->off + c->len;
    int ok[2] = {1, 1};
    for (int m = 0; m < 2; m++) for (uint32_t i = 0; i < n && ok[m]; i++) {
        uint32_t p = U(t + 4*i); if (!p) continue;
        if (p < lo || p + 84 > hi || !events_ok(g, obj_events(g, p, m), lo, hi)) ok[m] = 0;
    }
    if (!ok[0] && !ok[1]) { fail(g, "OBJT: unknown object layout"); return; }
    g->managed = !ok[0];
    g->obj = mem(g, n, sizeof(Object)); g->nobj = n;
    for (uint32_t i = 0; i < n && !g->bad; i++) {
        Object *o = &g->obj[i]; uint32_t p = U(t + 4*i); o->name = ""; o->parent = -1; o->sprite = -1; o->mask = -1;
        if (!p) continue;
        o->name = gm_strptr(g, U(p)); o->sprite = I(p + 4); o->visible = U(p + 8);
        uint32_t q = p + (g->managed ? 4 : 0);
        o->solid = U(q + 12); o->depth = I(q + 16); o->persistent = U(q + 20); o->parent = I(q + 24); o->mask = I(q + 28); if (U(q + 32) == 1) o->phys = q + 32;
        if (o->parent < 0) o->parent = -1;
        if (o->parent >= (int)n) { fail(g, "object %s: bad parent %d", o->name, o->parent); return; }
        uint32_t e = obj_events(g, p, g->managed), nt = U(e); int cap = 0;
        for (uint32_t ty = 0; ty < nt; ty++) {
            uint32_t l = U(e + 4 + 4*ty), ne = U(l); if (ne > g->n / 4) { fail(g, "object %s: bad event list", o->name); return; }
            for (uint32_t k = 0; k < ne && !g->bad; k++) {
                uint32_t ev = U(l + 4 + 4*k), na = U(ev + 4);
                if (!na) continue;
                int code = I(U(ev + 8) + 32);
                if (o->nev == cap) { cap = cap ? cap*2 : 8; o->ev = realloc(o->ev, cap * sizeof(Event)); }
                o->ev[o->nev++] = (Event){ (int)ty, (int)U(ev), code };
            }
        }
    }
    for (int i = 0; i < g->nobj && !g->bad; i++) { int k = 0; for (int p = i; p >= 0; p = g->obj[p].parent) if (++k > g->nobj) { fail(g, "object parent loop"); break; } }
}

/* ---- rooms (section 5) ---- */
static uint32_t room_ptr(Gm *g, uint32_t p, int k) { return U(p + 40 + 4*k); }
static void layer_depths(Gm *g, Room *r, uint32_t list) {
    if (!list) return;
    uint32_t n = U(list); if (n > 100000) { fail(g, "room %s: bad layer list", r->name); return; }
    for (uint32_t i = 0; i < n && !g->bad; i++) {
        uint32_t p = U(list + 4 + 4*i); if (!p || U(p + 8) != 2) continue;
        /* 2022.1 put effect fields before the data: accept the layout whose ids belong to this room */
        for (int fx = 0; fx < 2; fx++) {
            uint32_t q = p + 36; if (fx) { uint32_t np = U(q + 8); if (np > 1000) break; q += 12 + 12*np; }
            uint32_t c = U(q); if (c > (uint32_t)r->ninst) continue;
            int hit = 0;
            for (uint32_t k = 0; k < c; k++) for (int j = 0; j < r->ninst; j++) if (r->inst[j].id == I(q + 4 + 4*k)) { hit++; break; }
            if (hit != (int)c || (!c && !fx)) continue;
            for (uint32_t k = 0; k < c; k++) for (int j = 0; j < r->ninst; j++) if (r->inst[j].id == I(q + 4 + 4*k)) { r->inst[j].depth = I(p + 12); r->inst[j].layer = I(p + 4); }
            break;
        }
    }
}
static void load_rooms(Gm *g) {
    uint32_t n, t = plist(g, "ROOM", &n); g->room = mem(g, n, sizeof(Room)); g->nroom = n;
    int recsz = 0;
    for (uint32_t i = 0; i < n && !recsz; i++) { uint32_t p = U(t + 4*i); if (!p) continue; uint32_t l = room_ptr(g, p, 2); if (U(l) >= 2) recsz = U(l + 8) - U(l + 4); }
    if (!recsz) recsz = g->bc < 16 ? 36 : g->v23 ? 48 : 40;
    if (n && recsz != 36 && recsz != 40 && recsz != 48) { fail(g, "ROOM: unknown instance record size %d", recsz); return; }
    for (uint32_t i = 0; i < n && !g->bad; i++) {
        Room *r = &g->room[i]; uint32_t p = U(t + 4*i); r->name = ""; r->ccode = -1; if (!p) continue;
        r->off = p; r->name = gm_strptr(g, U(p)); r->w = U(p + 8); r->h = U(p + 12); r->speed = U(p + 16); r->persistent = U(p + 20); r->ccode = I(p + 32);
        uint32_t flags = U(p + 36), l = room_ptr(g, p, 2);
        r->ninst = U(l); if ((uint32_t)r->ninst > g->n / 4) { fail(g, "room %s: bad instance list", r->name); return; }
        r->inst = mem(g, r->ninst, sizeof(RoomInst));
        for (int k = 0; k < r->ninst; k++) {
            RoomInst *a = &r->inst[k]; uint32_t q = U(l + 4 + 4*k);
            a->x = I(q); a->y = I(q+4); a->obj = I(q+8); a->id = I(q+12); a->ccode = I(q+16); a->sx = F(g, q+20); a->sy = F(g, q+24); a->ispeed = 1;
            q += 28; if (recsz == 48) { a->ispeed = F(g, q); a->iindex = I(q+4); q += 8; }
            a->color = U(q); a->rot = F(g, q+4); a->pcode = recsz >= 40 ? I(q+8) : -1;
            a->layer = -1; a->depth = a->obj >= 0 && a->obj < g->nobj ? g->obj[a->obj].depth : 0;
        }
        if (g->major >= 2) layer_depths(g, r, U(p + 88 + (flags & 0x40000 ? 4 : 0)));
    }
}

static void load_masks(Gm *g, Sprite *s, uint32_t p) {
    if (s->nframes < 0 || (uint32_t)s->nframes > g->n / 4) { fail(g, "sprite %s: impossible frame count", s->name); s->nframes = 0; return; }
    uint32_t n = U(p); s->moff = p + 4; if (!n || n > 100000 || s->mw <= 0 || s->mh <= 0 || s->mw > 65535 || s->mh > 65535) return;
    /* 2024.6 stores only the bounding box. Tell by which size is followed by the end of the record: decided once per file from the version. */
    if (g->major > 2024 || (g->major == 2024 && g->minor >= 6)) { s->mx = s->l; s->my = s->t; s->mw = s->r - s->l + 1; s->mh = s->b - s->t + 1; s->mcrop = 1; if (s->mw <= 0 || s->mh <= 0) return; }
    uint64_t sz = (uint64_t)((s->mw + 7) / 8) * s->mh * n; if (sz > g->n - s->moff) return;          /* no usable mask: the box is used */
    s->nmask = n;
}
static void load_sprites(Gm *g) {
    uint32_t n, t = plist(g, "SPRT", &n); g->spr = mem(g, n, sizeof(Sprite)); g->nspr = n;
    for (uint32_t i = 0; i < n && !g->bad; i++) {
        Sprite *s = &g->spr[i]; uint32_t p = U(t + 4*i); s->name = ""; s->speed = 1; s->speed_unit = 1; if (!p) continue;
        s->name = gm_strptr(g, U(p)); s->w = U(p+4); s->h = U(p+8); s->l = I(p+12); s->r = I(p+16); s->b = I(p+20); s->t = I(p+24); s->ox = I(p+48); s->oy = I(p+52);
        int *lim[6] = { &s->l, &s->r, &s->t, &s->b, &s->ox, &s->oy }; for (int k = 0; k < 6; k++) if (*lim[k] < -1000000 || *lim[k] > 1000000) *lim[k] = 0;      /* damaged values; keeps later sums in range */
        int32_t k = I(p + 56); s->mkind = U(p+44); s->frames = p + 60; s->mw = s->w; s->mh = s->h;
        if (k != -1) { s->nframes = k; load_masks(g, s, p + 60 + 4*(uint32_t)k); continue; }
        uint32_t ver = U(p+60), ty = U(p+64), q = p + 68;
        if (g->major >= 2) { s->speed = F(g, q); s->speed_unit = U(q+4); q += 8; }
        if (ver >= 2) q += 4;
        if (ver >= 3) q += 4;
        s->frames = 0; if (ty == 0) { s->nframes = U(q); s->frames = q + 4; load_masks(g, s, q + 4 + 4*(uint32_t)s->nframes); }
    }
}

/* ---- code, and the variable / function chains (section 6) ---- */
#define MARK_FUNC 0x4655
#define MARK_VAR  0x5641
static void load_code(Gm *g) {
    uint32_t n, t = plist(g, "CODE", &n);
    if (!n) { g->yyc = 1; fail(g, "this game has no bytecode (compiled to native code with YYC); it cannot be interpreted"); return; }
    g->code = mem(g, n, sizeof(Code)); g->ncode = n;
    for (uint32_t i = 0; i < n && !g->bad; i++) {
        Code *c = &g->code[i]; uint32_t p = U(t + 4*i); c->name = ""; if (!p) continue;
        c->name = gm_strptr(g, U(p)); c->len = U(p+4); uint32_t w = U(p+8); c->nlocals = w & 0xFFFF; c->nargs = w >> 16 & 0x7FFF;
        c->base = p + 12 + U(p+12); c->start = U(p+16);
        if (c->base > g->n || c->len > g->n - c->base || c->start > c->len || (c->base | c->len | c->start) & 3) fail(g, "code %s is outside the file", c->name);
    }
    const Chunk *v = gm_chunk(g, "VARI");
    if (v && v->len >= 12) for (uint32_t p = v->off + 12; p + 20 <= v->off + v->len && !g->bad; p += 20) {
        if (!U(p)) break;                                   /* padding */
        const char *nm = gm_strptr(g, U(p)); int id = gm_intern(g, nm); uint32_t cnt = U(p+12), a = U(p+16);
        for (uint32_t k = 0; k < cnt && a != 0xFFFFFFFFu && !g->bad; k++) {
            uint32_t ins = U(a), raw = U(a+4), dist = raw & 0x07FFFFFF;
            put(g, a+4, (raw & 0xF8000000u) | (uint32_t)id);
            if (ins >> 24 == 0xC0 && (ins >> 16 & 15) == 2) put(g, a, (ins & 0xFFFF0000u) | MARK_VAR);
            if (k + 1 < cnt && (!dist || dist > g->n - a)) fail(g, "variable %s: broken reference chain", nm);
            a += dist;
        }
    }
    const Chunk *f = gm_chunk(g, "FUNC");
    if (f && f->len >= 4) {
        uint32_t cnt = U(f->off); if (cnt > f->len / 12) { fail(g, "FUNC: impossible count"); return; }
        g->func = mem(g, cnt, sizeof(Func)); g->nfunc = cnt;
        for (uint32_t i = 0; i < cnt && !g->bad; i++) {
            uint32_t p = f->off + 4 + 12*i, occ = U(p+4), a = U(p+8); g->func[i].name = gm_strptr(g, U(p)); g->func[i].code = g->func[i].builtin = -1;
            for (uint32_t k = 0; k < occ && a != 0xFFFFFFFFu && !g->bad; k++) {
                uint32_t op = g->v23 ? a : a + 4, ins = U(op-4), raw = U(op), mask = ins >> 24 == 0xFF ? 0xFFFFFF : 0x07FFFFFF, dist = raw & mask;
                put(g, op, ins >> 24 == 0xFF ? (raw & 0xFF000000u) | i : i);
                if (ins >> 24 == 0xC0 && (ins >> 16 & 15) == 2) put(g, op-4, (ins & 0xFFFF0000u) | MARK_FUNC);
                if (k + 1 < occ && (!dist || dist > g->n - a)) fail(g, "function %s: broken reference chain", g->func[i].name);
                a += dist;
            }
        }
        /* 2024.8 dropped the list that follows; asset type numbers had changed in 2024.4 */
        g->v244 = g->v23 && f->len - 4 - 12*cnt < 4;
    }
}

static int parse(Gm *g);
int gm_load(Gm *g, uint8_t *data, uint32_t len) { memset(g, 0, sizeof *g); g->d = data; g->n = g->total = len; g->hat = ~0u; return parse(g); }
/* The usual order ends with STRG, TXTR (pictures), AUDO (sounds). Then everything up to the list of pictures is loaded and the rest is read when needed. */
int gm_open(Gm *g, GmRead rd, void *ctx, uint32_t total, uint32_t limit) {
    memset(g, 0, sizeof *g); g->total = g->n = total; g->hat = ~0u; uint8_t h[12]; uint32_t res = total, hat = ~0u, hlen = 0; if (total > 0x7FFFFFF0u) { fail(g, "the file is too big"); return 1; }
    if (total > limit) {
        uint32_t cut = 0; int ok = 1, k = 0;
        for (uint32_t p = 8; ok && total - p >= 12 && k < 64; k++) {
            if (rd(ctx, p, h, 12)) { fail(g, "the game file could not be read"); return 1; }
            uint32_t l = h[4] | h[5] << 8 | h[6] << 16 | (uint32_t)h[7] << 24, c = h[8] | h[9] << 8 | h[10] << 16 | (uint32_t)h[11] << 24; if (l > total - p - 8) break;
            if (!memcmp(h, "ROOM", 4)) { hat = p + 8; hlen = l; }
            if (!memcmp(h, "TXTR", 4)) { cut = c < 100000 ? p + 8 + 4 + 44 * c : p + 12; if (cut > p + 8 + l) cut = p + 8 + l; } else if (cut && memcmp(h, "AUDO", 4)) ok = 0;
            p += 8 + l; if (p > total - 8) break;
        }
        if (ok && cut) { res = cut; if (res > 16u << 20 && hlen >= 1536u << 10 && hat < res && hlen < res - hat) { g->hat = hat; g->hlen = hlen; } }
    }
    g->n = res; uint32_t held = res - g->hlen; if (!(g->d = malloc((size_t)held + 4))) { fail(g, "it needs %u KB of memory, more than there is%s", (unsigned)(held / 1024), res == total && total > limit ? " (unusual order inside the file)" : ""); return 1; }
    for (uint32_t at = 0; at < res; ) { if (at == g->hat && g->hlen) { at += g->hlen; continue; } uint32_t top = at < g->hat && g->hat < res ? g->hat : res, k = top - at > 1u << 20 ? 1u << 20 : top - at; if (rd(ctx, at, gm_at(g, at), k)) { fail(g, "the game file could not be read"); return 1; } at += k; }
    memset(g->d + held, 0, 4); if (res < total) { g->rd = rd; g->rdctx = ctx; } return parse(g);
}
static int parse(Gm *g) {
    uint8_t *data = g->d; uint32_t len = g->total;
    if ((uintptr_t)data & 3) { fail(g, "the file buffer must be 4-byte aligned"); return 1; }
    if (len < 16 || g->n < 16 || memcmp(data, "FORM", 4)) { fail(g, "not a GameMaker data file (no FORM header)"); return 1; }
    uint32_t end = 8 + U(4); if (end > len || end < 8) { fail(g, "file is cut short: header says %u bytes, file has %u", end, len); return 1; }
    for (uint32_t p = 8; p + 8 <= end; ) {
        uint32_t l = U(p+4); if (l > end - p - 8) { fail(g, "the chunk at 0x%x runs past the end", p); return 1; }
        if (g->nchunk == 64) { fail(g, "too many chunks"); return 1; }
        if (!gm_read(g, p, g->chunk[g->nchunk].name, 4)) { fail(g, "the game file could not be read"); return 1; }
         g->chunk[g->nchunk++].c = (Chunk){ p+8, l }; p += 8 + l;
    }
    const Chunk *c = gm_chunk(g, "GEN8"); if (!c || c->len < 132 || c->off + 132 > g->n) { fail(g, "GEN8 chunk missing"); return 1; }
    uint32_t o = c->off; g->bc = data[o+1]; g->game = gm_strptr(g, U(o+100));
    g->major = U(o+44); g->minor = U(o+48); g->rel = U(o+52); g->build = U(o+56); g->next_id = U(o+12);
    if (g->major == 2 || (g->major == 2022 && g->minor < 8)) {      /* some games hide their real version, DELTARUNE says 2.0.0.0: parts of the file that came with later ones give it away */
        if (gm_chunk(g, "UILR")) { g->major = 2024; g->minor = 13; g->rel = 0; } else if (gm_chunk(g, "PSEM")) { g->major = 2023; g->minor = 2; g->rel = 0; } else if (gm_chunk(g, "FEAT")) { g->major = 2022; g->minor = 8; g->rel = 0; }
    }
    g->v23 = gm_chunk(g, "SEQN") != 0 || g->major > 2 || (g->major == 2 && g->minor >= 3);
    if (g->bc < 15 || g->bc > 17) { fail(g, "bytecode version %d is not supported (15, 16 and 17 are)", g->bc); return 1; }
    g->norder = U(o+128); if ((uint32_t)g->norder > c->len / 4) { fail(g, "GEN8: bad room order"); return 1; }
    g->order = mem(g, g->norder, sizeof(int)); for (int i = 0; i < g->norder; i++) g->order[i] = I(o + 132 + 4*i);
    uint32_t q = o + 132 + 4*g->norder; g->fps = 0;
    if (g->major >= 2 && q + 44 <= c->off + c->len) g->fps = F(g, q + 40);
    c = gm_chunk(g, "OPTN"); g->cow = !g->v23;
    if (g->v23 && c && c->len >= 16 && U(c->off) == 0x80000000u) g->cow = U(c->off + 8) >> 29 & 1;

    uint32_t n, t = plist(g, "STRG", &n); g->str = mem(g, n, sizeof(char *)); g->nstr = n;
    for (uint32_t i = 0; i < n && !g->bad; i++) g->str[i] = gm_strptr(g, U(t + 4*i) + 4);
    load_code(g); if (g->bad) return 1;
    t = plist(g, "SCPT", &n); g->scr = mem(g, n, sizeof(Script)); g->nscr = n;
    for (uint32_t i = 0; i < n && !g->bad; i++) { uint32_t p = U(t + 4*i); g->scr[i] = (Script){ "", -1 }; if (p) { int k = I(p+4); g->scr[i] = (Script){ gm_strptr(g, U(p)), k == -1 ? -1 : k & 0x7FFFFFFF }; } }
    c = gm_chunk(g, "GLOB"); if (c && c->len >= 4) { n = U(c->off); if (n > c->len / 4) fail(g, "GLOB: bad count"); else { g->glob = mem(g, n, sizeof(int)); g->nglob = n; for (uint32_t i = 0; i < n; i++) g->glob[i] = I(c->off + 4 + 4*i); } }
    load_objects(g); load_sprites(g); load_rooms(g);
    return g->bad;
}

/* ---- listing for debugging ---- */
static const char *opn(int op) {
    switch (op) { case 7: return "conv"; case 8: return "mul"; case 9: return "div"; case 10: return "rem"; case 11: return "mod"; case 12: return "add"; case 13: return "sub"; case 14: return "and"; case 15: return "or"; case 16: return "xor"; case 17: return "neg"; case 18: return "not"; case 19: return "shl"; case 20: return "shr"; case 21: return "cmp"; case 0x45: return "pop"; case 0x84: return "pushi"; case 0x86: return "dup"; case 0x99: return "callv"; case 0x9C: return "ret"; case 0x9D: return "exit"; case 0x9E: return "popz"; case 0xB6: return "b"; case 0xB7: return "bt"; case 0xB8: return "bf"; case 0xBA: return "pushenv"; case 0xBB: return "popenv"; case 0xC0: return "push"; case 0xC1: return "pushloc"; case 0xC2: return "pushglb"; case 0xC3: return "pushbltn"; case 0xD9: return "call"; case 0xFF: return "ext"; } return "???";
}
void gm_disasm(Gm *g, int ci) {
    static const char T[] = "dfilbvs????????e"; Code *c = &g->code[ci]; printf("%s:\n", c->name);
    for (uint32_t p = c->base + c->start, e = c->base + c->len; p < e; ) {
        uint32_t w = U(p); int op = w >> 24, t1 = w >> 16 & 15, t2 = w >> 20 & 15, ex = (int16_t)w; printf("  %05x  %s.%c.%c", p - c->base, opn(op), T[t1], T[t2]); p += 4;
        if (op >= 0xB6 && op <= 0xBB) { int d = (int32_t)(w << 9) >> 9; printf(" -> %05x", p - 4 + d*4 - c->base); }
        else if (op >= 0xC0 && op <= 0xC3) {
            if (t1 == 0) { uint64_t u = U(p) | (uint64_t)U(p+4) << 32; double d; memcpy(&d, &u, 8); printf(" %g", d); p += 8; }
            else if (t1 == 3) { printf(" %lld", (long long)(U(p) | (uint64_t)U(p+4) << 32)); p += 8; }
            else if (t1 == 15) printf(" %d", ex);
            else { uint32_t v = U(p); p += 4; if (t1 == 5) printf(" [%d]%s ref=%02x", ex, g->names[(v & 0x7FFFFFF) % g->nnames], v >> 24 & 0xF8); else if (t1 == 6) printf(" \"%s\"", v < (uint32_t)g->nstr ? g->str[v] : "?"); else if (t1 == 2 && (w & 0xFFFF) == MARK_FUNC) printf(" fn %s", g->func[v].name); else printf(" %d", (int)v); }
        }
        else if (op == 0x45 && t1 != 15) { uint32_t v = U(p); p += 4; printf(" [%d]%s ref=%02x", ex, g->names[(v & 0x7FFFFFF) % g->nnames], v >> 24 & 0xF8); }
        else if (op == 0xD9) { uint32_t v = U(p); p += 4; printf(" %s(%d)", v < (uint32_t)g->nfunc ? g->func[v].name : "?", ex); }
        else if (op == 0xFF) { printf(" %d", ex); if (t1 == 2) { printf(" %08x", U(p)); p += 4; } }
        else if (op == 0x15) printf(" kind %d", w >> 8 & 255);
        else printf(" %d", ex);
        putchar('\n');
    }
}
