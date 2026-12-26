/* Private to phys.c (the engine) and physgml.c (what scripts see). Units: metres, kilograms, seconds, radians; y points down, so angles grow clockwise. */
#ifndef PHYS_H
#define PHYS_H
#include "vm_int.h"
typedef gm_real num;
typedef struct { num x, y; } V2;
typedef struct { num l, t, r, b; } Box;
#define K(x) ((num)(x))
#define MAXV 8
enum { B_STATIC, B_KINEMATIC, B_DYNAMIC };
struct Body; struct Fix;
typedef struct Shape {                      /* a circle (n = 1), an edge (n = 2) or a convex polygon */
    struct Fix *f; struct Body *b; int n; num rad; V2 v[MAXV], nr[MAXV];        /* in the body's own axes; face i runs from point i to i + 1 */
    V2 wv[MAXV], wn[MAXV]; Box box, fat; uint32_t stamp;                        /* in the world */
} Shape;
typedef struct Fix { Shape *sh; int nsh, group, sensor; num density, friction, bounce; } Fix;
typedef struct Body {
    Obj *o; int type, idx;
    uint8_t asleep, off, inactive, fixed, bullet, mover, ownmass, busy;               /* off: takes no part in this step; busy: touches something or has a joint, and so moves in small steps from v0, w0; mover: a static body that scripts move */
    V2 p, c, lc, v, f, v0; num a, s, co, w, t, w0;                                      /* p: origin, c: centre of mass, lc: the same in own axes, f and t: force and torque until the next step */
    num m, I, im, iI, ld, ad, still, ext, in; int root;                         /* ext, in: radius around everything, of the thinnest part */
    Fix **fx; int nfx;                                                          /* places can be empty */
    num px, py, deg, prevx, prevy;                                              /* what x, y and phy_rotation show */
    struct Body *next;
} Body;
typedef struct { V2 ra, rb, at; num s, nm, tm, pn, pt, most, v0; int id; } Point;
typedef struct { Shape *a, *b; V2 n; int np, touch, live, axis; num mu, e; Point p[2]; } Contact;      /* n points from a to b */
enum { J_DISTANCE, J_ROPE, J_REVOLUTE, J_PRISMATIC, J_PULLEY, J_WHEEL, J_WELD, J_FRICTION, J_GEAR };
enum { R_OFF, R_EQ, R_MIN, R_SPEED, R_SOFT };                                    /* kept at 0, kept at 0 or more, kept at a speed, spring */
typedef struct { int kind; V2 n[4]; num a[4], em, gamma, b0, b1, C, lo, hi, P; } Row;    /* one number to hold: speed = sum of n.v + a*w over the bodies */
typedef struct Joint {
    int id, type, collide, nb; Body *b[4]; V2 la, lb, ax, ga, gb; num ref, len, ratio, lo, hi, speed, maxm, maxf, freq, damp; int limit, motor, on;      /* on: solved in this step; else its numbers are from the last time */
    struct Joint *j1, *j2; Row r[5];
} Joint;
typedef struct { Box b; int a, n; } Node;
typedef struct World {
    num scale; V2 g; int rate, iter, paused; num h;                              /* scale: metres per pixel; rate: steps per second */
    Body **b; int nb, capb; Contact *c; int nc, capc; Joint **j; int nj, capj;
    Shape **mv, **st; int nmv, nst, capmv, capst; Node *nd; int nnd, capnd;      /* shapes that can move, and a tree of those that do not */
    int dirty; uint32_t stamp;                                                  /* 1: the moving list, 2: also the tree */
    int (*may)(void *, Shape *, Shape *); void (*hit)(void *, Contact *, int begins); void *ctx;
} World;
World *w_new(num scale); void w_free(World *);
int  w_step(World *, num h);                                                    /* 0 = ok, -1 = out of memory */
int  w_add(World *, Body *); void w_take(World *, Body *);                      /* take: out of the world, without its joints */
void w_scale(World *, num scale), b_scale(Body *, num by);
Body *b_new(int type, V2 p, num a); void b_free(Body *);
int  b_fix(Body *, const V2 *pt, int n, num rad, int closed, int chain, V2 off, const Fix *like);       /* place of the new fixture; -1: not a usable shape, -2: out of memory */
int  b_put(Body *, Fix *); Fix *fix_copy(const Fix *);
void b_unfix(World *, Body *, int i); void b_mass(Body *), b_wake(Body *); void b_place(World *, Body *, V2 p, num a); void b_type(World *, Body *, int type);
V2   b_world(const Body *, V2), b_turn(const Body *, V2), b_local(const Body *, V2), b_back(const Body *, V2);     /* own axes to world: point, direction; and back */
void b_force(Body *, V2 f, V2 at), b_impulse(Body *, V2 j, V2 at);
int  w_join(World *, Joint *); void w_unjoin(World *, Joint *);
int  s_overlap(Shape *, Shape *); void b_shapes(Body *); int s_ray(const Shape *, V2 p, V2 d, num *t, V2 *n);
num  j_angle(const Joint *), j_slide(const Joint *);
#endif
