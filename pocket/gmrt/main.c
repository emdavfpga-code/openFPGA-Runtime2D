/* EmDav GameMaker-compatible runtime for openfpgaOS (Analogue Pocket). One program for all games.
 * Slot 4: the game's data.win. Slot 5: its companion file (src/pak.h), optional. Slot 6: its picture file (src/pics.h), optional. Slot 10: saves. Slot 11: a log for finding problems, optional.
 * Select + L: speed display. Select + R: draw every picture, however slow. */
#include "../../src/gm.h"
#include "../../src/pak.h"
#include "savebox.h"
#include <stdio.h>
#include <unistd.h>
#include "of.h"
#include "sndasync.h"
#define VERSION_TEXT "0.4.17"
#ifdef FAKE_OF_H
#define CLOCK() 0u                                  /* the clock of the PC tests moves on whenever it is read */
#define TEST(name) (getenv(name) != 0)
#define TEST_ONLY(name) TEST(name)
#else
#define CLOCK() of_time_us()
#define TEST(name) 1
#define TEST_ONLY(name) 0
#endif
extern void (*vm_breath)(void), (*vm_drawing)(int); extern int gfx_skip, snd_defer; int gfx_direct_ok(Vm *); void gfx_window(Vm *, int);

static Gm g; static Vm vm; static Box box; static Pak pak; static int have_pak, have_pics;

#ifdef SND_ASYNC
#define READ_DONE (snd_rd_poll() != 0)
#else
#define READ_DONE 1
#endif
/* ---------- the log ---------- */
static unsigned frames, room_ticks; static const char *phase = "start"; static char speed_line[256] = "", slow_line[120] = ""; static int logfail, nolog;
typedef struct { char name[20]; uint32_t tick, card, snd; } Door;         /* the last changes of place: time of the whole tick, how much of it went into the card and into sound */
static Door door[8]; static unsigned ndoor; static uint32_t card_us, breath_us; static int card_deep;
#define CARD_IN uint32_t ct_ = card_deep++ ? 0 : CLOCK()
#define CARD_OUT do { if (!--card_deep) card_us += CLOCK() - ct_; } while (0)
/* each place the player was in, without the ticks that change the place: speed, pictures, and the longest tick with the part that took most of it */
typedef struct { char name[8], part; unsigned seen, ticks, shown, slow; uint32_t us, want, longest; int objects; } Spot;      /* want: the time these ticks should take. A game may slow itself down, as Gato Roboto does when the player dies */
static Spot spot[20]; static unsigned nseen;
static void spot_add(const char *name, uint32_t us, uint32_t work, int pic, char part, uint32_t per) {
    static Spot *s = spot; if (!s->ticks || strcmp(s->name, name)) {
        Spot *old = spot; s = 0; for (int i = 0; i < 20 && !s; i++) { if (spot[i].ticks && !strcmp(spot[i].name, name)) s = &spot[i]; else if (spot[i].seen < old->seen) old = &spot[i]; }
        if (!s) { s = old; memset(s, 0, sizeof *s); snprintf(s->name, sizeof s->name, "%s", name); } s->seen = ++nseen;
    }
    if (s->us > 2000000000u) { s->us /= 2; s->want /= 2; s->ticks /= 2; s->shown /= 2; }
    s->us += us; s->ticks++; s->shown += pic != 0; s->want += per; if (vm.ninst > s->objects) s->objects = vm.ninst; if (work > per * 2) s->slow++; if (work > s->longest) { s->longest = work; s->part = part; }
}
static const char *room_name(void) { return vm.g && vm.room >= 0 && vm.room < g.nroom ? g.room[vm.room].name : "start-up"; }
static void checkpoint(const char *label, const char *why) {
    if (nolog) return; static char buf[3072]; memset(buf, 0, sizeof buf); size_t q = 0;
#define ADD(...) do { int k_ = snprintf(buf + q, sizeof buf - q, __VA_ARGS__); if (k_ > 0) { q += (size_t)k_; if (q > sizeof buf - 1) q = sizeof buf - 1; } } while (0)
    ADD("Runtime2D " VERSION_TEXT "\ngame %.60s, %u bytes%s\nframe %u room %.40s room_ticks %u\nstage %s event %s\nobjects %d VM KiB %u save bytes %u\n%s\n%s\n", g.game ? g.game : "?", (unsigned)g.total, have_pak ? have_pics ? ", pictures" : "" : ", no companion file", frames, room_name(), room_ticks, phase, label, vm.ninst, (unsigned)(vm.bytes / 1024), (unsigned)box.n, speed_line, slow_line);
    if (ndoor) ADD("doors=%u", ndoor);
    for (unsigned i = ndoor > 8 ? ndoor - 8 : 0; i < ndoor; i++) { Door *d = &door[i % 8]; ADD("%c%s %u/%u/%u", (ndoor - i) % 4 ? ' ' : '\n', d->name, (unsigned)(d->tick / 1000), (unsigned)(d->card / 1000), (unsigned)(d->snd / 1000)); }
    if (nseen) ADD("\nplaces: objects game/wanted/pictures seconds, longest tick ms and its part (L logic D draw P picture S sound C card O other), slow ticks");
    for (unsigned k = 0, n = 0; k < 20 && k < nseen; k++) for (int i = 0; i < 20; i++) { const Spot *s = &spot[i]; unsigned newer = 0; if (!s->ticks || !s->us) continue; for (int j = 0; j < 20; j++) newer += spot[j].seen > s->seen; if (newer != k) continue;      /* the latest first */
        ADD("%s%s %d %u/%u/%u %us %u%c %u", n++ % 3 ? " | " : "\n", s->name, s->objects, (unsigned)((s->ticks * 1000000ull + s->us / 2) / s->us), (unsigned)((s->ticks * 1000000ull + s->want / 2) / s->want), (unsigned)((s->shown * 1000000ull + s->us / 2) / s->us), (unsigned)(s->us / 1000000), (unsigned)(s->longest / 1000), s->part, s->slow); }
    ADD("\n%.400s\nEND\n", why ? why : "");
    snd_rd_wait(); FILE *f = fopen("save_1", "wb"); if (!f) { logfail = nolog = 1; return; } int ok = fwrite(buf, 1, sizeof buf, f) == sizeof buf; logfail = fclose(f) || !ok;
}
static void stop(const char *what, const char *why) {
    checkpoint(what, why); of_video_set_display_mode(OF_DISPLAY_TERMINAL); printf("\033[2J\033[H%s\n\n%s\n\nPress the Pocket's menu button to leave.\n", what, why); for (;;) usleep(100000);
}

/* ---------- files ---------- */
static uint8_t *whole(const char *name, uint32_t *len) {
    snd_rd_wait(); FILE *f = fopen(name, "rb"); if (!f) return 0; if (fseek(f, 0, SEEK_END)) { fclose(f); return 0; } long n = ftell(f); rewind(f); uint8_t *d = n > 0 ? malloc((size_t)n + 1) : 0; *len = n > 0 ? (uint32_t)n : 0;
    uint32_t got = 0; while (d && got < *len) { size_t k = *len - got > 1 << 20 ? 1 << 20 : *len - got; k = fread(d + got, 1, k, f); if (!k) { free(d); d = 0; break; } got += (uint32_t)k; } fclose(f); if (d) d[*len] = 0; return d;
}
static int part(FILE *f, uint32_t *at, uint32_t off, void *d, uint32_t n) {     /* 0 = ok */
    CARD_IN; snd_rd_wait(); int bad = off != *at && fseek(f, (long)off, SEEK_SET); *at = ~0u; if (!bad) { bad = fread(d, 1, n, f) != n; if (!bad) *at = off + n; } CARD_OUT; return bad;
}
static int from_file(void *f, uint32_t off, void *d, uint32_t n) { static uint32_t at = ~0u; return part(f, &at, off, d, n); }
static int from_pics(void *f, uint32_t off, void *d, uint32_t n) { static uint32_t at = ~0u; return part(f, &at, off, d, n); }
static int from_pak(void *f, uint32_t off, void *d, uint32_t n) { static uint32_t at = ~0u; return part(f, &at, off, d, n); }
static uint8_t *p_load(const char *n, uint32_t *len) {
    uint32_t z; if (box_find(&box, n, &z, 0)) return box_get(&box, n, len);
    if (have_pak) return pak_file(&pak, n, len);
    const char *s = strrchr(n, '/'); CARD_IN; uint8_t *d = whole(s ? s + 1 : n, len); CARD_OUT; return d;
}
static int store_(void) { snd_rd_wait(); FILE *f = fopen("save_0", "wb"); if (!f) return -1; int ok = fwrite(box.d, 1, box.n, f) == box.n; return fclose(f) || !ok ? -1 : 0; }
static int store(void) { CARD_IN; int r = store_(); CARD_OUT; return r; }
static int p_save(const char *n, const void *d, uint32_t len) { return box_put(&box, n, d, len) || store() ? -1 : 0; }
static int p_del(const char *n) { return box_del(&box, n) || store() ? -1 : 0; }
static const Plat plat = { p_load, p_save, p_del };
static void pages(int i, int n) { printf("\rPictures: %d of %d ", i + 1, n); fflush(stdout); }
static void say(const char *s) { printf("%s\n", s); }

/* Buttons act as a gamepad and as common keys at the same time. That is wrong for a game that gives both a job of their own: one button would then do
 * two things. "keys" in the settings lists such a game's keys, in the order of MAP; the game then gets only those, and a gamepad without buttons. */
static uint32_t buttons; static int keys_only;
static struct { uint32_t of; uint8_t pad, key; } MAP[] = {
    {OF_BTN_A,PAD_A,'Z'},{OF_BTN_B,PAD_B,'X'},{OF_BTN_X,PAD_X,'C'},{OF_BTN_Y,PAD_Y,' '},{OF_BTN_L1,PAD_L,'A'},{OF_BTN_R1,PAD_R,'S'},{OF_BTN_L2,PAD_L2,'Q'},{OF_BTN_R2,PAD_R2,'W'},{OF_BTN_SELECT,PAD_SELECT,16},{OF_BTN_START,PAD_START,13},{OF_BTN_L3,PAD_L3,0},{OF_BTN_R3,PAD_R3,0},
    {OF_BTN_UP,PAD_UP,38},{OF_BTN_DOWN,PAD_DOWN,40},{OF_BTN_LEFT,PAD_LEFT,37},{OF_BTN_RIGHT,PAD_RIGHT,39} };
static void input(void) {
    static uint32_t old; of_input_poll(); of_input_state_t s; of_input_state(0, &s); Input *in = &vm.in; uint32_t now = buttons = s.buttons, dn = now & ~old, up = old & ~now; old = now;
    in->pad_present = 1; in->pad = in->pad_pressed = in->pad_released = 0; memset(in->pressed, 0, sizeof in->pressed); memset(in->released, 0, sizeof in->released);
    for (unsigned i = 0; i < sizeof MAP / sizeof *MAP; i++) { uint32_t m = MAP[i].of, b = 1u << MAP[i].pad; int k = MAP[i].key; if (now & m) in->pad |= b; if (dn & m) in->pad_pressed |= b; if (up & m) in->pad_released |= b; if (k) { in->held[k] = (now & m) != 0; if (dn & m) { in->pressed[k] = 1; in->lastkey = k; } if (up & m) in->released[k] = 1; } }
    if (keys_only) in->pad = in->pad_pressed = in->pad_released = 0;
    in->axis[0] = s.joy_lx / 32768.0f; in->axis[1] = s.joy_ly / 32768.0f; in->axis[2] = s.joy_rx / 32768.0f; in->axis[3] = s.joy_ry / 32768.0f;
}

/* ---------- picture ---------- */
/* The smallest 4:3 screen that holds the picture, so pixels keep their shape; the Pocket scales it to its display. The picture is drawn straight
 * into screen memory when its size is known from the frame before. "crop" in the settings: only the middle columns of a wider picture. */
static int sw, sh, pw, ph, clr, crop, scaled, overlay; static of_video_mode_t mode;
static uint8_t *place(uint8_t *fb) { return fb + (size_t)(sh - ph) / 2 * mode.stride + (size_t)(sw - pw) / 2 * 2; }
static void aim(void) {
    if (!pw || clr || scaled || (mode.stride & 1) || !gfx_direct_ok(&vm)) return;
    uint8_t *fb = of_video_surface(); if (fb) gfx_direct(&vm, (uint16_t *)(void *)place(fb), pw, ph, mode.stride / 2);
}
static int set_mode(int W, int H) { of_video_mode_t want = { (uint16_t)W, (uint16_t)H, 0, OF_VIDEO_MODE_RGB565, 0 }, out = want; if (of_video_check_mode(&want, &out) || of_video_set_mode(&out)) return 0; of_video_get_mode(&mode); if (!mode.stride) mode.stride = (uint16_t)(W * 2); sw = W; sh = H; return 1; }
static void show(void) {
    int w, h, st; const uint16_t *p = gfx_screen(&vm, &w, &h, &st); if (!p || w < 1 || h < 1) return;
    if (crop && w > crop && h <= crop * 3 / 4) { p += ((w - crop) / 2 + 1) & ~1; w = crop; }
    int W = w * 3 >= h * 4 ? w : (h * 4 + 2) / 3; W = (W + 3) & ~3; int H = W * 3 / 4; if (H < h) H = h; static int small;
    if (scaled || (W <= sw && H <= sh)) small = !scaled && (W != sw || H != sh) ? small + 1 : 0; else small = 1000;
    if (w != pw || h != ph || small > 3) {           /* a smaller picture gets a smaller screen only when it stays: some games show one between two rooms */
        if (scaled || small > 3) { small = scaled = 0; if (!set_mode(W, H)) { scaled = 1; if (!set_mode(320, 240)) stop("Cannot show the picture", "The 320 x 240 screen failed."); } }
        if (!pw) of_video_set_display_mode(overlay ? OF_DISPLAY_OVERLAY : OF_DISPLAY_FRAMEBUFFER);
        pw = w; ph = h; clr = 3;
    }
    uint8_t *fb = of_video_surface(); if (clr || scaled || (const uint8_t *)p != place(fb)) gfx_direct(&vm, 0, 0, 0, 0);
    if (clr) { memset(fb, 0, (size_t)mode.stride * sh); clr--; }       /* the borders, once in each of the three buffers */
    if (!scaled) { uint8_t *to = place(fb); if ((const uint8_t *)p != to) for (int y = 0; y < h; y++) memcpy(to + (size_t)y * mode.stride, p + (size_t)y * st, (size_t)w * 2); }
    else {
        int W = sw, H = sh; if (w * sh > h * sw) H = h * sw / w; else W = w * sh / h; if (W < 1) W = 1; if (H < 1) H = 1; unsigned dx = ((unsigned)w << 16) / (unsigned)W;
        for (int y = 0; y < H; y++) { uint16_t *d = (uint16_t *)(void *)(fb + (size_t)(y + (sh - H) / 2) * mode.stride) + (sw - W) / 2; const uint16_t *s = p + (size_t)(y * h / H) * st; unsigned x = 0; for (int i = 0; i < W; i++, x += dx) d[i] = s[x >> 16]; }
    }
    of_video_flush(); of_video_flip();
}

/* ---------- sound ---------- */
static int cap, in_frame; static uint32_t breath_at, mix_us;
static void sound(void) { static int16_t buf[512 * 2]; for (int n = 0; n < 12; n++) { int used = cap - of_audio_free(); if (used >= 3600) return; uint32_t t = CLOCK(); snd_mix(&vm, buf, 512); mix_us += CLOCK() - t; of_audio_write(buf, 512); } }
static void breath(void) {                          /* scripts keep the game busy, building a room for example: keep the music going meanwhile */
    static unsigned n; if (!in_frame) return;
#ifdef FAKE_OF_H
    if (++n % 40) return;
#else
    if (++n & 7) return; uint32_t t = of_time_us(); if (t - breath_at < 15000) return;
#endif
    in_frame = 0; uint32_t s = CLOCK(); sound(); breath_us += CLOCK() - s; in_frame = 1; breath_at = CLOCK();
}

static uint32_t draw_from, draw_us;
static void drawing(int done) { if (done) draw_us = CLOCK() - draw_from; else draw_from = CLOCK(); }
static long conf(const char *key, long none) { const char *s = have_pak ? pak_conf(&pak, key) : 0; return s ? strtol(s, 0, 10) : none; }
static int has_name(const char *s) { for (int i = 0; i < g.nnames; i++) if (!strcmp(g.names[i], s)) return 1; return 0; }
static void set_keys(void) {
    const char *k = have_pak ? pak_conf(&pak, "keys") : 0;
    if (!k && has_name("keybinding_rocket_key")) k = "90,67,88,16,65,32,81,87,83";       /* Gato Roboto, also when it was prepared before "keys" existed: jump, rocket, shoot, leave; R dashes */
    for (unsigned i = 0; k && *k && i < sizeof MAP / sizeof *MAP; i++) { char *e; long v = strtol(k, &e, 10); if (e == k) break; MAP[i].key = (uint8_t)v; keys_only = 1; k = *e == ',' ? e + 1 : e; }
}
static void set_stray(void) { const char *k = have_pak ? pak_conf(&pak, "stray") : 0; if (!k && has_name("keybinding_rocket_key")) k = "obj_rocket_new,obj_camera,xmin,ymin,xmax,ymax,304,192,64"; vm_stray(&vm, k); }      /* Gato Roboto, also when it was prepared before */
static int name_of(const char *key) { const char *s = have_pak ? pak_conf(&pak, key) : 0; if (s) for (int i = 0; i < g.nnames; i++) if (!strcmp(g.names[i], s)) return i; return -1; }

int main(void) {
    of_video_init(); of_video_set_display_mode(OF_DISPLAY_TERMINAL); printf("\033[2J\033[HEmDav 2D Runtime " VERSION_TEXT "\n\nLoading...\n");
    box.d = malloc(BOX_SIZE); if (!box.d) stop("Out of memory", "The save area did not fit."); memset(box.d, 0, BOX_SIZE); { FILE *f = fopen("save_0", "rb"); if (f) { if (fread(box.d, 1, BOX_SIZE, f) < BOX_HEAD) box.d[0] = 0; fclose(f); } } box_open(&box);
    uint32_t n = 0; FILE *t = fopen("slot:4", "rb"); if (!t) stop("No game found", "Put the game's data.win in the core's\nassets folder. See INSTALL.txt.");
    size_t heap = of_get_caps()->heap_size; { long k = fseek(t, 0, SEEK_END) ? -1 : ftell(t); if (k <= 0) stop("Cannot load the game", "The game file could not be read."); n = (uint32_t)k; }
    FILE *q = fopen("slot:5", "rb"); char magic[4] = "";
    if (q) { setvbuf(q, 0, _IONBF, 0); if (from_pak(q, 0, magic, 4) || memcmp(magic, "EMPK", 4)) fclose(q); else if (pak_open(&pak, from_pak, q, n)) stop("Cannot use the companion file", pak.err); else have_pak = 1; }      /* anything else in slot 5 is a file of the game */
    if (gm_open(&g, from_file, t, n, (uint32_t)(heap / 3))) stop("Cannot use this game", g.err);       /* t stays open: pictures and sounds of a big game are read when needed */
    n = g.n - g.hlen; if (have_pak) { vm.pak = &pak; n += pak.held + pak.fxbytes; }
    if (vm_init(&vm, &g)) stop("Cannot start the game", vm.err);
    if (have_pak) vm.pak = &pak;
    crop = (int)conf("crop", 0); if (crop) gfx_window(&vm, crop);
    vm.plat = &plat; vm.print = say; size_t left = heap > n ? heap - n : 0, keep = have_pak ? 18u << 20 : g.rd ? 24u << 20 : 14u << 20; gfx_cache = left > keep + (4u << 20) ? left - keep : 4u << 20;      /* leave room for sounds, surfaces and scripts */
    printf("Game file: %u KB, in memory: %u KB, pictures: %u KB\n", (unsigned)(g.total / 1024), (unsigned)(n / 1024), (unsigned)(gfx_cache / 1024)); if (have_pak) printf("Companion file: %u files, %u sounds\n", (unsigned)pak.nfile, (unsigned)pak.nsnd);
    q = fopen("slot:6", "rb");
    if (q) { setvbuf(q, 0, _IONBF, 0); if (from_pics(q, 0, magic, 4) || memcmp(magic, "EMPC", 4)) fclose(q); else { printf("Loading pictures...\n"); const char *why = gfx_pics(&vm, from_pics, q, (uint32_t)g.total); if (why) { printf("Cannot use the picture file: %s\n", why); fclose(q); } else have_pics = 1; } }      /* without it the game still runs, with pauses */
    gfx_preload(&vm, pages); snd_preload(&vm);
    of_audio_init(); cap = of_audio_free(); checkpoint("launch", ""); phase = "start-up scripts"; if (vm_start(&vm)) stop("The game stopped with an error", vm.err);
    set_keys(); set_stray(); vm_drawing = drawing; if (TEST("APP_BREATH")) vm_breath = breath; if (TEST("APP_DEFER")) snd_defer = 1;

    int place_name = name_of("place"), skip_after = (int)conf("skip-after", 120), press_room = -1, press_at = 0; const char *pr = have_pak ? pak_conf(&pak, "press-start") : 0;       /* press-start=room,tick: skips a long introduction once, unless Select is held as it starts */
    if (pr) { const char *c = strchr(pr, ','); if (c) { press_at = atoi(c + 1); for (int i = 0; i < g.nroom; i++) if (!strncmp(g.room[i].name, pr, (size_t)(c - pr)) && !g.room[i].name[c - pr]) press_room = i; } }
    static char here[8]; uint32_t next = of_time_us(), stamp = next, logic = 0, draw = 0, video = 0, audio = 0, ticks = 0, shown = 0, cost = 0, longest = 0; int32_t behind = 0; uint32_t top = next; int combo = 0, toggle = 0, adaptive = skip_after >= 0, remaining = 0, again = 0, prev = -1, pressing = 0;
    for (;;) {
        phase = "input"; input(); int select = (buttons & OF_BTN_SELECT) != 0, c = select && (buttons & OF_BTN_L1), r = select && (buttons & OF_BTN_R1);
        if (c && !combo) { overlay = !overlay; printf("\033[2J\033[H"); of_video_set_display_mode(overlay ? OF_DISPLAY_OVERLAY : OF_DISPLAY_FRAMEBUFFER); }
        if (r && !toggle) { adaptive = !adaptive; remaining = 0; }
        combo = c; toggle = r;
        int moved = prev != vm.room, was = prev; if (moved) { prev = vm.room; remaining = 0; cost = 0; room_ticks = 0; if (vm.room == press_room) { pressing = !select && !TEST_ONLY("APP_NATURAL"); press_room = -1; } else pressing = 0; }
        if (pressing && (int)room_ticks >= press_at && (int)room_ticks <= press_at + 5) {
            const unsigned key = 1u << PAD_START; if ((int)room_ticks == press_at + 5) { vm.in.pad_released |= key; vm.in.released[13] = 1; vm.in.held[13] = 0; } else { vm.in.pad |= key; vm.in.held[13] = 1; if ((int)room_ticks == press_at) { vm.in.pad_pressed |= key; vm.in.pressed[13] = 1; vm.in.lastkey = 13; } }
        }
        if (adaptive && gfx_skip && !remaining && !again && behind > 3000) { again = 1; remaining = 1; }       /* one picture left out was not enough to catch up: a second one */
        gfx_skip = adaptive && (int)room_ticks >= skip_after && remaining > 0; if (gfx_skip) remaining--;
#ifdef FAKE_OF_H
        if ((int)room_ticks >= skip_after && getenv("APP_SKIP")) gfx_skip = frames % 2 == 0;
#endif
        room_ticks++; draw_us = card_us = breath_us = 0; uint32_t a = of_time_us(); breath_at = a; phase = "game"; if (!gfx_skip) aim();
        in_frame = 1; int res = vm_frame(&vm); in_frame = 0; if (res < 0) stop("The game stopped with an error", vm.err); if (res) stop("The game has ended", "");
        uint32_t b = of_time_us(); phase = "picture"; if (!gfx_skip) { show(); shown++; }
#ifdef FAKE_OF_H
        else if (++F.flips == F.last) fake_end();
#endif
        uint32_t v = of_time_us(); phase = "sound"; sound(); uint32_t e = of_time_us(); logic += b - a - draw_us; draw += draw_us; video += v - b; audio += e - v; ticks++; frames++;

        int left_place = 0; const char *now = 0; if (place_name >= 0) { for (int m = 0; m < vm.global->m.cap; m++) if (vm.global->m.k[m] == place_name) { Val x = vm.global->m.v[m]; if (x.t == V_STR) now = x.u.s->s; break; } }      /* a game that keeps all its places in one room */
        if (now ? strncmp(here, now, 7) : was >= 0 && moved) {
            left_place = 1;
            Door *d = &door[ndoor % 8]; if (now) { if (here[0]) { snprintf(d->name, sizeof d->name, "%.7s>%.7s", here, now); ndoor++; } else d = 0; snprintf(here, sizeof here, "%.7s", now); } else { snprintf(d->name, sizeof d->name, "%d>%d", was, prev); ndoor++; }
            if (d) { d->tick = e - a; d->card = card_us; d->snd = breath_us; }
        }
        if (room_ticks > 1 && e - a > longest) { longest = e - a; snprintf(slow_line, sizeof slow_line, "longest tick %u us at %u, place %.8s, objects %d", (unsigned)longest, room_ticks, here, vm.ninst); }
        static unsigned due; if (room_ticks == 60 || room_ticks % 600 == 0) due = frames;       /* the log waits for the music's read, up to 60 ticks, so that the game does not */
        if (due && (READ_DONE || frames - due > 60)) { due = 0; checkpoint("running", ""); longest = 0; }

        gm_real sp = vm.gv[G_room_speed].t == V_REAL ? vm.gv[G_room_speed].u.r : 60; uint32_t per = (uint32_t)(1000000 / (sp >= 1 && sp <= 240 ? sp : 60));
        if (adaptive && !gfx_skip) { uint32_t el = e - a > 100000 ? 100000 : e - a; cost = cost ? (cost * 3 + el) / 4 : el; int32_t late_us = behind + (int32_t)(e - a) - (int32_t)per; remaining = cost > per * 2 ? 2 : cost > per + 1000 || late_us > 4000 ? 1 : 0; again = remaining > 1;
            static uint32_t before; uint32_t now = e - a > 1000000 ? 1000000 : e - a, both = now < before ? now : before; before = now; if (both > per * 3) { remaining = (int)(both * 4 / (per * 3)); if (remaining > 9) remaining = 9; again = 1; } }      /* two in a row that took this long, so not just a door or a save: the game and its music keep their speed, with few pictures */
              /* too slow: leave out one or two pictures, the game keeps its speed */
        if (e - stamp >= 1000000) {
            uint32_t span = e - stamp; char more[100] = ""; snd_rd_info(more, sizeof more);
            snprintf(speed_line, sizeof speed_line, "game=%u of %u video=%u logic=%u draw=%u blit=%u sound=%u mix=%u%s", (unsigned)(ticks * 1000000ull / span), (unsigned)(1000000 / per), (unsigned)(shown * 1000000ull / span), (unsigned)(logic / ticks), (unsigned)(draw / ticks), (unsigned)(video / ticks), (unsigned)(audio / ticks), (unsigned)(mix_us / ticks), more);
            if (overlay) { printf("\033[H%s game %u of %u  video %u   \nLogic %u  Draw %u us    \nPicture %u  Sound %u us    \n", logfail ? "LOG!" : adaptive ? "AUTO" : "FULL", (unsigned)(ticks * 1000000ull / span), (unsigned)(1000000 / per), (unsigned)(shown * 1000000ull / span), (unsigned)(logic / ticks), (unsigned)(draw / ticks), (unsigned)(video / ticks), (unsigned)(audio / ticks)); fflush(stdout); }
            stamp = e; ticks = shown = logic = draw = video = audio = mix_us = 0;
        }
        next += per; int32_t left_us = (int32_t)(next - of_time_us()); behind = -left_us; uint32_t work = of_time_us() - top;
        if (behind > (int32_t)(per > 70000 ? per : 70000)) next = of_time_us();       /* a short delay is made up for by the next ticks, a long one is not */
        else while ((left_us = (int32_t)(next - of_time_us())) > 0) if (left_us > 2000) usleep((unsigned)left_us - 1000);
        uint32_t end = of_time_us(), l = b - a - draw_us, o = work - (e - a), big = l; char part = 'L', num[8]; if (draw_us > big) { big = draw_us; part = 'D'; } if (v - b > big) { big = v - b; part = 'P'; } if (e - v > big) { big = e - v; part = 'S'; } if (o > big) part = 'O'; if (card_us > work / 2) part = 'C';
        if (!here[0]) snprintf(num, sizeof num, "%d", prev); if (!left_place && !moved) spot_add(here[0] ? here : num, end - top, work, !gfx_skip, part, per); top = end;
    }
}
