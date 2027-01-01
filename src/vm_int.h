/* Private to vm.c and builtins.c */
#ifndef VM_INT_H
#define VM_INT_H
#include "gm.h"
static inline Val v_real(gm_real r) { Val v; v.t = V_REAL; v.sz = 8; v.u.l = 0; v.u.r = r; return v; }
static inline Val v_i32(int32_t i) { Val v; v.t = V_I32; v.sz = 4; v.u.l = 0; v.u.i = i; return v; }
static inline Val v_i64(int64_t i) { Val v; v.t = V_I64; v.sz = 8; v.u.l = i; return v; }
static inline Val v_bool(int b) { Val v = v_i32(b != 0); v.t = V_BOOL; return v; }
static inline Val v_str(Str *s) { Val v; v.t = V_STR; v.sz = 4; v.u.l = 0; v.u.s = s; return v; }
static inline Val v_arr(Arr *a) { Val v; v.t = V_ARR; v.sz = 16; v.u.l = 0; v.u.a = a; return v; }
static inline Val v_obj(Obj *o) { Val v; v.t = V_OBJ; v.sz = 16; v.u.l = 0; v.u.o = o; return v; }
#define V_U ((Val){ V_UNDEF, 16, { .l = 0 } })
#if defined(__GNUC__)
__attribute__((noreturn, format(printf, 2, 3)))
#endif
void vm_err(Vm *vm, const char *f, ...);
extern unsigned vm_gcs;                      /* changes when texts made before may be freed soon */
Str *str_new(Vm *, const char *, size_t); Str *str_cat(Vm *, Str *, Str *); Str *vm_lit(Vm *, int);
Arr *arr_new(Vm *, int n); void arr_grow(Vm *, Arr *, int n); Obj *obj_new(Vm *); Method *method_new(Vm *);
Val vm_caught(Vm *); int name_id(Vm *, const char *); Val *map_get(VarMap *, int); Val *map_put(VarMap *, int);
gm_real v_num(Vm *, Val); int64_t v_int(Vm *, Val); int v_true(Val); Val v_string(Vm *, Val); int v_cmp(Vm *, Val, Val, int); const char *vm_typename(Val);
int obj_is(Gm *, int, int); Obj *inst_find(Vm *, int64_t); Obj *inst_new(Vm *, int obj, double x, double y, int depth, int32_t id);
void vm_create(Vm *, Obj *, int pcode, int ccode); void vm_setvar(Vm *, Obj *, int name, Val); int vm_event(Vm *, Obj *, Obj *other, int type, int sub, int from);
Val vm_call(Vm *, Method *, Obj *self, Obj *other, int, Val *); Val vm_exec(Vm *, int code, Method *, Obj *self, Obj *other, int, Val *);
Method *vm_method(Vm *, int func); void vm_gc(Vm *);
#ifdef GM_REAL32
#define VM_DEPTH 400                                /* about 320 bytes of C stack per call, and the Pocket has 512 KB */
#else
#define VM_DEPTH 900
#endif
#define VM_STACK 65536                      /* values */
extern void (*vm_drawing)(int done);         /* called before and after the drawing of a frame, so that the host can time it. 0 = nothing */
extern void (*vm_breath)(void);             /* D13: called now and then while a script keeps the game busy for long: the host may feed the sound output. 0 = nothing */
/* D12: plain numbers such as 12, -3.25: digits that fit a float exactly, divided by an exact power of ten, give the same float as strtof (and strtod, then rounded). 0 = use those */
static inline int num_plain(const char *s, const char **end, float *out) {
    static const float ten[] = { 1e0f, 1e1f, 1e2f, 1e3f, 1e4f, 1e5f, 1e6f, 1e7f, 1e8f, 1e9f, 1e10f };
    int neg = *s == '-', k = 0, n = 0; uint32_t m = 0; s += neg; while (*s >= '0' && *s <= '9') { if (m > 1600000) return 0; m = m * 10 + (uint32_t)(*s++ - '0'); n++; } if (!n) return 0;
    if (*s == '.') { s++; if (!(*s >= '0' && *s <= '9')) return 0; for (int z = 1; *s >= '0' && *s <= '9'; s++) { if (*s == '0') { z++; continue; } for (; z; z--) { if (m > 1600000 || k == 10) return 0; m = m * 10; k++; } m += (uint32_t)(*s - '0'); z = 1; } }       /* zeros count only when another digit follows */
    if (*s == 'e' || *s == 'E' || *s == 'x' || *s == 'X' || *s == '.') return 0;
    float f = (float)m / ten[k]; *out = neg ? -f : f; *end = s; return 1;
}
#define ID0 100000                          /* first instance id */
#define DEG (3.14159265358979323846 / 180)
/* built-in instance variables as plain numbers. SETV needs an Obj *o in scope. */
static inline gm_real R(Obj *o, int i) { Val v = o->bv[i]; return v.t == V_REAL ? v.u.r : v.t == V_I32 || v.t == V_BOOL ? v.u.i : v.t == V_I64 ? (gm_real)v.u.l : 0; }
/* What is known about each instance, by its place in vm->inst, so that a frame passes over the many that stand still without touching
 * them. q holds Q_ bits; Obj.gc.still has all but Q_NOALARM as well, so that a write to a built-in variable can take them back at once:
 * every write to one of the variables up to I_WATCHED, other than from run.c's own loops, must go through SETV or be followed by WROTE. */
#define I_WATCHED I_vspeed
enum { Q_ANIM = 1, Q_MOVE = 2, Q_BOX = 4, Q_NOALARM = 8, Q_PREV = 16, Q_EXT = 32, Q_SEEN = 64, Q_LISTED = 128 };     /* the picture stays as it is; no path, speed or gravity; box is right; no alarm is running; xprevious and yprevious are x and y; ext is right; see is right; layer.c has listed it with its depth */
typedef struct { float l, t, r, b; } SeeBox;               /* where in the room its picture can be, whichever frame; l = r = -1e30: nowhere, it is not drawn */
typedef struct { gm_real l, t, r, b; } InstBox;             /* outer box of the mask. l = infinity: no mask at all */
extern struct InstQ { uint8_t *q; InstBox *box, *ext; int *ob, n; uint32_t (*pk)[2], (*bk)[2]; uint8_t *bok; SeeBox *see; } inst_q;    /* pk: box in whole numbers, rounded outwards, see collide.c; bk: the same around 16 places, right only while bok says so and all 16 have Q_BOX */ /* ext: the box as if x and y were 0; ob: the object */
void inst_wrote(Obj *, int ibv), inst_alarmed(Obj *), inst_forget(Vm *);        /* inst_forget: after changing the size, mask or frames of a sprite */
unsigned inst_order(Vm *);                  /* brings inst_q up to date. The result changes when instances may have moved to other places or have other objects */
#if defined(__riscv) && !defined(NO_FASTRAM) && defined(__has_include)
#if __has_include("of_fastram.h")
#include "of_fastram.h"
#define NEAR_RUN OF_FASTTEXT                /* on the Pocket next to the interpreter, so that they do not push each other out of the instruction cache */
#endif
#endif
#ifndef NEAR_RUN
#define NEAR_RUN
#endif
extern uint32_t *inst_watch; extern unsigned inst_ver[32];      /* inst_watch: per object, the lists of collide.c that it is on, one bit each; inst_ver: counts up when the box of something on that list may have changed */
int inst_kept(unsigned since);               /* this many places, from the first on, are as they were when inst_order gave this number: a list of places made then only needs its end made again */
int inst_living_of(Vm *, int obj, Obj **out, int *ob, int loose);  /* ob: also the object of each; loose: some may be dead, for who looks at that later anyway */ int inst_living(Vm *, int obj, Obj **out);  /* collide.c: the same as inst_collect */
extern int inst_relist;                     /* set to 1 whenever the instances that are drawn, or their depths, may not be those of the last frame */
extern int inst_off;                         /* set to 1 whenever an instance gets dead = 2; then some may be off for good */
extern int inst_dying, inst_lowest;         /* set to 1 whenever an instance gets dead = 1, and the other to its place or below */
#define WROTE(o, k) ((o)->gc.still && (k) <= I_WATCHED ? inst_wrote(o, k) : (void)0)
#define ALARMED(o) ((o)->alarms ? (void)0 : inst_alarmed(o))
#define SETV(n, v) (o->bv[I_##n] = v_real((gm_real)(v)), WROTE(o, I_##n))
void vm_stored(Vm *, Obj *, int ibv, int gbv);      /* call after writing a built-in variable from C */
void vm_markv(Val *);                       /* keep a value alive: call from data_mark for every value held outside script memory */
int vm_find_event(Gm *, int obj, int type, int sub, int *owner);

int  inst_collect(Vm *, int obj, Obj **out);  /* live instances of an object and its children, creation order; returns how many. out: vm->ninst places, or 0 to count */
void inst_changed(Vm *);                    /* call after changing o->obj of an existing instance */
gm_real vm_sind(gm_real), vm_cosd(gm_real); /* degrees */

/* D8: plain numbers without a call */
void d8_vm_ready(Vm *); extern unsigned d8_epoch;       /* d8_epoch: counts instances that changed their object */
#ifndef VM_OWN
static inline gm_real d8_num(Vm *vm, Val v) { return __builtin_expect(v.t == V_REAL, 1) ? v.u.r : v_num(vm, v); }
static inline int64_t d8_int(Vm *vm, Val v) { if (v.t == V_I32) return v.u.i; if (v.t == V_REAL && v.u.r > (gm_real)-2e9 && v.u.r < (gm_real)2e9) return (int32_t)v.u.r; return v_int(vm, v); }
#define v_num(vm, v) d8_num(vm, v)
#define v_int(vm, v) d8_int(vm, v)
#endif
/* built-in function tables, each ended by {0,0} */
typedef struct { const char *n; Val (*f)(Vm *, int, Val *); } Builtin;
extern const Builtin *const vm_tables[]; extern const int vm_ntables;    /* builtins.c. A number of a function = table * 4096 + place */
static inline Val vm_builtin_call(Vm *vm, int i, int c, Val *a) { return vm_tables[i >> 12][i & 4095].f(vm, c, a); }
extern const Builtin bi_core[], bi_data[], bi_col[], bi_snd[], bi_draw[], bi_layer[], bi_path[], bi_seq[], bi_grid[], bi_misc[], bi_shader[], bi_spr[];
#define FN(n) static Val n(Vm *vm, int c, Val *a)
#define UNUSED (void)vm; (void)c; (void)a
#define NEED(k) do { if (c < (k)) vm_err(vm, "a built-in function needs %d arguments, got %d", (k), c); } while (0)

/* data.c: ds_*, strings, files, input */
void data_mark(Vm *);
uint8_t *data_load(Vm *, const char *name, uint32_t *n);    /* a file in malloc'd memory, or 0; the name is cleaned as for every other file */
int  data_save(Vm *, const char *name, const void *d, size_t n);      /* 0 = ok */
int  data_map(Vm *); void data_map_put(Vm *, int map, const char *key, Val); void data_map_free(Vm *, int64_t map);
Val *data_grid(Vm *, Val id, int *w, int *h);               /* cells of a ds_grid: v[x + y * w] */
uint8_t *data_buf(Vm *, Val id, uint32_t *n); int data_buf_new(Vm *, const uint8_t *, uint32_t n); void data_buf_put(Vm *, Val id, int64_t at, const uint8_t *, uint32_t n);
/* misc.c */
enum { AS_BUFFER, AS_GROUP, AS_SOUND, AS_DIALOG, AS_IMAGE, AS_VIDEO };
void async_post(Vm *, int kind, int id, int status, int x, Val v);    /* an asynchronous event for a later frame. Never raises an error */
void async_frame(Vm *); void misc_mark(Vm *);
Method *misc_fn(Vm *, Val);                                 /* a function value, or the number of a script */
/* builtins.c */
void inst_destroy(Vm *, Obj *, int ev); void inst_change(Vm *, Obj *, int obj, int ev);
/* collide.c */
void inst_bbox(Vm *, Obj *, double b[4]);   /* left, top, right, bottom; right and bottom are inclusive, as in bbox_right */
typedef struct { gm_real left, top, cw, ch; int hc, vc; uint8_t *c; } MpGrid;      /* c[x + y * hc]: 1 = blocked */
void col_cells(Vm *, Val what, int prec, MpGrid *);         /* block the cells that these instances touch */
void col_events(Vm *);                      /* collision events, between movement and end step */
/* snd.c */
int  snd_init(Vm *);                        /* 0 = ok */
void snd_frame(Vm *);                       /* once per game frame */
/* gfx.c */
int  gfx_init(Vm *); void gfx_room(Vm *); void gfx_frame(Vm *); void gfx_mouse(Vm *);
int  layer_lookup(Vm *, Val); int layer_depth_of(Vm *, int id);     /* layer id for a name or number, -1 = none */
/* rooms.c: persistent rooms, timelines */
extern const Builtin bi_rooms[];
void rooms_leave(Vm *), rooms_mark(Vm *), rooms_reset(Vm *), tl_frame(Vm *); int rooms_back(Vm *, int room);
void *gfx_stash(Vm *); void gfx_unstash(Vm *, void *); void gfx_forget(void *);
enum { F_HOOK = -10, F_UNHOOK, F_ENDCATCH, F_ENDFINALLY };     /* Func.code of the calls that try, catch and finally turn into */
/* part.c */
extern const Builtin bi_part[];
void part_frame(Vm *), part_room(Vm *, int start), part_draw(Vm *, int i); int part_count(Vm *), part_shown(Vm *, int i, float *depth);
#define TMAP0 60000                         /* tile map ids lie between the objects and the first instance id, so that collision functions can tell them apart */
typedef struct { gm_real x, y; int tw, th, cols, rows; const uint32_t *tile; } TMap;
int  tilemap_info(Vm *, int id, TMap *);    /* 0 = no such map, or it has no tile set */
/* path.c */
int  path_fill(Vm *, Val path, const float *xy, int n);     /* give a path these points; 0 = there is no such path */
void path_step(Vm *, Obj *);
/* physgml.c: physics. vm->phys is 0 in games without it */
extern const Builtin bi_phys[];
void phys_init(Vm *), phys_step(Vm *, gm_real fps), phys_room(Vm *, int room), phys_leave(Vm *), phys_forget(Vm *), phys_build(Vm *, Obj *), phys_drop(Vm *, Obj *), phys_change(Vm *, Obj *), phys_copy(Vm *, Obj *, const Obj *from);
int  phys_moves(Vm *, const Obj *); Val phys_get(Vm *, Obj *, int ibv), phys_list(Vm *, int ibv); void phys_set(Vm *, Obj *, int ibv);
int  col_answer(Vm *, int x, int y);        /* collide.c: the object whose collision event in x answers y; -1 = none */
/* seq.c */
void seq_step(Vm *); void seq_event(Vm *, int which); void seq_room(Vm *); void seq_mark(Vm *);     /* which: 0 begin step, 1 step, 2 end step */
#endif
