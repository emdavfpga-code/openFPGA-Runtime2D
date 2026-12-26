/* Reads of the companion file (slot 5) that run while the game goes on. Include once, in main.c, after of.h.
 * Only with -DSND_ASYNC (for snd.c too); without it everything here is empty.
 * openfpgaOS runs one file read at a time and REFUSES an ordinary read while a background one runs,
 * so every other access to a file has to call snd_rd_wait() first. */
#ifndef SND_ASYNC
#define snd_rd_wait() ((void)0)
#define snd_rd_info(b, n) ((void)((b)[0] = 0))
#else
int snd_rd_start(uint32_t at, void *to, uint32_t n); int snd_rd_poll(void); void snd_rd_wait(void);
/* for the log: background reads, how often and how long the game still had to wait for one, reads of music in the ordinary way, 1 = background reading was given up */
static unsigned rd_starts, rd_waits, rd_wait_us; extern unsigned snd_rd_plain; extern int snd_rd_off;
#define snd_rd_info(b, n) snprintf(b, n, " bg=%u late=%u/%ums plain=%u off=%d rd=%u", rd_starts, rd_waits, rd_wait_us / 1000, snd_rd_plain, snd_rd_off, (unsigned)snd_rd_ms)
uint32_t snd_rd_ms = 40;
#ifndef FAKE_OF_H
#include "of_file.h"
static volatile int rd_state;                       /* 0 never used, 1 running, 2 done, -1 failed */
static int rd_dead, rd_open; static uint32_t rd_last, rd_from;
static void rd_seen(void) {                         /* counted until the game notices: that is what the music has to bridge */
    if (!rd_open || rd_state == 1) return; rd_open = 0; uint32_t ms = (of_time_us() - rd_from) / 1000; if (ms > 1000) ms = 1000; if (ms >= snd_rd_ms) snd_rd_ms = ms; else snd_rd_ms -= (snd_rd_ms - ms + 15) / 16;
}
static void rd_end(int token, int result) { (void)token; rd_state = result < 0 ? -1 : 2; }      /* called by an interrupt or by a poll */
int snd_rd_start(uint32_t at, void *to, uint32_t n) {
    if (rd_dead || rd_state == 1) return -1;
    rd_state = 1; rd_last = of_time_us(); if (of_file_read_async(5, at, to, n, rd_end) < 0) { rd_state = 0; return -1; }
    rd_open = 1; rd_from = rd_last; rd_starts++; return 0;
}
int snd_rd_poll(void) {                             /* not more often than every 250 us: the system gives up after 2000 polls */
    if (rd_state == 1) { uint32_t t = of_time_us(); if (t - rd_last >= 250) { rd_last = t; of_file_async_poll(); } }
    rd_seen(); return rd_state == 1 ? 0 : rd_state == 2 ? 1 : -1;
}
void snd_rd_wait(void) {
    if (rd_state != 1) return;
    uint32_t t = of_time_us(); while (rd_state == 1 && of_time_us() - t < 1000000u) snd_rd_poll();
    rd_waits++; rd_wait_us += of_time_us() - t;
    if (rd_state == 1) { rd_dead = 1; rd_state = -1; }                /* never again: snd.c goes back to ordinary reads */
}
#else                                               /* PC: the read "ends" a few polls later */
static FILE *rd_f; static uint32_t rd_at, rd_n, rd_seed = 7; static void *rd_to; static int rd_left, rd_st = -1; unsigned rd_count;
static void rd_do(void) { rd_left = 0; static int nth; static int fa = -1, bad; if (fa < 0) { fa = getenv("RD_FAIL") ? atoi(getenv("RD_FAIL")) : 0; bad = getenv("RD_BAD") != 0; } nth++; if (fa && nth >= fa) { memset(rd_to, 0x5A, rd_n); rd_st = -1; return; } if (bad) { memset(rd_to, 0x5A, rd_n); rd_st = 1; return; }     /* tests */
    rd_st = rd_f && !fseek(rd_f, (long)rd_at, SEEK_SET) && fread(rd_to, 1, rd_n, rd_f) == rd_n ? 1 : -1; }
int snd_rd_start(uint32_t at, void *to, uint32_t n) { if (rd_left) return -1; if (!rd_f) rd_f = fopen("slot5", "rb"); rd_at = at; rd_to = to; rd_n = n; rd_seed = rd_seed * 1103515245u + 12345u; rd_left = 1 + (int)(rd_seed >> 16) % 30; rd_st = 0; rd_count++; return 0; }
int snd_rd_poll(void) { if (rd_left && !--rd_left) rd_do(); return rd_st; }
void snd_rd_wait(void) { if (rd_left) rd_do(); }
#endif
#endif
