/* Stand-in for openfpgaOS so the Pocket app can be tested on a PC or in an emulator.
 * Time only moves when the app sleeps, presents or asks for it, so a run always gives the same result. */
#ifndef FAKE_OF_H
#define FAKE_OF_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "of_input_types.h"
#define OF_DISPLAY_TERMINAL 0
#define OF_DISPLAY_FRAMEBUFFER 1
#define OF_DISPLAY_OVERLAY 2
#define OF_VIDEO_MODE_RGB565 3
typedef struct { uint16_t width, height, stride; uint8_t color_mode, reserved; } of_video_mode_t;
typedef struct { uint32_t heap_size; } fake_caps; static inline const fake_caps *of_get_caps(void) { static fake_caps c = { 50u << 20 }; return &c; }
static struct { uint32_t us; int frame, last, flips, display; of_video_mode_t m; uint8_t fb[3][1 << 20]; int back; int ring, ringmax, under; uint32_t heard, loud, sum; const char *keys, *pic; } F;
static void fake_end(void) {
    fprintf(stderr, "frames %d, time %u ms, screen %dx%d, sound: %u pairs, loudest %u, gaps %d, checksum %08x\n", F.flips, F.us / 1000, F.m.width, F.m.height, F.heard, F.loud, F.under, F.sum);
    if (F.pic) { FILE *o = fopen(F.pic, "wb"); if (o) { fprintf(o, "P6\n%d %d\n255\n", F.m.width, F.m.height); uint8_t *b = F.fb[(F.back + 2) % 3]; for (int y = 0; y < F.m.height; y++) for (int x = 0; x < F.m.width; x++) { int c = ((uint16_t *)(b + y * F.m.stride))[x]; fputc((c >> 11) * 255 / 31, o); fputc((c >> 5 & 63) * 255 / 63, o); fputc((c & 31) * 255 / 31, o); } fclose(o); } }
    exit(F.display == OF_DISPLAY_TERMINAL ? 3 : 0);
}
static void fake_pass(uint32_t us) { static uint64_t part; uint64_t p = (uint64_t)us * 48000 + part; int n = (int)(p / 1000000); part = p % 1000000; F.us += us; if (F.heard) { if (n > F.ring) { F.under++; n = F.ring; } F.ring -= n; } }
static inline void of_video_init(void) { F.last = getenv("FAKE_FRAMES") ? atoi(getenv("FAKE_FRAMES")) : 60; F.keys = getenv("FAKE_KEYS"); F.pic = getenv("FAKE_PIC"); }
static inline void of_video_set_display_mode(int m) { F.display = m; }
static inline int of_video_check_mode(const of_video_mode_t *m, of_video_mode_t *o) { if (!m->width || !m->height || m->width > 800 || m->height > 600 || m->width * 2 * m->height > 1 << 20) return -1; of_video_mode_t t = *m; t.stride = (uint16_t)(m->width * 2); *o = t; return 0; }
static inline int of_video_set_mode(const of_video_mode_t *m) { F.m = *m; return 0; }
static inline void of_video_get_mode(of_video_mode_t *m) { *m = F.m; }
static inline uint8_t *of_video_surface(void) { return F.fb[F.back]; }
static inline void of_video_flush(void) {}
static inline void of_video_flip(void) { F.back = (F.back + 1) % 3; fake_pass(4000); if (++F.flips == F.last) fake_end(); }
static inline uint32_t of_time_us(void) { fake_pass(1); return F.us; }
static inline void of_audio_init(void) {}
static inline int of_audio_free(void) { return 131072 - F.ring; }
static inline int of_audio_write(const int16_t *s, int n) { F.ring += n; F.heard += n; for (int i = 0; i < n * 2; i++) { unsigned v = (unsigned)abs(s[i]); if (v > F.loud) F.loud = v; F.sum = F.sum * 31 + (uint16_t)s[i]; } return n; }
static inline void of_input_poll(void) { F.frame++; }
/* FAKE_KEYS: frame+button and frame-button, buttons as bit numbers */
static inline void of_input_state(int p, of_input_state_t *s) { (void)p; static uint32_t b; memset(s, 0, sizeof *s); for (const char *k = F.keys; k && *k;) { char *e; long f = strtol(k, &e, 10); if (f == F.frame) { uint32_t m = 1u << (atoi(e + 1) & 31); if (*e == '+') b |= m; else b &= ~m; } k = strchr(k, ','); if (k) k++; } s->buttons = b; }
static int fake_sleep(unsigned us) { fake_pass(us); if (F.display == OF_DISPLAY_TERMINAL) fake_end(); return 0; }
#define usleep fake_sleep
/* slots: files in the current folder */
static FILE *fake_open(const char *n, const char *m) { char b[8]; if (!strncmp(n, "slot:", 5) && n[5] && !n[6]) { snprintf(b, sizeof b, "slot%c", n[5]); n = b; } if (strchr(n, '/')) return 0; return fopen(n, m); }
#define fopen fake_open
#endif
