/* Sequences and animation curves (GameMaker 2.3+): the SEQN and ACRV chunks, playback, drawing, functions.
 * Section numbers refer to docs/sequence-notes.md. An asset is read from the file when it is first used, and then kept. */
#include "gfx_int.h"
#include <float.h>
#define FA(i) ((float)v_num(vm, a[i]))
#define NUM(x) return v_real((gm_real)(x))
void draw_self(Gfx *, Obj *);

typedef struct { float x, v, h[4]; } Pt;                        /* h: handles, relative: in x, in y, out x, out y */
typedef struct { const char *name; Pt *p; int type, iter, n; float lo, range; } Chan;
typedef struct { const char *name; Chan *ch; int n, state; Obj *o; } Curve;
typedef struct { float at, len; int ch; uint8_t stretch, wrap, font, align; union { float f; int32_t i; const char *s; } v; Curve *cv; } Key;      /* v.i of a sound: number, wrap = loop */
enum { K_NONE, K_GRAPHIC, K_AUDIO, K_REAL, K_COLOR, K_BOOL, K_STRING, K_SEQ, K_CLIP, K_GROUP = 11, K_FRAMES = 13, K_INST, K_TEXT = 17, K_PART, K_FX };      /* the seqtracktype_* numbers */
enum { P_GAIN = 5, P_PITCH, P_ROT = 8, P_ADD, P_MUL, P_MASK = 12, P_SUBJECT, P_POS, P_SCALE, P_ORIGIN, P_SPEED, P_INDEX, P_FRAME = 20, P_LINE = 22 };
typedef struct Track { const char *name; Key *k; struct Track *sub; int nk, nsub, builtin; uint8_t kind, keep, create, lerp; } Track;    /* keys in order of channel, then time. keep: children ignore the origin */
typedef struct { float at; const char *s; } Ev;
typedef struct Blk { struct Blk *next; } Blk;
typedef struct { const char *name; int state, mode, unit, nt, nmsg, nmom, live; float speed, len, ox, oy, vol; Track *t; Ev *msg, *mom; Obj *o; } Seq;      /* live: holds instances, sounds, messages or other sequences */
typedef struct { const Key *k; uint32_t path; int id; float gain, pitch; uint8_t kind, own, seen; } Ent;                                                  /* an instance or a playing sound made by a key */
typedef struct { int el, seq; float head, last, dir, scale; uint8_t paused, fin, begun, dead, seen, away; Obj *o; Ent *en; int nen; struct { int obj, id; } *ov; int nov; } Si;
enum { N_headPosition, N_headDirection, N_speedScale, N_paused, N_finished, N_sequence, N_elementID, N_activeTracks, N_name, N_loopmode, N_playbackSpeed, N_playbackSpeedType, N_length, N_volume, N_xorigin, N_yorigin, N_tracks, N_type, N_channels, N_iterations, N_points, N_posx, N_value, N_visible, N_enabled,
    N_event_create, N_event_destroy, N_event_clean_up, N_event_step_begin, N_event_step, N_event_step_end, N_event_broadcast_message, N_COUNT };
static const char *const NAMES[] = { "headPosition", "headDirection", "speedScale", "paused", "finished", "sequence", "elementID", "activeTracks", "name", "loopmode", "playbackSpeed", "playbackSpeedType", "length", "volume", "xorigin", "yorigin", "tracks", "type", "channels", "iterations", "points", "posx", "value", "visible", "enabled",
    "event_create", "event_destroy", "event_clean_up", "event_step_begin", "event_step", "event_step_end", "event_broadcast_message" };
typedef struct { int si, el, moment; const char *s; } Fire;
typedef struct { Seq *q; int nq; Curve *cv; int ncv; Si **x; int nx; size_t left; int form; Fire *f; int nf, capf; int nm[N_COUNT], named; } S;       /* form: which layout variant fitted last. left: bytes that assets may still take */
#define ST ((S *)vm->seq)

/* ---------- reading the chunks (sections 1 and 2) ---------- */
typedef struct { Vm *vm; Gm *g; uint32_t p, end; int bad, form, dry; Blk *mem; size_t took; } Rd;     /* form bits: 1 = short curve points, 2 = no width and height, 4 = short text keys. dry: count only */
static float fin(float x) { return x > -1e9f && x < 1e9f ? x : 0; }
static uint32_t ru(Rd *r) { if (r->bad || r->p > r->end || r->end - r->p < 4) { r->bad = 1; return 0; } r->p += 4; return gm_u32(r->g, r->p - 4); }
static float rf(Rd *r) { uint32_t u = ru(r); float f; memcpy(&f, &u, 4); return fin(f); }
static int rb(Rd *r) { uint32_t u = ru(r); if (u > 1) r->bad = 1; return u == 1; }
static const char *text(Gm *g, uint32_t p) { if (g->bad || p < 4) return ""; const char *s = gm_strptr(g, p); if (g->bad) { g->bad = 0; return ""; } return s; }     /* a damaged name must not stop the game */
static const char *rs(Rd *r) { return text(r->g, ru(r)); }
static int rn(Rd *r, uint32_t size) { uint32_t n = ru(r); if (r->bad || n > (r->end - r->p) / size) { r->bad = 1; return 0; } return (int)n; }     /* size: fewest bytes one item takes in the file */
static void *get(Rd *r, int n, size_t size) {
    S *s = r->vm->seq; size_t b = n * size + sizeof(Blk); if (r->bad || b > s->left) { r->bad = 1; return 0; }
    Blk *k = calloc(1, b); if (!k) { r->bad = 1; return 0; } k->next = r->mem; r->mem = k; r->took += b; s->left -= b; return k + 1;
}
static void drop(Rd *r) { while (r->mem) { Blk *b = r->mem; r->mem = b->next; free(b); } ((S *)r->vm->seq)->left += r->took; r->took = 0; }
static void limits(Chan *c) { float lo = FLT_MAX, hi = -FLT_MAX; for (int i = 0; i < c->n; i++) { lo = fminf(lo, c->p[i].v); hi = fmaxf(hi, c->p[i].v); } c->lo = c->n ? lo : 0; c->range = c->n && hi - lo > 1 ? hi - lo : 1; }
static void rcurve(Rd *r, Curve *c, int named) {                /* section 1 */
    const char *nm = named ? rs(r) : ""; ru(r); int n = rn(r, 16); if (!r->dry) { c->name = nm; c->ch = get(r, n, sizeof(Chan)); if (r->bad) return; c->n = n; c->state = 1; }
    for (int i = 0; i < n && !r->bad; i++) {
        Chan h = { 0 }; h.name = rs(r); h.type = (int)ru(r); h.iter = (int)ru(r); if ((uint32_t)h.type > 2) r->bad = 1; if (h.iter < 1) h.iter = 1; if (h.iter > 1024) h.iter = 1024;
        int sz = r->form & 1 ? 12 : 24, k = rn(r, sz); if (r->dry) { r->p += (uint32_t)(k * sz); continue; }
        h.p = get(r, k, sizeof(Pt)); if (r->bad) return; h.n = k; for (int j = 0; j < k; j++) { h.p[j].x = rf(r); h.p[j].v = rf(r); if (sz == 12) ru(r); else for (int m = 0; m < 4; m++) h.p[j].h[m] = rf(r); }
        limits(&h); c->ch[i] = h;
    }
}
static uint32_t entry(Vm *vm, const char *nm, int i, uint32_t *end, uint32_t *next, int *count) {      /* item i of a chunk: version 1, then a list of pointers. next: where the item after it starts */
    Gm *g = vm->g; const Chunk *c = gm_chunk(g, nm); if (count) *count = 0; if (!c || c->len < 8 || c->off > g->n || c->len > g->n - c->off) return 0;
    uint32_t p = (c->off + 3) & ~3u, e = c->off + c->len; if (e - p < 8 || gm_u32(g, p) != 1) return 0; uint32_t n = gm_u32(g, p + 4); if (n > (e - p - 8) / 4) return 0; if (count) { *count = (int)n; return 0; }
    if (i < 0 || (uint32_t)i >= n) return 0; uint32_t at = gm_u32(g, p + 8 + 4*(uint32_t)i); if (at < p + 8 || at >= e) return 0;
    *end = *next = e; for (uint32_t k = 0; k < n && n < 5000; k++) { uint32_t q = gm_u32(g, p + 8 + 4*k); if (q > at && q < *next) *next = q; } return at;
}
static S *st(Vm *vm);
static Curve *curve(Vm *vm, int i) {
    S *s = st(vm); if (i < 0 || i >= s->ncv) return 0; Curve *c = &s->cv[i]; if (c->state) return c->state == 1 ? c : 0; c->state = 2; uint32_t end, next, at = entry(vm, "ACRV", i, &end, &next, 0); if (!at) return 0;
    for (int k = 0; k < 4; k++) { Rd r = { .vm = vm, .g = vm->g, .p = at, .end = next, .form = k & 1 }; Curve t = { 0 }; rcurve(&r, &t, 1); if (!r.bad && (k > 1 || next - r.p < 16)) { *c = t; return c; } drop(&r); }      /* first the layout that fills the space, then any that fits */
    return 0;
}
static int bykey(const void *a, const void *b) { const Key *x = a, *y = b; return x->ch != y->ch ? (x->ch < y->ch ? -1 : 1) : x->at < y->at ? -1 : x->at > y->at; }
static int inline_curve(int kind) { return kind == K_REAL || kind == K_COLOR || kind == K_FX; }
static void rkeys(Rd *r, Track *t) {                            /* section 2.3: once to count, once to keep */
    r->p = (r->p + 3) & ~3u; if (inline_curve(t->kind)) t->lerp = ru(r) == 1; uint32_t p0 = r->p; int dry = r->dry, total = 0;
    for (int pass = 0; pass < (dry ? 1 : 2) && !r->bad; pass++) {
        if (pass) { t->k = get(r, total, sizeof(Key)); if (r->bad) return; r->p = p0; } r->dry = !pass; int n = rn(r, 20);
        for (int i = 0; i < n && !r->bad; i++) {
            Key b = { 0 }; b.at = rf(r); b.len = rf(r); b.stretch = (uint8_t)rb(r); int off = rb(r), nc = rn(r, 8);
            for (int c = 0; c < nc && !r->bad; c++) {
                Key k = b; k.ch = (int)ru(r);
                if (t->kind == K_REAL || t->kind == K_FX) k.v.f = rf(r); else if (t->kind == K_STRING) k.v.s = rs(r); else if (t->kind == K_TEXT) { k.v.s = rs(r); k.wrap = (uint8_t)rb(r); uint32_t al = ru(r), f = ru(r); k.align = (uint8_t)((al & 3) | (al >> 8 & 3) << 2); k.font = f < 255 ? (uint8_t)f : 255; if (!(r->form & 4)) { ru(r); if (ru(r) > 9) r->bad = 1; } }
                else k.v.i = (int32_t)ru(r);
                if (t->kind == K_AUDIO) { ru(r); k.wrap = ru(r) == 1; }
                if (inline_curve(t->kind)) { if (rb(r)) { if (ru(r) != 0xFFFFFFFFu) r->bad = 1; if (pass) { k.cv = get(r, 1, sizeof(Curve)); if (r->bad) return; } rcurve(r, k.cv, 0); } else { int id = (int)ru(r); if (pass && id >= 0) k.cv = curve(r->vm, id); } }
                if (!pass) total += !off; else if (!off && !r->bad && t->nk < total) t->k[t->nk++] = k;
            }
        }
    }
    r->dry = dry; if (t->nk > 1) qsort(t->k, (size_t)t->nk, sizeof(Key), bykey);
}
static int kindof(const char *m) {
    static const struct { const char *n; int k; } T[] = { {"GMGraphicTrack",K_GRAPHIC},{"GMAudioTrack",K_AUDIO},{"GMRealTrack",K_REAL},{"GMColourTrack",K_COLOR},{"GMBoolTrack",K_BOOL},{"GMStringTrack",K_STRING},{"GMSequenceTrack",K_SEQ},{"GMClipMaskTrack",K_CLIP},{"GMGroupTrack",K_GROUP},{"GMSpriteFramesTrack",K_FRAMES},{"GMInstanceTrack",K_INST},{"GMTextTrack",K_TEXT},{"GMParticleTrack",K_PART},{"GMAudioEffectTrack",K_FX} };
    for (size_t i = 0; i < sizeof T / sizeof *T; i++) if (!strcmp(m, T[i].n)) return T[i].k; return -1;
}
static void rtrack(Rd *r, Seq *q, Track *t, int depth) {        /* section 2.2 */
    int kind = kindof(rs(r)); if (kind < 0 || depth > 24) { r->bad = 1; return; } t->kind = (uint8_t)kind; t->name = rs(r); t->builtin = (int)ru(r); t->keep = ru(r) & 1; t->create = (uint8_t)rb(r);
    int tags = rn(r, 4), own = rn(r, 4), subs = rn(r, 4); if (r->bad || (uint32_t)tags > (r->end - r->p) / 4) { r->bad = 1; return; } r->p += 4 * (uint32_t)tags;
    for (int i = 0; i < own && !r->bad; i++) { if (strcmp(rs(r), "GMAnimCurve")) r->bad = 1; int d = r->dry; r->dry = 1; rcurve(r, 0, 1); r->dry = d; }       /* the keys hold their own copies */
    if (subs) { if ((uint32_t)subs > (r->end - r->p) / 32) r->bad = 1; t->sub = get(r, subs, sizeof(Track)); if (r->bad) return; t->nsub = subs; for (int i = 0; i < subs && !r->bad; i++) rtrack(r, q, &t->sub[i], depth + 1); }
    if (kind != K_GROUP && kind != K_CLIP && !r->bad) rkeys(r, t); if (kind == K_AUDIO || kind == K_INST || kind == K_SEQ) q->live = 1;
}
static Ev *revents(Rd *r, int *out) {                           /* messages or moments: keys whose channels hold lists of strings */
    uint32_t p0 = r->p; Ev *e = 0; int total = 0, k = 0;
    for (int pass = 0; pass < 2 && !r->bad; pass++) {
        if (pass) { if (!total) break; e = get(r, total, sizeof(Ev)); if (r->bad) return 0; r->p = p0; } int n = rn(r, 20);
        for (int i = 0; i < n && !r->bad; i++) { float at = rf(r); rf(r); rb(r); int off = rb(r), nc = rn(r, 8); for (int c = 0; c < nc && !r->bad; c++) { ru(r); int ns = rn(r, 4); for (int j = 0; j < ns; j++) { const char *s = rs(r); if (off) continue; if (!pass) total++; else if (k < total) e[k++] = (Ev){ at, s }; } } }
    }
    *out = k; return e;
}
static void rseq(Rd *r, Seq *q) {                               /* section 2.1 */
    q->name = rs(r); q->mode = (int)ru(r); q->speed = rf(r); q->unit = (int)ru(r); q->len = rf(r); q->ox = (float)(int)ru(r); q->oy = (float)(int)ru(r); q->vol = rf(r); if (!(r->form & 2)) { rf(r); rf(r); }
    if ((uint32_t)q->mode > 2 || (uint32_t)q->unit > 1 || q->len < 0) r->bad = 1; q->ox = fin(q->ox); q->oy = fin(q->oy); q->msg = revents(r, &q->nmsg);
    int n = rn(r, 32); q->t = get(r, n, sizeof(Track)); if (r->bad) return; q->nt = n; for (int i = 0; i < n && !r->bad; i++) rtrack(r, q, &q->t[i], 0);
    n = rn(r, 8); if (!r->bad) r->p += 8 * (uint32_t)n; q->mom = revents(r, &q->nmom);
}
static S *st(Vm *vm) {
    if (vm->seq) return vm->seq; S *s = calloc(1, sizeof *s); if (!s) vm_err(vm, "out of memory"); vm->seq = s; const Chunk *a = gm_chunk(vm->g, "SEQN"), *b = gm_chunk(vm->g, "ACRV"); s->left = 4096 + 12 * ((a ? (size_t)a->len : 0) + (b ? b->len : 0)); s->form = 6;
    entry(vm, "SEQN", 0, 0, 0, &s->nq); entry(vm, "ACRV", 0, 0, 0, &s->ncv); s->q = calloc((size_t)s->nq + 1, sizeof(Seq)); s->cv = calloc((size_t)s->ncv + 1, sizeof(Curve)); if (!s->q || !s->cv) vm_err(vm, "out of memory"); return s;
}
static Seq *seq(Vm *vm, int i) {                                /* 0 = no such sequence. A damaged one exists, but is empty */
    S *s = st(vm); if (i < 0 || i >= s->nq) return 0; Seq *q = &s->q[i]; if (q->state) return q; uint32_t end, next, at = entry(vm, "SEQN", i, &end, &next, 0);
    for (int k = 0; k < 16 && at; k++) {                        /* the version in the file cannot be trusted, so try the layouts */
        int form = (k & 7) ^ s->form; Rd r = { .vm = vm, .g = vm->g, .p = at, .end = next, .form = form }; Seq t = { 0 }; rseq(&r, &t);
        if (!r.bad && (k > 7 || next - r.p < 16)) { t.state = 1; *q = t; s->form = form; return q; } drop(&r);
    }
    memset(q, 0, sizeof *q); q->state = 1; q->name = ""; q->vol = 1; return q;
}

/* ---------- curves (section 1.2) ---------- */
static float knot(float ax, float ay, float bx, float by) { float d = (bx-ax)*(bx-ax) + (by-ay)*(by-ay); return sqrtf(sqrtf(d > 0 ? d : 0.0001f)); }
static float mix(float a, float b, float t0, float t1, float t) { return t1 > t0 ? a + (b - a) * (t - t0) / (t1 - t0) : a; }
static float chan_at(const Chan *c, float x) {
    int n = c->n; const Pt *p = c->p; if (n < 1) return 0; if (!(x > 0)) x = 0; if (x > 1) x = 1; if (n == 1 || x <= p[0].x) return p[0].v; if (x >= p[n-1].x) return p[n-1].v;
    int lo = 0, hi = n - 1; while (hi - lo > 1) { int m = (lo + hi) / 2; if (p[m].x <= x) lo = m; else hi = m; }
    const Pt *a = &p[lo], *b = a + 1; if (!c->type) return mix(a->v, b->v, a->x, b->x, x);
    /* the curve is made of straight pieces, as in GameMaker: find the piece by halving, without keeping a table */
    int N = c->type == 2 ? 2 * c->iter : c->iter, k0 = 0, k1 = N; float X[4], Y[4], t[4] = { 0 }, x0 = a->x, y0 = a->v, x1 = b->x, y1 = b->v;
    if (c->type == 2) { X[0] = a->x; Y[0] = a->v; X[1] = a->x + a->h[2]; Y[1] = a->v + a->h[3]; X[2] = b->x + b->h[0]; Y[2] = b->v + b->h[1]; X[3] = b->x; Y[3] = b->v; }
    else { for (int i = 0; i < 4; i++) { int j = lo - 1 + i; if (j < 0) j = 0; if (j >= n) j = n - 1; X[i] = p[j].x; Y[i] = (p[j].v - c->lo) / c->range; } for (int i = 1; i < 4; i++) t[i] = t[i-1] + knot(X[i-1], Y[i-1], X[i], Y[i]); }
    while (k1 - k0 > 1) {
        int m = (k0 + k1) / 2; float u = (float)m / N, xx, yy;
        if (c->type == 2) { float w = 1 - u, c0 = w*w*w, c1 = 3*w*w*u, c2 = 3*w*u*u, c3 = u*u*u; xx = c0*X[0] + c1*X[1] + c2*X[2] + c3*X[3]; yy = c0*Y[0] + c1*Y[1] + c2*Y[2] + c3*Y[3]; }
        else {
            float T = t[1] + (t[2] - t[1]) * u, q[2]; for (int d = 0; d < 2; d++) { const float *P = d ? Y : X; float a1 = mix(P[0], P[1], t[0], t[1], T), a2 = mix(P[1], P[2], t[1], t[2], T), a3 = mix(P[2], P[3], t[2], t[3], T), b1 = mix(a1, a2, t[0], t[2], T), b2 = mix(a2, a3, t[1], t[3], T); q[d] = mix(b1, b2, t[1], t[2], T); }
            xx = fmaxf(X[1], fminf(X[2], q[0])); yy = q[1] * c->range + c->lo;
        }
        if (xx <= x) { k0 = m; x0 = xx; y0 = yy; } else { k1 = m; x1 = xx; y1 = yy; }
    }
    return mix(y0, y1, x0, x1, x);
}

/* ---------- keys at a time (section 3.2) ---------- */
static int before(const Track *t, int ch, float h) { int a = 0, b = t->nk; while (a < b) { int m = (a + b) / 2; const Key *k = &t->k[m]; if (k->ch < ch || (k->ch == ch && k->at <= h)) a = m + 1; else b = m; } return a - 1; }     /* last key at or before h; its channel can be a lower one */
#define SAME(i) ((i) >= 0 && (i) < t->nk && t->k[i].ch == ch)
static float klen(const Seq *q, const Track *t, int i) { const Key *k = &t->k[i]; int ch = k->ch; return !k->stretch ? k->len : SAME(i + 1) ? t->k[i+1].at - k->at : fmaxf(q->len + 1 - k->at, 0); }
static const Key *active(const Seq *q, const Track *t, int ch, float h) {      /* the key that is on at time h */
    int i = before(t, ch, h); if (!SAME(i)) return 0; const Key *k = &t->k[i]; float e = k->at + klen(q, t, i); return h < e || (h >= q->len && e >= q->len && !SAME(i + 1)) ? k : 0;
}
static float keyval(const Key *k, int ch, int comp, float u) {     /* comp: 0 to 3 = alpha, red, green, blue; -1 = a number */
    if (k->cv && k->cv->n) { int c = comp >= 0 ? comp : ch; if (comp >= 0 && c >= k->cv->n) return 1; if (c >= k->cv->n) c = k->cv->n - 1; if (c < 0) c = 0; return chan_at(&k->cv->ch[c], u); }
    if (comp < 0) return k->v.f; static const uint8_t sh[4] = { 24, 0, 8, 16 }; return (float)((uint32_t)k->v.i >> sh[comp] & 255) * (1 / 255.0f);
}
static float value(const Seq *q, const Track *t, int ch, int comp, float h, float none) {
    int i = before(t, ch, h); if (!SAME(i)) return SAME(i + 1) ? keyval(&t->k[i+1], ch, comp, 0) : none;
    const Key *k = &t->k[i], *x = SAME(i + 1) ? k + 1 : 0; float l = klen(q, t, i), e = k->at; if (l > 1 || k->cv) e += l; if (comp >= 0 && l > 1 && !k->cv) e -= 1;      /* a value is held to the end of its key, one frame less for colours */
    if (h < e || (h == e && !x)) return keyval(k, ch, comp, l > 0 ? (h - k->at) / l : 0); float v = keyval(k, ch, comp, 1);
    return x && t->lerp ? mix(v, keyval(x, ch, comp, 0), e, x->at, h) : v;
}

/* ---------- walking the tracks (section 3.3) ---------- */
typedef struct { float a, b, c, d, x, y; } Mat;                 /* X = a px + c py + x, Y = b px + d py + y */
typedef struct { Mat m; float mul[4], add[4], gain, pitch, ix; int jump, tinted; } Node;      /* colours: red, green, blue, alpha */
typedef struct { float x, y, xs, ys, rot, ox, oy, ix, gain, pitch, fw, fh, sep, mul[4], add[4]; const Track *spd; uint32_t set; } Par;
enum { DRAW, STEP, MAKE };
typedef struct { Vm *vm; Gfx *G; Si *x; int si, mode, budget, layer, depth; float fps, eb[4]; } Ctx;
static Mat place(const Mat *m, float x, float y, float xs, float ys, float rot, float ox, float oy) {      /* origin, scale, turn, move, then m */
    float cs = 1, sn = 0; if (rot) { cs = cosf(rot * (float)DEG); sn = sinf(rot * (float)DEG); } float a = xs*cs, b = -xs*sn, c = ys*sn, d = ys*cs; x -= a*ox + c*oy; y -= b*ox + d*oy;
    return (Mat){ m->a*a + m->c*b, m->b*a + m->d*b, m->a*c + m->c*d, m->b*c + m->d*d, m->a*x + m->c*y + m->x, m->b*x + m->d*y + m->y };
}
static void apart(const Mat *m, float *xs, float *ys, float *rot) {        /* back to scales and an angle. A slant, from uneven scales above a turn, is lost */
    if (m->b == 0 && m->c == 0) { *xs = m->a; *ys = m->d; *rot = 0; return; } *xs = sqrtf(m->a*m->a + m->b*m->b); *rot = atan2f(-m->b, m->a) / (float)DEG; *ys = *xs > 0 ? (m->a*m->d - m->b*m->c) / *xs : 0; if (*xs == 0) { *ys = sqrtf(m->c*m->c + m->d*m->d); *rot = atan2f(m->c, m->d) / (float)DEG; }
}
static void params(const Seq *q, const Track *t, float h, Par *p) {
    *p = (Par){ .xs = 1, .ys = 1, .gain = 1, .pitch = 1, .sep = -1, .mul = { 1, 1, 1, 1 } };
    for (int i = 0; i < t->nsub; i++) {
        const Track *s = &t->sub[i]; if ((s->kind != K_REAL && s->kind != K_COLOR) || !s->nk || s->builtin < 0 || s->builtin > 31) continue; uint32_t bit = 1u << s->builtin; if (s->create && p->set & bit) continue; p->set |= bit;       /* a creation track only fills what nothing else sets */
#define V(ch, none) value(q, s, ch, -1, h, none)
        if (s->kind == K_COLOR) { float *o = s->builtin == P_MUL ? p->mul : s->builtin == P_ADD ? p->add : 0; if (o) for (int k = 0; k < 4; k++) o[k] = value(q, s, 0, (k + 1) & 3, h, 1); continue; }
        switch (s->builtin) {
        case P_GAIN: p->gain = V(0, 1); break; case P_PITCH: p->pitch = V(0, 1); break; case P_ROT: p->rot = V(0, 0); break; case P_POS: p->x = V(0, 0); p->y = V(1, 0); break; case P_SCALE: p->xs = V(0, 1); p->ys = V(1, 1); break;
        case P_ORIGIN: p->ox = V(0, 0); p->oy = V(1, 0); break; case P_SPEED: p->spd = s; break; case P_INDEX: p->ix = V(0, 0); break; case P_FRAME: p->fw = V(0, 0); p->fh = V(1, 0); break; case P_LINE: p->sep = V(0, -1); break;
        }
#undef V
    }
}
static float perstep(float speed, int unit, float fps) { return unit ? speed : speed / fps; }      /* unit 0: frames per second */
static int wrap(const Seq *q, float *p, float *dir, int *fin_) {           /* section 3.1. returns 1 when an end was passed */
    float L = q->len, x = *p; *fin_ = 0;
    if (q->mode == 0) { if (x <= 0) { *p = 0; if (*dir < 0) return *fin_ = 1; } if (x >= L) { *p = L; if (*dir > 0) return *fin_ = 1; } return 0; }
    if (x >= 0 && x < L) return 0; if (!(L > 0)) { *p = 0; return 1; }
    if (q->mode == 1) { x = fmodf(x, L); *p = x < 0 ? x + L : x; if (*p >= L) *p = 0; return 1; }
    x = fmodf(fabsf(x), 2 * L); if (x >= L) { *p = 2 * L - x; *dir = -1; } else { *p = x; *dir = 1; } return 1;
}
static void fire1(Ctx *c, const Ev *e, int n, float a, float b, int closed, int back, int moment) {       /* keys in [a, b), or [a, b] when closed */
    S *s = c->vm->seq; for (int i = 0; i < n; i++) {
        const Ev *k = &e[back ? n - 1 - i : i]; if (!(k->at >= a) || !(k->at < b || (closed && k->at == b)) || s->nf >= 1000) continue;
        if (s->nf == s->capf) { Fire *f = realloc(s->f, (size_t)(s->capf + 16) * sizeof *f); if (!f) return; s->f = f; s->capf += 16; } s->f[s->nf++] = (Fire){ c->si, c->x->el, moment, k->s };
    }
}
static void fire(Ctx *c, const Seq *q, float last, float dir0, float head, float dir, int wrapped) {
    for (int m = 0; m < 2; m++) {
        const Ev *e = m ? q->mom : q->msg; int n = m ? q->nmom : q->nmsg; if (!n) continue; int back = dir0 < 0;
        if (!wrapped) { if (back) fire1(c, e, n, head, last, 0, 1, m); else fire1(c, e, n, last, head, 0, 0, m); continue; }
        if (back) fire1(c, e, n, 0, last, 0, 1, m); else fire1(c, e, n, last, q->len, 1, 0, m);
        if (q->mode == 1) { if (back) fire1(c, e, n, head, q->len, 1, 1, m); else fire1(c, e, n, 0, head, 0, 0, m); }
        else if (q->mode == 2) { if (dir < 0) fire1(c, e, n, head, q->len, 0, 1, m); else fire1(c, e, n, 0, head, 0, 0, m); }
    }
}
static Val bcall(Vm *vm, const char *f, int n, Val *a) { int i = vm_builtin_find(f); return i < 0 ? V_U : vm_builtin_call(vm, i, n, a); }
static Ent *ent(Si *x, const Key *k, uint32_t path) { for (int i = 0; i < x->nen; i++) if (x->en[i].k == k && x->en[i].path == path) return &x->en[i]; return 0; }
static Ent *newent(Vm *vm, Si *x, const Key *k, uint32_t path, int kind) { if (x->nen >= 256) return 0; Ent *e = realloc(x->en, (size_t)(x->nen + 1) * sizeof *e); if (!e) vm_err(vm, "out of memory"); x->en = e; e += x->nen++; *e = (Ent){ .k = k, .path = path, .id = -1, .gain = -1, .pitch = -1, .kind = (uint8_t)kind }; return e; }
static Obj *inst_struct(Vm *, int si);
static void hold(Vm *vm, int id, int si) { Obj *o = inst_find(vm, id); if (!o) return; o->inseq = 1; SETV(in_sequence, 1); Obj *p = inst_struct(vm, si); o->bv[I_sequence_instance] = v_obj(p); }
static void letgo(Vm *vm, int id) { Obj *o = id >= ID0 && id - ID0 < vm->nbyid ? vm->byid[id - ID0] : 0; if (o) { o->inseq = 0; SETV(in_sequence, 0); o->bv[I_sequence_instance] = V_U; } }
static void make_instance(Ctx *c, const Key *k, uint32_t path) {
    Vm *vm = c->vm; Si *x = c->x; int obj = k->v.i; Ent *e; if (obj < 0 || obj >= vm->g->nobj || ent(x, k, path) || !(e = newent(vm, x, k, path, K_INST))) return;
    for (int i = 0; i < x->nov; i++) if (x->ov[i].obj == obj && inst_find(vm, x->ov[i].id)) { e->id = x->ov[i].id; hold(vm, e->id, c->si); return; }
    Obj *o = inst_new(vm, obj, 0, 0, c->depth, -1); SETV(layer, c->layer); e->id = o->iid; e->own = 1; hold(vm, o->iid, c->si); vm_create(vm, o, -1, -1);
}
static void hush(Vm *vm, Si *x) { int n = 0; for (int i = 0; i < x->nen; i++) { if (x->en[i].kind != K_AUDIO) { x->en[n++] = x->en[i]; continue; } if (x->en[i].id >= 0) { Val a = v_i32(x->en[i].id); bcall(vm, "audio_stop_sound", 1, &a); } } x->nen = n; }
static void sound(Ctx *c, const Seq *q, const Key *k, float h, uint32_t path, const Node *n, float rate) {
    Vm *vm = c->vm; Ent *e = ent(c->x, k, path); float g = fmaxf(0, n->gain * q->vol), p = n->pitch;
    if (e && n->jump) { if (e->id >= 0) { Val a = v_i32(e->id); bcall(vm, "audio_stop_sound", 1, &a); } e->id = -1; e->gain = -1; } else if (e && (e->id >= 0 || e->gain >= 0)) goto level;
    if (!e && !(e = newent(vm, c->x, k, path, K_AUDIO))) return;
    { float off = rate > 0 && h - k->at > rate ? (h - k->at) / (rate * c->fps) : -1; Val a[6] = { v_i32(k->v.i), v_i32(0), v_bool(k->wrap), v_real(g), off >= 0 ? v_real(off) : V_U, v_real(p) }; if (k->v.i >= 0) e->id = (int)v_int(vm, bcall(vm, "audio_play_sound", 6, a)); e->gain = g; e->pitch = p; }
level: e->seen = 1; if (e->id < 0) return;
    if (g != e->gain) { Val a[3] = { v_i32(e->id), v_real(g), v_i32(0) }; bcall(vm, "audio_sound_gain", 3, a); e->gain = g; } if (p != e->pitch) { Val a[2] = { v_i32(e->id), v_real(p) }; bcall(vm, "audio_sound_pitch", 2, a); e->pitch = p; }
}
static uint32_t tint(const Ctx *c, const Node *n, float *alpha) {
    uint32_t col = 0; for (int i = 0; i < 3; i++) { float v = (n->mul[i] + n->add[i]) * c->eb[i]; col |= (uint32_t)(fmaxf(0, fminf(1, v)) * 255 + 0.5f) << 8 * i; } *alpha = fmaxf(0, fminf(1, (n->mul[3] + n->add[3]) * c->eb[3])); return col;
}
static float frame_at(Ctx *c, const Seq *q, const Track *t, const Key *k, const Par *p, const Node *n, float h) {
    Sprite *s = &c->vm->g->spr[k->v.i]; if (s->nframes < 2) return 0; if (p->set >> P_INDEX & 1) return fmaxf(0, fminf((float)(s->nframes - 1), floorf(n->ix)));
    float rel = fmaxf(0, fminf(h - k->at, klen(q, t, (int)(k - t->k)))), r = perstep(q->speed, q->unit, c->fps);
    if (p->spd) { int m = rel > 64 ? 64 : (int)ceilf(rel); float d = m ? rel / m : 0, sum = 0; for (int i = 0; i < m; i++) sum += d * value(q, p->spd, 0, -1, k->at + (i + 0.5f) * d, 1); rel = sum; }       /* distance = sum of the speeds so far */
    float f = r != 0 ? rel * fabsf(perstep(s->speed, s->speed_unit, c->fps) / r) : 0; f = fmodf(f, (float)s->nframes); return f < 0 ? f + s->nframes : f;
}
static void move_instance(Ctx *c, int id, const Par *p, const Node *n) {
    Vm *vm = c->vm; Obj *o = inst_find(vm, id); if (!o) return; float xs, ys, rot; apart(&n->m, &xs, &ys, &rot); SETV(x, n->m.x); SETV(y, n->m.y); SETV(image_xscale, xs); SETV(image_yscale, ys); SETV(image_angle, rot);
    if (n->tinted || c->eb[0] < 1 || c->eb[1] < 1 || c->eb[2] < 1 || c->eb[3] < 1) { float al; SETV(image_blend, tint(c, n, &al)); SETV(image_alpha, al); } if (p->spd && p->spd->nk) SETV(image_speed, p->ix); if (p->set >> P_INDEX & 1) SETV(image_index, n->ix);
}
static void draw_text(Ctx *c, const Key *k, const Par *p, const Node *n) {
    Gfx *G = c->G; int f = G->fnt, ha = G->hal, va = G->val; float al, xs, ys, rot; uint32_t col = tint(c, n, &al); if (!(al > 0)) return; apart(&n->m, &xs, &ys, &rot);
    G->fnt = k->font == 255 ? -1 : k->font; G->hal = (k->align & 3) % 3; G->val = (k->align >> 2) % 3; float fx = p->fw > 0 ? p->fw * G->hal / 2 : 0, fy = p->fh > 0 ? p->fh * G->val / 2 : 0;       /* the frame is the box that the text is aligned in */
    c->vm->ndraw++; gx_text(G, n->m.x + n->m.a*fx + n->m.c*fy, n->m.y + n->m.b*fx + n->m.d*fy, k->v.s, p->sep, k->wrap && p->fw > 0 ? p->fw : 0, xs, ys, rot, col, al); G->fnt = f; G->hal = ha; G->val = va;
}
static void walk(Ctx *c, const Seq *q, const Track *ts, int nt, const Node *up, float h, float last, uint32_t path, int depth) {       /* path: which nested sequence this is */
    Vm *vm = c->vm; if (depth > 32) return;
    for (int i = 0; i < nt; i++) {
        const Track *t = &ts[i]; int kind = t->kind; if (kind != K_GRAPHIC && kind != K_AUDIO && kind != K_SEQ && kind != K_CLIP && kind != K_GROUP && kind != K_INST && kind != K_TEXT) continue; if (--c->budget < 0) return;
        if (c->mode == MAKE) {
            if (kind == K_INST) for (int j = 0; j < t->nk; j++) make_instance(c, &t->k[j], path);
            else if (kind == K_SEQ) for (int j = 0; j < t->nk; j++) { Seq *z = seq(vm, t->k[j].v.i); if (z && z->live) walk(c, z, z->t, z->nt, 0, 0, 0, path * 31 + (uint32_t)(t->k[j].v.i + 1) * 257 + (uint32_t)(i * 7 + j + 1), depth + 4); }
            walk(c, q, t->sub, t->nsub, 0, 0, 0, path, depth + 1); continue;
        }
        if (kind == K_GROUP && t->builtin == P_MASK) continue;                                /* the picture inside a mask is drawn whole */
        Par p; params(q, t, h, &p); Node n = *up; const Key *k = t->nk ? active(q, t, t->k[0].ch, h) : 0; Seq *z = kind == K_SEQ && k ? seq(vm, k->v.i) : 0; int spr = kind == K_GRAPHIC && k && k->v.i >= 0 && k->v.i < vm->g->nspr;
        if (spr) { p.ox += (float)vm->g->spr[k->v.i].ox; p.oy += (float)vm->g->spr[k->v.i].oy; } if (z) { p.ox += z->ox; p.oy += z->oy; }
        n.m = place(&up->m, p.x, p.y, p.xs, p.ys, p.rot, p.ox, p.oy); n.gain *= p.gain; n.pitch *= p.pitch; n.ix += p.ix; if (p.set & (1u << P_MUL | 1u << P_ADD)) { n.tinted = 1; for (int j = 0; j < 4; j++) { n.mul[j] *= p.mul[j]; n.add[j] += p.add[j]; } }
        if (spr && c->mode == DRAW) { float al, xs, ys, rot; uint32_t col = tint(c, &n, &al); if (al > 0) { apart(&n.m, &xs, &ys, &rot); vm->ndraw++; gx_tp(c->G, gx_frame(c->G, k->v.i, frame_at(c, q, t, k, &p, &n, h)), 0, 0, n.m.x, n.m.y, xs, ys, rot, col, al, 0); } }
        else if (kind == K_TEXT && k && c->mode == DRAW) draw_text(c, k, &p, &n);
        else if (kind == K_AUDIO && k && c->mode == STEP) sound(c, q, k, h, path, &n, perstep(fabsf(q->speed * c->x->scale), q->unit, c->fps));
        else if (kind == K_INST) for (int j = 0; j < t->nk; j++) {
            if (active(q, t, t->k[j].ch, h) != &t->k[j]) continue; Ent *e = ent(c->x, &t->k[j], path); if (!e) continue; if (c->mode == STEP) { if (p.spd) { Par w = p; w.ix = value(q, p.spd, 0, -1, h, 1); move_instance(c, e->id, &w, &n); } else move_instance(c, e->id, &p, &n); continue; }
            Obj *o = inst_find(vm, e->id); if (o && o->inseq && R(o, I_visible) > (gm_real)0.5) { if (!vm_event(vm, o, o, 8, 0, o->obj) && R(o, I_sprite_index) >= 0) { vm->ndraw++; draw_self(c->G, o); } }
        }
        else if (z && depth < 24) {                                                            /* section 3.4 */
            float l = klen(q, t, (int)(k - t->k)), r = perstep(q->speed, q->unit, c->fps), f = r != 0 ? perstep(z->speed, z->unit, c->fps) / r : 1, a = up->jump ? 0 : fmaxf(0, fminf(last - k->at, l)) * f, b = fmaxf(0, fminf(h - k->at, l)) * f, d0 = b < a ? -1 : 1, da = z->mode == 2 ? 1 : d0, d1 = da, a1 = a, b1 = b, L = z->len; int e0, e1;
            wrap(z, &a1, &da, &e0); int w = wrap(z, &b1, &d1, &e1); if (z->mode) { if (L > 0) w = floorf(a / L) != floorf(b / L); } else if (w && a1 == b1) w = 0; if (z->mode == 2) { da *= d0; d1 *= d0; }
            if (c->mode == STEP && a != b) fire(c, z, a1, da, b1, d1, w); Node m = n; m.jump |= w && z->mode == 1; walk(c, z, z->t, z->nt, &m, b1, a1, path * 31 + (uint32_t)(k->v.i + 1) * 257 + (uint32_t)(i * 7 + (int)(k - t->k) + 1), depth + 4);
        }
        if (t->nsub) { if (!t->keep) { n.m.x += n.m.a*p.ox + n.m.c*p.oy; n.m.y += n.m.b*p.ox + n.m.d*p.oy; } walk(c, q, t->sub, t->nsub, &n, h, last, path, depth + 1); }
    }
}
static Ctx context(Vm *vm, int si, const Elem *e, float lx, float ly, const Seq *q, Node *n, int mode) {
    float fps = (float)v_num(vm, vm->gv[G_room_speed]); Ctx c = { .vm = vm, .G = GX, .x = ST->x[si], .si = si, .mode = mode, .budget = 20000, .fps = fps >= 1 ? fps : 60, .eb = { (e->color & 255) / 255.0f, (e->color >> 8 & 255) / 255.0f, (e->color >> 16 & 255) / 255.0f, e->alpha } };
    static const Mat one = { 1, 0, 0, 1, 0, 0 }; *n = (Node){ .mul = { 1, 1, 1, 1 }, .gain = 1, .pitch = 1 }; n->m = place(&one, lx + e->x, ly + e->y, e->xs, e->ys, e->rot, q->ox, q->oy); return c;
}

/* ---------- structs that scripts see ---------- */
static void names(Vm *vm) { S *s = st(vm); if (s->named) return; for (int i = 0; i < N_COUNT; i++) { Val a = v_str(str_new(vm, NAMES[i], strlen(NAMES[i]))); s->nm[i] = (int)v_int(vm, bcall(vm, "variable_get_hash", 1, &a)); } s->named = 1; }
static void put(Vm *vm, Obj *o, int n, Val v) { v.sz = 16; if (v.t == V_I32) { v = v_real((gm_real)v.u.i); v.sz = 16; } *map_put(&o->m, ST->nm[n]) = v; }
#define PUT(n, v) put(vm, o, N_##n, v)
#define PUTN(n, x) put(vm, o, N_##n, v_real((gm_real)(x)))
static Val str(Vm *vm, const char *s) { return v_str(str_new(vm, s ? s : "", s ? strlen(s) : 0)); }
static float num(Vm *vm, Obj *o, int n, float old) { Val *v = map_get(&o->m, ST->nm[n]); return !v ? old : v->t == V_REAL ? fin((float)v->u.r) : v->t == V_I32 || v->t == V_BOOL ? (float)v->u.i : v->t == V_I64 ? fin((float)v->u.l) : old; }
enum { T_SEQ = 1, T_CURVE, T_CHAN, T_INST };                    /* a struct of ours says in iid what it stands for: kind << 28 | number */
static int tag(Val v, int kind) { return v.t == V_OBJ && !v.u.o->is_inst && v.u.o->iid >> 28 == kind ? v.u.o->iid & 0xFFFFFFF : -1; }
static Arr *list(Vm *vm, int n) { Arr *a = arr_new(vm, n); a->owned = 1; return a; }
static Val tracks(Vm *vm, const Track *t, int n) {
    Arr *a = list(vm, n); for (int i = 0; i < n; i++) { Obj *o = obj_new(vm); a->v[i] = v_obj(o); a->v[i].sz = 16; PUT(name, str(vm, t[i].name)); PUTN(type, t[i].kind); PUT(visible, v_bool(1)); PUT(enabled, v_bool(1)); PUT(tracks, tracks(vm, t[i].sub, t[i].nsub)); } return v_arr(a);
}
static Obj *seq_struct(Vm *vm, int i) {
    Seq *q = seq(vm, i); if (!q) return 0; if (q->o) return q->o; names(vm); Obj *o = q->o = obj_new(vm); o->iid = T_SEQ << 28 | i;
    PUT(name, str(vm, q->name)); PUTN(loopmode, q->mode); PUTN(playbackSpeed, q->speed); PUTN(playbackSpeedType, q->unit); PUTN(length, q->len); PUTN(volume, q->vol); PUTN(xorigin, q->ox); PUTN(yorigin, q->oy); PUT(tracks, tracks(vm, q->t, q->nt)); return o;
}
static void seq_pull(Vm *vm, Seq *q) {                          /* scripts may have changed the struct */
    Obj *o = q->o; if (!o) return; int m = (int)num(vm, o, N_loopmode, (float)q->mode); if (m >= 0 && m < 3) q->mode = m; m = (int)num(vm, o, N_playbackSpeedType, (float)q->unit); if (m == 0 || m == 1) q->unit = m;
    q->speed = num(vm, o, N_playbackSpeed, q->speed); q->len = fmaxf(0, num(vm, o, N_length, q->len)); q->vol = fmaxf(0, num(vm, o, N_volume, q->vol)); q->ox = num(vm, o, N_xorigin, q->ox); q->oy = num(vm, o, N_yorigin, q->oy);
}
static void push(Vm *vm, Si *x) { Obj *o = x->o; if (!o) return; PUTN(headPosition, x->head); PUTN(headDirection, x->dir); PUTN(speedScale, x->scale); PUT(paused, v_bool(x->paused)); PUT(finished, v_bool(x->fin)); }
static void pull(Vm *vm, Si *x) {
    Obj *o = x->o; if (!o) return; float h = num(vm, o, N_headPosition, x->head); if (h != x->head) x->head = x->last = h; h = num(vm, o, N_headDirection, x->dir); x->dir = h < 0 ? -1 : 1; x->scale = num(vm, o, N_speedScale, x->scale);
    Val *v = map_get(&o->m, ST->nm[N_sequence]); int i = v ? tag(*v, T_SEQ) : -1; if (i >= 0 && i < ST->nq) x->seq = i;
}
static Obj *inst_struct(Vm *vm, int si) {
    Si *x = ST->x[si]; if (x->o) return x->o; names(vm); Obj *o = x->o = obj_new(vm); if (x->el < 1 << 28) o->iid = T_INST << 28 | x->el;
    PUTN(elementID, x->el); PUT(activeTracks, v_arr(list(vm, 0))); Obj *q = seq_struct(vm, x->seq); PUT(sequence, q ? v_obj(q) : V_U); push(vm, x); return o;
}
static void event(Vm *vm, int si, int n) {                      /* a script put on the sequence struct as event_step and so on */
    S *s = ST; Si *x = s->x[si]; if (!s->named || x->seq < 0 || !s->q[x->seq].o) return; Val *v = map_get(&s->q[x->seq].o->m, s->nm[n]); if (!v || v->t != V_FUNC) return; Method *m = v->u.f->base; Obj *o = inst_struct(vm, si); vm_call(vm, m, o, o, 0, 0);
}
static Obj *curve_struct(Vm *vm, int i) {
    Curve *k = curve(vm, i); if (!k) return 0; if (k->o) return k->o; names(vm); Obj *o = k->o = obj_new(vm); o->iid = T_CURVE << 28 | i; PUT(name, str(vm, k->name)); Arr *a = list(vm, k->n); PUT(channels, v_arr(a));
    for (int j = 0; j < k->n; j++) {
        Chan *h = &k->ch[j]; o = obj_new(vm); if (i < 1 << 16 && j < 1 << 12) o->iid = T_CHAN << 28 | i << 12 | j; a->v[j] = v_obj(o); a->v[j].sz = 16; PUT(name, str(vm, h->name)); PUTN(type, h->type); PUTN(iterations, h->iter); Arr *p = list(vm, h->n); PUT(points, v_arr(p));
        for (int m = 0; m < h->n; m++) { o = obj_new(vm); p->v[m] = v_obj(o); p->v[m].sz = 16; PUTN(posx, h->p[m].x); PUTN(value, h->p[m].v); }
    }
    return k->o;
}
void seq_mark(Vm *vm) {
    S *s = ST; if (!s) return; Val v; for (int i = 0; i < s->nq; i++) if (s->q[i].o) { v = v_obj(s->q[i].o); vm_markv(&v); } for (int i = 0; i < s->ncv; i++) if (s->cv[i].o) { v = v_obj(s->cv[i].o); vm_markv(&v); } for (int i = 0; i < s->nx; i++) if (s->x[i] && s->x[i]->o) { v = v_obj(s->x[i]->o); vm_markv(&v); }
}

/* ---------- sequences on layers ---------- */
int seq_make(Vm *vm, int el, int i, float head, float scale) {     /* returns the number kept in Elem.back, -1 = none */
    S *s = st(vm); Seq *q = seq(vm, i); if (!q) return -1; int k = 0; while (k < s->nx && s->x[k]) k++;
    if (k == s->nx) { Si **p = realloc(s->x, (size_t)(k + 8) * sizeof *p); if (!p) vm_err(vm, "out of memory"); memset(p + k, 0, 8 * sizeof *p); s->x = p; s->nx = k + 8; }
    Si *x = s->x[k] = calloc(1, sizeof *x); if (!x) vm_err(vm, "out of memory"); x->el = el; x->seq = i; x->head = x->last = fmaxf(0, fminf(fin(head), q->len)); x->scale = fin(scale); x->dir = 1; x->seen = 1; return k;
}
static void release(Vm *vm, int si, int events) {
    Si *x = ST->x[si]; if (events) { event(vm, si, N_event_destroy); event(vm, si, N_event_clean_up); } hush(vm, x); ST->x[si] = 0;
    for (int i = 0; i < x->nen; i++) { Ent e = x->en[i]; if (e.id < ID0) continue; if (e.own && events && inst_find(vm, e.id)) { Val a = v_i32(e.id); bcall(vm, "instance_destroy", 1, &a); } else letgo(vm, e.id); }
    free(x->en); free(x->ov); free(x);
}
static void purge(Vm *vm) { for (int i = 0; i < ST->nx; i++) if (ST->x[i] && ST->x[i]->dead) release(vm, i, 1); }
void seq_room(Vm *vm) { S *s = ST; if (s) for (int i = 0; i < s->nx; i++) if (s->x[i] && !s->x[i]->away) release(vm, i, 0); }     /* a room starts: its layers go, and most instances are gone already */
void seq_away(Vm *vm, int i, int on) { S *s = ST; if (s) for (int k = i < 0 ? 0 : i; k < s->nx && (i < 0 || k == i); k++) if (s->x[k]) s->x[k]->away = (uint8_t)on; }     /* 1: waits with its persistent room; i = -1: all */
static Si *sinst(Vm *vm, const Elem *e) { S *s = ST; return e && e->kind == LY_SEQ && s && e->back >= 0 && e->back < s->nx && s->x[e->back] && s->x[e->back]->el == e->id && !s->x[e->back]->dead ? s->x[e->back] : 0; }
static void advance(Vm *vm, int si, const Elem *e, const Layer *l) {
    Si *x = ST->x[si]; int layer = l->id, depth = l->depth; float lx = l->x, ly = l->y; pull(vm, x); Seq *q = seq(vm, x->seq); if (!q) return; seq_pull(vm, q); Node n; Elem k = *e; Ctx c = context(vm, si, &k, lx, ly, q, &n, MAKE); c.layer = layer; c.depth = depth;
    if (!x->begun) { x->begun = 1; if (q->live) walk(&c, q, q->t, q->nt, 0, 0, 0, 1, 0); }
    int on = !x->paused && !x->fin; if (!on) { hush(vm, x); goto flags; }
    { float d0 = x->dir, step = x->dir * x->scale * perstep(q->speed, q->unit, c.fps); int f, w; if (step < 0) d0 = -1; else if (step > 0) d0 = 1; float d = d0; x->last = x->head; x->head += step; w = wrap(q, &x->head, &d, &f); if (q->mode == 2 && w && d != d0) x->dir = -x->dir; if (f) x->fin = 1;
      n.jump = w && q->mode == 1; for (int i = 0; i < x->nen; i++) x->en[i].seen = 0;
      fire(&c, q, x->last, d0, x->head, d, w); if (q->live) { c.mode = STEP; c.budget = 20000; walk(&c, q, q->t, q->nt, &n, x->head, x->last, 1, 0); }
      if (x->fin) hush(vm, x); else for (int i = 0; i < x->nen; ) { Ent *t = &x->en[i]; if (t->kind != K_AUDIO || t->seen) { i++; continue; } if (t->id >= 0) { Val a = v_i32(t->id); bcall(vm, "audio_stop_sound", 1, &a); } memmove(t, t + 1, (size_t)(--x->nen - i) * sizeof *t); } }
flags: on = !x->paused && !x->fin; for (int i = 0; i < x->nen; i++) if (x->en[i].kind == K_INST) { Obj *o = inst_find(vm, x->en[i].id); if (o && o->inseq) SETV(in_sequence, on); }
    push(vm, x);
}
static void deliver(Vm *vm) {                                   /* messages, then moments (section 3.5) */
    S *s = ST; for (int m = 0; m < 2; m++) for (int i = 0; i < s->nf; i++) {
        Fire f = s->f[i]; if (f.moment != m) continue;
        if (m) { Si *x = s->x[f.si]; if (!x || x->el != f.el) continue; Gm *g = vm->g; int code = -1; for (int k = 0; k < g->nscr && code < 0; k++) { const char *n = g->scr[k].name; if (!strcmp(n, f.s) || (!strncmp(n, "gml_Script_", 11) && !strcmp(n + 11, f.s))) code = g->scr[k].code; } if (code < 0 || code >= g->ncode) continue; Obj *o = inst_struct(vm, f.si); Val a = v_obj(o); vm_exec(vm, code, 0, o, o, 1, &a); continue; }
        Val map = bcall(vm, "ds_map_create", 0, 0), a[3] = { map, str(vm, "event_type"), str(vm, "sequence event") }; bcall(vm, "ds_map_add", 3, a); a[1] = str(vm, "element_id"); a[2] = v_i32(f.el); bcall(vm, "ds_map_add", 3, a); a[1] = str(vm, "message"); a[2] = str(vm, f.s); bcall(vm, "ds_map_add", 3, a);
        vm->gv[G_event_data] = map; for (int k = 0; k < s->nx; k++) if (s->x[k] && !s->x[k]->paused && !s->x[k]->fin) event(vm, k, N_event_broadcast_message);
        if (vm->has_ev[7][76]) { int n = vm->ninst; for (int k = 0; k < n; k++) { Obj *o = vm->inst[k]; if (!o->dead) vm_event(vm, o, o, 7, 76, o->obj); } }
        bcall(vm, "ds_map_destroy", 1, &map); vm->gv[G_event_data] = v_real(-1);
    }
    s->nf = 0;
}
void seq_event(Vm *vm, int which) { S *s = ST; if (!s || !s->named) return; for (int i = 0; i < s->nx; i++) if (s->x[i] && s->x[i]->begun && !s->x[i]->paused && !s->x[i]->fin && !s->x[i]->dead && !s->x[i]->away) { event(vm, i, N_event_step_begin + which); } }
void seq_step(Vm *vm) {                                         /* before the step events */
    Gfx *G = GX; S *s = ST; if (!s || !G) return; int any = 0, top = G->nextid; s->nf = 0; for (int i = 0; i < s->nx; i++) if (s->x[i] && !s->x[i]->away) { any = 1; s->x[i]->seen = 0; } if (!any) return;
    for (int i = 0; i < G->nlayer; i++) for (int k = 0; k < G->layer[i].nel && !G->layer[i].dead; k++) { Elem *e = &G->layer[i].el[k]; if (e->kind != LY_SEQ || e->dead || e->id > top) continue; Si *x = sinst(vm, e); if (!x) continue; x->seen = 1; advance(vm, e->back, e, &G->layer[i]); }     /* scripts can move the arrays, so they are looked up again each time */
    for (int i = 0; i < s->nx; i++) if (s->x[i] && !s->x[i]->seen && !s->x[i]->away) s->x[i]->dead = 1;
    deliver(vm); purge(vm); seq_event(vm, 1);
}
void seq_draw(Gfx *G, const Elem *e, float lx, float ly) {
    Vm *vm = G->vm; Si *x = sinst(vm, e); if (!x) return; Seq *q = seq(vm, x->seq); if (!q || !q->nt) return; Elem k = *e; Node n; Ctx c = context(vm, k.back, &k, lx, ly, q, &n, DRAW); walk(&c, q, q->t, q->nt, &n, x->head, x->last, 1, 0);
}

/* ---------- functions ---------- */
static int seqno(Vm *vm, Val v) { int i = tag(v, T_SEQ); if (i >= 0) return i; return v.t == V_REAL || v.t == V_I32 || v.t == V_I64 ? (int)v_int(vm, v) : -1; }
static Elem *elem(Vm *vm, Val v, Si **x) { Elem *e = v.t == V_REAL || v.t == V_I32 || v.t == V_I64 ? layer_elem(vm, (int)v_int(vm, v), 0) : 0; *x = sinst(vm, e); return *x ? e : 0; }
#define EL Si *x; Elem *e = elem(vm, a[0], &x)
FN(q_exists) { NEED(1); int i = seqno(vm, a[0]); return v_bool(i >= 0 && i < st(vm)->nq); }
FN(q_get) { NEED(1); Obj *o = seq_struct(vm, seqno(vm, a[0])); if (!o) vm_err(vm, "sequence_get: this sequence does not exist"); return v_obj(o); }
FN(q_create) { NEED(4); int i = seqno(vm, a[3]); if (!seq(vm, i)) NUM(-1); float X = FA(1), Y = FA(2); Elem *e = layer_newelem(vm, a[0]); if (!e) NUM(-1); e->kind = LY_SEQ; e->x = X; e->y = Y; int id = e->id; e->back = seq_make(vm, id, i, 0, 1); event(vm, e->back, N_event_create); NUM(id); }
FN(q_destroy) { NEED(1); EL; if (e) { e->dead = 1; x->dead = 1; } return V_U; }         /* its instances go at the next step */
FN(q_lexists) { NEED(2); Si *x; int l = -1; Elem *e = elem(vm, a[1], &x); if (e) layer_elem(vm, e->id, &l); return v_bool(e && l == layer_lookup(vm, a[0])); }
FN(q_inst) { NEED(1); EL; if (!e) NUM(-1); return v_obj(inst_struct(vm, e->back)); }
FN(q_seq) { NEED(1); EL; if (!e) NUM(-1); pull(vm, x); Obj *o = seq_struct(vm, x->seq); if (!o) NUM(-1); return v_obj(o); }
FN(q_play) { NEED(1); EL; if (!e) return V_U; pull(vm, x); x->paused = 0; if (x->fin) { Seq *q = seq(vm, x->seq); x->fin = 0; x->head = x->last = x->dir * x->scale < 0 && q ? fmaxf(0, q->len - 1) : 0; } push(vm, x); return V_U; }
FN(q_pause) { NEED(1); EL; if (e) { pull(vm, x); x->paused = 1; push(vm, x); } return V_U; }
FN(q_headpos) { NEED(2); EL; if (e) { pull(vm, x); Seq *q = seq(vm, x->seq); x->head = x->last = fmaxf(0, fminf(fin(FA(1)), q ? q->len : 0)); push(vm, x); } return V_U; }
FN(q_headdir) { NEED(2); EL; float d = FA(1); if (e && d != 0) { pull(vm, x); x->dir = d < 0 ? -1 : 1; push(vm, x); } return V_U; }
FN(q_speed) { NEED(2); EL; if (e) { pull(vm, x); x->scale = fin(FA(1)); push(vm, x); } return V_U; }
#define GET(n, z) FN(n) { NEED(1); EL; if (!e) NUM(-1); pull(vm, x); NUM(z); }
GET(q_gheadpos, x->head) GET(q_gheaddir, x->dir) GET(q_gspeed, x->scale) GET(q_gx, e->x) GET(q_gy, e->y) GET(q_gangle, e->rot) GET(q_gxs, e->xs) GET(q_gys, e->ys)
FN(q_length) { NEED(1); EL; Seq *q = e ? seq(vm, x->seq) : 0; if (!q) NUM(-1); seq_pull(vm, q); NUM(q->len); }
FN(q_paused) { NEED(1); EL; return v_bool(e && x->paused); } FN(q_finished) { NEED(1); EL; return v_bool(e && x->fin); }
#define SET(n, f) FN(n) { NEED(2); EL; if (e) e->f = fin(FA(1)); return V_U; }
SET(q_x, x) SET(q_y, y) SET(q_angle, rot) SET(q_xs, xs) SET(q_ys, ys)
FN(q_override) {                                                /* sequence_instance_override_object(sequence instance, object, instance) */
    NEED(3); int id = tag(a[0], T_INST), obj = (int)v_int(vm, a[1]), to = (int)v_int(vm, a[2]); Elem *e = id >= 0 ? layer_elem(vm, id, 0) : 0; Si *x = sinst(vm, e); if (!x) return V_U; int si = e->back, i = 0;
    while (i < x->nov && x->ov[i].obj != obj) i++; if (i == x->nov) { if (i >= 256) return V_U; void *p = realloc(x->ov, (size_t)(i + 1) * sizeof *x->ov); if (!p) vm_err(vm, "out of memory"); x->ov = p; x->nov++; } x->ov[i].obj = obj; x->ov[i].id = to; if (!inst_find(vm, to)) return V_U;
    for (i = 0; i < x->nen; i++) if (x->en[i].kind == K_INST && x->en[i].k->v.i == obj && x->en[i].id != to) { Ent old = x->en[i]; x->en[i].id = to; x->en[i].own = 0; hold(vm, to, si); if (old.own && inst_find(vm, old.id)) { Val b = v_i32(old.id); bcall(vm, "instance_destroy", 1, &b); } else letgo(vm, old.id); }
    return V_U;
}
FN(c_get) { NEED(1); if (a[0].t == V_OBJ) return a[0]; Obj *o = curve_struct(vm, seqno(vm, a[0])); if (!o) NUM(-1); return v_obj(o); }
FN(c_exists) { NEED(1); return v_bool(tag(a[0], T_CURVE) >= 0 || curve(vm, seqno(vm, a[0])) != 0); }
static Arr *arrof(Vm *vm, Val v, int n) { S *s = st(vm); if (v.t != V_OBJ || !s->named) return 0; Val *p = map_get(&v.u.o->m, s->nm[n]); return p && p->t == V_ARR ? p->u.a : 0; }
static int chan_no(Vm *vm, Val cv, Val which, Arr **out) {
    if (cv.t != V_OBJ) { Obj *o = curve_struct(vm, seqno(vm, cv)); if (!o) return -1; cv = v_obj(o); } Arr *h = *out = arrof(vm, cv, N_channels); if (!h) return -1;
    if (which.t != V_STR) { int64_t i = v_int(vm, which); return i >= 0 && i < h->n ? (int)i : -1; }
    for (int i = 0; i < h->n; i++) if (h->v[i].t == V_OBJ) { Val *p = map_get(&h->v[i].u.o->m, ST->nm[N_name]); if (p && p->t == V_STR && !strcmp(p->u.s->s, which.u.s->s)) return i; } return -1;
}
FN(c_index) { NEED(2); Arr *h; NUM(a[1].t == V_STR ? chan_no(vm, a[0], a[1], &h) : -1); }
FN(c_chan) { NEED(2); Arr *h; int i = chan_no(vm, a[0], a[1], &h); if (i < 0) NUM(-1); return h->v[i]; }
FN(c_eval) {
    NEED(2); float x = FA(1); st(vm); int i = tag(a[0], T_CHAN); if (i >= 0) { Curve *k = curve(vm, i >> 12); if (k && (i & 4095) < k->n) NUM(chan_at(&k->ch[i & 4095], x)); }
    Arr *p = arrof(vm, a[0], N_points); if (!p) vm_err(vm, "animcurve_channel_evaluate needs a channel struct"); Obj *o = a[0].u.o; Chan h = { .type = (int)num(vm, o, N_type, 0), .iter = (int)fmaxf(1, fminf(1024, num(vm, o, N_iterations, 16))) }; if ((uint32_t)h.type > 1) h.type = 0;       /* a channel made by a script. It has no handles, so a Bezier one is drawn with lines */
    if (!p->n) NUM(0); h.p = calloc((size_t)p->n, sizeof(Pt)); if (!h.p) vm_err(vm, "out of memory"); for (int j = 0; j < p->n; j++) if (p->v[j].t == V_OBJ) h.p[h.n++] = (Pt){ num(vm, p->v[j].u.o, N_posx, 0), num(vm, p->v[j].u.o, N_value, 0), { 0 } }; limits(&h); float r = chan_at(&h, x); free(h.p); NUM(r);
}
FN(c_new) { UNUSED; names(vm); Obj *o = obj_new(vm); PUT(name, str(vm, "")); PUT(channels, v_arr(list(vm, 0))); return v_obj(o); }
FN(c_newchan) { UNUSED; names(vm); Obj *o = obj_new(vm); PUT(name, str(vm, "")); PUTN(type, 0); PUTN(iterations, 16); PUT(points, v_arr(list(vm, 0))); return v_obj(o); }
FN(c_newpt) { UNUSED; names(vm); Obj *o = obj_new(vm); PUTN(posx, 0); PUTN(value, 0); return v_obj(o); }
FN(c_free) { UNUSED; return V_U; }
const Builtin bi_seq[] = {
    {"animcurve_get",c_get},{"animcurve_exists",c_exists},{"animcurve_get_channel",c_chan},{"animcurve_get_channel_index",c_index},{"animcurve_channel_evaluate",c_eval},{"animcurve_create",c_new},{"animcurve_channel_new",c_newchan},{"animcurve_point_new",c_newpt},{"animcurve_destroy",c_free},
    {"sequence_get",q_get},{"sequence_exists",q_exists},{"sequence_instance_override_object",q_override},{"layer_sequence_create",q_create},{"layer_sequence_destroy",q_destroy},{"layer_sequence_exists",q_lexists},{"layer_sequence_get_instance",q_inst},{"layer_sequence_get_sequence",q_seq},{"layer_sequence_play",q_play},{"layer_sequence_pause",q_pause},
    {"layer_sequence_x",q_x},{"layer_sequence_y",q_y},{"layer_sequence_angle",q_angle},{"layer_sequence_xscale",q_xs},{"layer_sequence_yscale",q_ys},{"layer_sequence_headpos",q_headpos},{"layer_sequence_headdir",q_headdir},{"layer_sequence_speedscale",q_speed},
    {"layer_sequence_get_x",q_gx},{"layer_sequence_get_y",q_gy},{"layer_sequence_get_angle",q_gangle},{"layer_sequence_get_xscale",q_gxs},{"layer_sequence_get_yscale",q_gys},{"layer_sequence_get_headpos",q_gheadpos},{"layer_sequence_get_headdir",q_gheaddir},{"layer_sequence_get_speedscale",q_gspeed},{"layer_sequence_get_length",q_length},{"layer_sequence_is_paused",q_paused},{"layer_sequence_is_finished",q_finished},
    {0,0}
};
