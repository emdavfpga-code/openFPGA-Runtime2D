"""Tests for src/img.c and src/snd.c: every picture and sound is made here and compared through a small C driver.
The GameMaker QOI encoder follows the same notes as the decoder, so it shows that the two agree, not that the notes are right.
FUZZ_SECONDS sets the time for damaged files. ffmpeg (if present) makes the Ogg files and checks the ADPCM decoders."""
import array, bisect, bz2, collections, glob, math, os, random, shutil, struct, subprocess, sys, tempfile, time, zlib
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE); sys.path.insert(0, HERE); from gmfile import Game
from concurrent.futures import ThreadPoolExecutor
TMP = tempfile.mkdtemp(); SRC = [f for f in sorted(glob.glob(ROOT + '/src/*.c')) if not f.endswith('main.c')]; FUZZ = float(os.environ.get('FUZZ_SECONDS', 20)); P = struct.pack
DRIVER = r'''
#include "vm_int.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
void *__real_malloc(size_t), *__real_calloc(size_t, size_t), *__real_realloc(void *, size_t); void __real_free(void *);
static size_t now, peak;
static void *in(void *p) { if (p) { now += malloc_usable_size(p); if (now > peak) peak = now; } return p; }
void *__wrap_malloc(size_t n) { return in(__real_malloc(n)); }
void *__wrap_calloc(size_t n, size_t m) { return in(__real_calloc(n, m)); }
void *__wrap_realloc(void *p, size_t n) { size_t o = p ? malloc_usable_size(p) : 0; void *q = __real_realloc(p, n); if (q) { now -= o; in(q); } return q; }
void __wrap_free(void *p) { if (p) now -= malloc_usable_size(p); __real_free(p); }
static double sec(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static uint32_t seed; static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static char dir[400];
static uint8_t *rd(const char *n, uint32_t *len) { FILE *f = fopen(n, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); long k = ftell(f); rewind(f); uint8_t *d = malloc(k ? k : 1); *len = fread(d, 1, k, f); fclose(f); return d; }
static uint8_t *pload(const char *n, uint32_t *len) { char b[900]; snprintf(b, sizeof b, "%s/%s", dir, n); return rd(b, len); }
static const Plat plat = { pload, 0, 0 };
static void damage(uint8_t *d, uint32_t from, uint32_t n) { static const int c[] = { 1, 1, 2, 4, 16 }; for (int k = c[rnd() % 5]; k--;) { uint32_t p = from + rnd() % (n - from); if (rnd() & 1) d[p] = rnd(); else if (p + 4 <= n) { uint32_t v[] = { 0, 1, ~0u, 0x7FFFFFFF, 0x80000000, rnd() % n, rnd() }, x = v[rnd() % 7]; if (rnd() & 1) x = __builtin_bswap32(x); memcpy(d + p, &x, 4); } } }
static void say(const char *s) { printf("print %s\n", s); }
static void quiet(const char *s) { (void)s; }
static Gm g; static Vm vm;
static int start(uint8_t *d, uint32_t n) { memset(&g, 0, sizeof g); if (gm_load(&g, d, n)) { printf("load error %s\n", g.err); return 1; } if (vm_init(&vm, &g)) return 1; vm.plat = &plat; vm.print = say; return snd_init(&vm); }
static Val call(const char *f, int n, Val *a) { int k = vm_builtin_find(f); if (k < 0) { printf("no function %s\n", f); exit(1); } return vm_builtin_call(&vm, k, n, a); }
int main(int c, char **v) {
    char err[200]; Image im; uint32_t n; setvbuf(stdout, 0, _IOFBF, 65536);
    if (!strcmp(v[1], "img")) for (int i = 2; i < c; i++) {
        uint8_t *d = rd(v[i], &n); char o[900]; snprintf(o, sizeof o, "%s.out", v[i]); if (img_decode(d, n, &im, err, sizeof err)) { printf("error %s\n", err); free(d); continue; }
        FILE *f = fopen(o, "wb"); for (int k = 0; k < im.w * im.h; k++) { uint32_t p = im.idx ? im.pal[im.idx[k]] : im.px[k]; fwrite(&p, 4, 1, f); } fclose(f); printf("%d %d %d\n", im.w, im.h, im.idx ? im.npal : 0); img_free(&im); free(d); size_t pool = (6u << 20) + 4096; if ((now > pool ? now - pool : now) > 70000) { printf("leak %zu\n", now); return 1; }
    }
    else if (!strcmp(v[1], "bench")) for (int i = 2; i < c; i++) {
        uint8_t *d = rd(v[i], &n); size_t b = now; peak = now; double t = sec(); int k = 0; do { if (img_decode(d, n, &im, err, sizeof err)) { printf("error %s\n", err); return 1; } k++; if (sec() - t < .3) img_free(&im); else break; } while (1);
        t = (sec() - t) / k; printf("%.1f %zu %zu\n", t * 1000, (peak - b) / 1024, (now - b) / 1024); img_free(&im); free(d);
    }
    else if (!strcmp(v[1], "one")) { uint8_t *d = rd(v[2], &n); return img_decode(d, n, &im, err, sizeof err); }
    else if (!strcmp(v[1], "fuzz")) {                /* seconds, seed, files */
        double end = sec() + atof(v[2]); seed = atoi(v[3]) * 7919 + 1; long runs = 0, ok = 0; int k = c - 4; uint8_t **d = calloc(k, sizeof *d); uint32_t *l = calloc(k, 4); for (int i = 0; i < k; i++) d[i] = rd(v[4+i], &l[i]); size_t base = now; peak = 0;
        while (sec() < end) { int i = rnd() % k; uint32_t m = rnd() % 8 ? l[i] : rnd() % l[i]; uint8_t *q = malloc(m + !m); memcpy(q, d[i], m); if (m > 8) damage(q, 4, m); if (!img_decode(q, m, &im, err, sizeof err)) { ok++; img_free(&im); } free(q); runs++; if (now != base) { printf("leak\n"); return 1; } }
        printf("%ld %ld %zu\n", runs, ok, (peak - base) / 1024);
    }
    else if (!strcmp(v[1], "sfuzz")) {               /* seconds, seed, folder, files */
        double end = sec() + atof(v[2]); seed = atoi(v[3]) * 7919 + 1; snprintf(dir, sizeof dir, "%s", v[4]); long runs = 0, played = 0; static int16_t buf[4096]; int k = c - 5; uint8_t **d = calloc(k, sizeof *d); uint32_t *l = calloc(k, 4); for (int i = 0; i < k; i++) d[i] = rd(v[5+i], &l[i]);
        while (sec() < end) {
            int i = rnd() % k; n = l[i]; uint8_t *q = malloc(n); memcpy(q, d[i], n); const uint8_t *so = memmem(q, n, "SOND", 4); damage(q, so - q + 4, n);
            if (start(q, n)) { free(q); runs++; continue; } vm.print = quiet; vm.jb_set = 1; if (!setjmp(vm.jb)) {
                for (int s = 0; s < 6; s++) { Val a[] = { v_real(s), v_real(1), v_bool(rnd() & 1), v_real(1), v_real(rnd() % 3 ? 0 : rnd() % 1000 / 300.), v_real(rnd() % 4 ? 1 : 3) }; if (v_num(&vm, call("audio_play_sound", 6, a)) >= 0) played++; call("audio_sound_length", 1, a); }
                for (int m = 0; m < 12; m++) snd_mix(&vm, buf, 2000);
                Val p[] = { v_real(rnd() % 6), v_real(rnd() % 100 / 30.) }; call("audio_sound_set_track_position", 2, p); snd_mix(&vm, buf, 2000); call("audio_stop_all", 0, 0);
            }
            free(q); runs++;                          /* the sound state itself is leaked: the runtime never closes it */
        }
        printf("%ld %ld\n", runs, played);
    }
    else if (!strcmp(v[1], "mixcost")) {             /* file, output frames, sound ids: the work for one emulator run */
        uint8_t *d = rd(v[2], &n); if (start(d, n)) return 1; int left = atoi(v[3]); static int16_t buf[1600]; for (int i = 4; i < c; i++) { Val a[] = { v_real(atoi(v[i])), v_real(0), v_bool(1) }; if (v_num(&vm, call("audio_play_sound", 3, a)) < 0) return 1; } for (; left > 0; left -= 800) snd_mix(&vm, buf, left < 800 ? left : 800);
    }
    else {                                           /* run: game file, folder, script, output */
        uint8_t *d = rd(v[2], &n); snprintf(dir, sizeof dir, "%s", v[3]); if (start(d, n)) return 1; FILE *s = fopen(v[4], "r"), *o = fopen(v[5], "wb"); char ln[600]; static int16_t buf[96000 * 2]; double r = -1, var[10] = {0}; peak = now; size_t base = now;
        if (setjmp(vm.jb)) { printf("vm error %s\n", vm.err); return 1; }
        while (fgets(ln, sizeof ln, s)) {
            char *w[12]; int k = 0; for (char *t = strtok(ln, " \n"); t && k < 12; t = strtok(0, " \n")) w[k++] = t; if (!k) continue;
            if (!strcmp(w[0], "mix")) { int m = atoi(w[1]), z = k > 2 ? atoi(w[2]) : 800; while (m > 0) { int q = m < z ? m : z; snd_mix(&vm, buf, q); fwrite(buf, 4, q, o); m -= q; } }
            else if (!strcmp(w[0], "frame")) for (int i = atoi(w[1]); i--;) snd_frame(&vm);
            else if (!strcmp(w[0], "set")) var[atoi(w[1])] = r;
            else if (!strcmp(w[0], "peak")) { printf("%zu\n", (peak - base) / 1024); peak = now; }
            else { Val a[12]; for (int i = 1; i < k; i++) a[i-1] = *w[i] == '"' ? v_str(str_new(&vm, w[i] + 1, strlen(w[i]) - 1)) : v_real(*w[i] == '$' ? var[w[i][1] - '0'] : atof(w[i])); Val x = call(w[0], k - 1, a); if (x.t == V_UNDEF) puts("-"); else if (x.t == V_STR) puts(x.u.s->s); else { r = v_num(&vm, x); printf("%g\n", r); } }
        }
        fclose(o);
    }
    return 0;
}
'''
fails = 0
def ok(good, name, more=''):
    global fails
    if not good: fails += 1; print('FAIL', name, more)
def build(out, objs, *flags):                        # linked with what make built, which uses the same options
    subprocess.run(['gcc', '-std=gnu11', '-O2', '-g', '-I', ROOT + '/src', *flags, '-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free', '-o', out, TMP + '/driver.c', *[ROOT + '/build/' + objs + '.o/' + os.path.basename(f)[:-2] + '.o' for f in SRC], '-lm'], check=True)
def sh(exe, *a, t=120):
    r = subprocess.run([exe, *map(str, a)], capture_output=True, text=True, errors='replace', timeout=t, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0'))
    if r.returncode: raise SystemExit('%s failed: %s\n%s' % (a[0], r.stdout[-500:], r.stderr[-3000:]))
    return r.stdout.split('\n')[:-1]
rnd = random.Random(5)

# ---------- pictures ----------
norm = lambda p: p if p[3] else (0, 0, 0, 0)
def png(w, h, typ, depth, rows, filt=None, plte=b'', trns=b'', level=6, strat=0, split=0, lace=0):     # rows: packed bytes per row
    bpp = max(1, {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[typ] * depth // 8); raw = bytearray(); prev = bytes(len(rows[0]))
    for y, r in enumerate(rows):
        f = y % 5 if filt is None else filt; raw.append(f); o = bytearray(r)
        for i in range(len(r)):
            a = r[i-bpp] if i >= bpp else 0; b = prev[i]; c = prev[i-bpp] if i >= bpp else 0
            q = a + b - c; pa, pb, pc = abs(q - a), abs(q - b), abs(q - c); pae = a if pa <= pb and pa <= pc else b if pb <= pc else c
            o[i] = (r[i] - (0, a, b, (a + b) >> 1, pae)[f]) & 255
        raw += o; prev = r
    z = zlib.compressobj(level, zlib.DEFLATED, 15, 9, strat); z = z.compress(bytes(raw)) + z.flush(); ch = lambda t, d: P('>I', len(d)) + t + d + P('>I', zlib.crc32(t + d))
    parts = [z[i:i+split] for i in range(0, len(z), split)] if split else [z]
    return b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', P('>IIBBBBB', w, h, depth, typ, 0, 0, lace)) + (ch(b'PLTE', plte) if plte else b'') + (ch(b'tRNS', trns) if trns else b'') + ch(b'tEXt', b'a\0b') + b''.join(ch(b'IDAT', p) for p in parts) + ch(b'IEND', b'')
def pngcase(w, h, typ, depth, ncol, trns, **k):      # returns file and pixels
    n = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[typ]; top = (1 << depth) - 1; pool = [tuple(rnd.randint(0, top) for _ in range(n)) for _ in range(ncol)]; plte = tr = b''
    if typ == 3: np = min(top + 1, max(1, ncol)); pal = [tuple(rnd.randrange(256) for _ in range(3)) for _ in range(np)]; plte = bytes(sum(pal, ())); al = [rnd.choice((0, 128, 255)) for _ in range(np // 2 + 1)] if trns else []; tr = bytes(al); pool = [(i,) for i in range(np)]
    key = pool[0] if trns and typ in (0, 2) else None
    if key: tr = b''.join(P('>H', x) for x in key)
    pix, rows = [], []
    for y in range(h):
        vals = []
        while len(vals) < w: vals += [rnd.choice(pool)] * rnd.choice((1, 1, 1, 2, 9))
        vals = vals[:w]; bits = 0; out = bytearray()
        flat = [x for v in vals for x in v]
        if depth == 16: out = bytearray(b''.join(P('>H', x) for x in flat))
        elif depth == 8: out = bytearray(flat)
        else:
            for i in range(0, len(flat), 8 // depth): c = 0; g = flat[i:i + 8 // depth]; [c := c << depth | x for x in g]; out.append(c << depth * (8 // depth - len(g)) & 255)
        rows.append(bytes(out)); s = lambda x: x >> 8 if depth == 16 else x * 255 // top
        for v in vals:
            if typ == 3: p = pal[v[0]] + ((al[v[0]] if v[0] < len(al) else 255),)
            elif typ in (0, 4): p = (s(v[0]),) * 3 + ((s(v[1]) if typ == 4 else 0 if v == key else 255),)
            else: p = tuple(map(s, v[:3])) + ((s(v[3]) if typ == 6 else 0 if v == key else 255),)
            pix.append(norm(p))
    return png(w, h, typ, depth, rows, plte=plte, trns=tr, **k), pix
def fioq(w, h, pix, plain=False, times=1):                   # section 3.3 of docs/format-notes.md, choosing at random between the forms that fit
    if times > 1: one = fioq(w, h, pix, plain)[12:]; two = fioq(w, h, pix * 2, plain)[12+len(one):]; o = one + two * (times - 1); return b'fioq' + P('<HHI', w, h * times, len(o)) + o      # from the second copy on the colour table repeats
    o = bytearray(); tab = [(0, 0, 0, 0)] * 64; cur = (0, 0, 0, 255); i = 0; sg = lambda d, b: -(1 << b - 1) <= d < 1 << b - 1
    while i < len(pix):
        p = pix[i]; run = 0
        while i + run < len(pix) and pix[i+run] == cur and run < 8224: run += 1
        if run: k = run if plain or run > 40 else rnd.randint(1, run); n = k - 1; o += bytes([0x40 | n]) if n < 32 else bytes([0x60 | (n - 32) >> 8, (n - 32) & 255]); i += k; continue
        d = [((a - b + 128) & 255) - 128 for a, b in zip(p, cur)]; forms = []; slot = (p[0] ^ p[1] ^ p[2] ^ p[3]) & 63
        if tab[slot] == p: forms.append(bytes([slot]))
        if not d[3] and all(sg(x, 2) for x in d[:3]): forms.append(bytes([0x80 | (d[0] & 3) << 4 | (d[1] & 3) << 2 | d[2] & 3]))
        if not d[3] and sg(d[0], 5) and sg(d[1], 4) and sg(d[2], 4): forms.append(bytes([0xC0 | d[0] & 31, (d[1] & 15) << 4 | d[2] & 15]))
        if all(sg(x, 5) for x in d): forms.append((0xE00000 | (d[0] & 31) << 15 | (d[1] & 31) << 10 | (d[2] & 31) << 5 | d[3] & 31).to_bytes(3, 'big'))
        forms.append(bytes([0xF0 | sum(8 >> k for k in range(4) if d[k])]) + bytes(p[k] for k in range(4) if d[k]))
        o += forms[0] if plain else rnd.choice(forms); cur = p; tab[slot] = p; i += 1
    return b'fioq' + P('<HHI', w, h, len(o)) + o
def bzq(q, w, h, new, level=9): return b'2zoq' + P('<HH', w, h) + (P('<I', len(q)) if new else b'') + bz2.compress(q, level)
def picture(w, h, ncol, near=False):
    pool = [tuple(rnd.randrange(256) for _ in range(3)) + (rnd.choice((255, 255, 128, 0)),) for _ in range(ncol)]; pix = []; c = pool[0]
    while len(pix) < w * h:
        c = tuple((x + rnd.randint(-9, 9)) & 255 for x in c) if near else rnd.choice(pool); pix += [c] * rnd.choice((1, 1, 2, 5, 60, 9000 if rnd.random() < .02 else 1))
    return pix[:w*h]
def pictures():
    files = []; add = lambda name, data, pix, w, h: files.append((name, data, pix, w, h))
    for typ, depths in ((0, (1, 2, 4, 8, 16)), (2, (8, 16)), (3, (1, 2, 4, 8)), (4, (8, 16)), (6, (8, 16))):
        for depth in depths:
            for f in (0, 1, 2, 3, 4, None):
                for tr in ((0, 1) if typ in (0, 2, 3) else (0,)):
                    w, h, nc = rnd.randint(1, 70), rnd.randint(5, 40), rnd.choice((2, 30, 700)); d, pix = pngcase(w, h, typ, depth, nc, tr, filt=f, level=rnd.choice((0, 1, 6, 9)), strat=rnd.choice((0, 0, zlib.Z_FIXED, zlib.Z_HUFFMAN_ONLY, zlib.Z_RLE)), split=rnd.choice((0, 0, 1, 7, 100))); add('png type %d depth %d filter %s trns %d' % (typ, depth, f, tr), d, pix, w, h)
    d, pix = pngcase(300, 220, 6, 8, 5000, 0, level=9); add('png larger than the window', d, pix, 300, 220)
    pix = [(7, 7, 7, 255)] * 40000; add('png long matches', png(400, 100, 2, 8, [bytes([7] * 1200)] * 100, level=9), pix, 400, 100)
    v = list(range(256)) + [0x0180]; row = b''.join(P('>H', x << 8 if x != 0x0180 else x) for x in v); add('png grey 16 with 257 colours', png(257, 1, 0, 16, [row], trns=P('>H', 0x0180)), [(x,) * 3 + (255,) if x != 0x0180 else (0, 0, 0, 0) for x in v], 257, 1)
    for n in (1, 255, 256, 257, 300):                # the change to 32 bits
        for z in (0, 1):
            pix = [(i & 255, i >> 8, 9, 255) for i in range(n - z)] + [(i, 1, 2, 0) for i in range(5 * z)]; pix += [pix[i % len(pix)] for i in range(40 * 40 - len(pix))]; add('%d colours%s' % (n, ', one of them transparent' * z), fioq(40, 40, pix), list(map(norm, pix)), 40, 40)
    for i in range(40):
        w, h = rnd.randint(1, 150), rnd.randint(1, 150); pix = picture(w, h, rnd.choice((1, 5, 200, 2000)), i & 1); q = fioq(w, h, pix); n = list(map(norm, pix)); add('qoi %d' % i, q, n, w, h)
        for new in (0, 1): add('bz2 qoi %d %d' % (i, new), bzq(q, w, h, new, rnd.choice((1, 9))) + bytes(5), n, w, h)
    w, h = 300, 300; pix = [tuple(rnd.randrange(256) for _ in range(4)) for _ in range(w * h)]; q = fioq(w, h, pix); assert len(q) > 250000; add('bz2 with several blocks', bzq(q, w, h, 1, 1), list(map(norm, pix)), w, h)
    pix = [(0, 0, 0, 0)] * (2048 * 512); add('empty page', bzq(fioq(2048, 512, pix), 2048, 512, 1), pix, 2048, 512)
    names = []
    for i, f in enumerate(files): names.append('%s/p%d' % (TMP, i)); open(names[-1], 'wb').write(f[1])
    for exe in (PC, CHECK):
        out = sh(exe, 'img', *names)
        for (name, d, pix, w, h), fn, l in zip(files, names, out):
            nc = len(set(pix)); want = '%d %d %d' % (w, h, nc if nc <= 256 else 0); got = l
            if ok(got == want, name, 'want %s got %s' % (want, got)) or got != want: continue
            ok(open(fn + '.out', 'rb').read() == bytes(x for p in pix for x in p), name, 'pixels differ')
        ok(len(out) == len(files), 'number of answers')
    bad = [('interlaced', png(4, 4, 0, 8, [bytes(4)] * 4, lace=1), 'interlaced'), ('cut', files[0][1][:-30], 'short'), ('huge', P('<4sHHI', b'fioq', 16384, 16384, 9) + bytes(9), 'short'), ('zero', P('<4sHHI', b'fioq', 0, 5, 9) + bytes(9), 'impossible'), ('huge png', png(16000, 16000, 6, 8, [bytes(4)]), 'short'), ('nothing', b'', 'unknown'), ('dds', b'DDS ' + bytes(200), 'DDS')]
    for n, d, w in bad: open(TMP + '/bad', 'wb').write(d); o = sh(CHECK, 'img', TMP + '/bad'); ok(o[0].startswith('error') and w in o[0], 'error text: ' + n, o)
    print('pictures: %d files x 2 builds, %d error texts' % (len(files), len(bad)))
    small = [n for n, f in zip(names, files) if len(f[1]) < 30000]; r = [subprocess.Popen([CHECK, 'fuzz', str(FUZZ / 2), str(i), *small], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors='replace', env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0')) for i in range(4)]; tot = 0
    for p in r: o, e = p.communicate(); ok(p.returncode == 0, 'damaged pictures', o + e[:2500]); tot += int(o.split()[0]) if p.returncode == 0 else 0; pk = o.split()[-1:]
    print('damaged pictures: %d tried, most memory %s KB' % (tot, pk[0] if pk else '?'))
def pages(times, h=128):                             # 2048 x (h x times): sprites on an empty page
    w = 2048; res = []
    for ncol, label in ((60, 'under 256 colours'), (3000, 'over 256 colours')):
        rows = [[(0, 0, 0, 0)] * w for _ in range(h)]; pool = [tuple(rnd.randrange(256) for _ in range(3)) + (255,) for _ in range(ncol)]
        for _ in range(60 * h // 128):
            sw = rnd.randint(16, 64); x0, y0 = rnd.randrange(w - 64), 0 if h < 66 else rnd.randrange(h - 65); cs = rnd.sample(pool, 12)
            for y in range(min(sw, h)):
                x = x0 + rnd.randrange(8)
                while x < x0 + sw: k = rnd.choice((1, 2, 3, 6)); rows[y0+y][x:x+k] = [rnd.choice(cs)] * k; x += k
        rows = [r[:w] for r in rows]; rows[0][0] = pool[0]; pix = [p for r in rows for p in r]; full = sum(p[3] > 0 for p in pix) * 100 // len(pix); q = fioq(w, h, pix, True, times); raw = b''
        for r in rows: b = bytes(x for p in r for x in p); raw += b'\1' + bytes((x - y) & 255 for x, y in zip(b, bytes(4) + b))
        ch = lambda t, d: P('>I', len(d)) + t + d + P('>I', zlib.crc32(t + d)); g = b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', P('>IIBBBBB', w, h * times, 8, 6, 0, 0, 0)) + ch(b'IDAT', zlib.compress(raw * times, 6)) + ch(b'IEND', b'')
        for n, d in (('png', g), ('qoi', q), ('bz2 qoi', bzq(q, w, h * times, 1))): f = '%s/page_%s_%d_%d' % (TMP, n[:3], ncol, times); open(f, 'wb').write(d); res.append((n, label, f, len(d), full))
    return res
def bench(res):
    print('  test page: %d%% covered by sprites' % res[0][4]); out = sh(PC, 'bench', *[r[2] for r in res])
    for (n, label, f, sz, _), l in zip(res, out): t, pk, left = l.split(); print('  2048x2048 %-8s %-18s %5d KB file: %6s ms, peak memory %6s KB, picture %6s KB' % (n, label, sz // 1024, t, pk, left))

# ---------- sounds ----------
def wav(ch, rate, tag, bits, data, align=None, ext=b'', fact=None, odd=False):
    align = align or ch * bits // 8; f = P('<HHIIHH', tag, ch, rate, rate * align, align, bits) + ext; b = b'WAVE' + (b'LIST' + P('<I', 5) + b'hello\0' if odd else b'') + b'fmt ' + P('<I', len(f)) + f + (b'fact' + P('<II', 4, fact) if fact is not None else b'') + b'data' + P('<I', len(data)) + data + b'\0' * (len(data) & 1); return b'RIFF' + P('<I', len(b)) + b
s16 = lambda l: P('<%dh' % len(l), *l)
def game(sounds, groups=('audiogroup_default',), long=False, path=None):      # sounds: name, file, flags, volume, group, audio index, data (in the main file)
    g = Game(); g.room('r', ccode=g.code('r', [('pushi', 0), ('popz', 'e')])); d = bytearray(g.build())
    o = 8
    while o < len(d): d[o:o+4] = d[o:o+4].lower() if d[o:o+4] in (b'SOND', b'AGRP', b'AUDO') else d[o:o+4]; o += 8 + struct.unpack('<I', d[o+4:o+8])[0]      # hide the builder's own, ours follow
    def chunk(n, f): d.extend(n + bytes(4)); p = len(d); f(); d.extend(bytes(-len(d) % 16)); d[p-4:p] = P('<I', len(d) - p)
    u = lambda *x: d.extend(P('<%dI' % len(x), *[k & 0xFFFFFFFF for k in x])); sp = {}
    def strings():
        for t in {x for s in sounds for x in (s[0], s[1], '.wav')} | set(groups) | ({path} if path else set()): u(len(t)); sp[t] = len(d); d.extend(t.encode() + b'\0'); d.extend(bytes(-len(d) % 4))
    def plist(items, f):
        u(len(items)); t = len(d); u(*[0] * len(items))
        for i, x in enumerate(items): d[t+4*i:t+4*i+4] = P('<I', len(d)); f(x)
    def sond(s): u(sp[s[0]], s[2], sp['.wav'], sp[s[1]], 0); d.extend(P('<ff', s[3], 0)); u(s[4], s[5]); d.extend(P('<f', 12.5) if long else b'')
    chunk(b'TEXT', strings); chunk(b'SOND', lambda: plist(sounds, sond)); chunk(b'AGRP', lambda: plist(groups, lambda g: (u(sp[g]), u(sp[path]) if path else 0)))
    chunk(b'AUDO', lambda: plist([s[6] for s in sounds if s[6] is not None], lambda b: (u(len(b)), d.extend(b), d.extend(bytes(-len(d) % 4))))); d[4:8] = P('<I', len(d) - 8); return bytes(d)
def group_file(blobs):
    d = bytearray(b'FORM\0\0\0\0AUDO\0\0\0\0'); d += P('<I', len(blobs)) + bytes(4 * len(blobs))
    for i, b in enumerate(blobs): d[20+4*i:24+4*i] = P('<I', len(d)); d += P('<I', len(b)) + b + bytes(-len(b) % 4)
    d[12:16] = P('<I', len(d) - 16); d[4:8] = P('<I', len(d) - 8); return bytes(d)
def run(path, script, exe=None): open(TMP + '/script', 'w').write(script); o = sh(exe or CHECK, 'run', path, TMP, TMP + '/script', TMP + '/mix'); a = array.array('h'); a.frombytes(open(TMP + '/mix', 'rb').read()); return o, a
CL = lambda x: max(-32768, min(32767, x))
STEP = [7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767]
def ima_encode(x, ch, align):                        # x: interleaved samples; returns blocks and what the decoder must give
    spb = (align - 4 * ch) * 2 // ch + 1; out = bytearray(); dec = []
    idx = [0] * ch
    for b in range(0, len(x) // ch, spb):
        fr = x[b*ch:(b+spb)*ch]; fr += [0] * (spb * ch - len(fr)); d = [[0] * ch for _ in range(spb)]; nib = [[] for _ in range(ch)]
        for c in range(ch):
            p = fr[c]; out += P('<hBB', p, idx[c], 0); d[0][c] = p
            for i in range(1, spb):
                s = STEP[idx[c]]; e = fr[i*ch+c] - p; y = 8 if e < 0 else 0; y |= min(7, abs(e) * 4 // s); df = s >> 3; df += (s >> 2) * (y & 1) + (s >> 1) * (y >> 1 & 1) + s * (y >> 2 & 1); p = CL(p - df if y & 8 else p + df); idx[c] = max(0, min(88, idx[c] + (-1, -1, -1, -1, 2, 4, 6, 8)[y & 7])); nib[c].append(y); d[i][c] = p
        for g in range(0, spb - 1, 8):
            for c in range(ch): out += bytes(nib[c][g+k] | nib[c][g+k+1] << 4 for k in (0, 2, 4, 6))
        dec += [v for r in d for v in r]
    return bytes(out), dec
def close(a, b, tol): return len(a) == len(b) and all(abs(x - y) <= tol for x, y in zip(a, b))
FF = shutil.which('ffmpeg')
def ff(*a): subprocess.run([FF, '-v', 'error', '-y', *a], check=True)
def raw(path): ff('-i', path, '-f', 's16le', TMP + '/raw'); a = array.array('h'); a.frombytes(open(TMP + '/raw', 'rb').read()); return list(a)
def tone(n, ch, rate, amp=9000): return [int(amp * (math.sin(6.28318 * (330 + 110 * c) * i / rate) + .5 * math.sin(6.28318 * (2100 + 700 * c) * i / rate) + .3 * rnd.random())) for i in range(n) for c in range(ch)]
def sounds():
    E, C, S = 0x65, 0x66, 0x64; mono = [rnd.randint(-32768, 32767) for _ in range(3000)]; st8 = [rnd.randrange(256) for _ in range(2 * 1001)]; half = [rnd.randint(-30000, 30000) for _ in range(500)]; two = tone(9000, 2, 48000)
    ib, idec = ima_encode(two, 2, 1024); mb, mdec = ima_encode(mono, 1, 256)
    L = [('snd_mono', 'a.wav', E, 1, 0, 0, wav(1, 48000, 1, 16, s16(mono), odd=True)), ('snd_st8', 'b.wav', E, 1, 0, 1, wav(2, 48000, 1, 8, bytes(st8))), ('snd_half', 'c.wav', E, .5, 0, 2, wav(1, 24000, 1, 16, s16(half))),
         ('snd_ima2', 'd.wav', E, 1, 0, 3, wav(2, 48000, 0x11, 4, ib, 1024, P('<HH', 2, 1017), 9000)), ('snd_ima1', 'e.wav', E, 1, 0, 4, wav(1, 48000, 0x11, 4, mb, 256, P('<HH', 2, 505))), ('snd_grp', 'f.wav', E, 1, 1, 0, None), ('mus_file', 'music/x', S, 1, 0, 0, None), ('snd_one', 'g.wav', E, 1, 0, 5, wav(1, 48000, 1, 16, s16([10000] * 48000)))]
    G = TMP + '/s.win'; open(G, 'wb').write(game(L, ('audiogroup_default', 'audiogroup_two'))); open(TMP + '/audiogroup1.dat', 'wb').write(group_file([wav(1, 48000, 1, 16, s16(mono[:700]))])); open(TMP + '/mus_file.ogg', 'wb').write(wav(1, 48000, 1, 16, s16(mono)))
    dup = lambda m: [x for v in m for x in (v, v)]; Z = lambda n: [0] * n
    def t(name, script, want, tol=0, exe=None): o, a = run(G, script, exe); a = list(a); ok(close(a, want, tol), name, '%d %d first difference at %s' % (len(a), len(want), next((i for i, (x, y) in enumerate(zip(a, want)) if abs(x - y) > tol), '-'))); return o
    for exe in (PC, CHECK):
        o = t('wav 16 mono', 'audio_play_sound 0 5 0\naudio_is_playing 0\nmix 3100 77\naudio_is_playing 0', dup(mono) + Z(200), exe=exe); ok(o == ['400000', '1', '0'], 'handle', o)
        t('wav 8 stereo', 'audio_play_sound 1 5 0\nmix 1001', [(x - 128) * 256 for x in st8], exe=exe)
        w = [v for i in range(499) for v in (half[i] * 2 , half[i] + half[i+1])]; t('24 kHz with volume 0.5', 'audio_play_sound 2 5 0\nmix 998', [x for v in w for x in (v / 4,) * 2], 1.01, exe=exe)
        t('IMA ADPCM stereo', 'audio_play_sound 3 5 0\nmix 9000', idec[:18000], exe=exe); t('IMA ADPCM mono', 'audio_play_sound 4 5 0\nmix 3000', dup(mdec[:3000]), exe=exe)
        t('IMA from the middle', 'audio_play_sound 3 5 0 1 0.1\nmix 1000', idec[9600:11600], exe=exe); t('loop', 'audio_play_sound 0 5 1\nmix 7000 333', dup((mono * 3)[:7000]), exe=exe)
        t('streamed file', 'audio_play_sound 6 5 0\nmix 3000', dup(mono), exe=exe)
        a, b = dup(mono[:2000]), dup(mono); t('two voices and clipping', 'audio_play_sound 0 5 0\naudio_play_sound 0 5 0\nmix 1000', [CL(2 * x) for x in a[:2000]], exe=exe)
        t('pitch 2', 'audio_play_sound 0 5 0 1 0 2\nmix 1400', dup(mono[0:2800:2]), exe=exe)
        o = t('groups', 'audio_play_sound 5 1 0\naudio_group_is_loaded 1\naudio_group_load 1\naudio_group_load 1\naudio_group_load_progress 1\naudio_play_sound 5 1 0\nmix 300\naudio_group_unload 1\nmix 100\naudio_play_sound 5 1 0\naudio_group_load 1\naudio_play_sound 5 1 0\nmix 700', dup(mono[:300]) + Z(200) + dup(mono[:700]), exe=exe); ok(o == '-1 0 1 0 100 400000 1 -1 1 400001'.split(), 'group answers', o)
        o = t('streams', 'audio_create_stream "mus_file.ogg\naudio_exists 300000\naudio_sound_length 300000\naudio_play_sound 300000 1 0\nmix 500\naudio_destroy_stream 300000\nmix 10\naudio_exists 300000\naudio_destroy_stream 300000\naudio_create_stream "none.ogg\naudio_play_sound 300000 1 0', dup(mono[:500]) + Z(20), exe=exe); ok(o == ['300000', '1', '0.0625', '400000', '1', '0', '-1', '300000', 'print sound none.ogg: the sound file is missing', '-1'], 'stream answers', o)
        o, m = run(G, 'audio_play_sound 7 1 1\nset 0\naudio_sound_gain $0 0 100\nmix 9600\naudio_sound_get_gain $0\naudio_sound_gain 7 0.5 0\naudio_sound_gain $0 1 0\nmix 4800\naudio_master_gain 0.5\nmix 4800\naudio_group_set_gain 0 0 50\nmix 4800\naudio_get_name $0', exe); m = m[::2]
        ok(abs(m[2400] - 5000) < 300 and abs(m[1200] - 7500) < 300 and m[5200] == 0 and m[14000] == 5000 and m[18000] == 2500 and abs(m[19200+1200] - 1250) < 200 and m[23000] == 0 and o[1:] == ['-', '0', '-', '-', '-', '-', 'snd_one'], 'fades and gains', (m[1200], m[2400], m[5200], m[14000], m[18000], m[20400], m[23000], o)); ok(max(abs(m[i] - m[i-1]) for i in range(1, 4800)) < 20, 'fade is smooth')
        o = t('pause', 'audio_play_sound 0 1 0\nset 0\nmix 100\naudio_pause_sound $0\naudio_is_paused 0\naudio_is_playing 0\nmix 50\naudio_sound_get_track_position $0\naudio_resume_all\nmix 100\naudio_stop_sound 0\naudio_is_playing $0\nmix 10', dup(mono[:100]) + Z(100) + dup(mono[100:200]) + Z(20), exe=exe); ok(o == ['400000', '-', '1', '1', '0.00208333', '-', '-', '0'], 'pause answers', o)
        o, m = run(G, 'audio_channel_num 2\naudio_play_sound 7 5 1\naudio_play_sound 7 9 1\naudio_play_sound 7 1 1\naudio_play_sound 7 7 1\naudio_is_playing 400000\naudio_is_playing 400001\naudio_channel_num 0\naudio_play_sound 7 5 1', exe); ok(o == ['-', '400000', '400001', '-1', '400002', '0', '1', '-', '-1'], 'priority', o)
        o, m = run(G, 'audio_play_sound 7 5 0\naudio_play_sound 7 5 1\nset 0\naudio_sound_set_track_position $0 0.5\nframe 59\naudio_is_playing 400000\naudio_sound_get_track_position $0\nframe 2\naudio_is_playing 400000\naudio_is_playing $0', exe); ok(o[3] == '1' and abs(float(o[4]) - .4833) < .01 and o[5:] == ['0', '1'], 'time passes without a mixer', o)
        o, m = run(G, 'audio_emitter_create\naudio_emitter_gain 0 0.5\naudio_play_sound_on 0 7 1 1\nmix 100\naudio_emitter_free 0\naudio_is_playing 7\naudio_play_sound_at 7 1 2 3 100 1000 1 0 5\nmix 100\naudio_sound_length 0\naudio_sound_get_gain 2\naudio_exists 99\naudio_get_name 99\naudio_is_playing -1\nsound_play 0\nsound_isplaying 0\nsound_stop_all', exe); ok(m[100] == 5000 and m[300] == 10000 and o == ['0', '-', '400000', '-', '0', '400001', '0.0625', '0.5', '0', '<undefined>', '0', '400002', '1', '-'], 'emitters and old functions', o)
    open(TMP + '/n.win', 'wb').write(game(L[:2], ('audiogroup_default', 'b'), long=True, path='x/y.dat')); o, m = run(TMP + '/n.win', 'audio_sound_length 0\naudio_group_load 1\naudio_play_sound 1 1 0'); ok(o == ['12.5', '1', '400000'], '2024.6 and 2024.14 layouts', o)
    print('sounds: WAV, IMA ADPCM, mixer and built-ins checked in 2 builds')
    fz = [game(L[:5])]
    if FF:
        fz.append(ogg(two, ib)); names = []
    else: print('ffmpeg is missing: Ogg Vorbis and MS ADPCM are NOT tested')
    names = []
    for i, d in enumerate(fz): names.append('%s/f%d.win' % (TMP, i)); open(names[-1], 'wb').write(d)
    r = [subprocess.Popen([CHECK, 'sfuzz', str(FUZZ / 2), str(i), TMP, *names], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors='replace', env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0')) for i in range(4)]; tot = pl = 0
    for p in r:
        o, e = p.communicate(); ok(p.returncode == 0, 'damaged sounds', o[-300:] + e[:2500])
        if p.returncode == 0: tot += int(o.split()[-2]); pl += int(o.split()[-1])
    print('damaged sounds: %d files tried, %d sounds still played' % (tot, pl))
def ogg(two, ib):
    long = tone(48000 * 8, 2, 48000); open(TMP + '/l.wav', 'wb').write(wav(2, 48000, 1, 16, s16(long))); open(TMP + '/t.wav', 'wb').write(wav(2, 48000, 1, 16, s16(two))); open(TMP + '/m.wav', 'wb').write(wav(1, 48000, 1, 16, s16(two[::2])))
    q = ['-map_metadata', '-1', '-c:a', 'libvorbis', '-q:a', '4']; ff('-i', TMP + '/l.wav', *q, TMP + '/long.ogg'); ff('-i', TMP + '/t.wav', *q, TMP + '/t.ogg'); ff('-i', TMP + '/m.wav', *q, TMP + '/m.ogg'); ff('-i', TMP + '/m.wav', '-ar', '22050', *q, TMP + '/r.ogg')
    ff('-i', TMP + '/t.wav', '-c:a', 'adpcm_ms', TMP + '/ms2.wav'); ff('-i', TMP + '/m.wav', '-c:a', 'adpcm_ms', TMP + '/ms1.wav'); ff('-i', TMP + '/t.wav', '-c:a', 'adpcm_ima_wav', TMP + '/im2.wav')
    rd = lambda n: open(TMP + '/' + n, 'rb').read(); L = [(n, 'x', 0x66, 1, 0, i, rd(n)) for i, n in enumerate(('t.ogg', 'm.ogg', 'long.ogg', 'ms2.wav', 'ms1.wav', 'im2.wav', 'r.ogg'))]; G = TMP + '/o.win'; open(G, 'wb').write(game(L)); dup = lambda m: [x for v in m for x in (v, v)]
    worst = lambda a, b: max(abs(x - y) for x, y in zip(a, b)) if a and b else 99999
    ref = {n: raw(TMP + '/' + n) for n in ('t.ogg', 'm.ogg', 'long.ogg', 'ms2.wav', 'ms1.wav', 'im2.wav')}; ref['m.ogg'] = dup(ref['m.ogg']); ref['ms1.wav'] = dup(ref['ms1.wav']); d = {}
    for n in ref: ref[n] = ref[n][:len(long) if n == 'long.ogg' else len(two)]      # ffmpeg also gives the padding after the last real sample
    for exe in (PC, CHECK):
        for i, (n, tol) in enumerate((('t.ogg', 2), ('m.ogg', 2), ('long.ogg', 2), ('ms2.wav', 1), ('ms1.wav', 1), ('im2.wav', 600))):
            fr = len(ref[n]) // 2; o, a = run(G, 'audio_play_sound %d 1 0\nmix %d\naudio_is_playing %d\npeak' % (i, fr + 2, i), exe); d[n] = worst(a, ref[n] + [0] * 4); ok(d[n] <= tol and o[1] == '0', 'against ffmpeg: ' + n, (d[n], o)); pk = o[2] if n != 'long.ogg' else pk
            if n == 'long.ogg': longpk = o[2]
        r = ref['long.ogg']; o, a = run(G, 'audio_play_sound 2 1 1\nset 0\nmix 5000 611\naudio_sound_set_track_position $0 7.5\nmix 30000\naudio_sound_get_track_position $0', exe); w = r[:10000] + r[720000:] + r[:12000]; ok(worst(a, w) <= 2 and abs(float(o[-1]) - .125) < .001, 'Vorbis stream: seek and loop', (worst(a, w), o))
        r = ref['t.ogg']; o, a = run(G, 'audio_play_sound 0 1 1\nmix 3000\naudio_play_sound 0 1 0 0\naudio_stop_sound 0\naudio_play_sound 0 1 1\nmix 20000', exe); ok(worst(a, r[:6000] + r * 2 + r[:4000]) <= 2, 'Vorbis short: shared buffer and loop', worst(a, r[:6000] + r * 2 + r[:4000]))
        o, a = run(G, 'audio_play_sound 6 1 0\nmix 9600\naudio_is_playing 6', exe); ok(o[1] == '0' and max(a) > 5000, '22 kHz Vorbis', o)
    print('Vorbis and ADPCM against ffmpeg, largest difference per sample: ' + ', '.join('%s %d' % x for x in d.items())); print('  memory while playing the long Vorbis file: %s KB' % longpk)
    return game([(x[0], 'x', 0x66, 1, 0, i, x[6][:60000]) for i, x in enumerate(L[:2] + L[3:])] )

# ---------- instruction counts on the Pocket's processor type ----------
def riscv(res):
    S = ROOT + '/pocket/sdk/src/sdk'; S = os.environ.get('GM_SDK', S); q = shutil.which('qemu-riscv32'); cc = shutil.which('riscv64-unknown-elf-gcc')
    if not (q and cc and os.path.isdir(S + '/musl')): print('RISC-V counts skipped: emulator, compiler or SDK missing'); return
    exe = TMP + '/rv.elf'; open(TMP + '/rv.c', 'w').write('#define _GNU_SOURCE\n' + DRIVER.replace('#include <malloc.h>', 'size_t malloc_usable_size(void *);'))
    F = '-march=rv32imafc -mabi=ilp32f -ffunction-sections -fdata-sections -falign-functions=64 -falign-loops=8 -fno-tree-loop-distribute-patterns -nostdinc -O2 -DGM_REAL32 -ffp-contract=off -nostdlib -static -Wl,--gc-sections -Wl,--no-warn-rwx-segments -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free'.split()
    INC = ['-isystem', S + '/musl/include', '-I', ROOT + '/src']; todo = [TMP + '/rv.c', *SRC]; objs = [TMP + '/rv_' + os.path.basename(f)[:-2] + '.o' for f in todo]
    with ThreadPoolExecutor(4) as cx: list(cx.map(lambda t: subprocess.run([cc, *[x for x in F if not x.startswith('-Wl')], *INC, '-c', '-o', t[1], t[0]], check=True), zip(todo, objs)))
    subprocess.run([cc, *F, '-isystem', S + '/musl/include', '-I', ROOT + '/src', '-T', S + '/app.ld', '-L' + S + '/musl/lib', S + '/musl/lib/crt1.o', S + '/musl/lib/crti.o', S + '/musl/lib/crtn.o', '-o', exe, *objs, '-Wl,--start-group', '-lc', '-lm', '-lgcc', '-Wl,--end-group'], check=True)
    def count(*a):                                   # the emulator logs every block it runs and, once, the instructions in it
        r = subprocess.Popen(['sh', '-c', '"$0" -d in_asm,exec,nochain -D /dev/fd/3 "$@" 3>&1 >/dev/null', q, exe, *map(str, a)], stdout=subprocess.PIPE); size, runs, pc = {}, collections.Counter(), None
        for l in r.stdout:
            if l[:5] == b'Trace': runs[int(l.split(b'/', 2)[1], 16)] += 1
            elif l[:3] == b'IN:': pc = None
            elif l[:2] == b'0x': k = int(l[:10], 16); pc = k if pc is None else pc; size[pc] = 1 if pc == k else size[pc] + 1
        if r.wait(): raise SystemExit('the RISC-V run failed')
        if os.environ.get('PROFILE'):                # most expensive functions
            t = sorted((int(x[0], 16), x[2]) for x in (l.split() for l in subprocess.run(['riscv64-unknown-elf-nm', exe], capture_output=True, text=True).stdout.split('\n')) if len(x) == 3 and x[1] in 'tT'); at = [x[0] for x in t]; by = collections.Counter()
            for p, n in runs.items(): by[t[bisect.bisect(at, p) - 1][1]] += n * size[p]
            print('    ', ', '.join('%s %.2fM' % (k, n / 1e6) for k, n in by.most_common(7)))
        return sum(n * size[p] for p, n in runs.items())
    ex = ThreadPoolExecutor(3)                      # each count is its own process
    for (n, label, f, sz, _), k in zip(res, ex.map(lambda r: count('one', r[2]), res)): print('  RV32 instructions, 2048x2048 %-8s %-18s %6.1f million' % (n, label, k * 2048 / 32 / 1e6))
    L = [wav(1, 48000, 1, 16, s16(tone(48000, 1, 48000))), wav(1, 22050, 1, 16, s16(tone(22050, 1, 22050))), wav(2, 44100, 1, 16, s16(tone(44100, 2, 44100)))]; jobs = [([0] * 8, '8 mono 48 kHz voices', 4800), ([1] * 8, '8 mono 22 kHz voices', 4800), ([2] * 8, '8 stereo 44.1 kHz voices', 4800)]
    if FF: open(TMP + '/v.wav', 'wb').write(wav(2, 44100, 1, 16, s16(tone(44100 * 5, 2, 44100)))); ff('-i', TMP + '/v.wav', '-map_metadata', '-1', '-c:a', 'libvorbis', '-q:a', '4', TMP + '/v.ogg'); L.append(open(TMP + '/v.ogg', 'rb').read()); jobs.append(([3], '1 stereo 44.1 kHz Vorbis stream', 19200))
    G = TMP + '/r.win'; open(G, 'wb').write(game([('s%d' % i, 'x', 0x65, 1, 0, i, d) for i, d in enumerate(L)]))
    z = count('mixcost', G, 0); cs = list(ex.map(lambda t: count('mixcost', G, t[0], *t[1]), [(k, j[0]) for j in jobs for k in (j[2], 1)]))
    for i, (ids, label, n) in enumerate(jobs): a, b = cs[2 * i], cs[2 * i + 1]; print('  RV32 instructions, 1 second of %-32s %6.1f million (start of the sound %.1f)' % (label, (a - b) * 48000 / n / 1e6, (b - z) / 1e6))
PC, CHECK = TMP + '/pc', TMP + '/check'
want = sys.argv[1:] or ['pictures', 'sounds', 'pages', 'riscv']
t0 = time.time()
open(TMP + '/driver.c', 'w').write(DRIVER); subprocess.run(['make', '-s', '-C', ROOT, 'build/gmrun', 'build/gmrun-check'], check=True)
with ThreadPoolExecutor(2) as ex: [f.result() for f in (ex.submit(build, PC, 'gmrun'), ex.submit(build, CHECK, 'gmrun-check', '-O1', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined'))]
if 'pictures' in want: pictures()
if 'sounds' in want: sounds()
if 'pages' in want: bench(pages(16))
if 'riscv' in want: riscv(pages(1, 32))           # counted on 1/64 of a page
shutil.rmtree(TMP, ignore_errors=True); print('%d failures, %d seconds' % (fails, time.time() - t0)); sys.exit(bool(fails))
