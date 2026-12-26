"""Tests for src/grid.c, src/misc.c and the smaller built-in functions beside them. Wanted values come from Python (hashlib, zlib, datetime,
a plain Dijkstra search) or are worked out by hand. A line "code => text" in a script prints the value and says what it must be.
Runs in build/gmrun, gmrun32 and gmrun-check, and then calls every new function with strange arguments in gmrun-check."""
import ast, base64, datetime, hashlib, heapq, math, os, random, re, struct, subprocess, sys, tempfile, textwrap, zlib
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE); from gmfile import Game; import minigml
B = os.path.join(HERE, '..', 'build'); SRC = os.path.join(HERE, '..', 'src'); TMP = tempfile.mkdtemp(); ALL = ('gmrun', 'gmrun32', 'gmrun-check'); F64 = ('gmrun', 'gmrun-check')
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1')

class C(minigml.C):                             # also arrays, undefined, functions (F_name) and arguments
    def num(s, v): (s.e('push.d', float(v)), s.e('conv', 'd', 'v')) if abs(v) >= 2**31 else super().num(v)
    def x(s, t):
        if isinstance(t, ast.List):
            for a in reversed(t.elts): s.x(a)
            s.e('call', '@@NewGMLArray@@', len(t.elts))
        elif isinstance(t, ast.Name) and t.id == 'undefined': s.e('call', '@@NullObject@@', 0)
        elif isinstance(t, ast.Name) and t.id[:2] == 'F_': s.e('push.fn', t.id); s.e('conv', 'i', 'v')
        elif isinstance(t, ast.Name) and t.id[:8] == 'argument': s.e('push.v', 'arg', t.id)
        else: super().x(t)
def gml(src, want=None, **const):
    out = []
    for l in textwrap.dedent(src).split('\n'):
        m = re.match(r'(\s*)(.*?) => (.*)$', l)
        if m: out.append('%sshow_debug_message(string(%s))' % (m[1], m[2])); want is not None and want.append(m[3])
        else: out.append(l)
    c = C(const); c.body(ast.parse('\n'.join(out)).body); return c.o
WHITE = (16, 16, b'\xff' * 1024)
def base(funcs='', v23=True):                   # funcs: "def F_x(): ..." blocks
    g = Game(v23); g.pages.append(WHITE); g.tpags.append((0, 0, 8, 8, 0, 0, 8, 8, 8, 8, 0)); g.sprite('s8', 8, 8, [0]); body = []; names = []
    for d in ast.parse(textwrap.dedent(funcs)).body: k = d.name; names.append(k); c = C({}); c.body(d.body); body += [('b', 'after' + k), ('label', k), *c.o, ('exit', 'i'), ('label', 'after' + k)]
    if names:
        p = g.code('gml_GlobalScript_lib', body); g.globs.append(p); g.scripts += [(k, len(g.codes) + i) for i, k in enumerate(names)]
        for k in names: g.code(k, None, p, k)
    return g
cases = []
def case(name, src, funcs='', exe=ALL, v23=True, **const): w = []; g = base(funcs, v23); g.room('r', ccode=g.code('main', gml(src, w, **const))); cases.append((name, g.build(), w, 1, exe))
def events(name, evs, want, frames, funcs='', objs=(), insts=((0, 0, 0, 100000),), setup=None, exe=ALL, room='', **const):  # evs: (type, number): source, of object 0; objs: sources of further objects
    g = base(funcs); own = []; g.obj('o', [(t, n, g.code('e%d_%d' % (t, n), gml(s, own if (t, n) == (0, 0) else None, **const))) for (t, n), s in evs.items()], sprite=0)
    for i, e in enumerate(objs): g.obj('o%d' % (i + 1), [(t, n, g.code('q%d_%d_%d' % (i, t, n), gml(s, **const))) for (t, n), s in e.items()], sprite=0)
    if setup: setup(g)
    g.room('r', list(insts), g.code('room', gml(room, **const)) if room else -1); cases.append((name, g.build(), own if want is None else want, frames, exe))

# ---- hashes, compression, text ----
def hashes():
    t = []
    for s in ['', 'abc', 'é€𝄞', 'a' * 55, 'a' * 56, 'a' * 64, 'The quick brown fox', 'x' * 1000]:
        for f, h, e in (('md5_string_utf8', 'md5', 'utf8'), ('sha1_string_utf8', 'sha1', 'utf8'), ('md5_string_unicode', 'md5', 'utf-16-le'), ('sha1_string_unicode', 'sha1', 'utf-16-le')): t.append('%s(%r) => %s' % (f, s, hashlib.new(h, s.encode(e)).hexdigest()))
    rnd = random.Random(4); text = ' '.join(rnd.choice(('door', 'key', 'enemy', 'coin', '%d' % rnd.randrange(99))) for _ in range(3000)).encode()
    for d in (text, bytes(rnd.randrange(256) for _ in range(700)), b'', b'a' * 5000):
        for l in (0, 1, 9): t += ['b = buffer_base64_decode("%s")' % base64.b64encode(zlib.compress(d, l)).decode(), 'q = buffer_decompress(b)', 'buffer_get_size(q) => %d' % max(len(d), 0), 'buffer_md5(q, 0, %d) => %s' % (len(d), hashlib.md5(d).hexdigest()), 'buffer_sha1(q, 0, %d) => %s' % (len(d), hashlib.sha1(d).hexdigest())]
        t += ['z = buffer_compress(q, 0, %d)' % len(d), 'buffer_md5(buffer_decompress(z), 0, %d) => %s' % (len(d), hashlib.md5(d).hexdigest())]
    return '\n'.join(t) + '\nbuffer_decompress(buffer_base64_decode("QUJDREVGR0g=")) => -1\nb = buffer_create(4, 0, 1)\nbuffer_write(b, 11, "xyz")\nbuffer_save(b, "f.bin")\nmd5_file("f.bin") => %s\nsha1_file("f.bin") => %s\nmd5_file("none") => \n' % (hashlib.md5(b'xyz\0').hexdigest(), hashlib.sha1(b'xyz\0').hexdigest())
case('hashes and compression', hashes())
def packed(out):                                # the compressed form must be readable by a real zlib
    a, b = out.split(); return None if zlib.decompress(base64.b64decode(a)) == b'banana' * 400 and len(base64.b64decode(a)) < 100 and zlib.decompress(base64.b64decode(b)) == bytes(range(256)) else 'zlib reads something else'
cases.append(('compressed form', (lambda g: (g.room('r', ccode=g.code('m', gml('b = buffer_base64_decode("%s")\nz = buffer_compress(b, 0, 2400)\nshow_debug_message(buffer_base64_encode(z, 0, buffer_get_size(z)))\nb = buffer_base64_decode("%s")\nz = buffer_compress(b, 0, 256)\nshow_debug_message(buffer_base64_encode(z, 0, buffer_get_size(z)))' % (base64.b64encode(b'banana' * 400).decode(), base64.b64encode(bytes(range(256))).decode())))), g.build())[1])(base()), packed, 1, ALL))

# ---- dates ----
def dates():
    E = datetime.datetime(1899, 12, 30); r = random.Random(8); t = []; D = lambda d: 'date_create_datetime(%d, %d, %d, %d, %d, %d)' % (d.year, d.month, d.day, d.hour, d.minute, d.second)
    show = lambda d: '%d/%d/%d %d:%02d:%02d %s' % (d.month, d.day, d.year, d.hour % 12 or 12, d.minute, d.second, 'AM' if d.hour < 12 else 'PM')
    for _ in range(25):
        d = datetime.datetime(1980, 1, 1) + datetime.timedelta(seconds=r.randrange(3 * 10**9)); n = r.randrange(-500, 500); y = d.timetuple().tm_yday; f = datetime.datetime(d.year, 1, 1)
        t += ['d = ' + D(d), 'date_datetime_string(d) => ' + show(d), 'date_date_string(d) => ' + show(d).split(' ')[0], 'date_time_string(d) => ' + show(d).split(' ', 1)[1], 'date_get_day_of_year(d) => %d' % y, 'date_get_hour_of_year(d) => %d' % ((d - f).total_seconds() // 3600), 'date_get_second_of_year(d) => %d' % (d - f).total_seconds(), 'date_date_of(d) => %d' % (d - E).days]
        for u, k in (('second', 1), ('minute', 60), ('hour', 3600), ('day', 86400), ('week', 604800)): t.append('date_datetime_string(date_inc_%s(d, %d)) => %s' % (u, n, show(d + datetime.timedelta(seconds=n * k))))
        m = d.year * 12 + d.month - 1 + n; last = [31, 29 if (m // 12) % 4 == 0 and ((m // 12) % 100 or (m // 12) % 400 == 0) else 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31][m % 12]
        t += ['date_datetime_string(date_inc_month(d, %d)) => %s' % (n, show(d.replace(year=m // 12, month=m % 12 + 1, day=min(d.day, last)))), 'date_days_in_month(date_inc_month(d, %d)) => %d' % (n, last), 'date_compare_datetime(d, date_inc_second(d, 1)) => -1', 'date_compare_date(d, date_inc_day(d, -1)) => 1', 'date_compare_time(d, date_inc_day(d, 5)) => 0', 'round(date_hour_span(d, date_inc_hour(d, %d))) => %d' % (n, abs(n))]
    return '\n'.join(t) + '''
date_leap_year(date_create_datetime(2000, 5, 5, 0, 0, 0)) => 1
date_days_in_year(date_create_datetime(1900, 5, 5, 0, 0, 0)) => 365
date_valid_datetime(2023, 2, 29, 0, 0, 0) => 0
date_valid_datetime(2024, 2, 29, 23, 59, 59) => 1
date_is_today(date_current_datetime()) => 1
date_is_today(5) => 0'''
case('dates', dates(), exe=F64)

# ---- arrays, structs, maths ----
case('arrays and small functions', '''
a = [1, 2, 3, 4, 5, 6]
array_map_ext(a, F_twice, 1, 2) => 2
a => [ 1,4,6,4,5,6 ]
array_filter_ext(a, F_even, 1, 4) => 3
a => [ 1,4,6,4,6 ]
array_unique_ext(a) => 3
a => [ 1,4,6 ]
array_contains_ext(a, [9, 4]) => 1
array_contains_ext(a, [9, 4], True) => 0
array_contains_ext(a, [6, 1], True) => 1
array_contains_ext(a, [1], False, 1, 2) => 0
array_union([1, 2], [2, 3], [3, "x"]) => [ 1,2,3,x ]
array_intersection([1, 2, 2, 3], [2, 3, 4], [3, 2]) => [ 2,3 ]
script_exists(F_even) => 1
script_exists(1) => 1
script_exists(500) => 0
script_exists(-1) => 0
script_exists(undefined) => 0
script_execute_ext(F_sub, [9, 4]) => 5
script_execute_ext(F_sub, [9, 4, 1], 1) => 3
script_execute_ext(F_sub, [9, 4, 1], 1, -2) => -5
db_to_lin(0) => 1
round(lin_to_db(10)) => 20
rectangle_in_triangle(1, 1, 2, 2, 0, 0, 10, 0, 0, 10) => 1
rectangle_in_triangle(1, 1, 20, 2, 0, 0, 10, 0, 0, 10) => 2
rectangle_in_triangle(8, 8, 9, 9, 0, 0, 10, 0, 0, 10) => 0
room_next(0) => -1
room_set_width(0, 77)
highscore_add("ann", 5)
highscore_add("bob", 9)
highscore_add("cy", 5)
highscore_name(1) => bob
highscore_name(2) => ann
highscore_value(3) => 5
highscore_name(4) => <nobody>
highscore_add("zero", 0)
highscore_name(4) => <nobody>
is_vec3([1, 2, 3]) => 1
is_vec3([1, 2, "3"]) => 0
filename_drive("C:\\\\a") => C:
clipboard_set_text("cut")
clipboard_get_text() => cut
clipboard_has_text() => 1
w = weak_ref_create(a)
asset_get_type("s8") => 1
asset_get_type("r") => 3
asset_get_type("F_sub") => 6
asset_get_type("no such thing") => -1
''', funcs='''
def F_twice(): return argument0 * 2
def F_even(): return argument0 % 2 == 0
def F_sub(): return argument0 - argument1
''')
case('files of bytes and tables', '''
f = file_bin_open("b", 1)
file_bin_write_byte(f, 65)
file_bin_write_byte(f, 300)
file_bin_write_byte(f, 67)
file_bin_seek(f, 0)
file_bin_write_byte(f, 90)
file_bin_size(f) => 3
file_bin_position(f) => 1
file_bin_close(f)
f = file_bin_open("b", 0)
file_bin_read_byte(f) => 90
file_bin_read_byte(f) => 44
file_bin_read_byte(f) => 67
file_bin_read_byte(f) => 0
file_bin_close(f)
file_bin_open("none", 0) => -1
t = file_text_open_write("t.csv")
file_text_write_string(t, 'a,"b,""q""",c')
file_text_writeln(t)
file_text_write_string(t, ',2')
file_text_close(t)
q = load_csv("t.csv")
ds_grid_width(q) => 3
ds_grid_height(q) => 2
ds_grid_get(q, 1, 0) => b,"q"
ds_grid_get(q, 0, 1) => 
ds_grid_get(q, 1, 1) => 2
load_csv("none") => -1
m = ds_map_create()
ds_map_set(m, "k", "vé")
ds_map_secure_save(m, "sec")
ds_map_find_value(ds_map_secure_load("sec"), "k") => vé
ds_map_secure_load("none") => -1
''')

# ---- paths ----
case('paths', '''
p = path_add()
path_set_closed(p, False)
path_add_point(p, 0, 0, 100)
path_add_point(p, 30, 0, 100)
path_add_point(p, 30, 40, 50)
path_get_length(p) => 70
path_get_number(p) => 3
path_insert_point(p, 1, 30, -40, 80)
path_get_length(p) => 130
path_get_point_y(p, 1) => -40
path_get_point_speed(p, 1) => 80
path_delete_point(p, 1)
path_change_point(p, 2, 30, 10, 50)
path_get_length(p) => 40
path_get_x(p, 0.5) => 20
path_get_y(p, 1) => 10
path_reverse(p)
path_get_x(p, 0) => 30
path_shift(p, 5, 6)
path_get_point_x(p, 0) => 35
path_get_point_y(p, 0) => 16
q = path_duplicate(p)
path_rescale(q, 2, 1)
path_get_point_x(q, 0) - path_get_point_x(q, 2) => 60
path_mirror(q)
path_get_point_x(q, 0) - path_get_point_x(q, 2) => -60
path_flip(q)
path_get_point_y(q, 0) - path_get_point_y(q, 2) => -10
path_append(q, p)
path_get_number(q) => 6
path_assign(q, p)
path_get_number(q) => 3
path_set_closed(p, True)
path_get_closed(p) => 1
round(path_get_length(p) * 100) => 7162
path_get_kind(p) => 0
path_exists(q) => 1
path_delete(q)
path_exists(q) => 0
path_clear_points(p)
path_get_length(p) => 0
path_exists(-1) => 0
''')

# ---- motion planning grids ----
def plan(name, w, h, blocks, trips, diag):      # the runtime's path must be legal and as cheap as the best one found here
    cells = ''.join('1' if (x, y) in blocks else '0' for y in range(h) for x in range(w)); src = 'g_ = mp_grid_create(3, 5, %d, %d, 10, 8)\np = path_add()\nb = "%s"\ni = 0\nwhile i < %d:\n    if string_char_at(b, i + 1) == "1":\n        mp_grid_add_cell(g_, i %% %d, i // %d)\n    i += 1\n' % (w, h, cells, w * h, w, w)
    for a, b in trips: src += 't = mp_grid_path(g_, p, %d, %d, %d, %d, %d)\nshow_debug_message(string(t))\ni = 0\nt = ""\nwhile i < path_get_number(p):\n    t = t + string(round(path_get_point_x(p, i))) + "," + string(round(path_get_point_y(p, i))) + " "\n    i += 1\nshow_debug_message(t)\n' % (*a, *b, diag)
    def best(s, e):
        dist = {s: 0}; q = [(0, s)]
        while q:
            d, (x, y) = heapq.heappop(q)
            if (x, y) == e: return d
            if d > dist[x, y]: continue
            for n, k in steps(x, y):
                if d + k < dist.get(n, 1e9): dist[n] = d + k; heapq.heappush(q, (d + k, n))
    free = lambda x, y: 0 <= x < w and 0 <= y < h and (x, y) not in blocks
    def steps(x, y):
        for dx in (-1, 0, 1):
            for dy in (-1, 0, 1):
                if (dx or dy) and free(x + dx, y + dy) and (not (dx and dy) or (diag and free(x + dx, y) and free(x, y + dy))): yield (x + dx, y + dy), 7 if dx and dy else 5
    def check(out):
        out = out.split('\n')
        for k, (a, b) in enumerate(trips):
            s, e = ((a[0] - 3) // 10, (a[1] - 5) // 8), ((b[0] - 3) // 10, (b[1] - 5) // 8); want = best(s, e) if free(*s) and free(*e) else None
            if out[2*k] != str(int(want is not None)): return 'trip %d: found %s, best cost %s' % (k, out[2*k], want)
            if want is None: continue
            pts = [tuple(map(int, p.split(','))) for p in out[2*k+1].split()]
            if pts[0] != a or pts[-1] != b: return 'trip %d: wrong ends %s' % (k, pts)
            at = [((x - 3) // 10, (y - 5) // 8) for x, y in pts]; cost = 0
            if any((x, y) != (3 + 10 * cx + 5, 5 + 8 * cy + 4) for (x, y), (cx, cy) in zip(pts[1:-1], at[1:-1])): return 'trip %d: not in the middle of cells %s' % (k, pts)
            for u, v in zip(at, at[1:]):
                if u == v: continue
                d = dict(steps(*u))
                if v not in d: return 'trip %d: bad step %s %s' % (k, u, v)
                cost += d[v]
            if cost != want: return 'trip %d: cost %d, best %d' % (k, cost, want)
    g = base(); g.room('r', ccode=g.code('m', gml(src))); cases.append((name, g.build(), check, 1, ALL))
def plans():
    r = random.Random(12)
    for k in range(8):
        w, h = (r.randrange(3, 22), r.randrange(3, 22)); bl = {(x, y) for x in range(w) for y in range(h) if r.random() < (.1, .25, .35, .45)[k % 4]}; pt = lambda: (r.randrange(3, 3 + w * 10), r.randrange(5, 5 + h * 8)); plan('paths in grid %d' % k, w, h, bl, [(pt(), pt()) for _ in range(12)], k & 1 or k > 5)
    plan('long way round', 60, 50, {(x, y) for x in range(4, 56, 4) for y in range(50) if y != (49 if x % 8 else 0)}, [((4, 6), (600, 400)), ((600, 400), (4, 6))], 1)
plans()
case('grid functions', '''
g_ = mp_grid_create(0, 0, 6, 5, 10, 10)
mp_grid_add_rectangle(g_, 12, 11, 31, 19)
i = 0
t = ""
while i < 30:
    t = t + string(mp_grid_get_cell(g_, i % 6, i // 6))
    i += 1
t => 00000-1-1-10000000000000000000
mp_grid_clear_cell(g_, 2, 1)
mp_grid_get_cell(g_, 2, 1) => 0
mp_grid_get_cell(g_, 6, 0) => -1
mp_grid_clear_rectangle(g_, 0, 0, 15, 15)
mp_grid_get_cell(g_, 1, 1) => 0
mp_grid_get_cell(g_, 3, 1) => -1
d = ds_grid_create(6, 5)
mp_grid_to_ds_grid(g_, d)
ds_grid_get_sum(d, 0, 0, 5, 4) => -1
ds_grid_get(d, 3, 1) => -1
mp_grid_clear_all(g_)
mp_grid_get_cell(g_, 3, 1) => 0
mp_grid_path(g_, path_add(), 5, 5, 700, 5, True) => 0
mp_grid_destroy(g_)
'''.replace('00000-1-1-10000000000000000000', '0000000-1-1-100000000000000000000'))

# ---- instances ----
events('copies and positions', {(0, 0): '''
g.born = 0
hp = 7
arr_ = [1, 2]
n = instance_create_depth(50, 60, 5, 1)
n.hp = 3
position_destroy(54, 64)
instance_exists(n) => 0
position_destroy(500, 64)
instance_create_depth(50, 60, 5, 1)
instance_create_depth(55, 60, 5, 1)
instance_number(1) => 2
instance_number(2) => 0
position_change(56, 63, 2, True)
instance_number(1) => 0
instance_number(2) => 2
g.born => 2
x = 5
direction = 90
k = instance_copy(False)
k != id => 1
k.hp => 7
k.x => 5
k.direction => 90
k.object_index => 0
instance_number(0) => 2
k.hp = 1
hp => 7
instance_id_get(0) == id => 1
''', (1, 0): 'x = x'}, None, 1, objs=({(1, 0): 'x = x'}, {(0, 0): 'g.born += 1'}), insts=((0, 100, 100, 100000),))

# ---- tile maps as solid things ----
def tiled(cols, rows, words, x=0, y=0):
    def f(g): g.tpags.append((0, 0, 16, 16, 0, 0, 16, 16, 16, 16, 0)); g.backs.append(('ts', 1, 8, 8, 0, 2, 4)); g.roomx['r'] = dict(layers=[('inst', 1, 2, 0, 0, 0, 0, 0, 1, [k for k in f.ids]), ('tiles', 3, 4, 200, x, y, 0, 0, 1, (0, cols, rows, words))])
    f.ids = [100000]; return f
r = random.Random(5); W, H = 9, 7; words = [r.choice((0, 0, 1, 2, 3 | 1 << 28)) for _ in range(W * H)]; words[4] = 1 << 28; first = [[W * 8, 0]]
# every function must give the same answer for the tile map as for solid 8 x 8 instances standing in its place
calls = ['place_meeting(X, Y, @)', 'instance_place(X, Y, @) > 0', 'instance_position(X, Y, @) > 0', 'position_meeting(X, Y, @)', 'collision_point(X, Y, @, False, True) > 0', 'collision_rectangle(X, Y, X + Z, Y + 5, @, False, True) > 0', 'collision_circle(X, Y, Z, @, False, True) > 0', 'collision_ellipse(X, Y, X + Z, Y + 6, @, False, True) > 0', 'collision_line(X, Y, X + Z, Y - 9, @, False, True) > 0']
body = 'm = layer_tilemap_get_id("tiles")\n%s\nrandom_set_seed(3)\nn = 0\nbad = 0\nhits = 0\nwhile n < 300:\n    X = random(90) - 10\n    Y = random(76) - 10\n    Z = random(20)\n    if n %% 2:\n        X = floor(X)\n        Y = floor(Y)\n        Z = floor(Z)\n' % '\n'.join('instance_create_depth(%d, %d, 0, 1)' % (i % W * 8, i // W * 8) for i, w in enumerate(words) if w & 0x7FFFF)
for t in calls: body += '    _a = %s\n    _b = %s\n    hits += _a\n    if _a != _b:\n        bad += 1\n        show_debug_message("%s " + string(X) + " " + string(Y) + " " + string(Z))\n' % (t.replace('@', 'm'), t.replace('@', '1'), t)
body += '    n += 1\nbad => 0\nhits > 400 => 1\nhits < 2000 => 1\n'
events('tile maps against instances', {(0, 0): body}, None, 1, objs=({(1, 0): 'x = x'},), setup=tiled(W, H, words))
flat = [0] * 80; flat[4*10+0:4*10+10] = [1] * 10; flat[3*10+5] = 2
events('tile maps', {(0, 0): '''
m = layer_tilemap_get_id("tiles")
place_meeting(0, 24, m) => 0
place_meeting(0, 25, m) => 1
place_meeting(0, 25, [1, m]) => 1
instance_place(0, 25, m) == m => 1
instance_place(0, 5, m) => -4
collision_point(41, 25, [m, 1], False, True) == m => 1
_l = ds_list_create()
instance_create_depth(0, 28, 0, 1)
instance_place_list(0, 25, [1, m], _l, False) => 2
ds_list_find_value(_l, 1) == m => 1
position_destroy(1, 29)
instance_number(1) => 0
x = 8
y = 10
_r = move_and_collide(0, 20, m, 20)
y => 24
x => 8
array_length(_r) => 1
_r[0] == m => 1
y = 18
_r = move_and_collide(60, 0, m, 60)
x => 68
y => 16
x = 20
y = 24
_r = move_and_collide(30, 0, m, 30, 0, 0, 5)
x => 25
array_length(move_and_collide(0, 0, m)) => 0
tilemap_set(m, 0, 5, 3)
place_meeting(36, 24, m) => 0
tilemap_clear(m, 1)
place_meeting(0, 0, m) => 1
tilemap_set_width(m, 3)
tilemap_get_width(m) => 3
place_meeting(24, 0, m) => 0
place_meeting(23, 0, m) => 1
layer_tilemap_exists("tiles", m) => 1
layer_get_element_type(m) => 5
layer_get_element_type(id) => 2
layer_get_name(layer_get_element_layer(m)) => tiles
array_length(layer_get_all_elements("tiles")) => 1
layer_has_instance("inst", id) => 1
layer_has_instance("inst", 1) => 0
g_ = mp_grid_create(0, 0, 8, 8, 8, 8)
mp_grid_add_instances(g_, m, False)
mp_grid_get_cell(g_, 2, 0) => -1
mp_grid_get_cell(g_, 3, 0) => 0
layer_tilemap_destroy(m)
place_meeting(0, 0, m) => 0
layer_tilemap_exists("tiles", m) => 0
'''}, None, 1, objs=({(1, 0): 'x = x'},), setup=tiled(10, 8, flat))
events('planning by steps', {(0, 0): '''
p = path_add()
mp_linear_path(p, 40, 0, 4, False) => 1
path_get_number(p) => 11
path_get_length(p) => 40
x => 0
speed => 0
instance_create_depth(20, 0, 0, 1)
mp_linear_path(p, 40, 0, 4, True) => 0
mp_potential_path(p, 60, 0, 4, 6, True) => 1
path_get_length(p) > 60 => 1
path_get_x(p, 1) => 60
mp_grid_add_instances(mp_grid_create(0, 0, 4, 4, 10, 10), 1, True)
mp_grid_get_cell(0, 1, 0) => 0
mp_grid_get_cell(0, 2, 0) => -1
mp_grid_get_cell(0, 3, 0) => 0
'''}, None, 1, objs=({(1, 0): 'x = x'},))

# ---- asynchronous events ----
events('files later', {(0, 0): '''
g.f = 0
b = buffer_create(4, 1, 1)
buffer_write(b, 11, "hey")
n = buffer_save_async(b, "one", 0, 4)
buffer_async_group_begin("grp")
buffer_save_async(b, "a", 0, 4)
buffer_save_async(b, "b", 1, 2)
buffer_async_group_option("showdialog", 0)
k = buffer_async_group_end()
async_load => -1
''', (3, 0): '''
show_debug_message("step " + string(g.f))
g.f += 1
if g.f == 4:
    c_ = buffer_create(1, 1, 1)
    j = buffer_load_async(c_, "one", 0, -1)
    z = buffer_load_async(c_, "none", 0, -1)
''', (7, 72): '''
_i = ds_map_find_value(async_load, "id")
m = async_load
show_debug_message(string(g.f) + " " + string(_i == n) + string(_i == k) + " " + string(ds_map_find_value(async_load, "status")))
if g.f > 3:
    buffer_seek(c_, 0, 0)
    show_debug_message(buffer_read(c_, 11))
''', (2, 0): 'x = x', (3, 2): '''
if g.f == 3:
    show_debug_message(string(async_load) + string(ds_exists(m, 1)) + string(file_exists("grp/b")))'''}, ['-1', 'step 0', 'step 1', '2 10 1', '2 01 1', 'step 2', '-101', 'step 3', 'step 4', '5 00 1', 'hey', '5 00 0', 'hey'], 5)
def wav(n): return b'RIFF' + struct.pack('<I', 36 + n) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 8000, 8000, 1, 8) + b'data' + struct.pack('<I', n) + b'\x80' * n
events('sounds ending', {(0, 0): 'g.f = 0\nv = audio_play_sound(1, 0, False)\naudio_play_sound(0, 0, True)\naudio_group_load(0)', (3, 0): 'g.f += 1\nif g.f == 3:\n    audio_stop_sound(v)', (7, 80): '''
show_debug_message(string(ds_map_find_value(async_load, "sound_id") == v) + " " + string(ds_map_find_value(async_load, "asset_id")) + " " + string(ds_map_find_value(async_load, "was_stopped")) + " " + string(g.f))
'''}, ['1 1 1 4'], 8, setup=lambda g: g.sounds.extend([('sa', wav(8000)), ('sb', wav(8000))]))
events('timers', {(0, 0): '''
g.f = 0
call_later(2, 1, F_a)
c_ = call_later(3, 1, F_b)
call_cancel(c_)
call_later(0.1, 0, F_b)
t = time_source_create(1, 2, 1, F_c, ["x"], 3)
time_source_get_state(t) => 0
time_source_start(t)
time_source_get_state(t) => 1
u = time_source_create(t, 1, 1, F_a, [], -1)
time_source_get_reps_remaining(t) => 3
array_length(time_source_get_children(t)) => 1
time_source_exists(99) => 0
''', (3, 0): '''
g.f += 1
_s = string_repeat("waste ", 500000)
if g.f == 9:
    show_debug_message(string(time_source_get_state(t)) + string(time_source_get_reps_completed(t)))
    time_source_destroy(t)
    show_debug_message(string(time_source_exists(t)) + string(time_source_exists(u)))'''}, None, 12, funcs='''
def F_a(): show_debug_message("a" + string(g.f))
def F_b(): show_debug_message("b" + string(g.f))
def F_c(): show_debug_message(argument0 + string(g.f))
''')
cases[-1] = cases[-1][:2] + (cases[-1][2] + ['a3', 'x3', 'x5', 'b7', 'x7', '33', '00'],) + cases[-1][3:]

# ---- drawing, old tiles, resources ----
Q5, Q6 = (lambda v: (v >> 3) * 255 // 31), (lambda v: (v >> 2) * 255 // 63); RED, BLUE = Q5(255), Q5(255) << 16
def look(name, draw, want, setup=None): events(name, {(8, 0): draw + '\nroom_speed = 60'}, want, 1, setup=setup)
look('drawn pixels', '''
draw_set_color(255)
draw_arrow(10, 20, 40, 20, 12)
show_debug_message(string(draw_getpixel(15, 20)) + " " + string(draw_getpixel(15, 22)) + " " + string(draw_getpixel(30, 22)) + " " + string(draw_getpixel(45, 20)))
draw_roundrect_color(50, 50, 80, 80, 16711680, 16711680, False)
show_debug_message(string(draw_getpixel(65, 65)) + " " + string(draw_getpixel(50, 50)))
draw_sprite_pos(0, 0, 100, 100, 120, 100, 120, 130, 100, 130, 1)
show_debug_message(string(draw_getpixel(101, 101) > 16000000) + string(draw_getpixel(118, 128) > 16000000) + string(draw_getpixel(122, 115)))
s = surface_create(8, 8)
surface_set_target(s)
draw_clear_alpha(255, 1)
surface_reset_target()
draw_surface_tiled_ext(s, 3, 3, 1, 1, 16711680, 1)
show_debug_message(string(draw_getpixel(300, 200)))
u_ = surface_create(8, 8)
surface_set_target(u_)
draw_clear_alpha(0, 0)
surface_reset_target()
surface_copy_part(u_, 2, 2, s, 0, 0, 3, 3)
show_debug_message(string(surface_getpixel(u_, 1, 1)) + " " + string(surface_getpixel(u_, 2, 2)) + " " + string(surface_getpixel(u_, 4, 4)) + " " + string(surface_getpixel(u_, 5, 5)))
gpu_push_state()
gpu_set_blendmode(1)
gpu_pop_state()
show_debug_message(gpu_get_blendmode())
draw_getpixel(-5, 1000000)''', ['%d 0 %d 0' % (RED, RED), '%d %d' % (BLUE, BLUE), '110', '0', '0 %d %d 0' % (RED, RED), '0'])
def olds():
    g = base(v23=False); g.backs.append(('bg', 0)); w = []; g.room('r', ccode=g.code('m', gml('''
t = tile_add(0, 1, 2, 4, 5, 30, 40, 100)
u = tile_add(0, 0, 0, 8, 8, 60, 40, 100)
tile_exists(t) => 1
tile_get_left(t) + tile_get_width(t) => 5
tile_set_position(t, 31, 41)
tile_get_x(t) => 31
tile_layer_find(100, 33, 43) == t => 1
tile_layer_find(100, 36, 43) => -1
tile_layer_shift(100, 10, 0)
tile_get_x(u) => 70
array_length(tile_get_ids()) => 2
tile_delete(t)
tile_exists(t) => 0
tile_layer_delete(100)
tile_exists(u) => 0
background_exists(0) => 1
background_exists(1) => 0
background_get_name(0) => bg
object_get_visible(5) => 0
window_has_focus() => 1
window_mouse_get_x() => 0
window_view_mouse_get_y(0) => 0
display_get_frequency() => 60
''', w))); cases.append(('old tiles', g.build(), w, 1, ALL))
olds()
events('drag and drop', {(0, 0): '''
action_set_relative(0)
action_move_to(30, 40)
action_set_relative(1)
action_move_to(5, -5)
x => 35
y => 35
action_set_hspeed(2)
action_set_hspeed(2)
hspeed => 4
action_reverse_xdir()
hspeed => -4
action_set_relative(0)
action_move("000001000", 3)
direction => 0
speed => 3
action_move("000010000", 3)
speed => 0
action_set_score(10)
action_set_relative(1)
action_set_score(5)
score => 15
action_if_score(15, 0) => 1
action_if_score(15, 2) => 0
action_if_variable("a", "a", 0) => 1
action_if_variable(3, 4, 1) => 1
action_create_object(1, 10, 0)
instance_number(1) => 1
action_if_number(1, 1, 0) => 1
action_if_object(1, 10, 0) => 1
action_if_object(1, 100, 0) => 0
action_set_alarm(5, 2)
alarm_get(2) => 5
action_if_next_room() => 0
action_execute_script(F_add, 3, 4) => 7
action_if_dice(1) => 1
''', (2, 2): 'x = x'}, None, 1, funcs='def F_add(): return argument0 + argument1', objs=({(1, 0): 'x = x'},))

# ---- strange arguments: any answer or clean error is fine, a memory error or an endless loop is not ----
def names(f, only=None):
    t = open(os.path.join(SRC, f), encoding='utf8').read(); return set(re.findall(r'\{"([a-z_0-9]+)",', t)) | set(re.findall(r'\bE\(([a-z_]+)\)', t))
NAMES = sorted(set().union(*(names(f) for f in ('grid.c', 'misc.c', 'layer.c', 'draw.c', 'path.c', 'collide.c', 'data.c'))) - {'game_end', 'action_end_game'}); FRESH = sorted(names('grid.c') | names('misc.c') | names('path.c'))
def strange(seed):
    r = random.Random(seed); g = base('def F_f(): return argument0'); n = lambda: r.choice(('0', '0', '1', '1', '2', '3', '5', '-1', '-2', '-3', '-4', '-5', '0.5', '16', '100000', '100001', '60000', '3000000000', '-3000000000', '1e300', 'nan_', 'inf_', 'm', 'id'))
    arg = lambda: n() if r.random() < .75 else r.choice(('""', '"a"', '"tiles"', '"é,b"', 'ar', 'F_f', 'undefined', '[1, "a"]', '[]', 'st')); some = lambda: '%s(%s)' % (r.choice(NAMES if r.random() < .5 else FRESH), ', '.join(arg() for _ in range(r.choice((1, 2, 3, 4, 5, 7, 9, 11, 15)))))
    init = 'ar = [1, 2, [3]]\ninf_ = 1e300 * 1e300\nnan_ = inf_ - inf_\nst = weak_ref_create(1)\nm = layer_tilemap_get_id("tiles")\nds_map_create()\nds_list_create()\nds_grid_create(3, 2)\nbuffer_create(8, 1, 1)\npath_add()\npath_add_point(0, 1, 2, 3)\npath_add_point(0, 9, 4, 3)\nmp_grid_create(0, 0, 9, 9, 8, 8)\nsurface_create(9, 9)\ntime_source_create(1, 1, 1, F_f, [1], 2)\ntime_source_start(2)\n'
    # one call in each event, because an error ends the game
    f = tiled(4, 3, [0, 1, 2, 1 << 28, 3, 0, 0, 1, 1, 1, 0, 2]); f(g); ev = [(0, 0, init + some()), (8, 0, some() + '\n' + some()), (3, 0, some() + '\n' + some()), (7, 72, some()), (7, 80, some()), (1, 0, 'x = x')]
    g.obj('o', [(t, k, g.code('e%d_%d' % (t, k), gml(s))) for t, k, s in ev], sprite=0); g.room('r', [(0, 0, 0, 100000), (0, 9, 9, 100001)])
    d = os.path.join(TMP, 'x%d' % seed); os.mkdir(d); p = os.path.join(d, 'g.win'); open(p, 'wb').write(g.build())
    try: q = subprocess.run([os.path.join(B, 'gmrun-check'), 'run', p, '3', '100000'], capture_output=True, encoding='utf8', errors='replace', timeout=30)
    except subprocess.TimeoutExpired: return 'strange arguments %d: no end: %s' % (seed, ev)
    m = re.search(r'runtime error.*|ERROR: .*(\n.*)*? in [a-z_0-9]+ [^ ]*src.*', q.stderr); strange.errors += q.returncode == 1
    return 'strange arguments %d: %s\n   %s' % (seed, m[0][-300:] if m else q.returncode, [s for _, _, s in ev]) if m or q.returncode not in (0, 1) else None
strange.errors = 0

def run(a):
    k, (name, data, want, frames, _), exe = a; d = os.path.join(TMP, '%d-%s' % (k, exe)); os.mkdir(d); p = os.path.join(d, 'g.win'); open(p, 'wb').write(data)      # a folder each: the games write files
    q = subprocess.run([os.path.join(B, exe), 'run', p, str(frames), '60000000'], capture_output=True, encoding='utf8', errors='replace', timeout=60); out = q.stdout.replace('\r', '')
    if q.returncode: return '%s [%s]: %s %s' % (name, exe, out[-300:], q.stderr[-1500:])
    if callable(want): e = want(out); return e and '%s [%s]: %s' % (name, exe, e)
    got = out.split('\n')[:-1]
    if got == want: return None
    i = next(i for i in range(max(len(got), len(want))) if got[i:i+1] != want[i:i+1]); return '%s [%s]: line %d: wanted %r, got %r (after %r)' % (name, exe, i, want[i:i+1], got[i:i+1], got[max(0, i-2):i])
if __name__ == '__main__':
    only = sys.argv[1:]
    with ThreadPoolExecutor(3) as ex:
        res = list(ex.map(run, [(k, c, e) for k, c in enumerate(cases) if not only or any(o in c[0] for o in only) for e in c[4]])); n = int(os.environ.get('STRANGE', 400)); res += list(ex.map(strange, range(n))) if not only else []
    bad = [r for r in res if r]; print('\n'.join(bad)); print('%d of %d checks of small functions passed (%d functions tried with strange arguments, %d of the games stopped with a clean error)' % (len(res) - len(bad), len(res), len(NAMES), strange.errors)); sys.exit(bool(bad))
