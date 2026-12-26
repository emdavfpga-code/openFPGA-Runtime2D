"""Particles: counts, movement, colours, emitters, rooms, bad arguments; in all three builds, then damaged calls."""
import os, random, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game; from minigml import gml
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1')
B = os.path.join(os.path.dirname(__file__), '..', 'build'); T = tempfile.mkdtemp(); cases = []; P = 'show_debug_message'
def game(setup, step='pass', v23=True, draw=None):
    g = Game(v23); g.roomx['r'] = dict(size=(64, 48), color=0); ev = [(0, 0, g.code('c', gml('n = 0\n' + setup))), (3, 1, g.code('s', gml('n += 1\n' + step)))] + ([(8, 0, g.code('d', gml(draw)))] if draw else []); g.obj('o', ev); g.room('r', [(0, 0, 0, 100000)]); return g
def case(name, g, frames, want='', px={}): cases.append((name, g.build(), frames, want, px))
q = lambda r, g, b: ((r >> 3) * 255 // 31, (g >> 2) * 255 // 63, (b >> 3) * 255 // 31)
S = 's = part_system_create()\nt = part_type_create()\n'
C = f'{P}(string(part_particles_count(s)))'
case('life', game(S + 'part_type_life(t, 3, 3)\npart_particles_create(s, 10, 10, t, 5)', C), 6, '5|5|5|0|0|0')
# a pixel at (10, 10) with speed 2 to the right: after 4 steps at 18
MOVE = S + 'part_type_life(t, 99, 99)\npart_type_speed(t, 2, 2, 0, 0)\npart_type_direction(t, 0, 0, 0, 0)\npart_type_colour1(t, 255)\npart_particles_create(s, 10, 10, t, 1)'
case('movement', game(MOVE), 4, px={(18, 10): q(255, 0, 0), (17, 10): (0, 0, 0), (19, 10): (0, 0, 0), (10, 10): (0, 0, 0)})
case('gravity', game(S + 'part_type_life(t, 99, 99)\npart_type_speed(t, 0, 0, 0, 0)\npart_type_gravity(t, 1, 270)\npart_particles_create(s, 5, 5, t, 1)'), 4, px={(5, 15): q(255, 255, 255), (5, 14): (0, 0, 0)})      # 1 + 2 + 3 + 4
case('speed grows', game(S + 'part_type_life(t, 99, 99)\npart_type_speed(t, 0, 0, 1, 0)\npart_type_direction(t, 270, 270, 0, 0)\npart_particles_create(s, 5, 5, t, 1)'), 4, px={(5, 15): q(255, 255, 255)})
case('system position', game(MOVE + '\npart_system_position(s, 20, 5)'), 4, px={(38, 15): q(255, 0, 0), (18, 10): (0, 0, 0)})
case('big square', game(S + 'part_type_life(t, 99, 99)\npart_type_speed(t, 0, 0, 0, 0)\npart_type_size(t, 9, 9, 0, 0)\npart_particles_create(s, 20, 20, t, 1)'), 2, px={(16, 16): q(255, 255, 255), (24, 24): q(255, 255, 255), (15, 20): (0, 0, 0), (25, 20): (0, 0, 0)})
case('sphere', game(S + 'part_type_life(t, 99, 99)\npart_type_speed(t, 0, 0, 0, 0)\npart_type_shape(t, 7)\npart_type_size(t, 0.5, 0.5, 0, 0)\npart_particles_create_color(s, 32, 24, t, 65280, 1)'), 2, px={(32, 24): q(0, 255, 0), (32, 5): (0, 0, 0), (12, 24): (0, 0, 0)})
case('three colours', game(S + 'part_type_life(t, 10, 10)\npart_type_speed(t, 0, 0, 0, 0)\npart_type_colour3(t, 255, 65280, 16711680)\npart_particles_create(s, 5, 5, t, 1)'), 5, px={(5, 5): q(0, 255, 0)})
case('fades', game(S + 'part_type_life(t, 10, 10)\npart_type_speed(t, 0, 0, 0, 0)\npart_type_alpha3(t, 1, 0, 1)\npart_particles_create(s, 5, 5, t, 1)'), 5, px={(5, 5): (0, 0, 0)})
case('death makes more', game(S + 'u = part_type_create()\npart_type_life(u, 2, 2)\npart_type_life(t, 2, 2)\npart_type_death(t, 3, u)\npart_particles_create(s, 5, 5, t, 2)', C), 6, '2|2|6|6|0|0')
case('step makes more', game(S + 'u = part_type_create()\npart_type_life(u, 1, 1)\npart_type_life(t, 9, 9)\npart_type_step(t, 2, u)\npart_particles_create(s, 5, 5, t, 1)', C), 4, '1|3|3|3')
EM = S + 'part_type_life(t, 2, 2)\ne = part_emitter_create(s)\npart_emitter_region(s, e, 10, 20, 10, 20, 0, 0)\n'
case('burst', game(EM + 'part_emitter_burst(s, e, t, 7)', C), 4, '7|7|0|0')
case('stream', game(EM + 'part_emitter_stream(s, e, t, 3)', C + '\nif n == 5: part_emitter_destroy(s, e)'), 8, '0|3|6|6|6|3|0|0')
case('destroyed type', game(EM + 'part_emitter_stream(s, e, t, 3)', C + '\nif n == 3: part_type_destroy(t)'), 5, '0|3|6|0|0')
case('manual update', game(S + 'part_type_life(t, 3, 3)\npart_system_automatic_update(s, 0)\npart_particles_create(s, 5, 5, t, 1)', C + '\nif n > 3: part_system_update(s)'), 8, '1|1|1|1|1|1|0|0')
case('hidden', game(MOVE + '\npart_system_automatic_draw(s, 0)'), 4, px={(18, 10): (0, 0, 0)})
case('drawn by hand', game(MOVE + '\npart_system_automatic_draw(s, 0)', draw='part_system_drawit(s)'), 4, px={(18, 10): q(255, 0, 0)})
BOX = S + 'part_type_life(t, 99, 99)\npart_type_speed(t, 0, 0, 0, 0)\npart_type_size(t, 9, 9, 0, 0)\npart_type_colour1(t, 255)\npart_particles_create(s, 20, 20, t, 1)\n'
DR = 'draw_set_color(65280)\ndraw_rectangle(10, 10, 30, 30, 0)'
case('behind', game(BOX + 'depth = 0\npart_system_depth(s, 10)', draw=DR), 2, px={(20, 20): q(0, 255, 0)})
case('in front', game(BOX + 'depth = 0\npart_system_depth(s, -10)', draw=DR), 2, px={(20, 20): q(255, 0, 0)})
case('limit', game(S + 'part_type_life(t, 9, 9)\npart_particles_create(s, 5, 5, t, 2000000000)', C), 2, '20000|20000')
case('exists', game(S + f'{P}(string(part_system_exists(s)) + string(part_type_exists(t)))\npart_system_destroy(s)\npart_type_destroy(t)\n{P}(string(part_system_exists(s)) + string(part_type_exists(t)))'), 1, '11|00')
case('effects end', game('\n'.join(f'effect_create_above({k}, 30, 20, {k % 3}, 255)\neffect_create_below({k}, 30, 20, 2, 255)' for k in range(12)), f'if n == 1500: {P}("ok")'), 1500, 'ok')
g = Game(True); g.obj('o', [(0, 0, g.code('c', gml('n = 0\npersistent = 1\n' + S + 'part_type_life(t, 99, 99)\nl = layer_create(0)\na = part_system_create_layer(l, 0)\nb = part_system_create_layer(l, 1)'))), (3, 0, g.code('s', gml(f'n += 1\nif n == 2: room_goto_next()\nif n == 4: {P}(string(part_system_exists(s)) + string(part_system_exists(a)) + string(part_system_exists(b)))')))]); g.room('r', [(0, 0, 0, 100000)]); g.room('r2'); case('room change', g, 5, '101')
def run(exe, data, n, frames):
    p = os.path.join(T, n + '.win'); open(p, 'wb').write(data); r = subprocess.run([os.path.join(B, exe), 'run', p, str(frames), '3000000', p + '.ppm'], capture_output=True, text=True, timeout=30, errors='replace'); return r, p
def check(a):
    k, exe = a; name, data, fr, want, px = cases[k]; r, p = run(exe, data, '%d-%s' % (k, exe), fr); out = '|'.join(r.stdout.split('\n')[:-1]); msg = ''
    if r.returncode or out != want: msg = 'want %s got %s %s' % (want, out, r.stderr[-700:])
    elif px:
        d = open(p + '.ppm', 'rb').read().split(b'\n', 3); w = int(d[1].split()[0])
        for (x, y), c in px.items():
            i = (y * w + x) * 3; v = tuple(d[3][i:i+3])
            if any(abs(m - n) > 9 for m, n in zip(v, c)): msg += ' at %d,%d want %s got %s' % (x, y, c, v)
    return name, exe, msg
import re; NAMES = [n for n in re.findall(r'\{"((?:part|effect)_\w+)"', open(os.path.join(B, '..', 'src', 'part.c'), encoding='utf8').read())]; stop = [0]
def fuzz(i):                                    # random calls with odd numbers
    if time.time() > stop[0]: return None
    r = random.Random(i); v = lambda: r.choice(['0', '1', '2', '3', '-1', '5', '0.5', '30', '100', '-7', '1000000000', '-1000000000', '0.001', '99999', 's', 't', 'e', 'ln(-1)', 'power(10, 30)'])
    line = lambda: '%s(%s)' % (r.choice(NAMES), ', '.join([v() if r.random() < .5 else 's', v() if r.random() < .6 else 't'] + [v() for _ in range(8)]))
    g = game(EM + 'part_emitter_stream(s, e, t, 3)\n' + '\n'.join(line() for _ in range(25)), '\n'.join(line() for _ in range(6)))
    try: q, p = run('gmrun-check', g.build(), 'z%d' % i, 6)
    except subprocess.TimeoutExpired: return 'timeout %d' % i
    if (q.returncode in (0, 1) or 'cannot write the picture' in q.stderr) and 'runtime error' not in q.stderr and 'Sanitizer' not in q.stderr: [os.path.exists(x) and os.unlink(x) for x in (p, p + '.ppm')]; return ('?' if q.returncode else '')
    return next((l for l in q.stderr.splitlines() if 'runtime error' in l or 'SUMMARY' in l), 'code %d' % q.returncode) + ' ' + p
with ThreadPoolExecutor(4) as ex:
    res = list(ex.map(check, [(k, e) for k in range(len(cases)) for e in ('gmrun', 'gmrun32', 'gmrun-check')])); bad = [r for r in res if r[2]]
    for r in bad: print('FAIL', *r)
    stop[0] = time.time() + float(os.environ.get('FUZZ_SECONDS', 10)); z = [x for x in ex.map(fuzz, range(20000)) if x is not None]; cr = [x for x in z if len(x) > 1]
print('%d of %d particle checks passed\n%d random games (%d stopped with a script error), %d crashes' % (len(res) - len(bad), len(res), len(z), z.count('?'), len(cr))); [print(c) for c in cr[:6]]
sys.exit(bool(bad or cr))
