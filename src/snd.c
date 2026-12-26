/* Sounds: loading, playing and mixing. File layouts and choices: docs/sound-notes.md.
 * Everything runs from the main loop. Compressed sounds are decoded in pieces of PIECE frames while
 * they play: a short sound collects its pieces in memory and is never decoded twice, a long one
 * (music) keeps only the last piece. */
#include "vm_int.h"
#include "pak.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_HEADER_ONLY
#include "third_party/stb_vorbis.c"
#undef STB_VORBIS_HEADER_ONLY

#ifndef SND_MEM
#define SND_MEM (6u << 20)                          /* most memory for decoded sounds and decoders together */
#endif
#ifndef SND_FILES
#define SND_FILES (4u << 20)                        /* sound files read from the card that stay in memory while unused */
#endif
#ifndef SND_SHORT
#define SND_SHORT (512u << 10)                      /* sounds up to this decoded size stay in memory */
#endif
#define RATE 48000
#ifndef SND_OFTEN
#define SND_OFTEN (64u << 10)                      /* long sounds of the companion file up to this decoded size stay in memory at once, larger ones when they play twice at a time */
#endif
#define VOICES 32
#define PIECE 1024                                  /* frames decoded at a time */
#define BLOCK 256                                   /* output frames between volume updates */
#define ZN 3                                        /* pieces of a long sound in memory: PAK_BLOCKS blocks each, about 0.7 seconds of stereo music */
#define STREAM0 300000                              /* ids from audio_create_stream */
#define VOICE0 400000                               /* playing sounds; 32-bit reals hold these exactly up to VOICE1 */
#define VOICE1 16000000

enum { K_NONE, K_PCM16, K_PCM8, K_IMA, K_MS, K_OGG };
typedef struct { float v, to, ms; } Ramp;           /* value, goal, milliseconds left */
struct S;
typedef struct { struct S *s; const PakSnd *p; uint8_t *mem; int at[ZN], cur, leak; } Stream;       /* at: which piece is in each place, -1 none, -2 never use it again; cur: the piece that plays */
typedef struct {
    Stream *z; const uint8_t *d; uint32_t n; int kind, ch, align, spb; uint32_t len, pos;
    stb_vorbis *v; char *mem; uint32_t cost; int16_t *blk; int bn, bk;
} Dec;
typedef struct { int16_t *pcm; uint32_t len, have, used, loud; Dec *dec; int refs; } Buf;      /* loud: from this frame on, all that is there so far is silence */
typedef struct {
    const char *name, *file; int streamed, group, audio, info, told;    /* info: 0 not looked at, 1 good, -1 cannot be played */
    float len_s, pitch, offset, own; Ramp gain;        /* own: the volume in the game file, whatever scripts set later */
    const PakSnd *z; const uint8_t *d; uint32_t n; int kind, ch, rate, align, spb; uint32_t len;       /* z: a long sound in the companion file */
    uint32_t vneed; Buf *buf; uint8_t *fmem; int frefs; uint32_t fsize, fused;
} Snd;
typedef struct {
    int id; uint8_t on, paused, loop, eos, lost; Snd *s; double prio; Ramp gain; float pitch; int em, g;    /* g: volume now, 1.0 = 16384, -1 = new */
    const int16_t *p; uint32_t n, k, at, frac;      /* pcm in reach, place in it, frame number of p[0] */
    uint8_t end;                                    /* over, not yet reported */
    Buf *buf; Dec *dec; int16_t *win;
    int held;                                       /* blocks spent waiting for the first samples */
} Voice;
typedef struct { const char *name, *path; uint8_t *mem; uint32_t n, off, cnt; int loaded, pak; Ramp gain; } Group;
typedef struct { float pos[3], vel[3], fall[3], gain, pitch; int used, mask; } Emitter;
typedef struct S {
    Vm *vm; Snd *snd; int nsnd; Snd **st; int nst; Group *grp; int ngrp; Emitter *em; int nem;
    Voice v[VOICES]; int chan, next, fading, mixing; float master; uint32_t used, stamp; int key[7], keys;
    int32_t acc[BLOCK * 2], mono[BLOCK];
    uint8_t *fxm; const uint8_t *fx;                /* the short sounds of the companion file */
    Stream *owner; int ochunk, oslot; uint8_t *orphan; int aheads;      /* whose piece is being read, which one and to where; a block nobody needs, but which is still being written; aheads: 1 works, -1 does not */
} S;

static uint32_t rd32(const uint8_t *d, uint32_t n, uint32_t o) { return o > n || n - o < 4 ? 0 : d[o] | d[o+1] << 8 | d[o+2] << 16 | (uint32_t)d[o+3] << 24; }
static uint32_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t snu(Gm *g, uint32_t o) { return gm_in(g, o, 4) ? gm_u32(g, o) : 0; }
static float snum(Gm *g, uint32_t o) { uint32_t u = snu(g, o); float f; memcpy(&f, &u, 4); return f; }
static const char *str(Gm *g, uint32_t p) { if (p < 4 || p >= g->n) return ""; uint32_t l = snu(g, p - 4); return l >= g->n - p || gm_at(g, p)[l] ? "" : (const char *)gm_at(g, p); }
static float good(double x, float lo, float hi) { return x > lo ? x < hi ? (float)x : hi : lo; }      /* NaN becomes lo */
static void tell(S *s, Snd *a, const char *why) { if (a->told++ || !s->vm->print) return; char b[200]; snprintf(b, sizeof b, "sound %.60s: %s", a->name, why); s->vm->print(b); }

#ifdef SND_ASYNC                                    /* the host reads the companion file in the background, see pocket/gmrt/sndasync.h */
extern int  snd_rd_start(uint32_t at, void *to, uint32_t n);      /* 0 = started */
extern int  snd_rd_poll(void);                      /* 0 running, 1 done, -1 failed or nothing there; the answer stays until the next start */
extern void snd_rd_wait(void);                      /* until nothing runs: needed before any other access to files */
#endif
int snd_defer; unsigned snd_rd_plain; int snd_rd_off;       /* defer: set by the host, sounds that are not there yet stay silent for a moment. The others are for the log */

static const int16_t ima_step[89] = { 7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767 };
static int clip(int x) { return x < -32768 ? -32768 : x > 32767 ? 32767 : x; }
static int ima_block(const uint8_t *b, int n, int ch, int16_t *o) {     /* frames */
    static const int8_t adj[8] = { -1, -1, -1, -1, 2, 4, 6, 8 }; if (n < 4 * ch) return 0;
    static int32_t tab[89 * 16];         /* for every step and nibble: how far the sample moves, and the next step * 16 in the low 11 bits */
    if (!tab[0]) for (int x = 88; x >= 0; x--) for (int y = 15; y >= 0; y--) {
        int st = ima_step[x], df = (st >> 3) + (y & 1 ? st >> 2 : 0) + (y & 2 ? st >> 1 : 0) + (y & 4 ? st : 0), k = x + adj[y & 7]; k = k < 0 ? 0 : k > 88 ? 88 : k; tab[x * 16 + y] = (y & 8 ? -df : df) * 2048 + k * 16;
    }
    int groups = (n - 4 * ch) / (4 * ch), fr = groups * 8 + 1;
    for (int c = 0; c < ch; c++) {
        int p = (int16_t)rd16(b + 4*c), x = b[4*c+2]; if (x > 88) x = 88; x *= 16; int16_t *w = o + c; *w = (int16_t)p; const uint8_t *q = b + 4*ch + 4*c;
        for (int g = 0; g < groups; g++, q += 4 * ch) {
            uint32_t v = q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24;
            for (int i = 0; i < 8; i++, v >>= 4) { int32_t e = tab[x + (int)(v & 15)]; x = e & 2047; p += e >> 11; if (__builtin_expect((unsigned)(p + 32768) > 65535, 0)) p = clip(p); w += ch; *w = (int16_t)p; }
        }
    }
    return fr;
}
static int ms_block(const uint8_t *b, int n, int ch, int16_t *o) {
    static const int16_t c1[7] = { 256, 512, 0, 192, 240, 460, 392 }, c2[7] = { 0, -256, 0, 64, 0, -208, -232 }, ad[16] = { 230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230 };
    if (n < 7 * ch) return 0;
    int k[2], de[2], s1[2], s2[2], fr = (n - 7 * ch) * 2 / ch;
    for (int c = 0; c < ch; c++) { k[c] = b[c] > 6 ? 0 : b[c]; de[c] = (int16_t)rd16(b + ch + 2*c); s1[c] = (int16_t)rd16(b + 3*ch + 2*c); s2[c] = (int16_t)rd16(b + 5*ch + 2*c); o[c] = (int16_t)s2[c]; o[ch+c] = (int16_t)s1[c]; }
    b += 7 * ch; o += 2 * ch;
    for (int i = 0; i < fr * ch; i++) {
        int c = i % ch, y = i & 1 ? b[i >> 1] & 15 : b[i >> 1] >> 4, p = clip((s1[c] * c1[k[c]] + s2[c] * c2[k[c]]) / 256 + (y > 7 ? y - 16 : y) * de[c]);
        s2[c] = s1[c]; s1[c] = p; o[i] = (int16_t)p; de[c] = ad[y] * de[c] / 256; if (de[c] < 16) de[c] = 16; if (de[c] > 65535) de[c] = 65535;
    }
    return fr + 2;
}
#define DATA(m) ((uint8_t *)(((uintptr_t)(m) + 127) & ~(uintptr_t)63))      /* nothing else shares a cache line with it */
/* ---------- long sounds: pieces of the companion file ---------- */
static uint32_t z_size(const PakSnd *p) { return (uint32_t)PAK_BLOCKS * p->align; }
static int z_count(const PakSnd *p) { return (int)((p->bytes + z_size(p) - 1) / z_size(p)); }
static uint8_t *z_place(Stream *z, int i) { return DATA(z->mem) + (size_t)i * z_size(z->p); }
static uint32_t z_bytes(const PakSnd *p, int c) { uint32_t o = (uint32_t)c * z_size(p), n = p->bytes - o; return n > z_size(p) ? z_size(p) : n; }
static int z_find(Stream *z, int c) { for (int i = 0; i < ZN; i++) if (z->at[i] == c) return i; return -1; }
#ifdef SND_ASYNC
static int z_next(Stream *z, int loop, int *have) {  /* the first piece that will be needed and is not there, -1 = none; have: how many are there before it */
    int c = z->cur, all = z_count(z->p); *have = 0;
    for (int k = 0; k < ZN; k++) { if (z_find(z, c) < 0) return c; ++*have; if (++c >= all) { if (!loop) return -1; c = 0; } if (c == z->cur) return -1; }
    return -1;
}
#endif
static int z_free(Stream *z) {                      /* a place whose piece is not needed soon */
    int best = -1, far = -1, all = z_count(z->p); for (int i = 0; i < ZN; i++) { if (z->at[i] == -2) continue; if (z->at[i] < 0) return i; int k = z->at[i] - z->cur; if (k < 0) k += all; if (k > far) { far = k; best = i; } }
    return best;
}
static void ahead_poll(S *s) {                      /* has the running read ended? */
#ifdef SND_ASYNC
    int r; if ((!s->owner && !s->orphan) || !(r = snd_rd_poll())) return;
    if (r < 0) { s->aheads = -1; snd_rd_off = 1; }
    if (s->owner) {
        Stream *z = s->owner; s->owner = 0; if (r < 0) { z->at[s->oslot] = -2; z->leak = 1; return; }       /* nobody knows who still writes there */
        if (!s->aheads) {                           /* the very first one: is it what an ordinary read gives? */
            Pak *p = s->vm->pak; uint8_t t[512]; uint32_t n = z_bytes(z->p, s->ochunk); if (n > sizeof t) n = sizeof t; s->aheads = 1;
            if (p->rd(p->f, z->p->pos + (uint32_t)s->ochunk * z_size(z->p), t, n) || memcmp(t, z_place(z, s->oslot), n)) { s->aheads = -1; snd_rd_off = 1; if (s->vm->print) s->vm->print("background reading does not work here"); return; }
        }
        z->at[s->oslot] = s->ochunk; return;
    }
    if (r > 0) free(s->orphan);
    s->orphan = 0;
#else
    (void)s;
#endif
}
static const uint8_t *z_get(Stream *z, int c) {      /* right now, whatever it takes */
    S *s = z->s; int i = z_find(z, c); z->cur = c;
#ifdef SND_ASYNC
    if (i < 0) { snd_rd_wait(); ahead_poll(s); i = z_find(z, c); }
#endif
    if (i < 0) {
        Pak *p = s->vm->pak; if ((i = z_free(z)) < 0) return 0; z->at[i] = -1; snd_rd_plain++;
        if (p->rd(p->f, z->p->pos + (uint32_t)c * z_size(z->p), z_place(z, i), z_bytes(z->p, c))) return 0;
        z->at[i] = c;
    }
    return z_place(z, i);
}
static void z_close(Stream *z) { if (!z) return; S *s = z->s; if (s->owner == z) { s->owner = 0; s->orphan = z->mem; ahead_poll(s); } else if (!z->leak) free(z->mem); free(z); }
static void dec_close(S *s, Dec *d) { if (!d) return; s->used -= d->cost; z_close(d->z); free(d->mem); free(d->blk); free(d); }
static int evict(S *s);
static int room(S *s, uint32_t n) { while (n > SND_MEM - s->used) if (!evict(s)) return 0; return 1; }
static Dec *dec_open(S *s, Snd *a) {
    uint32_t extra = a->kind == K_IMA || a->kind == K_MS ? (uint32_t)a->spb * a->ch * 2 : 0, zs = a->z ? ZN * z_size(a->z) + 192 : 0; if (!room(s, extra + zs)) return 0;
    Dec *d = calloc(1, sizeof *d); if (!d) return 0;
    d->d = a->d; d->n = a->n; d->kind = a->kind; d->ch = a->ch; d->align = a->align; d->spb = a->spb; d->len = a->len;
    if (extra) { if (!(d->blk = malloc(extra))) { free(d); return 0; } d->cost = extra; s->used += extra; }
    if (zs) { Stream *z = d->z = calloc(1, sizeof *z); if (z) { z->s = s; z->p = a->z; for (int i = 0; i < ZN; i++) z->at[i] = -1; z->mem = malloc(zs); } if (!z || !z->mem) { dec_close(s, d); return 0; } d->cost += zs; s->used += zs; }
    if (a->kind == K_OGG) for (uint32_t n = a->vneed ? a->vneed : 208u << 10;; n += n / 4) {      /* the decoder works inside one block of memory: damaged files cannot take more */
        if (n > 2u << 20 || !room(s, n) || !(d->mem = malloc(n))) { free(d); return 0; }
        int e = 0; stb_vorbis_alloc al = { d->mem, (int)n }; d->v = stb_vorbis_open_memory(a->d, (int)a->n, &e, &al);
        if (d->v) {
            stb_vorbis_info i = stb_vorbis_get_info(d->v); uint32_t t = i.temp_memory_required > i.setup_temp_memory_required ? i.temp_memory_required : i.setup_temp_memory_required;
            a->vneed = (i.setup_memory_required + t + 8191) & ~4095u; d->cost = n; s->used += n; break;
        }
        free(d->mem); d->mem = 0; if (e != VORBIS_outofmem) { free(d); return 0; }
    }
    return d;
}
static int dec_block(Dec *d, uint32_t b) {          /* ADPCM: unpack block b */
    uint64_t o = (uint64_t)b * d->align; d->bn = d->bk = 0; if (o >= d->n) return 0;
    int n = d->n - (uint32_t)o < (uint32_t)d->align ? (int)(d->n - (uint32_t)o) : d->align;
    if (d->z) { const uint8_t *q = z_get(d->z, (int)(b / PAK_BLOCKS)); return d->bn = q ? ima_block(q + (b % PAK_BLOCKS) * (uint32_t)d->align, n, d->ch, d->blk) : 0; }
    d->bn = d->kind == K_IMA ? ima_block(d->d + o, n, d->ch, d->blk) : ms_block(d->d + o, n, d->ch, d->blk); return d->bn;
}
static int dec_read(Dec *d, int16_t *o, int fr) {   /* frames, 0 = end */
    if (d->kind == K_OGG) return stb_vorbis_get_samples_short_interleaved(d->v, d->ch, o, fr * d->ch);
    if ((uint32_t)fr > d->len - d->pos) fr = (int)(d->len - d->pos);
    int n = fr * d->ch, got = 0;
    if (d->kind == K_PCM16) for (const uint8_t *p = d->d + (size_t)d->pos * d->ch * 2; n--; p += 2) *o++ = (int16_t)rd16(p);
    else if (d->kind == K_PCM8) for (const uint8_t *p = d->d + (size_t)d->pos * d->ch; n--;) *o++ = (int16_t)((*p++ - 128) * 256);
    else {
        while (got < fr) { if (d->bk >= d->bn && !dec_block(d, (d->pos + got) / d->spb)) break; int k = d->bn - d->bk; if (k > fr - got) k = fr - got; memcpy(o + got * d->ch, d->blk + d->bk * d->ch, (size_t)k * d->ch * 2); d->bk += k; got += k; }
        fr = got;
    }
    d->pos += fr; return fr;
}
static void dec_seek(Dec *d, uint32_t f) {
    if (d->kind == K_OGG) { if (!f || !stb_vorbis_seek(d->v, f)) stb_vorbis_seek_start(d->v); return; }
    if (f > d->len) f = d->len;
    d->pos = f; d->bn = d->bk = 0; if (d->blk && dec_block(d, f / d->spb)) { d->bk = f % d->spb; if (d->bk > d->bn) d->bk = d->bn; }
}

/* ---------- finding the data of a sound ---------- */
static const char *head_wav(Snd *a, const uint8_t *d, uint32_t n) {
    uint32_t o = 12, tag = 0, bits = 0, fact = 0;
    while (n - o >= 8) {
        uint32_t l = rd32(d, n, o + 4), left = n - o - 8; const uint8_t *p = d + o + 8; if (l > left) l = left;
        if (!memcmp(d + o, "fmt ", 4) && l >= 16) { tag = rd16(p); a->ch = rd16(p + 2); a->rate = (int)rd32(p, 16, 4); a->align = rd16(p + 12); bits = rd16(p + 14); if (tag == 0xFFFE && l >= 26) tag = rd16(p + 24); }
        else if (!memcmp(d + o, "fact", 4) && l >= 4) fact = rd32(p, 4, 0);
        else if (!memcmp(d + o, "data", 4)) {
            if (a->ch < 1 || a->ch > 2) return "WAV files need 1 or 2 channels";
            a->d = p; a->n = l; int c = a->ch;
            if (tag == 1 && bits == 16) { a->kind = K_PCM16; a->len = l / (2 * c); }
            else if (tag == 1 && bits == 8) { a->kind = K_PCM8; a->len = l / c; }
            else if ((tag == 0x11 || tag == 2) && bits == 4) {
                int hd = tag == 2 ? 7 * c : 4 * c, add = tag == 2 ? 2 : 1, al = a->align; if (al <= hd) return "damaged ADPCM header";
                if (tag != 2) al = hd + (al - hd) / (4 * c) * 4 * c;      /* whole groups of 8 samples */
                a->kind = tag == 2 ? K_MS : K_IMA; a->spb = (al - hd) * 2 / c + add; uint32_t r = l % a->align; if (tag != 2 && r > (uint32_t)hd) r = hd + (r - hd) / (4 * c) * 4 * c;
                a->len = l / a->align * a->spb + (r >= (uint32_t)hd ? (r - hd) * 2 / c + add : 0); if (fact && fact < a->len) a->len = fact;
            } else return "this kind of WAV file is not supported";
            return 0;
        }
        if (l == left) break;
        o += 8 + l + (l & 1); if (o > n) break;
    }
    return "the WAV file has no samples";
}
static const char *head_ogg(Snd *a, const uint8_t *d, uint32_t n) {     /* identification header, then the sample count on the last page */
    uint32_t o = n > 27 ? 27u + d[26] : n; if (o > n || n - o < 16 || memcmp(d + o, "\1vorbis", 7)) return "this Ogg file is not Vorbis";
    a->ch = d[o+11] > 1 ? 2 : 1; a->rate = (int)rd32(d, n, o + 12); a->kind = K_OGG; a->d = d; a->n = n; a->len = 0;
    for (uint32_t p = n - 14, stop = n > 131072 ? n - 131072 : 0; p > stop && !a->len; p--) if (d[p] == 'O' && !memcmp(d + p, "OggS", 4) && rd32(d, n, p + 10) == 0) a->len = rd32(d, n, p + 6);
    return a->len ? 0 : "damaged Ogg file (no length)";
}
static uint8_t *load(S *s, const char *a, const char *b, uint32_t *n) { char nm[300]; if (!*a || !s->vm->plat || !s->vm->plat->load) return 0; snprintf(nm, sizeof nm, "%s%s", a, b); *n = 0; return s->vm->plat->load(nm, n); }
static void buf_free(S *s, Snd *a);
static void unload(S *s, Snd *b) { if (b->buf && b->buf->dec) buf_free(s, b); free(b->fmem); b->fmem = 0; b->d = 0; b->fsize = 0; }
static void files_room(S *s, uint32_t n) {          /* let go of files that nothing plays, the longest unused first */
    if (n > SND_FILES) n = SND_FILES;
    for (;;) {
        uint32_t sum = 0; Snd *o = 0; for (int i = 0; i < s->nsnd + s->nst; i++) { Snd *b = i < s->nsnd ? &s->snd[i] : s->st[i - s->nsnd]; if (!b || !b->fmem || b->frefs || (b->buf && b->buf->refs)) continue; sum += b->fsize; if (!o || b->fused < o->fused) o = b; }
        if (!o || sum + n <= SND_FILES) return; unload(s, o);
    }
}
static int info(S *s, Snd *a) {                     /* 1 = data and header are there */
    if (a->info == 1 && (a->z || a->d || (a->buf && !a->buf->dec))) { a->fused = ++s->stamp; return 1; }
    if (a->info < 0) return 0;
    const uint8_t *d = 0; uint32_t n = 0; const char *e = 0; Pak *P = s->vm->pak; const PakSnd *z = 0;
    if (P && a->streamed) { if (!(z = pak_stream(P, a->file))) z = pak_stream(P, a->name); }
    else if (P && !a->streamed && s->grp[a->group].loaded) z = pak_sound(P, a->group, a->audio);
    if (z) { a->kind = K_IMA; a->ch = z->ch; a->rate = (int)z->rate; a->align = z->align; a->spb = z->spb; a->n = z->bytes; a->len = z->len; if ((z->flags & 1) && s->fx) a->d = s->fx + (z->pos - P->fxpos); else a->z = z; a->info = 1; a->fused = ++s->stamp; return 1; }
    if (a->streamed) {
        files_room(s, 1u << 20);
        if (!(d = load(s, a->name, ".ogg", &n)) && !(d = load(s, a->file, "", &n))) d = load(s, a->file, ".ogg", &n);
        a->fmem = (uint8_t *)d; a->fsize = n; if (!d) e = "the sound file is missing";
    } else {
        Group *g = &s->grp[a->group]; if (!g->loaded) return 0;       /* not an error: the game has to load the group first */
        if (g->pak) return 0; const uint8_t *m = g->mem ? g->mem : s->vm->g->d; uint32_t p = a->audio >= 0 && (uint32_t)a->audio < g->cnt ? rd32(m, g->n, g->off + 4 + 4 * a->audio) : 0;
        if (!g->mem && s->vm->g->rd) {               /* a big game: the sound is still on the card */
            Gm *G = s->vm->g; uint8_t h[4]; e = "no sound data";
            if (a->audio >= 0 && (uint32_t)a->audio < g->cnt && gm_read(G, g->off + 4 + 4 * (uint32_t)a->audio, h, 4) && (p = rd32(h, 4, 0)) && p <= G->total && gm_read(G, p, h, 4)) {
                n = rd32(h, 4, 0); if (n > G->total - p - 4) n = G->total - p - 4;
                files_room(s, n); if (!(a->fmem = malloc((size_t)n + 1))) { files_room(s, SND_FILES); a->fmem = malloc((size_t)n + 1); }
                if (!a->fmem) return 0;              /* may work later */
                if (gm_read(G, p + 4, a->fmem, n)) { d = a->fmem; a->fsize = n; e = 0; } else e = "the game file could not be read";
            }
        } else if (!p || p > g->n || g->n - p < 4) e = "no sound data"; else { n = rd32(m, g->n, p); d = m + p + 4; if (n > g->n - p - 4) n = g->n - p - 4; }
    }
    if (!e) {
        if (n >= 20 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4)) e = head_wav(a, d, n);
        else if (n >= 28 && !memcmp(d, "OggS", 4)) e = head_ogg(a, d, n);
        else e = n > 2 && (!memcmp(d, "ID3", 3) || (d[0] == 0xFF && d[1] >= 0xE0)) ? "MP3 is not supported" : "unknown sound format";
        if (!e && (a->rate < 1000 || a->rate > 384000)) e = "impossible sample rate";
        if (!e && !a->len) e = "the sound is empty";
    }
    a->info = e ? -1 : 1; a->fused = ++s->stamp; if (e) { tell(s, a, e); free(a->fmem); a->fmem = 0; a->d = 0; } return !e;
}

/* ---------- voices ---------- */
static void buf_free(S *s, Snd *a) { Buf *b = a->buf; if (!b) return; dec_close(s, b->dec); s->used -= b->len * a->ch * 2; free(b->pcm); free(b); a->buf = 0; }
static int evict(S *s) {                            /* free the decoded sound that has been unused for longest */
    Snd *o = 0; for (int i = 0; i < s->nsnd + s->nst; i++) { Snd *a = i < s->nsnd ? &s->snd[i] : s->st[i - s->nsnd]; if (a && a->buf && !a->buf->refs && (!o || a->buf->used < o->buf->used)) o = a; }
    if (o) buf_free(s, o);
    return o != 0;
}
static uint32_t win_size(Snd *a) { return (uint32_t)(PIECE + 1) * a->ch * 2; }
static void ahead(S *s) {                           /* start reading what some voice will need next: the one that runs dry first */
#ifdef SND_ASYNC
    ahead_poll(s); if (s->owner || s->orphan || s->aheads < 0) return;
    Stream *next = 0; int piece = 0; uint32_t least = ~0u;
    for (int i = 0; i < s->chan; i++) {
        Voice *v = &s->v[i]; Dec *d = v->dec ? v->dec : v->buf ? v->buf->dec : 0; if (!v->on || !d || !d->z || v->eos) continue; Stream *z = d->z; int have, c = z_next(z, v->dec && v->loop, &have); if (c < 0) continue;
        uint32_t left = (uint32_t)have * PAK_BLOCKS * z->p->spb / (z->p->rate / 1000) + (v->paused ? 1000000 : 0); if (left < least) { least = left; next = z; piece = c; }
    }
    if (!next) return; int i = z_free(next); if (i < 0) return; next->at[i] = -1;
    if (!snd_rd_start(next->p->pos + (uint32_t)piece * z_size(next->p), z_place(next, i), z_bytes(next->p, piece))) { s->owner = next; s->ochunk = piece; s->oslot = i; }
#else
    (void)s;
#endif
}
/* a long sound whose next samples are not there yet is silent for a moment, instead of keeping the game waiting. 1 = not yet */
static int waiting(S *s, Voice *v, uint32_t fr, uint32_t step) {
    if (v->buf && v->buf->dec && v->buf->dec->z && snd_defer && s->aheads >= 0) {      /* the same for one that several voices share */
        Buf *b = v->buf; Dec *d = b->dec; uint64_t to = v->k + (((uint64_t)fr * step) >> 16) + 2; if (to <= b->have) return 0;
        ahead_poll(s); uint32_t q = to + PIECE > b->len ? b->len - 1 : (uint32_t)to + PIECE; int c = (int)(d->pos / d->spb / PAK_BLOCKS), e = (int)(q / d->spb / PAK_BLOCKS); if (e > c + 1) e = c + 1;
        if (z_find(d->z, c) >= 0 && z_find(d->z, e) >= 0) { v->held = 0; return 0; }
        if (v->held++ > 400) return 0;
        d->z->cur = c; ahead(s); return 1;
    }
    if (!snd_defer || !v->dec || !v->dec->z || v->eos || s->aheads < 0) return 0;
    Dec *d = v->dec; Stream *z = d->z; if (!v->lost && v->k + (uint32_t)(((uint64_t)fr * step) >> 16) + 2 < v->n) return 0;
    uint32_t p = v->lost ? v->at : d->pos, q; if (p >= d->len) { if (!v->loop) return 0; p = 0; }
    ahead_poll(s); int c = (int)(p / d->spb / PAK_BLOCKS), e; q = p + PIECE; if (q >= d->len) q = v->loop ? 0 : d->len - 1; e = (int)(q / d->spb / PAK_BLOCKS);
    if (z_find(z, c) >= 0 && z_find(z, e) >= 0) { v->held = 0; return 0; }
    if (v->held++ > 400) return 0;                  /* two seconds: something is wrong, read it the ordinary way */
    z->cur = c; ahead(s); return 1;
}
static void halt(S *s, Voice *v, int asked) {       /* asked: a script or a more important sound ended it */
    if (!v->on) return;
    if (s->vm->has_ev[7][80]) { int k = (int)(v->s - s->snd); if (v->s < s->snd || v->s >= s->snd + s->nsnd) for (k = 0; k < s->nst && s->st[k] != v->s;) k++; else k -= STREAM0; async_post(s->vm, AS_SOUND, v->id, asked, STREAM0 + k, V_U); }
    v->on = 0; if (v->buf) { v->buf->refs--; v->buf->used = ++s->stamp; } if (v->dec) dec_close(s, v->dec); if (v->win) { s->used -= win_size(v->s); free(v->win); }
    if (v->s->fmem) v->s->frefs--;
    v->buf = 0; v->dec = 0; v->win = 0;
}
static void stop(S *s, Voice *v) { halt(s, v, 1); }
static uint32_t vpos(Voice *v) { uint32_t p = v->at + v->k, n = v->s->len; return p <= n ? p : v->loop || v->dec ? p % n : n; }
static void vset(Voice *v, uint32_t p) { v->frac = 0; v->eos = 0; if (v->dec) { v->at = p; v->k = v->n = 0; v->lost = 1; } else v->k = p; }
static int more(S *s, Voice *v) {                   /* bring more pcm into reach, 0 = there is no more */
    int ch = v->s->ch;
    if (v->buf) {
        Buf *b = v->buf; if (v->n < b->have) { v->n = b->have; return 1; } if (!b->dec) return 0;
        uint32_t want = b->len - b->have; int r = dec_read(b->dec, b->pcm + (size_t)b->have * ch, (int)(want < PIECE ? want : PIECE));
        if (r > 0) { const int16_t *p = b->pcm + (size_t)b->have * ch; int n = r * ch; while (n > 0 && !p[n-1]) n--; if (n) b->loud = b->have + (uint32_t)(n + ch - 1) / (uint32_t)ch; b->have += r; }
        if (r <= 0 || b->have == b->len) { dec_close(s, b->dec); b->dec = 0; }
        v->n = b->have; return r > 0;
    }
    if (!v->dec || v->eos) return 0;
    if (v->lost) { dec_seek(v->dec, v->at); v->lost = 0; }
    uint32_t keep = v->k < v->n ? v->n - v->k : 0, gone = keep ? v->k : v->n;        /* normally one frame is left */
    if (keep) memmove(v->win, v->win + (size_t)gone * ch, (size_t)keep * ch * 2);
    v->at += gone; v->k -= gone; v->n = keep;
    int r = dec_read(v->dec, v->win + (size_t)keep * ch, PIECE + 1 - keep);
    if (r <= 0 && v->loop) { dec_seek(v->dec, 0); r = dec_read(v->dec, v->win + (size_t)keep * ch, PIECE + 1 - keep); }
    if (r <= 0) { v->eos = 1; return 0; }
    v->n += r; return 1;
}
static int source(S *s, Voice *v) {                 /* where the samples come from: the file itself, a shared buffer, or a decoder of its own */
    Snd *a = v->s; if (a->kind == K_PCM16 && a->d && !((uintptr_t)a->d & 1)) { v->p = (const int16_t *)(const void *)a->d; v->n = a->len; return 1; }
    uint64_t sz = (uint64_t)a->len * a->ch * 2;
    int own = 0; if (a->z && !a->buf && sz > SND_OFTEN) { own = 1; for (int i = 0; i < s->chan; i++) if (s->v[i].on && s->v[i].s == a) own = 0; }
    if (!own && !a->buf && sz <= SND_SHORT && room(s, (uint32_t)sz)) {
        Buf *b = calloc(1, sizeof *b); if (b) { s->used += (uint32_t)sz; b->len = a->len; b->pcm = malloc(sz); if (b->pcm) b->dec = dec_open(s, a); if (b->dec) a->buf = b; else { free(b->pcm); free(b); s->used -= (uint32_t)sz; } }
    }
    if (a->buf) { v->buf = a->buf; v->buf->refs++; v->p = v->buf->pcm; v->n = v->buf->have; return 1; }
    uint32_t w = win_size(a); if (!room(s, w) || !(v->win = malloc(w))) return 0;
    s->used += w; if (!(v->dec = dec_open(s, a))) { free(v->win); v->win = 0; s->used -= w; return 0; }
    v->p = v->win; return 1;
}
static void ramp_set(Ramp *r, double to, double ms) { r->to = good(to, 0, 1000); r->ms = good(ms, 0, 1e9f); if (r->ms <= 0) r->v = r->to; }
static void ramp_go(Ramp *r, float ms) { if (r->ms <= 0) return; if (r->ms <= ms) { r->v = r->to; r->ms = 0; } else { r->v += (r->to - r->v) * ms / r->ms; r->ms -= ms; } }
static int play(S *s, Snd *a, double prio, int loop, double gain, double off, double pitch, int em) {       /* off < 0 = the sound's own start */
    if (!a || !s->chan || !info(s, a)) return -1;
    Voice *v = 0; for (int i = 0; i < s->chan; i++) { Voice *x = &s->v[i]; if (!x->on) { v = x; break; } if (!v || x->prio < v->prio || (x->prio == v->prio && x->id < v->id)) v = x; }
    if (v->on) { if (v->prio > prio) return -1; stop(s, v); }           /* the least important voice, the oldest among equals */
    memset(v, 0, sizeof *v); v->s = a; if (!source(s, v)) { tell(s, a, "not enough sound memory, or damaged data"); return -1; }
    v->on = 1; v->loop = loop; v->prio = prio; ramp_set(&v->gain, gain, 0); v->pitch = good(pitch, 1 / 256.f, 256); v->em = em; v->g = -1; if (a->fmem) a->frefs++;
    double p = (off >= 0 ? off : a->offset) * a->rate; if (p > 0) vset(v, p < a->len ? (uint32_t)p : a->len);
    v->id = s->next++; if (s->next >= VOICE1) s->next = VOICE0;
    return v->id;
}

/* ---------- mixing ---------- */
static void fades(S *s, float ms) {                 /* sounds and groups; each voice does its own */
    if (!s->fading) return;
    s->fading = 0;
    for (int i = 0; i < s->nsnd + s->nst; i++) { Snd *a = i < s->nsnd ? &s->snd[i] : s->st[i - s->nsnd]; if (a && a->gain.ms > 0) { ramp_go(&a->gain, ms); s->fading = 1; } }
    for (int i = 0; i < s->ngrp; i++) if (s->grp[i].gain.ms > 0) { ramp_go(&s->grp[i].gain, ms); s->fading = 1; }
}
static float speed(S *s, Voice *v) { return v->s->rate * v->s->pitch * v->pitch * (v->em >= 0 ? s->em[v->em].pitch : 1); }     /* source frames per second */
/* The inner loops. cnt output frames from p, all with their right-hand neighbour in reach; frames past that are not touched.
 * Sample x volume keeps 2 extra bits, which the last step rounds off. Sounds with one channel are first added up in s->mono,
 * so the usual case, one piece of stereo music, goes straight to the output while the others are added on the way. */
enum { TO_MONO, ADD_MONO, TO_ACC, ADD_ACC, TO_OUT, TO_OUT_MONO };
#if defined(__GNUC__)
#define INLINE static inline __attribute__((always_inline))
#define OFTEN(x) __builtin_expect(!!(x), 1)
#define SELDOM(x) __builtin_expect(!!(x), 0)
#else
#define INLINE static inline
#define OFTEN(x) (x)
#define SELDOM(x) (x)
#endif
typedef struct { const int16_t *p; uint32_t q, step, cnt; int gq, dg; } Run;
/* write one frame; l, r: sample x volume >> 12 */
INLINE void put(const int l, const int r, int32_t *a, const int32_t *m, int16_t *o, const int to, const int loud) {
    if (to == TO_MONO) *a = l; else if (to == ADD_MONO) *a += l;
    else if (to == TO_ACC) { a[0] = l; a[1] = r; } else if (to == ADD_ACC) { a[0] += l; a[1] += r; }
    else {
        const int more = (to == TO_OUT_MONO ? *m : 0) + 2; int x = (l + more) >> 2, y = (r + more) >> 2;
        if (loud && SELDOM((((unsigned)x + 32768u) | ((unsigned)y + 32768u)) > 65535u)) { x = clip(x); y = clip(y); }
        o[0] = (int16_t)x; o[1] = (int16_t)y;
    }
}
INLINE void loop(const Run *u, int32_t *a, const int32_t *m, int16_t *o, const int to, const int ramp, const int loud) {
    const int two = to >= TO_ACC, by = to >= TO_ACC ? 2 : 1; const int16_t *p = u->p; uint32_t cnt = u->cnt, step = u->step; int gq = u->gq, w = gq >> 12; const int dg = u->dg;
    if (step < 65536) {                             /* moves on by one frame at most: keep both neighbours at hand */
        uint32_t q = u->q << 16; step <<= 16; int l = p[0], r = two ? p[1] : 0, dl = p[by] - l, dr = two ? p[3] - r : 0;
#define FRAME(i) { \
            int f = (int)(q >> 17); if (ramp) w = (gq += dg) >> 12; \
            if (to == TO_OUT && !loud) { o[(i)*2] = (int16_t)(((l + (dl * f >> 15)) * w + 8192) >> 14); o[(i)*2+1] = (int16_t)(((r + (dr * f >> 15)) * w + 8192) >> 14); }       /* the same roundings in one */ \
            else put((l + (dl * f >> 15)) * w >> 12, two ? (r + (dr * f >> 15)) * w >> 12 : 0, a + (i) * by, m + (i), o + (i) * 2, to, loud); }
#define NEXT if (OFTEN((q += step) < step)) { l += dl; dl = p[by*2] - l; if (two) { r += dr; dr = p[5] - r; } p += by; }
#define FURTHER(n) { if (to < TO_OUT) a += (n) * by; else { o += (n) * 2; if (to == TO_OUT_MONO) m += (n); } }
        while (cnt > 4) { FRAME(0) NEXT FRAME(1) NEXT FRAME(2) NEXT FRAME(3) NEXT FURTHER(4) cnt -= 4; }
        for (;;) { FRAME(0) if (!--cnt) return; NEXT FURTHER(1) }
    }
    for (uint32_t q = u->q;; q += step) {
        const int16_t *t = p + (size_t)(q >> 16) * by; int f = (int)(q >> 1 & 32767); if (ramp) w = (gq += dg) >> 12;
        put((t[0] + ((t[by] - t[0]) * f >> 15)) * w >> 12, two ? (t[1] + ((t[3] - t[1]) * f >> 15)) * w >> 12 : 0, a, m, o, to, loud);
        if (!--cnt) return;
        FURTHER(1)
    }
#undef FRAME
#undef NEXT
#undef FURTHER
}
#define RUN(TO, LOUD) if (u->dg) loop(u, a, m, o, TO, 1, LOUD); else loop(u, a, m, o, TO, 0, LOUD); break;
static void mix_run(const Run *u, int32_t *a, const int32_t *m, int16_t *o, int to, int loud) {
    switch (to) {
    case TO_MONO: RUN(TO_MONO, 0)
    case ADD_MONO: RUN(ADD_MONO, 0)
    case TO_ACC: RUN(TO_ACC, 0)
    case ADD_ACC: RUN(ADD_ACC, 0)
    case TO_OUT: if (!loud) { RUN(TO_OUT, 0) } RUN(TO_OUT, 1)
    default: RUN(TO_OUT_MONO, 1)
    }
}
#undef RUN
static void fill(S *s, uint32_t i, uint32_t fr, int16_t *out, int to) {        /* frames i .. fr have nothing from this voice */
    if (to == TO_MONO) memset(s->mono + i, 0, (fr - i) * 4); else if (to == TO_ACC) memset(s->acc + i * 2, 0, (fr - i) * 8);
    else if (to == TO_OUT) memset(out + i * 2, 0, (fr - i) * 4);
    else if (to == TO_OUT_MONO) for (; i < fr; i++) out[i*2] = out[i*2+1] = (int16_t)clip((s->mono[i] + 2) >> 2);
}
static void mix_voice(S *s, Voice *v, uint32_t fr, float ms, int16_t *out, int to) {
    ramp_go(&v->gain, ms);
    int tg = (int)good(s->master * s->grp[v->s->group].gain.v * v->s->gain.v * v->gain.v * (v->em >= 0 ? s->em[v->em].gain : 1) * 16384.f + 0.5f, 0, 65535); if (v->g < 0) v->g = tg;
    int g = v->g, loud = g > 16384 || tg > 16384; Run u; u.dg = (tg - g) * 4096 / (int)fr; u.gq = g * 4096; u.step = (uint32_t)good(speed(s, v) * (65536.f / RATE) + 0.5f, 1, 255 * 65536.f);
    const uint32_t ch = v->s->ch, by = to >= TO_ACC ? 2 : 1; const int quiet = (!g && !u.dg) || (v->buf && v->k >= v->buf->loud && v->k + (((uint64_t)fr * u.step) >> 16) + 2 <= v->buf->have); uint32_t i = 0;      /* no volume, or silence in the sound itself */
    int32_t *base = to >= TO_ACC ? s->acc : s->mono;
    v->g = tg; if (quiet) fill(s, 0, fr, out, to);
    if (waiting(s, v, fr, u.step)) { if (!quiet) fill(s, 0, fr, out, to); return; }
    while (i < fr) {
        if (v->k + 1 >= v->n && more(s, v)) continue;
        if (v->k + 1 < v->n) {
            uint32_t lim = v->n - v->k - 1, q = v->frac; if (lim > 65535) lim = 65535;
            u.cnt = ((lim << 16) - 1 - q) / u.step + 1; if (u.cnt > fr - i) u.cnt = fr - i;
            u.p = v->p + (size_t)v->k * ch; u.q = q; if (!quiet) mix_run(&u, base + i * by, s->mono + i, out + i * 2, to, loud);
            u.gq += (int)u.cnt * u.dg; q += u.cnt * u.step; v->k += q >> 16; v->frac = q & 65535; i += u.cnt;
        } else if (v->k >= v->n) {
            if (!v->loop || v->dec || !v->n) { v->end = 1; if (!quiet) fill(s, i, fr, out, to); return; }
            v->k %= v->n;
        } else {                                    /* the last frame: next to it is the first one, or itself */
            const int16_t *a = v->p + (size_t)v->k * ch, *b = v->loop && !v->dec ? v->p : a; int16_t t[4]; t[0] = a[0]; t[ch-1] = a[ch-1]; t[ch] = b[0]; t[2*ch-1] = b[ch-1];
            Run e = u; e.p = t; e.q = v->frac; e.cnt = 1; e.gq -= e.dg; if (!quiet) mix_run(&e, base + i * by, s->mono + i, out + i * 2, to, loud);
            u.gq += u.dg; uint32_t q = v->frac + u.step; v->k += q >> 16; v->frac = q & 65535; i++;
        }
    }
}
void snd_mix(Vm *vm, int16_t *out, int frames) {
    S *s = vm->snd; if (frames <= 0) return;
    if (!s) { memset(out, 0, (size_t)frames * 4); return; }
    s->mixing = 1;
    while (frames > 0) {
        int n = frames < BLOCK ? frames : BLOCK, mono = 0, wide = 0, nw = 0; float ms = n * (1000.f / RATE); fades(s, ms);
        for (int i = 0; i < s->chan; i++) if (s->v[i].on && !s->v[i].paused) { if (s->v[i].s->ch == 1) mix_voice(s, &s->v[i], n, ms, 0, mono++ ? ADD_MONO : TO_MONO); else nw++; }
        if (nw) for (int i = 0; i < s->chan; i++) if (s->v[i].on && !s->v[i].paused && s->v[i].s->ch == 2) mix_voice(s, &s->v[i], n, ms, out, nw > 1 ? wide++ ? ADD_ACC : TO_ACC : mono ? TO_OUT_MONO : TO_OUT);
        if (wide) for (int i = 0; i < n; i++) { int m = (mono ? s->mono[i] : 0) + 2; out[i*2] = (int16_t)clip((s->acc[i*2] + m) >> 2); out[i*2+1] = (int16_t)clip((s->acc[i*2+1] + m) >> 2); }
        else if (!nw) { if (mono) fill(s, 0, n, out, TO_OUT_MONO); else memset(out, 0, n * 4); }
        if (mono + nw) for (int i = 0; i < s->chan; i++) if (s->v[i].end) { s->v[i].end = 0; halt(s, &s->v[i], 0); }        /* in the order of the voices, as scripts hear of it */
        out += n * 2; frames -= n;
    }
    ahead(s);
}
void snd_frame(Vm *vm) {                            /* if the host never mixes, sounds still have to end on time */
    async_frame(vm); S *s = vm->snd; if (!s || s->mixing) return;
    Val f = vm->gv[G_room_speed]; float fps = f.t == V_REAL && f.u.r >= 1 ? (float)f.u.r : f.t == V_I32 && f.u.i > 0 ? f.u.i : 60, ms = 1000 / fps; fades(s, ms);
    for (int i = 0; i < s->chan; i++) {
        Voice *v = &s->v[i]; if (!v->on || v->paused) continue;
        ramp_go(&v->gain, ms); double p = vpos(v) + speed(s, v) / fps + 0.5; uint32_t n = v->s->len;
        if (p >= n) { if (!v->loop) { halt(s, v, 0); continue; } p = fmod(p, n); }
        vset(v, (uint32_t)p);
    }
}

/* ---------- start-up ---------- */
static void find_audo(const uint8_t *d, uint32_t n, Group *g) {
    if (n < 8 || memcmp(d, "FORM", 4)) return;
    for (uint32_t o = 8; n - o >= 8;) { uint32_t l = rd32(d, n, o + 4); if (l > n - o - 8) l = n - o - 8; if (!memcmp(d + o, "AUDO", 4)) { uint32_t c = rd32(d, n, o + 8); if (l >= 4) { g->off = o + 8; g->cnt = c > (l - 4) / 4 ? (l - 4) / 4 : c; } return; } o += 8 + l; }
}
int snd_init(Vm *vm) {
    if (vm->snd) return 0;
    Gm *g = vm->g; S *s = calloc(1, sizeof *s); if (!s) return -1;
    s->vm = vm; s->chan = VOICES; s->next = VOICE0; s->master = 1;
    const Chunk *c = gm_chunk(g, "AGRP"); uint32_t n = c && c->len >= 4 ? snu(g, c->off) : 0, o; if (n > (c ? c->len / 4 : 0)) n = 0;
    int base = g->major < 2 && g->build < 1250;     /* very old files number the built-in group 1 */
    s->ngrp = n > (uint32_t)base ? (int)n : base + 1; if (!(s->grp = calloc(s->ngrp, sizeof *s->grp))) { free(s); return -1; }
    int wide = n > 1 && snu(g, c->off + 8) - snu(g, c->off + 4) >= 8;       /* 2024.14: a file path follows the name */
    for (int i = 0; i < s->ngrp; i++) {
        Group *q = &s->grp[i]; q->gain.v = 1; q->name = q->path = ""; if ((uint32_t)i < n && (o = snu(g, c->off + 4 + 4*i))) { q->name = str(g, snu(g, o)); if (wide) q->path = str(g, snu(g, o + 4)); }
        if (i <= base) { q->loaded = 1; q->n = g->n; const Chunk *k = gm_chunk(g, "AUDO"); if (g->rd) { if (k && k->len >= 4) { q->off = k->off; q->cnt = gm_u32(g, k->off); if (q->cnt > (k->len - 4) / 4) q->cnt = (k->len - 4) / 4; } } else find_audo(g->d, g->n, q); }
    }
    c = gm_chunk(g, "SOND"); n = c && c->len >= 4 ? snu(g, c->off) : 0; if (n > (c ? c->len / 4 : 0)) n = 0;
    if (!(s->snd = calloc(n + 1, sizeof *s->snd))) { free(s->grp); free(s); return -1; }
    s->nsnd = (int)n; uint32_t gap = ~0u, last = 0; for (uint32_t i = 0; i < n; i++) if ((o = snu(g, c->off + 4 + 4*i))) { if (last && o > last && o - last < gap) gap = o - last; last = o; }
    for (uint32_t i = 0; i < n; i++) {
        Snd *a = &s->snd[i]; a->name = a->file = ""; a->pitch = 1; a->gain.v = 1; if (!(o = snu(g, c->off + 4 + 4*i)) || o > g->n - 36) { a->info = a->told = -1; continue; }
#define F(k) snu(g, o + (k))
        a->name = str(g, F(0)); a->file = str(g, F(12)); a->streamed = !(F(4) & 3); a->own = a->gain.v = good(snum(g, o + 20), 0, 1000); float p = snum(g, o + 24); if (p > 0 && p < 256) a->pitch = p;
        a->group = (F(4) & 0x64) == 0x64 ? (int)F(28) : 0; a->audio = (int)F(32); if (gap >= 40 && gap != ~0u) a->len_s = good(snum(g, o + 36), 0, 1e6f);
        if (a->group <= base) a->group = a->group < 0 ? a->audio = -1, 0 : 0; else if (a->group >= s->ngrp) { a->group = 0; a->audio = -1; }
    }
    Pak *p = vm->pak; if (p && p->fxbytes && (s->fxm = malloc((size_t)p->fxbytes + 128))) { if (!p->rd(p->f, p->fxpos, DATA(s->fxm), p->fxbytes)) s->fx = DATA(s->fxm); else { free(s->fxm); s->fxm = 0; } }     /* without them the short ones play from the file, too */
    vm->snd = s; return 0;
}

/* a big game: read the short sounds at the start, so that they do not hold up the game later */
void snd_preload(Vm *vm) {
    if (snd_init(vm) || !vm->g->rd || pak_group(vm->pak, 0)) return; S *s = vm->snd; uint32_t sum = 0;
    for (int i = 0; i < s->nsnd && sum < SND_FILES * 3 / 4; i++) { Snd *a = &s->snd[i]; uint8_t h[4]; Group *g = &s->grp[a->group]; uint32_t p, n; if (a->streamed || a->group || a->info || a->audio < 0 || (uint32_t)a->audio >= g->cnt) continue;
        if (!gm_read(vm->g, g->off + 4 + 4 * (uint32_t)a->audio, h, 4) || !(p = rd32(h, 4, 0)) || !gm_read(vm->g, p, h, 4) || (n = rd32(h, 4, 0)) > 256u << 10) continue; if (info(s, a)) sum += a->fsize; }
}

/* ---------- built-ins ---------- */
static S *st(Vm *vm) { if (snd_init(vm)) vm_err(vm, "out of memory for sound"); return vm->snd; }
static int64_t idof(Vm *vm, Val v) { return v.t == V_UNDEF ? -1 : v_int(vm, v); }
static Snd *asset(S *s, int64_t i) { return i < 0 ? 0 : i < s->nsnd ? &s->snd[i] : i >= STREAM0 && i < STREAM0 + s->nst ? s->st[i - STREAM0] : 0; }
static Voice *voice(S *s, int64_t i) { if (i >= VOICE0) for (int k = 0; k < s->chan; k++) if (s->v[k].on && s->v[k].id == i) return &s->v[k]; return 0; }
#define NUM(i) ((double)v_num(vm, a[i]))
#define OPT(i, d) (c > (i) && a[i].t != V_UNDEF ? NUM(i) : (d))
#define ID(i) idof(vm, a[i])
#define RET(x) return v_real((gm_real)(x))
/* every playing voice that a sound id or a playing-sound id stands for */
#define EACH(v, which) for (int64_t i_ = (which), k_ = 0; k_ < s->chan; k_++) for (Voice *v = &s->v[k_]; v && v->on && (i_ >= VOICE0 ? v->id == i_ : asset(s, i_) && v->s == asset(s, i_)); v = 0)
#define ALL(v) for (int k_ = 0; k_ < s->chan; k_++) for (Voice *v = &s->v[k_]; v && v->on; v = 0)

FN(b_play) { NEED(3); S *s = st(vm); RET(play(s, asset(s, ID(0)), NUM(1), v_true(a[2]), OPT(3, 1), OPT(4, -1), OPT(5, 1), -1)); }
FN(b_play_at) { NEED(9); S *s = st(vm); RET(play(s, asset(s, ID(0)), NUM(8), v_true(a[7]), OPT(9, 1), OPT(10, -1), OPT(11, 1), -1)); }
static int emitter(S *s, int64_t i) { return i >= 0 && i < s->nem && s->em[i].used ? (int)i : -1; }
FN(b_play_on) { NEED(4); S *s = st(vm); int e = emitter(s, ID(0)); if (e < 0) RET(-1); RET(play(s, asset(s, ID(1)), NUM(3), v_true(a[2]), OPT(4, 1), OPT(5, -1), OPT(6, 1), e)); }
FN(b_play_ext) {
    static const char *const nm[] = { "sound", "priority", "loop", "gain", "offset", "pitch", "emitter" }; NEED(1); S *s = st(vm); if (a[0].t != V_OBJ) vm_err(vm, "audio_play_sound_ext needs a struct");
    if (!s->keys) { s->keys = 1; for (int k = 0; k < 7; k++) { s->key[k] = -1; for (int i = 0; i < vm->g->nnames; i++) if (!strcmp(vm->g->names[i], nm[k])) { s->key[k] = i; break; } } }
    Val x[7]; for (int k = 0; k < 7; k++) { Val *p = s->key[k] >= 0 ? map_get(&a[0].u.o->m, s->key[k]) : 0; x[k] = p ? *p : V_U; }
    a = x; c = 7; int e = x[6].t == V_UNDEF ? -1 : emitter(s, ID(6)); RET(play(s, asset(s, ID(0)), OPT(1, 0), x[2].t != V_UNDEF && v_true(x[2]), OPT(3, 1), OPT(4, -1), OPT(5, 1), e));
}
FN(b_stop) { NEED(1); S *s = st(vm); EACH(v, ID(0)) stop(s, v); return V_U; }
FN(b_stop_all) { UNUSED; S *s = st(vm); ALL(v) stop(s, v); return V_U; }
FN(b_pause) { NEED(1); S *s = st(vm); EACH(v, ID(0)) v->paused = 1; return V_U; }
FN(b_resume) { NEED(1); S *s = st(vm); EACH(v, ID(0)) v->paused = 0; return V_U; }
FN(b_pause_all) { UNUSED; S *s = st(vm); ALL(v) v->paused = 1; return V_U; }
FN(b_resume_all) { UNUSED; S *s = st(vm); ALL(v) v->paused = 0; return V_U; }
FN(b_playing) { NEED(1); S *s = st(vm); EACH(v, ID(0)) return v_bool(1); return v_bool(0); }
FN(b_paused) { NEED(1); S *s = st(vm); EACH(v, ID(0)) if (v->paused) return v_bool(1); return v_bool(0); }
FN(b_gain) { NEED(2); S *s = st(vm); int64_t i = ID(0); double g = NUM(1), t = OPT(2, 0); Snd *q = asset(s, i); Voice *v = voice(s, i); if (q) { ramp_set(&q->gain, g, t); s->fading = 1; } if (v) ramp_set(&v->gain, g, t); return V_U; }
/* "file-volume": scripts that work out a sound's volume from the one it has, again and again (an options page that does so for every picture). They get the
 * volume of the game file each time, otherwise the sound soon has none left */
FN(b_get_gain) {
    NEED(1); S *s = st(vm); Snd *q = asset(s, ID(0)); Voice *v = voice(s, ID(0)); if (q && q >= s->snd && q < s->snd + s->nsnd && vm->pak && vm->cur_code && pak_conf_has(vm->pak, "file-volume", vm->cur_code)) RET(q->own);
    RET(q ? q->gain.v : v ? v->gain.v : 0); }
FN(b_pitch) { NEED(2); S *s = st(vm); float p = good(NUM(1), 1 / 256.f, 256); Snd *q = asset(s, ID(0)); Voice *v = voice(s, ID(0)); if (q) q->pitch = p; if (v) v->pitch = p; return V_U; }
FN(b_get_pitch) { NEED(1); S *s = st(vm); Snd *q = asset(s, ID(0)); Voice *v = voice(s, ID(0)); RET(q ? q->pitch : v ? v->pitch : 1); }
FN(b_loop) { NEED(2); S *s = st(vm); Voice *v = voice(s, ID(0)); if (v) { v->loop = v_true(a[1]); v->eos = 0; } return V_U; }
FN(b_get_loop) { NEED(1); S *s = st(vm); Voice *v = voice(s, ID(0)); return v_bool(v && v->loop); }
static Snd *either(S *s, int64_t i) { Voice *v = voice(s, i); return v ? v->s : asset(s, i); }
FN(b_length) { NEED(1); S *s = st(vm); Snd *q = either(s, ID(0)); if (!q) RET(-1); if (q->len_s > 0) RET(q->len_s); RET(info(s, q) ? (double)q->len / q->rate : 0); }
FN(b_get_pos) { NEED(1); S *s = st(vm); Snd *q = asset(s, ID(0)); Voice *v = voice(s, ID(0)); RET(q ? q->offset : v ? (double)vpos(v) / v->s->rate : 0); }
FN(b_set_pos) { NEED(2); S *s = st(vm); double t = good(NUM(1), 0, 1e6f); Snd *q = asset(s, ID(0)); Voice *v = voice(s, ID(0)); if (q) q->offset = (float)t; if (v) { double p = t * v->s->rate; vset(v, p < v->s->len ? (uint32_t)p : v->s->len); } return V_U; }
FN(b_exists) { NEED(1); S *s = st(vm); return v_bool(either(s, ID(0)) != 0); }
FN(b_name) { NEED(1); S *s = st(vm); Snd *q = either(s, ID(0)); const char *n = q ? q->name : "<undefined>"; return v_str(str_new(vm, n, strlen(n))); }
FN(b_type) { NEED(1); S *s = st(vm); Snd *q = either(s, ID(0)); RET(q ? q->streamed : -1); }
FN(b_master) { NEED(1); st(vm)->master = good(NUM(0), 0, 1000); return V_U; }
FN(b_set_master) { NEED(2); st(vm)->master = good(NUM(1), 0, 1000); return V_U; }
FN(b_get_master) { UNUSED; RET(st(vm)->master); }
FN(b_channels) { NEED(1); S *s = st(vm); double n = NUM(0); ALL(v) stop(s, v); s->chan = n > 0 ? n < VOICES ? (int)n : VOICES : 0; return V_U; }
FN(b_true) { UNUSED; return v_bool(1); }
FN(b_nothing) { UNUSED; return V_U; }
FN(b_zero) { UNUSED; RET(0); }
FN(b_one) { UNUSED; RET(1); }

static Group *group(S *s, int64_t i) { return i >= 0 && i < s->ngrp ? &s->grp[i] : 0; }
FN(b_grp_load) {
    NEED(1); S *s = st(vm); int64_t i = ID(0); Group *g = group(s, i); if (!g || g->loaded) return v_bool(0);
    if (pak_group(vm->pak, (int)i)) { g->loaded = g->pak = 1; async_post(vm, AS_GROUP, (int)i, 1, 0, V_U); return v_bool(1); } char nm[32]; snprintf(nm, sizeof nm, "audiogroup%d.dat", (int)i); g->mem = load(s, g->path, "", &g->n); if (!g->mem) g->mem = load(s, nm, "", &g->n);
    if (!g->mem) { if (vm->print) { char b[80]; snprintf(b, sizeof b, "%s is missing", nm); vm->print(b); } return v_bool(0); }
    find_audo(g->mem, g->n, g); g->loaded = 1; async_post(vm, AS_GROUP, (int)i, 1, 0, V_U); return v_bool(1);
}
FN(b_grp_unload) {
    NEED(1); S *s = st(vm); int64_t i = ID(0); Group *g = group(s, i); if (!g || (!g->mem && !g->pak)) return v_bool(0);
    ALL(v) if (!v->s->streamed && v->s->group == i) stop(s, v);
    for (int k = 0; k < s->nsnd; k++) { Snd *q = &s->snd[k]; if (q->group == i && !q->streamed) { buf_free(s, q); q->d = 0; q->z = 0; q->info = 0; } }
    free(g->mem); g->mem = 0; g->loaded = 0; g->pak = 0; g->cnt = 0; return v_bool(1);
}
FN(b_grp_loaded) { NEED(1); Group *g = group(st(vm), ID(0)); return v_bool(g && g->loaded); }
FN(b_grp_progress) { NEED(1); Group *g = group(st(vm), ID(0)); RET(g && g->loaded ? 100 : 0); }
FN(b_grp_stop) { NEED(1); S *s = st(vm); int64_t i = ID(0); ALL(v) if (v->s->group == i) stop(s, v); return V_U; }
FN(b_grp_gain) { NEED(2); S *s = st(vm); Group *g = group(s, ID(0)); if (g) { ramp_set(&g->gain, NUM(1), OPT(2, 0)); s->fading = 1; } return V_U; }
FN(b_grp_get_gain) { NEED(1); Group *g = group(st(vm), ID(0)); RET(g ? g->gain.v : 0); }
FN(b_grp_name) { NEED(1); Group *g = group(st(vm), ID(0)); const char *n = g ? g->name : "<undefined>"; return v_str(str_new(vm, n, strlen(n))); }

FN(b_stream) {
    NEED(1); S *s = st(vm); Str *f = v_string(vm, a[0]).u.s; int i = 0; while (i < s->nst && s->st[i]) i++;
    if (i == s->nst) { Snd **p = i < VOICE0 - STREAM0 ? realloc(s->st, (i + 1) * sizeof *p) : 0; if (!p) RET(-1); s->st = p; p[s->nst++] = 0; }
    Snd *q = calloc(1, sizeof *q + f->len + 1); if (!q) RET(-1);
    char *n = (char *)(q + 1); memcpy(n, f->s, f->len); q->name = q->file = n; q->streamed = 1; q->pitch = 1; q->gain.v = 1; s->st[i] = q; RET(STREAM0 + i);
}
FN(b_stream_free) { NEED(1); S *s = st(vm); int64_t i = ID(0); Snd *q = i >= STREAM0 ? asset(s, i) : 0; if (!q) RET(-1); ALL(v) if (v->s == q) stop(s, v); buf_free(s, q); free(q->fmem); free(q); s->st[i - STREAM0] = 0; RET(1); }

FN(b_em_new) {
    UNUSED; S *s = st(vm); int i = 0; while (i < s->nem && s->em[i].used) i++;
    if (i == s->nem) { Emitter *p = i < 65536 ? realloc(s->em, (i + 16) * sizeof *p) : 0; if (!p) vm_err(vm, "too many audio emitters"); memset(p + i, 0, 16 * sizeof *p); s->em = p; s->nem += 16; }
    s->em[i] = (Emitter){ .used = 1, .gain = 1, .pitch = 1, .fall = { 100, 100000, 1 }, .mask = 1 }; RET(i);
}
FN(b_em_free) { NEED(1); S *s = st(vm); int e = emitter(s, ID(0)); if (e >= 0) { ALL(v) if (v->em == e) stop(s, v); s->em[e].used = 0; } return V_U; }
FN(b_em_exists) { NEED(1); S *s = st(vm); return v_bool(emitter(s, ID(0)) >= 0); }
static Emitter *em(Vm *vm, Val v) { S *s = st(vm); int e = emitter(s, idof(vm, v)); if (e < 0) vm_err(vm, "this audio emitter does not exist"); return &s->em[e]; }
FN(b_em_pos) { NEED(4); Emitter *e = em(vm, a[0]); for (int i = 0; i < 3; i++) e->pos[i] = (float)NUM(i + 1); return V_U; }
FN(b_em_vel) { NEED(4); Emitter *e = em(vm, a[0]); for (int i = 0; i < 3; i++) e->vel[i] = (float)NUM(i + 1); return V_U; }
FN(b_em_fall) { NEED(4); Emitter *e = em(vm, a[0]); for (int i = 0; i < 3; i++) e->fall[i] = (float)NUM(i + 1); return V_U; }
FN(b_em_gain) { NEED(2); em(vm, a[0])->gain = good(NUM(1), 0, 1000); return V_U; }
FN(b_em_pitch) { NEED(2); em(vm, a[0])->pitch = good(NUM(1), 1 / 256.f, 256); return V_U; }
FN(b_em_mask) { NEED(2); em(vm, a[0])->mask = (int)v_int(vm, a[1]); return V_U; }
#define EG(n, f) FN(n) { NEED(1); RET(em(vm, a[0])->f); }
EG(b_eg_gain, gain) EG(b_eg_pitch, pitch) EG(b_eg_x, pos[0]) EG(b_eg_y, pos[1]) EG(b_eg_z, pos[2]) EG(b_eg_vx, vel[0]) EG(b_eg_vy, vel[1]) EG(b_eg_vz, vel[2]) EG(b_eg_mask, mask)

FN(b_old_play) { NEED(1); S *s = st(vm); RET(play(s, asset(s, ID(0)), 0, 0, 1, -1, 1, -1)); }
FN(b_old_loop) { NEED(1); S *s = st(vm); RET(play(s, asset(s, ID(0)), 0, 1, 1, -1, 1, -1)); }
FN(b_old_volume) { NEED(2); return b_gain(vm, 2, a); }

const Builtin bi_snd[] = {
    {"audio_play_sound",b_play},{"audio_play_sound_at",b_play_at},{"audio_play_sound_on",b_play_on},{"audio_play_sound_ext",b_play_ext},{"audio_stop_sound",b_stop},{"audio_stop_all",b_stop_all},
    {"audio_pause_sound",b_pause},{"audio_resume_sound",b_resume},{"audio_pause_all",b_pause_all},{"audio_resume_all",b_resume_all},{"audio_is_playing",b_playing},{"audio_is_paused",b_paused},
    {"audio_sound_gain",b_gain},{"audio_sound_get_gain",b_get_gain},{"audio_sound_pitch",b_pitch},{"audio_sound_get_pitch",b_get_pitch},{"audio_sound_length",b_length},{"audio_sound_loop",b_loop},{"audio_sound_get_loop",b_get_loop},
    {"audio_sound_get_track_position",b_get_pos},{"audio_sound_set_track_position",b_set_pos},{"audio_exists",b_exists},{"audio_get_name",b_name},{"audio_get_type",b_type},
    {"audio_master_gain",b_master},{"audio_set_master_gain",b_set_master},{"audio_get_master_gain",b_get_master},{"audio_channel_num",b_channels},{"audio_system_is_available",b_true},{"audio_system_is_initialised",b_true},{"audio_debug",b_nothing},
    {"audio_group_load",b_grp_load},{"audio_group_unload",b_grp_unload},{"audio_group_is_loaded",b_grp_loaded},{"audio_group_load_progress",b_grp_progress},{"audio_group_stop_all",b_grp_stop},{"audio_group_set_gain",b_grp_gain},{"audio_group_get_gain",b_grp_get_gain},{"audio_group_name",b_grp_name},
    {"audio_create_stream",b_stream},{"audio_destroy_stream",b_stream_free},{"audio_falloff_set_model",b_nothing},
    {"audio_emitter_create",b_em_new},{"audio_emitter_free",b_em_free},{"audio_emitter_exists",b_em_exists},{"audio_emitter_position",b_em_pos},{"audio_emitter_velocity",b_em_vel},{"audio_emitter_falloff",b_em_fall},{"audio_emitter_gain",b_em_gain},{"audio_emitter_pitch",b_em_pitch},{"audio_emitter_set_listener_mask",b_em_mask},
    {"audio_emitter_get_gain",b_eg_gain},{"audio_emitter_get_pitch",b_eg_pitch},{"audio_emitter_get_x",b_eg_x},{"audio_emitter_get_y",b_eg_y},{"audio_emitter_get_z",b_eg_z},{"audio_emitter_get_vx",b_eg_vx},{"audio_emitter_get_vy",b_eg_vy},{"audio_emitter_get_vz",b_eg_vz},{"audio_emitter_get_listener_mask",b_eg_mask},
    {"audio_listener_position",b_nothing},{"audio_listener_velocity",b_nothing},{"audio_listener_orientation",b_nothing},{"audio_listener_set_position",b_nothing},{"audio_listener_set_velocity",b_nothing},{"audio_listener_set_orientation",b_nothing},{"audio_listener_get_count",b_one},{"audio_listener_get_info",b_zero},{"audio_get_listener_count",b_one},{"audio_get_listener_mask",b_one},{"audio_set_listener_mask",b_nothing},{"audio_sound_get_listener_mask",b_one},{"audio_sound_set_listener_mask",b_nothing},
    {"sound_play",b_old_play},{"sound_loop",b_old_loop},{"sound_stop",b_stop},{"sound_stop_all",b_stop_all},{"sound_isplaying",b_playing},{"sound_volume",b_old_volume},
    {0,0}
};

/* ---------- Vorbis (third party, public domain or MIT) ---------- */
#ifndef NDEBUG
#define NDEBUG                                      /* damaged files must end in silence, not in abort() */
#endif
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
/* Its tables need sine and cosine from 0 to pi, as floats. The library versions work with doubles inside,
 * which this processor has to do in software: millions of instructions at the start of every sound. */
static float quarter(float x, int c) {              /* 0 to pi/2; c = cosine */
    if (x > 0.785398163f) { x = 1.570796327f - x; c = !c; }
    float z = x * x; return c ? 1 - z * 0.5f + z * z * (4.1666646e-2f + z * (-1.3887316e-3f + z * 2.4433157e-5f)) : x + x * z * (-1.6666655e-1f + z * (8.3321609e-3f - z * 1.9515296e-4f));
}
static float fsin(float x) { return quarter(x > 1.570796327f ? 3.141592654f - x : x, 0); }
static float fcos(float x) { return x > 1.570796327f ? -quarter(3.141592654f - x, 1) : quarter(x, 1); }
#undef M_PI
#define M_PI 3.141592654f
#define sin(x) fsin((float)(x))
#define cos(x) fcos((float)(x))
#define ldexp(x, n) ldexpf((float)(x), n)
#include "third_party/stb_vorbis.c"
#undef sin
#undef cos
#undef ldexp
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
