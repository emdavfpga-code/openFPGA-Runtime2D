"""Tests for physics (src/phys.c, src/physgml.c). Wanted numbers are worked out by hand: the laws of motion, or the sums that steps of 1/60 second give.
Scripts print "name value" lines; wants: {name: (value, tolerance)}. Runs in build/gmrun, gmrun32 and gmrun-check; then damaged settings and strange arguments in gmrun-check."""
import ast, math, os, random, re, struct, subprocess, sys, tempfile, textwrap
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE); from gmfile import Game; import minigml
B = os.path.join(HERE, '..', 'build'); TMP = tempfile.mkdtemp(); ALL = ('gmrun', 'gmrun32', 'gmrun-check'); os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1')
class C(minigml.C):
    def num(s, v): (s.e('push.d', float(v)), s.e('conv', 'd', 'v')) if abs(v) >= 2**31 else super().num(v)
    def x(s, t):
        if isinstance(t, ast.Name) and t.id == 'undefined': s.e('call', '@@NullObject@@', 0)
        elif isinstance(t, ast.List):
            for a in reversed(t.elts): s.x(a)
            s.e('call', '@@NewGMLArray@@', len(t.elts))
        else: super().x(t)
def gml(src, **k):                              # "name <- value" prints
    src = re.sub(r'(?m)^(\s*)([\w. ]+) <- (.*)$', r'\1show_debug_message("\2 " + string(1000 * (\3)))', textwrap.dedent(src)); c = C(k); c.body(ast.parse(src).body); return c.o
def box(w, h, **k): return dict(shape=1, points=[(-w, -h), (w, -h), (w, h), (-w, h)], **k)
def ball(r, **k): return dict(shape=0, points=[(0, 0), (r, r)], **k)
STEP, CREATE, HIT = (3, 0), (0, 0), lambda o: (4, o)
cases = []
def case(name, frames, wants, objs, insts, gravity=(0, 10), scale=.1, setup=None, rooms=1, exe=ALL, **k):
    """objs: (settings or 0, {(type, number): source}); insts: (object, x, y). Object 0 usually watches: its step event can use t, the number of the frame."""
    g = Game(True); g.sprite('s', 20, 20, [], 10, 10)
    for i, (p, ev) in enumerate(objs):
        if p: g.phys['o%d' % i] = p
        ev = dict(ev); 
        if i == 0: ev[CREATE] = 't = 0\n' + textwrap.dedent(ev.get(CREATE, '')); ev[STEP] = 't = t + 1\n' + textwrap.dedent(ev.get(STEP, ''))
        g.obj('o%d' % i, [(t, n, g.code('e%d_%d_%d' % (i, t, n), gml(s, **k))) for (t, n), s in ev.items()], sprite=0)
    for r in range(rooms):
        if gravity: g.roomx['r%d' % r] = {'phys': (*gravity, scale)}
        g.room('r%d' % r, [(o, x, y, 100000 + r * 100 + i) for i, (o, x, y) in enumerate(insts if r == 0 else [])])
    if setup: setup(g)
    cases.append((name, g.build(), wants, frames, exe))
NEAR = 'x = x'
# ---- free fall: after n steps the speed is g*n/60 and the way g*n*(n+1)/7200 metres. Step events run before the physics of their frame ----
way = lambda n, g=10: g * n * (n + 1) / 7200 * 10
case('free fall', 63, {'y': (100 + way(60), .02), 'v': (100, .02), 'step': (100 / 60, .01), 'x': (50, 0), 'prev': (100 + way(59), .02), 'speed': (100 / 60, .01), 'com': (100 + way(60), .02), 'mass': (4, .001), 'turn': (4 * (4 + 4) / 12, .001), 'dyn': (1, 0), 'kin': (0, 0)},
    [(0, {STEP: 'if t == 61:\n    y <- o.y\n    v <- o.phy_linear_velocity_y\n    step <- o.phy_speed_y\n    x <- o.x\n    prev <- o.phy_position_yprevious\n    speed <- o.phy_speed\n    com <- o.phy_com_y\n    mass <- o.phy_mass\n    turn <- o.phy_inertia\n    dyn <- o.phy_dynamic\n    kin <- o.phy_kinematic'}), (box(10, 10, density=1), {})], [(0, 0, 0), (1, 50, 100)], o=1)
# a falling body with a picture made during play, deleted on the way down: the body does not care
case('sprite made during play on a body', 63, {'y': (100 + way(60), .02), 'made': (1, 0), 'width': (16, 0), 'gone': (0, 0), 'after': (0, 0)}, [(0, {CREATE: 'k = -1', STEP: '''
    if t == 1:
        s = surface_create(16, 16)
        k = sprite_create_from_surface(s, 0, 0, 16, 16, 0, 0, 8, 8)
        o1.sprite_index = k
    if t == 20:
        made <- sprite_exists(k)
        width <- o1.sprite_width
        sprite_delete(k)
    if t == 61:
        y <- o1.y
        gone <- sprite_exists(k)
        after <- o1.sprite_width'''}), (box(10, 10, density=1), {})], [(0, 0, 0), (1, 50, 100)], o1=1)
# slower room, faster world: the same second
case('two steps in a frame', 33, {'y': (100 + 10 * 60 * 61 / 7200 * 10, .05)}, [(0, {CREATE: 'game_set_speed(30, 0)\nphysics_world_update_speed(60)', STEP: 'if t == 31:\n    y <- o.y'}), (box(10, 10, density=1), {})], [(0, 0, 0), (1, 50, 100)], o=1)
case('damping, wind and paths of force', 63, {'a': (50 + 10 * sum((lambda v: v)(sum(1 / (1 + 1 / 60) ** k for k in range(1, n + 1)) / 60 * 5 / 60) for n in range(1, 61)), .05), 'spin': (math.degrees(2 / (4 * 8 / 12)), .1), 'back': (-math.degrees(2 / (4 * 8 / 12)), .5), 'jump': (3 / 4 * 10, .01), 'local': (7.5, .02)},
    [(0, {STEP: '''
    if t == 1:
        with o2: physics_apply_angular_impulse(2)
        with o3: physics_apply_impulse(x, y, 3, 0)
        with o4:
            phy_rotation = 90
            physics_apply_local_impulse(0, 0, 3, 0)
    if t < 61:
        with o1: physics_apply_force(x, y, 20, 0)
    if t == 61:
        a <- (1).x
        spin <- (2).phy_angular_velocity
        back <- (2).image_angle
        jump <- (3).phy_linear_velocity_x
        local <- (4).phy_linear_velocity_y''' .replace('(1).', 'o1.').replace('(2).', 'o2.').replace('(3).', 'o3.').replace('(4).', 'o4.')}), (box(10, 10, density=1, ld=1), {})] + [(box(10, 10, density=1), {})] * 3, [(0, 0, 0), (1, 50, 50), (2, 150, 50), (3, 250, 50), (4, 350, 50)], gravity=(0, 0), o1=1, o2=2, o3=3, o4=4)
# ---- resting, stacks ----
hit = {HIT(1): NEAR, HIT(2): NEAR}
case('ten boxes stay on each other', 400, {'low': (290, .3), 'high': (110, 1.5), 'side': (200, .5), 'tilt': (0, .5), 'asleep': (1, 0), 'floor': (310, 0)},
    [(0, {STEP: 'if t == 399:\n    low <- (100002).y\n    high <- (100011).y\n    side <- (100011).x\n    tilt <- (100011).image_angle\n    asleep <- (100011).phy_sleeping\n    floor <- (100001).y'}), (box(200, 10), {}), (box(10, 10, density=1, friction=.5), hit)], [(0, 0, 0), (1, 200, 310)] + [(2, 200, 290 - 20 * i) for i in range(10)])
# ---- bounce: a ball that falls h and gets e of its speed back rises e*e*h ----
case('bounce', 260, {'top': (300 - 200 * .64, 6), 'low': (300, 1.5), 'dead': (300, .6)},
    [(0, {CREATE: 'top = 999\nlow = 0\nup = 0', STEP: 'if o.phy_speed_y < -0.1: up = 1\nif up and o.y < top: top = o.y\nif o.y > low: low = o.y\nif t == 259:\n    top <- top\n    low <- low\n    dead <- q.y'}), (box(200, 10), {}), (ball(10, density=1, bounce=.8), hit), (ball(10, density=1), {HIT(1): NEAR})], [(0, 0, 0), (1, 200, 320), (2, 200, 100), (3, 300, 100)], o=2, q=3)
# ---- a slope of 30 degrees: slides with a = g (sin - mu cos), or stays when mu > tan 30 = 0.577 ----
S30, C30 = .5, math.cos(math.radians(30)); G = lambda mu, n: 10 * (S30 - mu * C30) * n * (n + 1) / 7200 * 10
case('friction on a slope', 64, {'slide': (G(.3, 60), 1), 'stay': (0, .5), 'ice': (G(0, 60), 1)},
    [(0, {STEP: '''
    if t == 1:
        with every: phy_rotation = 30
        with some:
            phy_position_x = 300 + (x - 300) * %r + 20 * 0.5
            phy_position_y = 300 + (x - 300 - 20 * 0.5) * 0.5 / %r - 20 * %r
            xstart = x
            ystart = y
    if t == 61:
        slide <- point_distance(a.x, a.y, a.xstart, a.ystart)
        stay <- point_distance(b.x, b.y, b.xstart, b.ystart)
        ice <- point_distance(c.x, c.y, c.xstart, c.ystart)''' % (C30, C30, C30)}), (box(400, 10, friction=1), {})] + [(box(10, 10, density=1, friction=m), {HIT(1): NEAR}) for m in (.09, .9, 0)] + [(0, {})],
    [(0, 0, 0), (1, 300, 300)] + [(2 + i, 300 + d, 200) for i, d in enumerate((-150, 0, 150))], every=-3, some=5, a=2, b=3, c=4, setup=lambda g: [g.objects.__setitem__(i, (*g.objects[i][:2], 5, *g.objects[i][3:])) for i in (2, 3, 4)])
# ---- who meets whom ----
case('collision events, groups and sensors decide', 100, {'event': (290, .5), 'child': (290, .5), 'none': (200 + way(98), .1), 'plus': (290, .5), 'minus': (200 + way(98), .1), 'sensor': (200 + way(98), .1)},
    [(0, {STEP: 'if t == 99:\n    event <- min(999, (1).y)\n    child <- min(999, (2).y)\n    none <- min(999, (3).y)\n    plus <- min(999, (4).y)\n    minus <- min(999, (5).y)\n    sensor <- min(999, (6).y)'.replace('(1)', '(100001)').replace('(2)', '(100002)').replace('(3)', '(100003)').replace('(4)', '(100004)').replace('(5)', '(100005)').replace('(6)', '(100006)')}),
     (box(10, 10, density=1), {HIT(7): NEAR}), (box(10, 10, density=1), {}), (box(10, 10, density=1), {}), (box(10, 10, density=1, group=3), {}), (box(10, 10, density=1, group=-4), {HIT(8): NEAR}), (box(10, 10, density=1, sensor=1), {HIT(7): NEAR}), (box(300, 10, group=3), {}), (box(300, 10, group=-4), {})],
    [(0, 0, 0)] + [(i, 40 * i, 200) for i in range(1, 7)] + [(7, 200, 310), (8, 200, 310)], setup=lambda g: g.objects.__setitem__(2, (*g.objects[2][:2], 1, *g.objects[2][3:])))
case('collision events', 60, {'hits': (1, 0), 'points': (2, 0), 'px': (100, 10.1), 'py': (290, .5), 'py1': (290, .5), 'plain': (290, .5), 'nx': (0, .001), 'ny': (1, .001), 'other': (1, 0), 'back': (1, 0), 'first': (1, 0), 'after': (0, 0), 'more': (1, 0)},
    [(0, {CREATE: 'n = 0\nm = 0', STEP: 'if t == 59:\n    after <- phy_collision_points + (100001).phy_collision_points\n    more <- n > 20 and m == n'}),
     (box(10, 10, density=1), {CREATE: 'n = 0', HIT(2): '''
        w.n = w.n + 1
        n = n + 1
        if n == 5:
            hits <- 1
            points <- phy_collision_points
            px <- (phy_collision_x[0] + phy_collision_x[1]) / 2
            py <- phy_collision_y[0]
            py1 <- phy_collision_y[1]
            plain <- phy_collision_y
            nx <- phy_col_normal_x
            ny <- abs(phy_col_normal_y[0])
            other <- other.object_index == 2'''}), (box(100, 10), {CREATE: 'n = 0', HIT(1): 'n = n + 1\nw.m = w.m + 1\nif n == 1:\n    back <- other.object_index == 1\n    first <- w.n == 1'})], [(0, 0, 0), (1, 100, 270), (2, 100, 300)], w=0)
case('a sensor tells once', 150, {'n': (1, 0), 'gone': (1, 0)}, [(0, {CREATE: 'n = 0', STEP: 'if t == 149:\n    n <- n\n    gone <- instance_number(2) == 0'}), (ball(10, density=1), {HIT(2): 'w.n = w.n + 1\nwith -2: instance_destroy()'}), (box(100, 30, sensor=1), {})], [(0, 0, 0), (1, 100, 100), (2, 100, 300)], w=0)
# ---- fast things do not fall through; edges and chains ----
case('no tunnel, chains and edges', 120, {'fast': (1, 0), 'roll': (289, 3), 'moved': (1, 0), 'edge': (290, 1), 'loop': (1, 0)},
    [(0, {CREATE: '''
        f = physics_fixture_create()
        physics_fixture_set_chain_shape(f, False)
        i = 0
        while i < 21:
            physics_fixture_add_point(f, i * 20, 0)
            i = i + 1
        physics_fixture_set_collision_group(f, 1)
        with instance_create(0, 300, 1): physics_fixture_bind(w.f, id)
        physics_fixture_set_edge_shape(f, 450, 0, 600, 0)
        with instance_create(0, 300, 1): physics_fixture_bind(w.f, id)
        physics_fixture_set_chain_shape(f, True)
        physics_fixture_add_point(f, 0, 0)
        physics_fixture_add_point(f, 100, 0)
        physics_fixture_add_point(f, 100, 100)
        physics_fixture_add_point(f, 0, 100)
        with instance_create(0, 100, 1): physics_fixture_bind(w.f, id)
        g.b = instance_create(50, 150, 3)
        g.b.phy_linear_velocity_x = 3000
        physics_fixture_delete(f)''', STEP: 'if t == 1:\n    with 2: phy_linear_velocity_x = 60\nif t == 119:\n    fast <- (100003).y < 480\n    roll <- (100001).y\n    moved <- (100001).x > 120 and abs((100001).image_angle) < 3\n    edge <- (100002).y\n    loop <- g.b.x > 0 and g.b.x < 100 and g.b.y > 100 and g.b.y < 200'}),
     (0, {}), (box(10, 10, density=1, friction=0, group=1), {}), (ball(10, density=1, group=1), {}), (box(300, 1, group=1), {})], [(0, 0, 0), (2, 40, 280), (3, 500, 200), (3, 300, 480 - 119), (4, 300, 480)], w=0)
case('thin floor', 90, {'y': (469, 1.5)}, [(0, {STEP: 'if t == 1: (100001).phy_linear_velocity_y = 1200\nif t == 89:\n    y <- (100001).y'}), (ball(10, density=1), {HIT(2): NEAR}), (box(300, 1), {})], [(0, 0, 0), (1, 300, 100), (2, 300, 480)])
# ---- moving bodies ----
case('kinematic lift, statics that are moved, active', 130, {'lift': (200 - 60, 1.1), 'rider': (200 - 60 - 20, 1.5), 'on': (160, 1.5), 'off': (100, 0), 'x': (100, .01), 'set': (333, 0)},
    [(0, {STEP: 'if t == 1:\n    (100001).phy_linear_velocity_y = -60\n    (100005).phy_active = False\n    (100003).phy_position_y = 180\nif t == 10: (100003).x = 7\nif t == 61:\n    lift <- (100001).y\n    rider <- (100002).y\nif t == 129:\n    on <- (100004).y\n    off <- (100005).y\n    x <- (100001).x\n    (100005).phy_position_x = 333\n    set <- (100005).x'}), (box(50, 10, kinematic=1), {}), (box(10, 10, density=1), {HIT(1): NEAR, HIT(3): NEAR}), (box(30, 10), {})], [(0, 0, 0), (1, 100, 200), (2, 100, 180), (3, 300, 250), (2, 300, 100), (2, 400, 100)])
case('a path carries a kinematic body', 40, {'x': (100 + 2 * 37, 2.1), 'load': (1, 0)}, [(0, {CREATE: 'p = path_add()\npath_set_closed(p, False)\npath_add_point(p, 100, 200, 100)\npath_add_point(p, 500, 200, 100)\nwith 1: path_start(w.p, 2, 0, True)'.replace('with 1', 'with k'), STEP: 'if t == 38:\n    x <- (100001).x\n    load <- (100001).phy_position_x == (100001).x'}), (box(50, 10, kinematic=1), {})], [(0, 0, 0), (1, 100, 200)], w=0, k=1)
case('no hspeed or gravity for bodies', 20, {'a': (100, 0), 'b': (100 + 5 * 18, .01)}, [(0, {STEP: 'if t == 19:\n    a <- (100001).x\n    b <- (100002).x'}), (box(10, 10, density=1), {CREATE: 'hspeed = 5\ngravity = 1'}), (0, {CREATE: 'hspeed = 5'})], [(0, 0, 0), (1, 100, 100), (2, 100, 100)], gravity=(0, 0))
# ---- joints ----
def joints(name, make, frames, wants, step, insts, gravity=(0, 10), extra=(), **k): case(name, frames, wants, [(0, {CREATE: make, STEP: step}), (box(10, 10), {}), (box(10, 10, density=1), {}), *extra], [(0, 0, 0), *insts], gravity=gravity, **k)
A, D, E_ = '100001', '100002', '100003'
# a pendulum of a 2 x 2 m box 9.95 m below its pin, let go at a small angle: T = 2 pi sqrt((L*L + 8/12) / (g L))
T_ = 2 * math.pi * math.sqrt((99.01 + 8 / 12) / (10 * math.sqrt(99.01)))
joints('revolute: a pendulum', 'g.j = physics_joint_revolute_create(%s, %s, 300, 100, 0, 0, False, 0, 0, False, False)\nc = 0\nl = 0' % (A, D), 800, {'half': (T_ / 2 * 60, 6), 'far': (math.sqrt(9901), .3), 'swing': (1, .05), 'angle': (0, .15)},
    'v = (%s).x - 300\nif t > 1 and v * l < 0:\n    c = c + 1\n    if c == 1: g.a = t\n    if c == 2:\n        half <- t - g.a\n        angle <- (%s).phy_rotation * 3.14159265 / 180 - physics_joint_get_value(g.j, 8)\nl = v\nif t == 799:\n    far <- point_distance(300, 100, (%s).x, (%s).y)\n    swing <- c > 3' % (D, D, D, D), [(1, 300, 100), (2, 310, 199)])
joints('revolute: motor and limits', 'g.j = physics_joint_revolute_create(%s, %s, 300, 100, -30, 45, True, 1000, 3, True, False)' % (A, D), 200, {'speed': (3, .02), 'end': (45, .5), 'torque': (1000, 5), 'back': (-30, .5), 'free': (0, 0)},
    'if t == 10:\n    speed <- physics_joint_get_value(g.j, 12)\nif t == 90:\n    end <- (%s).phy_rotation\n    torque <- physics_joint_get_value(g.j, 9)\n    physics_joint_set_value(g.j, 7, -3)\nif t == 180:\n    back <- (%s).phy_rotation\n    physics_joint_delete(g.j)\nif t == 199:\n    free <- physics_joint_get_value(g.j, 20)' % (D, D), [(1, 300, 100), (2, 300, 100)], gravity=(0, 0))
# bodies with joints move in four small steps a frame, which shortens the first way a little
joints('distance and rope', 'g.j = physics_joint_distance_create(%s, %s, 300, 100, 300, 150, False)\ng.k = physics_joint_rope_create(%s, %s, 500, 100, 500, 130, 80, False)' % (A, D, E_, '100004'), 300, {'d': (50, .1), 'pull': (40, .5), 'slack': (130 + 80 * 81 / 2 / 240 ** 2 * 100, .02), 'r': (180, .3), 'len': (50, .001), 'max': (80, .001)},
    'if t == 21:\n    slack <- (100004).y\nif t == 299:\n    d <- point_distance(300, 100, (%s).x, (%s).y)\n    r <- (100004).y\n    pull <- abs(physics_joint_get_value(g.j, 5))\n    len <- physics_joint_get_value(g.j, 15)\n    max <- physics_joint_get_value(g.k, 22)' % (D, D), [(1, 300, 100), (2, 300, 150), (1, 500, 100), (2, 500, 130)])
joints('distance as a spring', 'g.j = physics_joint_distance_create(%s, %s, 300, 100, 300, 150, False)\nphysics_joint_set_value(g.j, 18, 1)\nphysics_joint_set_value(g.j, 17, 0.5)' % (A, D), 900, {'sag': (150 + 10 / (2 * math.pi) ** 2 * 10, .1)}, 'if t == 899:\n    sag <- (%s).y' % D, [(1, 300, 100), (2, 300, 150)])
joints('prismatic', 'g.j = physics_joint_prismatic_create(%s, %s, 300, 100, 1, 0, -20, 60, True, 500, 2, True, False)' % (A, D), 300, {'speed': (20, .1), 'level': (100, .1), 'turn': (0, .05), 'end': (360, .4), 'slide': (60, .4), 'force': (500, 2), 'back': (280, .4)},
    'if t == 30:\n    speed <- (%s).phy_linear_velocity_x\nif t == 220:\n    level <- (%s).y\n    turn <- (%s).phy_rotation\n    end <- (%s).x\n    slide <- physics_joint_get_value(g.j, 11)\n    force <- physics_joint_get_value(g.j, 13)\n    physics_joint_set_value(g.j, 7, -20)\nif t == 299:\n    back <- (%s).x' % (D, D, D, D, D), [(1, 300, 100), (2, 300, 100)])
# equal masses, ratio 2: pull T on the first, 2 T on the second, which goes up half as fast: the first falls at 0.4 g
joints('pulley', 'g.j = physics_joint_pulley_create(%s, %s, 200, 100, 400, 100, 0, 0, 0, 0, 2, False)' % ('100001', D), 62, {'a': (300 + 4 * 1830 / 360, .3), 'b': (300 - 2 * 1830 / 360, .3), 'sum': (600, .3)}, 'if t == 61:\n    a <- (100001).y\n    b <- (%s).y\n    sum <- physics_joint_get_value(g.j, 15) + 2 * physics_joint_get_value(g.j, 16)' % D, [(2, 200, 300), (2, 400, 300)])
joints('wheel', 'g.j = physics_joint_wheel_create(%s, %s, 300, 200, 0, 1, True, 1000, 5, 2, 0.7, False)' % (A, D), 600, {'x': (300, .1), 'sag': (200 + 10 / (4 * math.pi) ** 2 * 10, .1), 'spin': (5, .02)}, 'if t == 599:\n    x <- (%s).x\n    sag <- (%s).y\n    spin <- (%s).phy_angular_velocity * 3.14159265 / 180' % (D, D, D), [(1, 300, 200), (2, 300, 200)])
joints('weld', 'g.j = physics_joint_weld_create(%s, %s, 310, 100, 0, 0, 0, False)' % (A, D), 300, {'x': (320, .2), 'y': (100, .3), 'turn': (0, .3), 'force': (40, .5), 'torque': (40, 1)}, 'if t == 299:\n    x <- (%s).x\n    y <- (%s).y\n    turn <- (%s).phy_rotation\n    force <- abs(physics_joint_get_value(g.j, 5))\n    torque <- abs(physics_joint_get_value(g.j, 6))' % (D, D, D), [(1, 300, 100), (2, 320, 100)])
# 4 kg with friction force 8 N slows by 2 m/s each second
joints('friction', 'g.j = physics_joint_friction_create(%s, %s, 300, 100, 8, 0, False)\n(%s).phy_linear_velocity_x = 50' % (A, D, D), 240, {'v': (30, .1), 'stop': (0, .001), 'way': (300 + 62.5, .6)}, 'if t == 61:\n    v <- (%s).phy_linear_velocity_x\nif t == 239:\n    stop <- (%s).phy_linear_velocity_x\n    way <- (%s).x' % (D, D, D), [(1, 300, 100), (2, 300, 100)], gravity=(0, 0))
joints('gear', 'g.a = physics_joint_revolute_create(100001, 100002, 200, 100, 0, 0, False, 1000, 2, True, False)\ng.b = physics_joint_revolute_create(100001, 100003, 400, 100, 0, 0, False, 0, 0, False, False)\ng.j = physics_joint_gear_create(100002, 100003, g.a, g.b, 2)\nbad <- physics_joint_gear_create(100002, 100003, g.a, 77, 2)', 100, {'bad': (-1, 0), 'one': (2, .02), 'two': (-1, .02), 'gone': (1, 0)},
    'if t == 60:\n    one <- (100002).phy_angular_velocity * 3.14159265 / 180\n    two <- (100003).phy_angular_velocity * 3.14159265 / 180\n    physics_joint_delete(g.a)\n    gone <- physics_joint_get_value(g.a, 7) == 0', [(1, 300, 100), (2, 200, 100), (2, 400, 100)], gravity=(0, 0))
joints('a chain of ten', 'i = 0\nwhile i < 10:\n    physics_joint_revolute_create(100001 + i, 100002 + i, 300 + i * 20 + 10, 100, 0, 0, False, 0, 0, False, False)\n    i = i + 1', 1500, {'end': (1, 0)}, 'if t == 1499:\n    end <- point_distance(300, 100, (100011).x, (100011).y) < 205 and (100011).y > 200', [(1, 300, 100)] + [(2, 320 + 20 * i, 100) for i in range(10)], extra=[(0, {})])
# ---- fixtures, tests, rays ----
case('fixtures', 6, {'bad': (1, 0), 'none': (-1, 0), 'slot': (0, 0), 'slot2': (1, 0), 'mass': (math.pi + 1, .01), 'com': (100 + 10 * 1 / (math.pi + 1) * 3, .02), 'again': (0, 0), 'less': (1, .01), 'dens': (1, 0), 'fric': (.2, .0001), 'rest': (.5, 0), 'heavy': (2, .01), 'own': (9, .001), 'fixed': (0, 0), 'turnmass': (9 * 4 + 3, .001)},
    [(0, {CREATE: '''
        f = physics_fixture_create()
        physics_fixture_set_circle_shape(f, 10)
        physics_fixture_set_density(f, 1)
        physics_fixture_set_restitution(f, 0.5)
        q = physics_fixture_create()
        physics_fixture_set_polygon_shape(q)
        physics_fixture_set_density(q, 1)
        physics_fixture_add_point(q, -5, -5)
        physics_fixture_add_point(q, 5, 5)
        bad <- is_undefined(physics_fixture_bind(q, 1))
        physics_fixture_add_point(q, 5, -5)
        physics_fixture_add_point(q, -5, 5)
        physics_fixture_add_point(q, 0, 0)
        none <- physics_fixture_bind(f, 100077)
        slot <- physics_fixture_bind(f, 1)
        slot2 <- physics_fixture_bind_ext(q, 1, 30, 0)
        with 1:
            mass <- phy_mass
            com <- phy_com_x
            physics_remove_fixture(id, 0)
            less <- phy_mass
            again <- physics_fixture_bind(w.f, id)
            dens <- physics_get_density(1)
            fric <- physics_get_friction(1)
            rest <- physics_get_restitution(0)
            physics_remove_fixture(id, 0)
            physics_set_density(1, 2)
            heavy <- phy_mass
            physics_mass_properties(9, 20, 0, 3)
            own <- phy_mass
            turnmass <- phy_inertia
            phy_fixed_rotation = True
            physics_apply_angular_impulse(50)
            fixed <- phy_angular_velocity'''.replace('with 1:', 'with k:').replace(', 1)\n', ', k)\n').replace('(q, 1))', '(q, k))').replace('ext(q, 1,', 'ext(q, k,').replace('_density(f, k)', '_density(f, 1)').replace('_density(q, k)', '_density(q, 1)')}), (0, {})], [(0, 0, 0), (1, 100, 100)], w=0, k=1)
case('overlap and rays', 6, {'yes': (1, 0), 'no': (0, 0), 'turned': (1, 0), 'straight': (0, 0), 'who': (100002, 0), 'hx': (190, .01), 'hy': (100, .01), 'nx': (-1, .001), 'f': (.45, .001), 'n': (2, 0), 'second': (100003, 0), 'circle': (286, .01), 'miss': (1, 0), 'short': (1, 0)},
    [(0, {STEP: '''
    if t == 3:
        with 1:
            yes <- physics_test_overlap(185, 100, 0, 2)
            no <- physics_test_overlap(175, 100, 0, 2)
            straight <- physics_test_overlap(179, 79, 0, 2)
            turned <- physics_test_overlap(177, 100, 45, 2)
        r = physics_raycast(100, 100, 300, 100, -3, True)
        n <- array_length(r)
        who <- variable_struct_get(r[0], "instance")
        hx <- variable_struct_get(r[0], "hitpointX")
        hy <- variable_struct_get(r[0], "hitpointY")
        nx <- variable_struct_get(r[0], "normalX")
        f <- variable_struct_get(r[0], "fraction")
        second <- variable_struct_get(r[1], "instance")
        circle <- variable_struct_get(r[1], "hitpointX")
        miss <- is_undefined(physics_raycast(100, 50, 300, 50, -3))
        short <- is_undefined(physics_raycast(100, 100, 300, 100, -3, False, 0.4))'''.replace('with 1:', 'with k:')}), (box(10, 10, density=1), {}), (box(10, 10), {}), (ball(10), {})], [(0, 0, 0), (1, 50, 300), (2, 200, 100), (3, 294, 106)], k=1, gravity=(0, 0))
# ---- life of an instance ----
case('destroy, change, copy, deactivate', 60, {'left': (1, 0), 'wall': (1, 0), 'speed': (30, .01), 'round': (math.pi, .001), 'copy': (1, 0), 'two': (30, .01), 'frozen': (100 + way(9), .3), 'thaw': (1, 0), 'off': (0, 0)},
    [(0, {STEP: '''
    if t == 1:
        with 100001: phy_linear_velocity_x = 30
        with 100001: instance_change(3, True)
        speed <- (100001).phy_linear_velocity_x
        round <- (100001).phy_mass
        with 100001: g.c = instance_copy(False)
        two <- g.c.phy_linear_velocity_x
        with 100001: instance_change(4, True)
        off <- (100001).phy_mass
    if t == 10: instance_deactivate_object(100002)
    if t == 30: instance_activate_object(100002)
    if t == 31:
        frozen <- (100002).y - (100002).phy_speed_y
    if t == 32: (100003).k = 1
    if t == 59:
        thaw <- (100002).y > 105
        left <- instance_exists(100004) and not instance_exists(100003)
        wall <- (100005).y > 238
        copy <- g.c.x > 115 and g.c != 100001'''}), (box(10, 10, density=1), {}), (box(10, 10, density=1), {(7, 5): NEAR}), (ball(10, density=1), {}), (0, {}), (box(20, 10), {CREATE: 'k = 0', STEP: 'if k: instance_destroy()'}), (box(10, 10, density=1), {HIT(5): NEAR})], [(0, 0, 0), (1, 100, 100), (2, 300, 100), (5, 400, 250), (6, 500, 100), (6, 400, 230)])
# ---- rooms: a body that comes along keeps its speed and its fixtures; a persistent room waits with its world; restart begins again ----
def three(g):
    g.objects[1] = (*g.objects[1],); g.roomx['r1'] = {'phys': (0, 0, .2)}
case('rooms', 60, {'room': (1, 0), 'speed': (30, .01), 'mass': (4 * 4, .01), 'went': (1, 0), 'y': (100 + way(9), .05), 'joint': (1, 0), 'wait': (1, 0), 'fresh': (1, 0), 'plain': (1, 0)},
    [(0, {CREATE: 'persistent = True', STEP: '''
    if t == 1:
        g.p = instance_create(50, 50, 2)
        g.p.phy_linear_velocity_x = 30
        g.p.persistent = True
        room_persistent = True
        g.j = physics_joint_revolute_create(100001, 100002, 300, 100, 0, 0, False, 0, 0, False, False)
    if t == 10:
        g.x = (100003).y
        g.v = (100003).phy_speed_y
        room_goto(1)
    if t == 11:
        room <- room
        speed <- g.p.phy_linear_velocity_x
        mass <- g.p.phy_mass
        g.q = instance_create(300, 300, 2)
    if t == 20:
        went <- g.p.x > 50 and g.q.y == 300
        room_goto(0)
    if t == 21:
        y <- g.x
        wait <- abs((100003).phy_speed_y - g.v) < 0.03
        joint <- physics_joint_get_value(g.j, 0) > 0
        room_persistent = False
        room_goto(2)
    if t == 23:
        plain <- g.p.phy_mass == 0
        room_goto(0)
    if t == 25:
        fresh <- (100003).y < 101 and physics_joint_get_value(g.j, 0) == 0'''}), (box(10, 10), {}), (box(10, 10, density=1), {})], [(0, 0, 0), (1, 300, 100), (2, 300, 150), (2, 400, 100)], rooms=3, setup=lambda g: (three(g), g.roomx.pop('r2')))
case('restart and pause', 60, {'stop': (1, 0), 'go': (1, 0), 'new': (1, 0)}, [(0, {CREATE: 'if variable_global_exists("runs"): g.runs = g.runs + 1\nelse: g.runs = 0', STEP: 'if t == 5:\n    physics_pause_enable(True)\n    g.y = (100001).y\nif t == 10:\n    if g.runs == 0:\n        stop <- (100001).y == g.y\n    physics_pause_enable(False)\nif t == 20 and g.runs == 0:\n    go <- (100001).y > g.y\n    game_restart()\nif t == 2 and g.runs == 1:\n    new <- (100001).y < 101'}), (box(10, 10, density=1), {})], [(0, 0, 0), (1, 100, 100)])
case('a world made by a script', 40, {'none': (0, 0), 'y': (100 + 3.2 * way(30), .1), 'up': (1, 0)}, [(0, {CREATE: 'none <- (100001).phy_mass\nphysics_world_create(0.03125)\nphysics_world_gravity(0, 10)\nf = physics_fixture_create()\nphysics_fixture_set_box_shape(f, 16, 16)\nphysics_fixture_set_density(f, 1)\nphysics_fixture_bind(f, 100001)', STEP: 'if t == 31:\n    y <- (100001).y\n    physics_world_gravity(0, -20)\nif t == 39:\n    up <- (100001).phy_speed_y < 0.0 + 8'}), (0, {})], [(0, 0, 0), (1, 100, 100)], gravity=0)

def message(name, src, want, **k): case(name, 3, want, [(0, {CREATE: src}), (box(10, 10, density=1), {})], [(0, 0, 0), (1, 9, 9)], **k)
message('liquids are refused', 'physics_particle_create(0, 1, 1, 0, 0, 0, 1, 1)', 'physics particles (liquids and soft bodies) are not supported')
message('no world', 'physics_world_gravity(0, 1)\nphysics_world_create(1)', 'this room has no physics world', gravity=0)

# ---- damaged settings, strange arguments: a clean error or none. No new fixtures and joints in events that run again and again: those pile up until a frame takes minutes ----
FN = sorted(re.findall(r'\{"(physics_[a-z_]+)",', open(os.path.join(HERE, '..', 'src', 'physgml.c'), encoding='utf8').read())); VARS = sorted(set(re.findall(r'case I_(phy_[a-z_]+)', open(os.path.join(HERE, '..', 'src', 'physgml.c'), encoding='utf8').read())))
def odd(seed):
    r = random.Random(seed); n = lambda: r.choice(('0', '1', '1', '2', '3', '5', '-1', '-3', '-4', '0.001', '30', '100', '-50', '100000', '100001', '100002', '3e9', '-1e30', 'inf_', 'nan_', 'id', '45')); fl = lambda: r.choice((0, 1, -1, .5, 1e-20, 1e30, -1e30, float('inf'), float('nan'), 10, 20, 300, r.uniform(-30, 30)))
    call = lambda f: '%s(%s)' % (f, ', '.join('0' if not i and 'fixture_' in f and r.random() < .98 else n() if r.random() < .999 else '"a"' for i in range(13 if r.random() < .98 else 3)))
    calls = lambda k, more=0: '\n'.join('phy = %s\n%s' % (n(), '%s = %s' % (r.choice(VARS), n()) if r.random() < .3 else 'zz = %s' % r.choice(VARS) if r.random() < .2 else call(r.choice([f for f in FN if 'pause' not in f and (more or not re.search('bind|joint.*create', f)) and (r.random() < .02 or 'particle' not in f)]))) for _ in range(k))
    g = Game(True); g.sprite('s', 20, 20, [], 10, 10); start = 'inf_ = 1e300 * 1e300\nnan_ = inf_ - inf_\nphysics_fixture_create()\nphysics_fixture_set_box_shape(0, 9, 9)\nphysics_fixture_set_density(0, 1)\nphysics_fixture_bind(0, id)\n'
    for i in range(4): d = r.random() < .5; g.phys['o%d' % i] = dict(shape=r.choice((0, 1, 2, 9)), sensor=r.random() < .1, group=r.choice((0, 0, 1, -1)), density=fl() if d else r.choice((0, 1)), bounce=fl() if d else .5, friction=fl() if d else .3, ld=fl() if d else 0, ad=fl() if d else 0, points=[(fl(), fl()) for _ in range(r.randrange(12))] if d else box(20, 10)['points']); g.obj('o%d' % i, [(t, k, g.code('c%d_%d_%d' % (i, t, k), gml(s))) for t, k, s in ((0, 0, start + calls(2, 1)), (3, 0, calls(1)), (4, r.randrange(4), calls(1)), (8, 0, 'physics_world_draw_debug(127)'))], sprite=0)
    for k in range(2): g.roomx['r%d' % k] = {'phys': (fl(), fl(), r.choice((.1, .1, .03, 1, 0, -1, 1e-30, float('nan'), 1e30)))}; g.room('r%d' % k, [(r.randrange(4), r.randrange(100), r.randrange(100), 100000 + 50 * k + i) for i in range(12)])
    b = bytearray(g.build()); 
    if seed % 3 == 0:                           # damage inside the settings themselves
        at = b.find(b'OBJT'); end = at + 8 + struct.unpack('<I', b[at+4:at+8])[0]
        for _ in range(3): p = r.randrange(at + 28, end) & ~3; b[p:p+4] = struct.pack('<I', r.choice((0, 1, 2, 64, 65, 0x7FFFFFFF, 0xFFFFFFFF, r.randrange(1 << 32), len(b))))
    p = os.path.join(TMP, 'x%d.win' % seed); open(p, 'wb').write(b)
    try: q = subprocess.run([os.path.join(B, 'gmrun-check'), 'run', p, '8', '100000'], capture_output=True, encoding='utf8', errors='replace', timeout=60)
    except subprocess.TimeoutExpired: return 'strange game %d: no end' % seed
    odd.errors += q.returncode == 1; odd.what.append((re.findall(r'(?:script )?error in.*', q.stderr + q.stdout) or [(q.stderr or 'fine') if q.returncode else 'fine'])[0][:150]); m = re.search(r'runtime error.*|ERROR: .*(\n.*)*? in [a-z_0-9]+ [^ ]*src.*', q.stderr); os.remove(p) if q.returncode in (0, 1) and not m else 0
    return 'strange game %d (%s): %s' % (seed, p, m[0][-300:] if m else q.returncode) if m or q.returncode not in (0, 1) else None
odd.errors = 0; odd.what = []
def run(a):
    k, (name, data, want, frames, _), exe = a; d = os.path.join(TMP, '%d-%s' % (k, exe)); os.mkdir(d); p = os.path.join(d, 'g.win'); open(p, 'wb').write(data)
    q = subprocess.run([os.path.join(B, exe), 'run', p, str(frames), '60000000'], capture_output=True, encoding='utf8', errors='replace', timeout=120); out = q.stdout.replace('\r', ''); tag = '%s [%s]' % (name, exe)
    if isinstance(want, str): return None if want in out + q.stderr and q.returncode == 1 else '%s: %s %s' % (tag, out[-200:], q.stderr[-300:])
    if q.returncode: return '%s: %s %s' % (tag, out[-300:], q.stderr[-1500:])
    got = {}
    for l in out.split('\n')[:-1]:
        f = l.rsplit(' ', 1); got.setdefault(f[0], float(f[1]) / 1000)
    bad = ['%s wanted %.4g +- %g, got %s' % (n, v, t, got.get(n)) for n, (v, t) in want.items() if n not in got or not abs(got[n] - v) <= t + 1e-3]
    return '%s: %s' % (tag, '; '.join(bad)) if bad else None
if __name__ == '__main__':
    only = sys.argv[1:]
    with ThreadPoolExecutor(3) as ex:
        res = list(ex.map(run, [(k, c, e) for k, c in enumerate(cases) if not only or any(o in c[0] for o in only) for e in c[4]])); n = int(os.environ.get('STRANGE', 300)); res += list(ex.map(odd, range(n))) if not only else []
    if os.environ.get('WHY'): print('\n'.join(sorted(odd.what)))
    bad = [r for r in res if r]; print('\n'.join(bad)); print('%d of %d physics checks passed (%d strange games, %d of them stopped with a clean error)' % (len(res) - len(bad), len(res), 0 if only else n, odd.errors)); sys.exit(bool(bad))
