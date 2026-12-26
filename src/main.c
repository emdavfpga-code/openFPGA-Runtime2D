/* gmrun: look inside a data.win file, or run its scripts and measure the work per frame. */
#include "gm.h"
#include "pak.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../tools/packpics.c"
static char base[512]; static Pak pak, *the_pak;
static int badname(const char *n) { return !*n || *n == '/' || *n == '\\' || strchr(n, ':') || strstr(n, ".."); }
static uint8_t *slurp(const char *p, uint32_t *len) { FILE *f = fopen(p, "rb"); if (!f) return 0; fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); uint8_t *d = n >= 0 && n < 0x7FFFFFFF ? malloc(n + 1) : 0; if (d && fread(d, 1, n, f) != (size_t)n) { free(d); d = 0; } fclose(f); if (d) d[n] = 0; *len = (uint32_t)n; return d; }
/* saved files go to a folder called "save" next to the game */
static uint8_t *p_load(const char *n, uint32_t *len) { char p[1024]; if (badname(n)) return 0; snprintf(p, sizeof p, "%ssave/%s", base, n); uint8_t *d = slurp(p, len); if (d) return d; snprintf(p, sizeof p, "%s%s", base, n); if ((d = slurp(p, len))) return d; return the_pak ? pak_file(the_pak, n, len) : 0; }
static int p_save(const char *n, const void *d, uint32_t len) { char p[1024]; if (badname(n)) return -1; snprintf(p, sizeof p, "%ssave", base); mkdir(p, 0777); size_t b = strlen(p) + 1; snprintf(p, sizeof p, "%ssave/%s", base, n); for (char *q = b < sizeof p ? p + b : 0; q && (q = strchr(q, '/')); q++) { *q = 0; mkdir(p, 0777); *q = '/'; } FILE *f = fopen(p, "wb"); if (!f) return -1; int ok = fwrite(d, 1, len, f) == len; return fclose(f) || !ok; }
static int p_del(const char *n) { char p[1024]; if (badname(n)) return -1; snprintf(p, sizeof p, "%ssave/%s", base, n); return remove(p); }
static const Plat plat = { p_load, p_save, p_del };
static void say(const char *s) { puts(s); }
static void keys(Input *in, const char *s, int frame) {
    memset(in->pressed, 0, sizeof in->pressed); memset(in->released, 0, sizeof in->released);
    while (s && *s) { char *e; long f = strtol(s, &e, 10); int c = *e, k = c ? atoi(e + 1) & 255 : 0; if (f == frame && c == '+') { in->pressed[k] = in->held[k] = 1; in->lastkey = k; } if (f == frame && c == '-') { in->held[k] = 0; in->released[k] = 1; } s = strchr(s, ','); if (s) s++; }
}
static int from_file(void *f, uint32_t off, void *d, uint32_t n) { return fseek(f, (long)off, SEEK_SET) || fread(d, 1, n, f) != n; }
static uint32_t cnt(Gm *g, const char *n) { const Chunk *c = gm_chunk(g, n); return c && c->len >= 4 ? gm_u32(g, c->off) : 0; }
static int cmp64(const void *a, const void *b) { uint64_t x = *(uint64_t *)a, y = *(uint64_t *)b; return x < y ? -1 : x > y; }
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: gmrun info|code|run FILE [frames [instruction limit [picture.ppm [keys]]]]\nkeys: frame+key and frame-key, as in 10+39,60-39 (hold the right arrow for 50 frames)\n"); return 2; }
    FILE *f = fopen(argv[2], "rb"); if (!f) { fprintf(stderr, "cannot open %s\n", argv[2]); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); if (n < 0 || n > 0x7FFFFFF0l) { fprintf(stderr, "cannot read the file\n"); return 2; }
    const char *lim = getenv("GMRUN_WHOLE");      /* files with more bytes than this are read piece by piece, as on the Pocket */
    static Gm g; static Vm vm;
    if (gm_open(&g, from_file, f, (uint32_t)n, lim ? (uint32_t)strtoul(lim, 0, 10) : 0xFFFFFFFFu)) { fprintf(stderr, "load error: %s\n", g.err); return 1; }
    { const char *s = strrchr(argv[2], '/'); snprintf(base, sizeof base, "%.*s", s ? (int)(s - argv[2] + 1) : 0, argv[2]); }
    { const char *p = getenv("GMRUN_PAK"); FILE *q = p ? fopen(p, "rb") : 0; if (p && !q) { fprintf(stderr, "cannot open %s\n", p); return 2; } if (q) { if (pak_open(&pak, from_file, q, (uint32_t)n)) { fprintf(stderr, "companion file: %s\n", pak.err); return 1; } the_pak = &pak; } }      /* the companion file, see tools/addgame.py */
    if (vm_init(&vm, &g)) { fprintf(stderr, "error: %s\n", vm.err); return 1; }
    if (!strcmp(argv[1], "pics")) { if (argc < 4) { fprintf(stderr, "gmrun pics data.win OUT\n"); return 2; } return pack_pics(&vm, (uint32_t)n, argv[3]); }
    { const char *p = getenv("GMRUN_PICS"), *w; FILE *q = p ? fopen(p, "rb") : 0; if (p && !q) { fprintf(stderr, "cannot open %s\n", p); return 2; } if (q && (w = gfx_pics(&vm, from_file, q, (uint32_t)n))) { fprintf(stderr, "picture file: %s\n", w); return 1; } }
    if (!strcmp(argv[1], "code")) { for (int i = 0; i < g.ncode; i++) gm_disasm(&g, i); return g.bad; }
    if (!strcmp(argv[1], "info")) {
        printf("game: %s\nversion in file: %d.%d.%d.%d, bytecode %d, %s\n", g.game, g.major, g.minor, g.rel, g.build, g.bc, g.v23 ? "GameMaker 2.3 or later" : "before GameMaker 2.3");
        printf("rooms %d, objects %d, scripts %d, code entries %d, sprites %d, texture pages %u, shaders %u, sounds %u\n", g.nroom, g.nobj, g.nscr, g.ncode, g.nspr, cnt(&g, "TXTR"), cnt(&g, "SHDR"), cnt(&g, "SOND"));
        int miss = 0; for (int i = 0; i < g.nfunc; i++) if (g.func[i].builtin < 0 && g.func[i].code == -1) miss++;
        printf("functions used %d, not available yet %d\n", g.nfunc, miss); for (int i = 0; i < g.nfunc; i++) if (g.func[i].builtin < 0 && g.func[i].code == -1) printf("  %s\n", g.func[i].name);
        return 0;
    }
    int frames = argc > 3 ? atoi(argv[3]) : 60, rc = 0, i; if (frames < 1) frames = 1; vm.print = say; vm.plat = &plat; vm.pak = the_pak; snd_preload(&vm); const char *shot = argc > 5 ? argv[5] : 0; if (argc > 4) vm.oplimit = strtoull(argv[4], 0, 10); uint64_t *op = calloc(frames, 8), maxd = 0, maxb = 0;
    if (vm_start(&vm)) { fprintf(stderr, "script error: %s\n", vm.err); return 1; }
    uint64_t start = vm.nop;
    for (i = 0; i < frames && !rc; i++) { if (argc > 6) keys(&vm.in, argv[6], i); uint64_t o = vm.nop, dr = vm.ndraw, b = vm.nbuiltin; rc = vm_frame(&vm); op[i] = vm.nop - o; if (vm.ndraw - dr > maxd) maxd = vm.ndraw - dr; if (vm.nbuiltin - b > maxb) maxb = vm.nbuiltin - b; }
    if (rc < 0) fprintf(stderr, "script error in frame %d: %s\n", i, vm.err);
    if (shot) { int w, h, st; const uint16_t *p = gfx_screen(&vm, &w, &h, &st); FILE *o = fopen(shot, "wb"); if (!o || !p) { fprintf(stderr, "cannot write the picture\n"); return 2; } fprintf(o, "P6\n%d %d\n255\n", w, h); for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) { int c = p[y*st+x]; fputc((c >> 11) * 255 / 31, o); fputc((c >> 5 & 63) * 255 / 63, o); fputc((c & 31) * 255 / 31, o); } fclose(o); }
    uint64_t sum = 0; for (int k = 0; k < i; k++) sum += op[k];
    qsort(op, i, 8, cmp64);
    fprintf(stderr, "frames %d, start-up ops %llu, ops per frame: median %llu, average %llu, most %llu; most built-in calls %llu, most draws %llu; memory %zu KB\n", i, (unsigned long long)start, (unsigned long long)op[i/2], (unsigned long long)(sum / i), (unsigned long long)op[i-1], (unsigned long long)maxb, (unsigned long long)maxd, vm.bytes / 1024);
    for (int k = 0; k < g.nfunc; k++) if (vm.missing[k]) fprintf(stderr, "missing function %s: %d calls\n", g.func[k].name, vm.missing[k]);
    return rc < 0;
}
