/* EmDav GameMaker-compatible runtime: shared types.
 * Written from docs/format-notes.md. Plain C11, no OS calls outside main.c.
 * Build with -DGM_REAL32 to store GML reals as 32-bit floats. */
#ifndef GM_H
#define GM_H
#include <stdint.h>
#include <stddef.h>
#include <setjmp.h>
#include "pool.h"

#ifdef GM_REAL32
typedef float gm_real;
#else
typedef double gm_real;
#endif

/* ---------- loaded file ---------- */
typedef struct { uint32_t off, len; } Chunk;
typedef struct { const char *name; uint32_t base, len, start; int nlocals, nargs; } Code;
typedef struct { const char *name; int code; int builtin; } Func;
typedef struct { int type, sub, code; } Event;
typedef struct {
    const char *name; int sprite, visible, solid, depth, persistent, parent, mask;
    Event *ev; int nev; uint32_t phys;      /* phys: file offset of the physics settings, 0 = none */
} Object;
typedef struct { int x, y, obj, id, ccode, pcode, depth; float sx, sy, rot, ispeed; int iindex; uint32_t color; int layer; } RoomInst;
typedef struct { const char *name; int w, h, speed, persistent, ccode; uint32_t off; RoomInst *inst; int ninst; } Room;
typedef struct { const char *name; int w, h, l, t, r, b, ox, oy, nframes; float speed; int speed_unit, gone;       /* gone: deleted during play */
    int mkind, nmask, mcrop, mx, my, mw, mh; uint32_t moff;     /* 3.1: mask kind; masks at file offset moff, each mh rows of (mw+7)/8 bytes, placed at (mx, my) */
    uint32_t frames;                        /* file offset of nframes pointers to TPAG entries, 0 = none */
    struct Own *own; uint8_t *mask; size_t maskn;      /* made during play (spr.c): own pictures; masks in place of those in the file */
} Sprite;
typedef struct { const char *name; int code; } Script;

typedef struct {
    uint8_t *d; uint32_t n; uint32_t hat, hlen;    /* hlen bytes from hat on, the rooms of a big game, are not in d: use gm_at. */
    uint8_t *rm; uint32_t rmat, rmlen, rmcap;       /* the room that was read last */
    /* the file, patched by linking; of a big file only the front part, without pictures and sounds */
    uint32_t total; int (*rd)(void *ctx, uint32_t off, void *dst, uint32_t n); void *rdctx; uint8_t win[64]; uint32_t winat; int winok;     /* length of the whole file and how to read the rest */
    uint8_t *dyn; uint32_t ndyn;            /* page entries made during play, at offsets from DYN on */
    char err[256]; int bad;
    int bc, v23, v244, managed, major, minor, rel, build, cow, yyc;
    const char *game; float fps; uint32_t next_id;
    struct { char name[5]; Chunk c; } chunk[64]; int nchunk;
    const char **str; int nstr;
    Code *code; int ncode;
    Func *func; int nfunc;
    Object *obj; int nobj;
    Room *room; int nroom; int *order; int norder;
    Sprite *spr; int nspr;
    Script *scr; int nscr;
    int *glob; int nglob;
    const char **names; int nnames, capnames; int *nhash; int nhashcap;   /* interned variable names */
} Gm;

typedef int (*GmRead)(void *ctx, uint32_t off, void *dst, uint32_t n);      /* 0 = ok */
int  gm_open(Gm *g, GmRead rd, void *ctx, uint32_t total, uint32_t limit);   /* files longer than limit keep pictures and sounds on the card */
int  gm_read(Gm *g, uint32_t off, void *dst, uint32_t n);                    /* 1 = ok; from memory or from the card */
int  gm_load(Gm *g, uint8_t *data, uint32_t len);   /* 0 = ok; otherwise g->err */
int  gm_intern(Gm *g, const char *s);
const Chunk *gm_chunk(const Gm *g, const char *name);
uint32_t gm_u32(Gm *g, uint32_t off);
#define DYN 0x30000000u                     /* above every offset in the file; without bit 30, which marks a surface as a texture */
int  gm_dyn16(Gm *g, uint32_t off);
const char *gm_strptr(Gm *g, uint32_t p);
static inline uint8_t *gm_at(const Gm *g, uint32_t o) { return g->d + (__builtin_expect(o >= g->hat, 1) ? o - g->hlen : o); }     /* a place below n and outside the rooms */
static inline int gm_in(const Gm *g, uint32_t o, uint32_t n) { return o <= g->n && n <= g->n - o && (o >= g->hat ? o - g->hat >= g->hlen : n <= g->hat - o); }
int gm_find(const Gm *g, const char *name);      /* number of a variable name, -1 = not used in the game */

/* ---------- values ---------- */
enum { V_UNDEF, V_REAL, V_I32, V_I64, V_BOOL, V_STR, V_ARR, V_OBJ, V_FUNC };
typedef struct Gc { struct Gc *next; uint8_t kind, mark, still; } Gc;      /* still: only for instances, see inst_q in vm_int.h */
typedef struct Str { Gc gc; uint32_t len, hash; char s[]; } Str;      /* hash: of a text that was used as a key, 0 = not known yet */
struct Arr; struct Obj; struct Method;
typedef struct Val {
    uint8_t t, sz;                          /* sz: bytes this value has on GameMaker's stack */
    union { gm_real r; int32_t i; int64_t l; Str *s; struct Arr *a; struct Obj *o; struct Method *f; } u;
} Val;
typedef struct Arr { Gc gc; int n, cap; Val *v; struct Arr **row; int nrow; uint8_t owned; } Arr;
typedef struct { int n, cap; int32_t *k; Val *v; } VarMap;
typedef struct Method { Gc gc; int code, builtin; struct Obj *self; int bound; struct Obj *statics; int static_done; struct Method *base; } Method;

/* instance variables with fixed slots */
#define IBV(X) X(x) X(y) X(sprite_index) X(depth) /* four values fill a line of the CPU's memory cache: keep what a frame needs together */ \
  X(visible) X(image_xscale) X(image_yscale) X(image_angle) X(mask_index) X(image_index) X(image_speed) X(alarm) \
  X(xprevious) X(yprevious) X(image_alpha) X(image_blend) X(path_index) X(friction) X(gravity) X(speed) X(hspeed) X(vspeed) /* writes up to here are watched, see I_WATCHED */ X(solid) X(persistent) \
  X(xstart) X(ystart) X(direction) X(gravity_direction) X(image_number) X(id) X(object_index) X(sprite_width) X(sprite_height) X(sprite_xoffset) X(sprite_yoffset) \
  X(bbox_left) X(bbox_right) X(bbox_top) X(bbox_bottom) \
  X(layer) X(path_position) X(path_positionprevious) X(path_speed) X(path_orientation) X(path_scale) X(path_endaction) \
  X(timeline_index) X(timeline_position) X(timeline_speed) X(timeline_running) X(timeline_loop) X(in_sequence) X(sequence_instance) \
  X(phy_active) X(phy_angular_velocity) X(phy_angular_damping) X(phy_linear_velocity_x) X(phy_linear_velocity_y) X(phy_linear_damping) X(phy_speed) X(phy_speed_x) X(phy_speed_y) /* phy_: only in games with physics, always last */ \
  X(phy_position_x) X(phy_position_y) X(phy_position_xprevious) X(phy_position_yprevious) X(phy_rotation) X(phy_fixed_rotation) X(phy_bullet) X(phy_com_x) X(phy_com_y) X(phy_mass) X(phy_inertia) X(phy_dynamic) X(phy_kinematic) X(phy_sleeping) \
  X(phy_collision_points) X(phy_collision_x) X(phy_collision_y) X(phy_col_normal_x) X(phy_col_normal_y)
#define GBV(X) X(room) X(room_speed) X(room_width) X(room_height) X(room_first) X(room_last) X(score) X(lives) X(health) \
  X(current_time) X(instance_count) X(fps) X(delta_time) X(argument_count) X(undefined) X(pointer_null) X(infinity) X(NaN) \
  X(application_surface) X(mouse_x) X(mouse_y) X(mouse_button) X(keyboard_key) X(keyboard_lastkey) X(keyboard_string) X(keyboard_lastchar) X(fps_real) X(room_persistent) X(room_caption) \
  X(view_enabled) X(view_current) X(view_visible) X(view_xview) X(view_yview) X(view_wview) X(view_hview) X(view_xport) X(view_yport) X(view_wport) X(view_hport) \
  X(view_hborder) X(view_vborder) X(view_hspeed) X(view_vspeed) X(view_object) X(view_angle) X(view_camera) \
  X(background_color) X(background_colour) X(background_showcolor) X(background_showcolour) X(background_visible) X(background_foreground) X(background_index) X(background_x) X(background_y) \
  X(background_htiled) X(background_vtiled) X(background_hspeed) X(background_vspeed) X(background_alpha) X(background_blend) X(background_xscale) X(background_yscale) X(background_width) X(background_height) \
  X(game_id) X(game_display_name) X(game_project_name) X(working_directory) X(program_directory) X(temp_directory) X(game_save_id) X(os_type) X(os_browser) X(os_device) X(os_version) X(browser_width) X(browser_height) X(display_aa) X(debug_mode) X(async_load) \
  X(event_type) X(event_number) X(event_object) X(event_action) X(cursor_sprite) X(error_last) X(error_occurred) X(current_year) X(current_month) X(current_day) X(current_weekday) X(current_hour) X(current_minute) X(current_second) X(secure_mode) X(caption_score) X(event_data)
enum {
#define X(n) I_##n,
  IBV(X) I_COUNT
#undef X
};
enum {
#define X(n) G_##n,
  GBV(X) G_COUNT
#undef X
};
typedef struct Obj {                        /* struct, instance or the global object */
    Gc gc; VarMap m; uint8_t is_inst, dead, hover, outside, alarms, inseq, leaving; uint16_t body; int obj; int32_t iid; Val *bv; Method *ctor; int pos;    /* pos: place in vm->inst, as of the last inst_order */
} Obj;

typedef struct { int16_t ibv, gbv, arg; } NameInfo;

/* what the host program provides */
typedef struct {
    uint8_t *(*load)(const char *name, uint32_t *len);     /* whole file in malloc'd memory (saved file first, then game file); 0 = not there */
    int (*save)(const char *name, const void *d, uint32_t len);    /* 0 = ok */
    int (*del)(const char *name);
} Plat;
/* filled by the host before each vm_frame. Keys are Windows virtual key codes. */
enum { PAD_A, PAD_B, PAD_X, PAD_Y, PAD_L, PAD_R, PAD_L2, PAD_R2, PAD_SELECT, PAD_START, PAD_L3, PAD_R3, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_N };
typedef struct {
    uint8_t held[256], pressed[256], released[256];
    uint32_t pad, pad_pressed, pad_released; int pad_present; float axis[4];    /* bits by PAD_*; left x, y, right x, y */
    int mx, my; uint8_t mheld, mpressed, mreleased;         /* bits: 0 left, 1 right, 2 middle */
    int lastkey;
} Input;

typedef struct Vm {
    Input in; const Plat *plat; struct Pak *pak;     /* pak: the companion file, 0 = none */
    void *gfx, *dat, *snd, *col, *path, *rooms, *tl, *part, *seq, *grid, *misc, *shd, *phys;    /* each belongs to its module */
    int16_t evslot[16][256]; int nslot; struct EvRef { int code, owner; } *evtab;     /* event lookup: evtab[object * nslot + evslot[type][sub]] */
    uint8_t *has_draw; uint8_t has_ev[16][256]; int ev_other, newlayer, restart, nbv;       /* nbv: how many built-in variables instances have */
    Gm *g; NameInfo *ni; int nni;
    Val *st; int sp, spmax;
    Gc *all; size_t bytes, gc_at;
    Obj *global; Val gv[G_COUNT];
    Obj **inst; int ninst, capinst;         /* creation order */
    Obj **byid; int nbyid;                  /* index = id - 100000 */
    Method **fobj;                          /* one shared method value per FUNC entry */
    Method **cobj;                          /* one per code entry that keeps static variables without being a function, such as an object's event; made when first needed */
    Obj *cur_self, *cur_other;
    int ev_type, ev_sub, ev_owner; int depth;
    int room, room_next, quit;
    uint64_t rng; gm_real eps;
    /* measurements */
    uint64_t nop, ncall, nbuiltin, ndraw, nalloc; unsigned frame_no; struct Obj *newvars;
    int *missing;                           /* per FUNC: calls to functions we do not have */
    Str **lit; Method *cur_fn; uint64_t oplimit;
    jmp_buf jb; int jb_set; char err[320];
    struct Fr *top; Val thrown, handler; int throwing, fatal;        /* running code entries, newest first; the value on its way to a catch; fatal errors cannot be caught */
    void (*print)(const char *);
    const char *cur_code; int trace_draw;
} Vm;

int  vm_init(Vm *vm, Gm *g);                /* 0 = ok */
void vm_stray(Vm *vm, const char *what);     /* things to remove once they left the place for good (run.c); 0 = none */
int  vm_start(Vm *vm);                      /* global scripts, first room */
int  vm_frame(Vm *vm);                      /* one step + draw. 1 = game ended, <0 = error */
int  vm_builtin_find(const char *name);     /* -1 = none */
void gm_disasm(Gm *g, int code);
void snd_mix(Vm *vm, int16_t *out, int frames);     /* adds nothing to the clock; fills interleaved stereo at 48 kHz */
/* the picture after vm_frame: RGB565, w x h, stride in pixels */
extern size_t gfx_cache;                    /* most bytes of decoded texture pages kept; a host with little memory lowers it after loading the game */
void gfx_direct(Vm *, uint16_t *px, int w, int h, int stride);     /* before each frame: draw the next picture here if it is w x h; saves a copy */
/* px stays as the runtime left it until it is given again; after writing there itself, the host calls gfx_direct(vm, 0, 0, 0, 0) */
const char *gfx_pics(Vm *, int (*rd)(void *, uint32_t, void *, uint32_t), void *f, uint32_t game);       /* use a picture file (pics.h); 0 = ok, else what is wrong with it. Lowers gfx_cache by what it keeps */
int gfx_preload(Vm *, void (*progress)(int done, int all));      /* decode pages now, as many as the limit allows; returns how many */
const uint16_t *gfx_screen(Vm *vm, int *w, int *h, int *stride);

/* img.c: PNG, GameMaker QOI and BZ2-packed QOI */
typedef struct { int w, h; uint8_t *idx; uint32_t pal[256]; int npal; uint32_t *px; } Image;   /* colour = 0xAABBGGRR. 256 colours or fewer: idx and pal; more: px */
int  img_decode(const uint8_t *d, uint32_t n, Image *out, char *err, int errsize);    /* 0 = ok; n may be longer than the image */
typedef void (*ImgRow)(void *ctx, const Image *im, int y, const uint32_t *px);
int  img_decode_rows(const uint8_t *d, uint32_t n, Image *out, ImgRow row, void *ctx, char *err, int errsize);     /* the same, but a picture with more than 256 colours goes to row() line by line and out has no pixels */
void img_free(Image *);
void snd_preload(Vm *);
#endif
