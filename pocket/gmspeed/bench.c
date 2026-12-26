/* Script speed test. The same code runs on the Pocket and, with -DBENCH_POSIX, on a PC or in qemu. */
#include "../../src/gm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "games.h"
#include "expect.h"
#ifdef BENCH_POSIX
#include <time.h>
static uint32_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000000u + t.tv_nsec / 1000); }
#else
#include <unistd.h>
#include "of.h"
#define now of_time_us
#endif
enum { WARM = 120, FRAMES = 180, COLD = 10, LIMIT = 16667 };   /* LIMIT: microseconds in 1/60 s */

/* order-independent sum over every instance variable; floats are compared bit for bit */
static uint32_t mix(uint32_t h) { h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; return h ^ h >> 16; }
static uint32_t hval(const Val *v) {
    uint32_t b = 0;
    if (v->t == V_REAL) { float f = (float)v->u.r; memcpy(&b, &f, 4); }
    else if (v->t == V_I32 || v->t == V_BOOL) b = (uint32_t)v->u.i;
    else if (v->t == V_I64) b = (uint32_t)v->u.l;
    else if (v->t == V_STR && v->u.s) for (uint32_t i = 0; i < v->u.s->len; i++) b = mix(b + (uint8_t)v->u.s->s[i] + 1);
    else if (v->t == V_ARR && v->u.a) for (int i = 0; i < v->u.a->n; i++) b = mix(b + hval(&v->u.a->v[i]) + 1);
    return mix(b + v->t * 0x9e3779b9u);
}
static uint32_t state(Vm *vm) {
    uint32_t h = 0;
    for (int i = 0; i < vm->ninst; i++) {
        Obj *o = vm->inst[i]; uint32_t k = mix((uint32_t)o->iid);
        for (int j = 0; j < o->m.cap; j++) if (o->m.k[j] >= 0) h += mix(k ^ (mix((uint32_t)o->m.k[j]) + hval(&o->m.v[j])));
        static const uint8_t bv[] = { I_x, I_y, I_image_xscale, I_image_speed };
        for (uint32_t j = 0; j < 4; j++) h += mix(k ^ (j + 1 + hval(&o->bv[bv[j]])));
    }
    return h;
}
static int bad;
static int cmp(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
/* push the game out of the CPU caches: 256 KB is twice the largest data cache */
static void chill(void) {
    static uint8_t junk[256 * 1024]; static volatile uint32_t sink; uint32_t s = 0;
    for (size_t i = 0; i < sizeof junk; i += 32) s += junk[i]++;
    sink = s;
#ifndef BENCH_POSIX
    of_cache_invalidate_icache();
#endif
}
static int fits[16];                        /* script instructions that fit in 1/60 s, per test */
static unsigned cold_us, warm_us; static uint32_t base;      /* base: all frames of the empty room, which is clearing the picture and fixed work */
static void run(int k, const char *name, const uint8_t *data, uint32_t len) {
    static Gm g; static Vm vm; static uint32_t us[FRAMES]; const uint32_t *want = expect[k];
    printf("%-8s", name); fflush(stdout);
    memset(&g, 0, sizeof g); memset(&vm, 0, sizeof vm);
    uint8_t *d = malloc(len); if (!d) { printf("no memory\n"); bad++; return; }
    memcpy(d, data, len);
    if (gm_load(&g, d, len)) { printf("load: %.60s\n", g.err); bad++; return; }
    if (vm_init(&vm, &g) || vm_start(&vm)) { printf("start: %.60s\n", vm.err); bad++; return; }
    uint32_t total = 0, late = 0; uint64_t ops = 0;
    for (int f = 0; f < WARM + FRAMES; f++) {
        uint64_t o = vm.nop; uint32_t t = now(); int rc = vm_frame(&vm); t = now() - t;
        if (rc) { printf("frame %d: %.60s\n", f, vm.err); bad++; return; }
        if (f >= WARM) { us[f - WARM] = t; total += t; ops += vm.nop - o; late += t > LIMIT; }
    }
    uint32_t h = state(&vm); int ok = h == want[0] && (uint32_t)ops == want[1]; if (!ok) bad++;
    qsort(us, FRAMES, sizeof *us, cmp);
    printf("%6u%6u%6u%4u%6u %s\n", (unsigned)(total / FRAMES), (unsigned)us[FRAMES - 1 - FRAMES / 100], (unsigned)us[FRAMES - 1], (unsigned)late, (unsigned)((uint32_t)ops / FRAMES), ok ? "ok" : "BAD");
    if (!strcmp(name, "empty")) base = total;
    if (ops >= 1000 * FRAMES) fits[k] = (int)((float)ops * LIMIT / (float)(total > base ? total - base : 1));
    if (!strcmp(name, "platform")) {        /* after the answers are taken, because these frames change them */
        uint32_t c = 0; for (int f = 0; f < COLD; f++) { chill(); uint32_t t = now(); int rc = vm_frame(&vm); c += now() - t; if (rc) { bad++; break; } }
        cold_us = c / COLD; warm_us = total / FRAMES;
    }
#ifdef BENCH_POSIX
    fprintf(stderr, "    {0x%08xu, %uu}, /* %s */\n", (unsigned)h, (unsigned)ops, name);
#endif
    fflush(stdout); free(vm.st);
}
/* the screen is 40 columns by 30 rows */
int main(void) {
#ifndef BENCH_POSIX
    of_video_init();
    const struct of_capabilities *c = of_get_caps();
    printf("\033[2J\033[H");
#endif
    printf("EmDav script speed test 0.3.0\n");
#ifndef BENCH_POSIX
    printf("CPU %u.%02u MHz  variant %u\n", (unsigned)(c->cpu_freq_hz / 1000000), (unsigned)(c->cpu_freq_hz / 10000 % 100), (unsigned)c->core_variant);
#endif
    printf("%d-bit numbers, %d frames per test\n", (int)sizeof(gm_real) * 8, FRAMES);
    printf("\nMicroseconds per frame. Goal: %d\n\n%-8s%6s%6s%6s%4s%6s\n", LIMIT, "test", "avg", "99%", "worst", "lag", "ops");
#define GAME(n) run(k++, #n, game_##n, sizeof game_##n);
    int k = 0;
    GAMES
#undef GAME
#define GAME(n) if (fits[k]) printf("%-9s%7d%s", #n, fits[k], ++shown & 1 ? "    " : "\n"); k++;
    int shown = 0; k = 0; printf("\nScript steps (ops) in 1/60 s of scripts,\nempty-room time taken off:\n");
    GAMES
    printf("%splatform, empty caches: %u, not %u\n", shown & 1 ? "\n\n" : "\n", cold_us, warm_us);
    printf("lag = frames over the goal, of %d\nNo sprites or sound are tested.\n\n", FRAMES);
    printf("%s\nDone. Please take a photo.\n", bad ? "FAIL: wrong answers, ignore the speeds" : "PASS: all answers match the PC");
    fflush(stdout);
#ifdef BENCH_POSIX
    return bad != 0;
#else
    for (;;) usleep(100000);
#endif
}
