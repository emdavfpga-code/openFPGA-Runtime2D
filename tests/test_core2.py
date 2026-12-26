"""try/catch/finally, persistent rooms and timelines, in all three builds, then damaged copies of the same games."""
import os, random, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game; from minigml import gml
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1')
B = os.path.join(os.path.dirname(__file__), '..', 'build'); T = tempfile.mkdtemp(); cases = []
def case(name, g, want, frames=1, rc=0): cases.append((name, g.build(), want.split('|'), frames, rc))
def one(src, scripts={}, v23=True):
    g = Game(v23)
    for n, s in scripts.items(): g.scripts.append((n, g.code('gml_Script_' + n, gml(s))))
    g.room('r', ccode=g.code('gml_Room_r_Create', gml(src))); return g
P = 'show_debug_message'
case('no error', one(f'''
try:
    {P}("a")
except E as _e: {P}("bad")
finally: {P}("f")
{P}("z")'''), 'a|f|z')
case('throw value', one(f'''
_n = 5
try:
    _n = 6
    raise "boom"
    {P}("bad")
except E as _e:
    {P}(_e); {P}(string(_n))
finally: {P}("f")
{P}("z")'''), 'boom|6|f|z')
case('from a script', one(f'''
_k = 1
try: deep(3)
except E as _e: {P}(_e)
{P}(string(_k))''', {'deep': '''
_v = argument0
if _v == 0: raise "down"
deep(_v - 1)'''}), 'down|1')
case('runtime error', one(f'''
try: _x = nothere
except E as _e:
    {P}(string_copy(variable_struct_get(_e, "message"), 1, 16)); {P}(string(is_array(variable_struct_get(_e, "stacktrace"))))
try: sqrt(-4)
except E as _e: {P}(variable_struct_get(_e, "message"))'''), 'variable nothere|1|square root of a negative number')
case('nested', one(f'''
try:
    try: raise "one"
    except E as _e:
        {P}(_e)
        raise "two"
    finally: {P}("inner")
except E as _e: {P}(_e)
try:
    try: raise "three"
    finally: {P}("always")
except E as _e: {P}(_e)'''), 'one|two|always|three')     # after a throw inside catch the inner finally code is not reached: the compiler has already removed the handler
case('in a loop', one(f'''
_i = 0; _c = 0
while _i < 3000:
    _i += 1
    try:
        if _i % 2: raise _i
        _c += 1
    except E as _e: _c += _e
{P}(string(_c))'''), str(1500 + sum(range(1, 3001, 2))))
case('inside with', (lambda: (lambda g: (g.obj('o', [(0, 0, g.code('c', gml('v = 1')))]), g.room('r', [(0, 5, 0, 100000), (0, 6, 0, 100001)], g.code('rc', gml(f'''
w = 9
with o:
    try:
        with o: raise "x"
    except E as _e: v = v + x
with o: {P}(string(v))
{P}(string(w))''', o=0))), g)[-1])(Game(True)))(), '6|7|9')
case('locals kept', one(f'''
_a1 = 1; _a2 = 2; _a3 = 3; _a4 = 4; _a5 = 5; _a6 = 6; _a7 = 7; _a8 = 8
try:
    _b1 = 1; _b2 = 2; _b3 = 3; _b4 = 4; _b5 = 5; _b6 = 6; _b7 = 7; _b8 = 8; _b9 = 9; _c1 = 10; _c2 = 11; _c3 = 12
    raise 0
except E as _e: {P}(string(_a1 + _a8 + _b9 + _c3))'''), '30')
case('return in try', one(f'''{P}(string(f2()))
try: raise 7
except E as _e: {P}(string(_e))''', {'f2': '''
try: return 42
except E as _e: return 1'''}), '42|7')
case('too deep is caught', one(f'''
try: r2()
except E as _e: {P}(variable_struct_get(_e, "message"))''', {'r2': 'r2()'}), 'calls are nested too deep')
case('not caught', one('raise "lost"'), 'an exception was not caught: lost', rc=1)
case('throw a struct', one(f'''
_s = json_parse('{{"message":"mm"}}')
raise _s'''), 'an exception was not caught: mm', rc=1)

# timelines: moment 0 runs in the first step; loop goes back to 0 after passing the last moment
def tl(setup, step='', frames=8, extra=''):
    g = Game(True); m = lambda k: g.code('m%d' % k, gml(f'{P}("m{k} " + string(n))')); g.lines.append(('tl', [(0, m(0)), (2, m(2)), (4, m(4))]))
    g.obj('o', [(0, 0, g.code('c', gml('n = 0\ntimeline_index = 0\ntimeline_running = 1\n' + setup))), (3, 1, g.code('b', gml('n += 1'))), (3, 0, g.code('s', gml(step or 'pass')))]); g.room('r', [(0, 0, 0, 100000)]); return g
case('timeline', tl(''), 'm0 1|m2 3|m4 5', 9)
case('timeline loop', tl('timeline_loop = 1'), 'm0 1|m2 3|m4 5|m0 6|m2 8', 8)
case('timeline fast', tl('timeline_speed = 3'), 'm0 1|m2 1|m4 2', 5)
case('timeline back', tl('timeline_position = 4\ntimeline_speed = -1\ntimeline_loop = 1'), 'm4 1|m2 3|m0 5|m4 6', 6)
case('timeline stop', tl('', 'if n == 2: timeline_running = 0\nif n == 6: timeline_running = 1'), 'm0 1|m2 7', 7)
case('timeline functions', one(f'''
_t = timeline_add(); timeline_moment_add_script(_t, 9, s1); timeline_moment_add_script(_t, 3, s1); timeline_moment_add_script(_t, 3, s1)
{P}(string(timeline_size(_t))); {P}(string(timeline_max_moment(_t))); timeline_moment_clear(_t, 9); {P}(string(timeline_max_moment(_t)))
timeline_delete(_t); {P}(string(timeline_exists(_t))); {P}(string(timeline_exists(-1)))'''.replace('s1', '0'), {'s1': 'pass'}), '2|9|3|0|0')

# persistent rooms: r0 keeps its instances and values, the plain room r1 does not; h goes along
def rooms(pers, src='room_goto(1 - room)', frames=8):
    g = Game(True); c = lambda n, s: g.code(n, gml(s))
    A = g.obj('a', [(0, 0, c('ac', f'n = 0\n{P}("create a")')), (3, 0, c('as', 'n += 1\nx += 2')), (7, 4, c('ar', f'{P}("start a " + string(n) + " " + string(x))')), (7, 5, c('ae', f'{P}("end a")')), (12, 0, c('ax', f'{P}("clean a")'))])
    H = g.obj('h', [(0, 0, c('hc', 'persistent = 1\nt = 0')), (3, 0, c('hs', 't += 1\nif t % 3 == 0:\n    ' + src))])
    if pers: g.pers.add('r0')
    g.room('r0', [(A, 10, 0, 100000), (H, 0, 0, 100001)], c('rc', f'{P}("code 0")')); g.room('r1', [], c('rc1', f'{P}(string(instance_number(0)) + string(instance_exists(100000)))')); return g
case('persistent room', rooms(1), 'create a|code 0|start a 0 10|end a|00|start a 3 16|end a|00', 9)
case('plain room', rooms(0), 'create a|code 0|start a 0 10|end a|clean a|00|create a|code 0|start a 0 10|end a|clean a|00', 9)
case('persistent by function', rooms(0, 'room_set_persistent(0, 1)\n    room_goto(1 - room)'), 'create a|code 0|start a 0 10|end a|00|start a 3 16', 6)
case('persistent by variable', rooms(0, 'room_persistent = 1\n    room_goto(1 - room)'), 'create a|code 0|start a 0 10|end a|00|start a 3 16', 6)
case('restart forgets', rooms(1, 'if t == 3: room_goto(1)\n    else: game_restart()'), 'create a|code 0|start a 0 10|end a|00|create a|code 0|start a 0 10', 6)
case('many rounds', rooms(1, 'if t < 600: room_goto(1 - room)\n    else: %s(string(t))' % P), 'START*', 650)

def run(exe, data, n, frames, limit=5000000):
    p = os.path.join(T, '%s.win' % n); open(p, 'wb').write(data); r = subprocess.run([os.path.join(B, exe), 'run', p, str(frames), str(limit)], capture_output=True, text=True, timeout=40, errors='replace'); return r, p
def check(a):
    k, exe = a; name, data, want, frames, rc = cases[k]; r, _ = run(exe, data, '%d-%s' % (k, exe), frames); got = r.stdout.split('\n')[:-1]
    ok = r.returncode == rc and (want[0] in r.stderr if rc else len(got) > 200 if want == ['START*'] else got == want)
    return ok, name, exe, '' if ok else 'want %s\ngot %s %d\n%s' % (want, got[:20], r.returncode, r.stderr[-900:])
stop = [0]
def fuzz(i):
    if time.time() > stop[0]: return None
    r = random.Random(i); d = bytearray(cases[i % len(cases)][1])
    for _ in range(r.choice((1, 2, 4, 12))):
        p = r.randrange(8, len(d) - 4) & ~3; d[p:p+4] = (r.randrange(2**32) if r.random() < .3 else r.choice((0, 1, 7, 0xFFFFFFFF, 0x7FFFFFFF, r.randrange(len(d))))).to_bytes(4, 'little')
    try: q, p = run('gmrun-check', bytes(d), 'z%d' % i, 12, 200000)
    except subprocess.TimeoutExpired: return 'timeout %d' % i
    if q.returncode in (0, 1) and 'runtime error' not in q.stderr and 'Sanitizer' not in q.stderr: os.unlink(p); return ''
    return next((l for l in q.stderr.splitlines() if 'runtime error' in l or 'SUMMARY' in l), 'code %d' % q.returncode) + ' ' + p
with ThreadPoolExecutor(4) as ex:
    res = list(ex.map(check, [(k, e) for k in range(len(cases)) for e in ('gmrun', 'gmrun32', 'gmrun-check')])); bad = [r for r in res if not r[0]]
    for r in bad: print('FAIL', r[1], r[2]); print(r[3])
    stop[0] = time.time() + float(os.environ.get('FUZZ_SECONDS', 10)); z = [x for x in ex.map(fuzz, range(60000)) if x is not None]; cr = [x for x in z if x]
    print('%d of %d checks passed\n%d damaged files, %d crashes' % (len(res) - len(bad), len(res), len(z), len(cr))); [print(c) for c in cr[:6]]
sys.exit(bool(bad or cr))
