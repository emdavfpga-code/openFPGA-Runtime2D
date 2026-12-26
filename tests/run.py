"""Runs every test game in the normal, 32-bit-float and memory-checked builds, then feeds the checked build damaged files."""
import os, random, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game; os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1')
B = os.path.join(os.path.dirname(__file__), '..', 'build'); TMP = tempfile.mkdtemp()
say = lambda *push: [*push, ('call', 'string', 1), ('call', 'show_debug_message', 1), ('popz', 'v')]
sayv = lambda sc, nm: say(('push.v', sc, nm))
def one(ins, v23=False):                       # a game whose room creation code is the test
    g = Game(v23); g.room('r', ccode=g.code('gml_Room_r_Create', ins)); return g
cases = []
def case(name, g, want, frames=1, err=None): cases.append((name, g.build(), want, frames, err))

# for (i = 0; i < 10; i++) sum += i;
case('loop', one([('pushi', 0), ('pop', 'self', 'sum', 'var', 'e'), ('pushi', 0), ('pop', 'local', 'i', 'var', 'e'), ('label', 'top'), ('push.v', 'local', 'i'), ('pushi', 10), ('cmp', '<', 'e', 'v'), ('bf', 'end'),
    ('push.v', 'self', 'sum'), ('push.v', 'local', 'i'), ('add', 'v', 'v'), ('pop', 'self', 'sum'), ('push.v', 'local', 'i'), ('pushi', 1), ('add', 'e', 'v'), ('pop', 'local', 'i'), ('b', 'top'), ('label', 'end'), *sayv('self', 'sum')]), '45')
def expr(*i): return say(*i)
I = lambda n: [('pushi', n), ('conv', 'e', 'v')]
D = lambda x: [('push.d', x), ('conv', 'd', 'v')]
def bi(op, a, b): return expr(*a, *b, (op, 'v', 'v'))
case('numbers', one([*bi('div', I(7), I(2)), *bi('rem', I(-7), I(2)), *bi('mod', I(-7), I(3)), *bi('mod', D(5.5), I(2)), *bi('mul', D(0.5), I(4)), *bi('and', I(12), I(10)), *bi('or', I(12), I(10)), *bi('xor', I(12), I(10)),
    *expr(*D(2.5), ('call', 'round', 1)), *expr(*D(3.5), ('call', 'round', 1)), *expr(*D(-1.5), ('call', 'floor', 1)), *expr(*D(1/3)),
    *expr(('push.i', 2147483647), ('pushi', 1), ('add', 'e', 'i'), ('conv', 'i', 'v')), *expr(*D(1.000001), *I(1), ('cmp', '==', 'v', 'v'), ('conv', 'b', 'v')), *expr(*D(1.001), *I(1), ('cmp', '>', 'v', 'v'), ('conv', 'b', 'v')), *expr(*D(0.5), ('conv', 'v', 'b'), ('conv', 'b', 'v')), *expr(*D(0.75), ('conv', 'v', 'b'), ('conv', 'b', 'v'))]),
    '3.50\n-3\n-1\n1.50\n2\n8\n14\n6\n2\n4\n-2\n0.33\n2147483648\n1\n1\n0\n1')
case('strings', one([*say(('push.s', 'ab'), ('push.s', 'cd'), ('add', 's', 's'), ('conv', 's', 'v')), *say(*I(2), *I(2), ('push.s', 'héllo'), ('conv', 's', 'v'), ('call', 'string_copy', 3)), *say(('push.s', 'héllo'), ('conv', 's', 'v'), ('call', 'string_length', 1)),
    *say(('push.s', 'hello'), ('conv', 's', 'v'), ('push.s', 'll'), ('conv', 's', 'v'), ('call', 'string_pos', 2)), *say(('push.s', ' 12.5'), ('conv', 's', 'v'), ('call', 'real', 1))]), 'abcd\nél\n5\n3\n12.50')
# arguments: max is order free, so use power(2, 5) and point_direction(0, 0, 0, -1)
case('argument order', one([*say(*I(5), *I(2), ('call', 'power', 2)), *say(*I(-1), *I(0), *I(0), *I(0), ('call', 'point_direction', 4))]), '32\n90')
S = [('pushi', -1)]                             # instance number of self
case('array before 2.3', one([('pushi', 7), ('conv', 'e', 'v'), *S, ('pushi', 3), ('pop', 'self', 'a', 'arr'), *say(*S, ('pushi', 3), ('push.v', 'self', 'a', 'arr')), *say(*S, ('pushi', 1), ('push.v', 'self', 'a', 'arr')),
    *S, ('pushi', 3), ('dup', 'i', 1), ('push.v', 'self', 'a', 'arr'), ('pushi', 5), ('add', 'e', 'v'), ('pop', 'self', 'a', 'arr', 'v', 'i'), *say(*S, ('pushi', 3), ('push.v', 'self', 'a', 'arr')),       # a[3] += 5
    ('pushi', 9), ('conv', 'e', 'v'), *S, ('push.i', 32005), ('pop', 'self', 'a', 'arr'), *say(*S, ('push.i', 32005), ('push.v', 'self', 'a', 'arr')), *say(('push.v', 'self', 'a'), ('call', 'array_length_1d', 1)), *say(('push.v', 'self', 'a'), ('call', 'array_height_2d', 1)),
    ('push.v', 'self', 'a'), ('pop', 'self', 'b'), ('pushi', 1), ('conv', 'e', 'v'), *S, ('pushi', 3), ('pop', 'self', 'b', 'arr'), *say(*S, ('pushi', 3), ('push.v', 'self', 'a', 'arr'))]), '7\n0\n12\n9\n4\n2\n12')
def counting():                                 # a parent and child object, alarm, with, create and destroy, event_inherited, room change
    g = Game(); c = g.code; inst = lambda o, i, x=0: (o, x, 0, i)
    cp = c('p_create', [('pushi', 1), ('pop', 'self', 'hp', 'var', 'e'), ('pushi', 3), ('conv', 'e', 'v'), *S, ('pushi', 0), ('pop', 'self', 'alarm', 'arr')])
    al = c('p_alarm', [*say(('push.s', 'alarm '), ('conv', 's', 'v'), ('push.v', 'self', 'id'), ('call', 'string', 1), ('add', 'v', 'v'))])
    cc = c('c_create', [('call', 'event_inherited', 0), ('popz', 'v'), ('push.v', 'self', 'hp'), ('pushi', 10), ('add', 'e', 'v'), ('pop', 'self', 'hp'), ('pushi', 2), ('pop', 'self', 'hspeed', 'var', 'e')])
    ds = c('p_destroy', say(('push.s', 'gone'), ('conv', 's', 'v')))
    P = g.obj('p', [(0, 0, cp), (2, 0, al), (1, 0, ds)]); C = g.obj('c', [(0, 0, cc)], parent=P)
    st = c('k_step', [('push.v', 'self', 'n'), ('pushi', 1), ('add', 'e', 'v'), ('pop', 'self', 'n'), ('push.v', 'self', 'n'), ('pushi', 4), ('cmp', '==', 'e', 'v'), ('bf', 'x'),
        ('pushi', P), ('pushenv', 'e'), ('label', 'b'), *sayv('self', 'hp'), *sayv('self', 'x'), ('push.v', 'other', 'n'), ('pop', 'self', 'seen'), ('label', 'e'), ('popenv', 'b'),
        ('pushi', C), ('conv', 'e', 'v'), ('call', 'instance_destroy', 1), ('popz', 'v'), *say(('pushi', P), ('conv', 'e', 'v'), ('call', 'instance_number', 1)),
        *I(C), *I(-5), *I(1), *I(50), ('call', 'instance_create_depth', 4), ('pop', 'self', 'made'), *say(('push.v', 'self', 'made'), ('conv', 'v', 'i'), ('push.v', 'self', 'hp', 'st')),
        *I(1), ('call', 'room_goto', 1), ('popz', 'v'), ('label', 'x')])
    K = g.obj('k', [(0, 0, c('k_create', [('pushi', 0), ('pop', 'self', 'n', 'var', 'e')])), (3, 0, st)])
    g.room('one', [inst(P, 100000, 5), inst(C, 100001, 100), inst(K, 100002)]); g.room('two', ccode=c('two', [*say(('push.s', 'room two'), ('conv', 's', 'v')), *say(('pushi', -3), ('conv', 'e', 'v'), ('call', 'instance_number', 1)), ('call', 'game_end', 0), ('popz', 'v')])); return g
case('objects and events', counting(), 'alarm 100000\nalarm 100001\n1\n5\n11\n106\ngone\n1\n11\nroom two\n0', 6)
def breakwith():
    g = Game(); o = g.obj('o'); g.room('r', [(o, 1, 0, 100000), (o, 2, 0, 100001)], g.code('r', [('pushi', o), ('pushenv', 'e'), ('label', 'b'), *sayv('self', 'x'), ('b', 'out'), ('label', 'e'), ('popenv', 'b'), ('b', 'z'), ('label', 'out'), ('popenv_break',), ('label', 'z'),
        ('pushi', -4), ('pushenv', 'e2'), ('label', 'b2'), *say(*I(99)), ('label', 'e2'), ('popenv', 'b2'), ('pushi', 8), ('conv', 'e', 'v'), ('pushi', o), ('pop', 'self', 'y', 'st'), *say(('push.i', 100001), ('push.v', 'self', 'y', 'st'))])); return g
case('with: break and none, write to all', breakwith(), '1\n8')
def script16():
    g = Game(); s = g.code('gml_Script_scr_fact', [('push.v', 'builtin', 'argument0'), ('pushi', 1), ('cmp', '<=', 'e', 'v'), ('bf', 'r'), ('pushi', 1), ('conv', 'e', 'v'), ('ret', 'v'), ('label', 'r'), ('push.v', 'builtin', 'argument0'), ('push.v', 'builtin', 'argument0'), ('pushi', 1), ('sub', 'e', 'v'), ('call', 'scr_fact', 1), ('mul', 'v', 'v'), ('ret', 'v')])
    g.scripts.append(('scr_fact', s)); g.room('r', ccode=g.code('r', say(*I(10), ('call', 'scr_fact', 1)))); return g
case('recursive script', script16(), '3628800')
def emptyscript():                              # a script without code (-1 in the file) does nothing and gives 0
    g = Game(); g.scripts.append(('scr_empty', -1)); g.room('r', ccode=g.code('r', [*say(*I(0), ('call', 'script_execute', 1)), *say(*I(7))])); return g
case('empty script', emptyscript(), '0\n7')

def modern():                                   # 2.3: functions, constructor, statics, methods, nested arrays, swaps
    g = Game(True); V = ('conv', 'i', 'v')
    body = [('b', 'afteradd'), ('label', 'add'), ('push.v', 'arg', 'argument0'), ('push.v', 'arg', 'argument1'), ('sub', 'v', 'v'), ('ret', 'v'), ('exit', 'i'), ('label', 'afteradd'),
        ('b', 'afterpt'), ('label', 'pt'), ('push.v', 'arg', 'argument0'), ('pop', 'self', 'px'),
        ('ext', -6), ('bt', 'havestatic'), ('b', 'afterget'), ('label', 'get'), ('push.v', 'self', 'px'), ('push.v', 'arg', 'argument0'), ('mul', 'v', 'v'), ('ret', 'v'), ('exit', 'i'), ('label', 'afterget'),
        ('push.fn', 'gml_Script_get'), V, ('pushi', -16), ('conv', 'e', 'v'), ('call', 'method', 2), ('pop', 'static', 'get'), ('ext', -7), ('label', 'havestatic'), ('exit', 'i'), ('label', 'afterpt')]
    p = g.code('gml_GlobalScript_lib', body); g.globs.append(p)
    for n, l in (('gml_Script_add', 'add'), ('gml_Script_pt', 'pt'), ('gml_Script_get', 'get')): g.code(n, None, p, l)
    A = lambda *k: [('push.v', 'local', 'arr', 'mpush') if 0 else x for x in k]
    main = [*say(*I(3), *I(10), ('call', 'gml_Script_add', 2)),                                  # 10 - 3
        *I(6), ('push.fn', 'gml_Script_pt'), V, ('call', '@@NewGMLObject@@', 2), ('pop', 'local', 'o'),
        # o.get(7): object, argument, swap, dup, member, callv
        *say(('push.v', 'local', 'o'), *I(7), ('dup', 'v', 1, 1), ('dup', 'v', 0), ('push.v', 'stack', 'get'), ('callv', 1)),
        # o.px += 4, with the object on the stack
        ('push.v', 'local', 'o'), ('pushi', -9), ('dup', 'i', 4), ('push.v', 'self', 'px', 'st'), ('pushi', 4), ('add', 'e', 'v'), ('pop', 'self', 'px', 'st', 'v', 'i'), *say(('push.v', 'local', 'o'), ('push.v', 'stack', 'px')),
        # arr = [[1, 2], [3, 4]]; arr[1][0]; arr[1][1] = 9; arr[1][1]
        *I(4), *I(3), ('call', '@@NewGMLArray@@', 2), *I(2), *I(1), ('call', '@@NewGMLArray@@', 2), ('call', '@@NewGMLArray@@', 2), ('pop', 'self', 'arr'),
        *say(*S, ('pushi', 1), ('push.v', 'self', 'arr', 'mpush'), ('pushi', 0), ('ext', -2)), *I(9), *S, ('pushi', 1), ('push.v', 'self', 'arr', 'mpop'), ('pushi', 1), ('ext', -3), *say(*S, ('pushi', 1), ('push.v', 'self', 'arr', 'mpush'), ('pushi', 1), ('ext', -2)),
        # arr[0][1] += 5, the save/restore pattern
        *S, ('pushi', 0), ('push.v', 'self', 'arr', 'mpop'), ('pushi', 1), ('dup', 'i', 4), ('ext', -8), ('ext', -2), ('pushi', 5), ('add', 'e', 'v'), ('ext', -9), ('dup', 'i', 4, 5), ('ext', -3), *say(*S, ('pushi', 0), ('push.v', 'self', 'arr', 'mpush'), ('pushi', 1), ('ext', -2)),
        # undefined ?? 5
        *say(('call', '@@NullObject@@', 0), ('ext', -10), ('bf', 'n'), ('popz', 'v'), *I(5), ('label', 'n')),
        # arrays are shared, not copied
        ('push.v', 'self', 'arr'), ('pop', 'self', 'same'), *I(77), *S, ('pushi', 0), ('pop', 'self', 'same', 'arr'), *say(*S, ('pushi', 0), ('push.v', 'self', 'arr', 'arr'))]
    g.room('r', ccode=g.code('main', main)); return g
case('2.3 language features', modern(), '7\n42\n10\n3\n9\n7\n5\n77')
def garbage():                                  # 2,000 strings a step: memory must stay flat
    g = Game(); st = g.code('s', [('pushi', 2000), ('label', 't'), ('push.s', 'abcdefgh'), ('push.s', 'ijkl'), ('add', 's', 's'), ('conv', 's', 'v'), ('pop', 'self', 'q'), ('pushi', 1), ('sub', 'e', 'i'), ('dup', 'i', 0), ('bt', 't'), ('popz', 'i'), *sayv('self', 'q')])
    g.room('r', [(g.obj('o', [(3, 0, st)]), 0, 0, 100000)]); return g
case('memory is reclaimed', garbage(), '\n'.join(['abcdefghijkl'] * 60), 60)
case('error: index out of range', one([*I(1), *S, ('pushi', 0), ('pop', 'self', 'a', 'arr'), *say(*S, ('pushi', 4), ('push.v', 'self', 'a', 'arr'))]), '', 1, 'out of range')
case('error: variable not set', one(sayv('self', 'nope')), '', 1, 'nope is not set')
case('error: string plus number', one(say(('push.s', 'a'), ('conv', 's', 'v'), *I(1), ('add', 'v', 'v'))), '', 1, 'cannot add')
case('error: endless loop', one([('label', 'a'), ('b', 'a')]), '', 1, 'without finishing')
good = cases[0][1]; k = good.index(b'CODE')
cases.append(('error: cut file', good[:-100], '', 1, 'cut short'))
cases.append(('error: compiled game', good[:k] + b'XODE' + good[k+4:], '', 1, 'YYC'))

def run(exe, path, frames, limit=5000000): return subprocess.run([os.path.join(B, exe), 'run', path, str(frames), str(limit)], capture_output=True, text=True, errors='replace', timeout=60)
def check(a):
    (name, data, want, frames, err), exe = a; path = os.path.join(TMP, '%s-%s.win' % (exe, abs(hash(name)))); open(path, 'wb').write(data); r = run(exe, path, frames)
    if exe == 'gmrun32' and name == 'numbers': want = want.replace('2147483648', '2147483648')
    ok = (err in r.stderr and r.returncode == 1) if err else (r.stdout.strip() == want and r.returncode == 0)
    return ok, '%s [%s]' % (name, exe), '' if ok else 'want:\n%s\ngot:\n%s\n%s' % (err or want, r.stdout, r.stderr[-1500:])
bad = 0
with ThreadPoolExecutor(4) as ex:
    res = list(ex.map(check, [(c, e) for c in cases for e in ('gmrun', 'gmrun32', 'gmrun-check')]))
    for ok, n, msg in res:
        if not ok: bad += 1; print('FAIL', n); print(msg)
    print('%d of %d checks passed' % (len(res) - bad, len(res)))
    # damaged files: any clean result or clean error is fine, a crash or memory error is not
    rnd = random.Random(1); stop = time.time() + float(os.environ.get('FUZZ_SECONDS', 25)); src = [c[1] for c in cases[:12]]
    def fuzz(i):
        if time.time() > stop: return None
        r = random.Random(i); d = bytearray(src[i % len(src)])
        for _ in range(r.choice((1, 1, 2, 4, 16))):
            p = r.randrange(8, len(d) - 4)
            if r.random() < .5: d[p] = r.randrange(256)
            else: p &= ~3; d[p:p+4] = r.choice((0, 1, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, r.randrange(len(d)), r.randrange(2**32))).to_bytes(4, 'little')
        path = os.path.join(TMP, 'fuzz%d.win' % i); open(path, 'wb').write(d)
        try: q = run('gmrun-check', path, 3, 200000)
        except subprocess.TimeoutExpired: return i, 'timeout', path
        if q.returncode in (0, 1) and 'Sanitizer' not in q.stderr.replace('LeakSanitizer', '') and 'runtime error' not in q.stderr: os.unlink(path); return i, None, 0
        return i, q.stderr[:1800], path
    out = [x for x in ex.map(fuzz, range(200000)) if x]; crash = [x for x in out if x[1]]
    print('%d damaged files tried, %d crashes' % (len(out), len(crash)))
    seen = set()
    for i, m, p in crash:
        key = next((l for l in m.splitlines() if 'runtime error' in l or l.strip().startswith('#') and '/src/' in l), m[:80])
        if key not in seen and len(seen) < 6: seen.add(key); print('  ', p, key)
sys.exit(bool(bad or crash))
