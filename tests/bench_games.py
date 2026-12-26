"""Stress-test games for the Pocket speed test. Nothing here needs sin, cos, sqrt or
another library result, so the PC and RISC-V answers must agree to the last bit.
Usage: bench_games.py OUT.h   writes them as C arrays."""
import os, sys
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game
S = [('pushi', -1)]; I = lambda n: [('pushi', n), ('conv', 'i', 'v')]
gt = lambda nm: ('push.v', 'self', nm); lo = lambda nm: ('push.v', 'local', nm)
put = lambda nm, *a: ('pop', 'self', nm, 'var', *a); lput = lambda nm, *a: ('pop', 'local', nm, 'var', *a)
def loop(n, body, k):                    # for (var i = 0; i < n; i++) body
    return [('pushi', 0), lput('i', 'i'), ('label', 't%d' % k), lo('i'), ('pushi', n), ('cmp', '<', 'i', 'v'), ('bf', 'z%d' % k), *body, lo('i'), ('pushi', 1), ('add', 'i', 'v'), lput('i'), ('b', 't%d' % k), ('label', 'z%d' % k)]
def game(create, step, count, scripts=()):
    g = Game()
    for n, c in scripts: g.scripts.append((n, g.code('gml_Script_' + n, c)))
    o = g.obj('o', [(0, 0, g.code('create', create)), (3, 0, g.code('step', step))])
    g.room('r', [(o, 16 * (i % 40), 16 * (i // 40), 100000 + i) for i in range(count)]); return g.build()
arith = game([('pushi', 1), put('a', 'i')], loop(1000, [gt('a'), ('push.d', 1.01), ('mul', 'd', 'v'), lo('i'), ('add', 'v', 'v'), ('push.d', 0.5), ('mul', 'd', 'v'), put('a')], 0), 1)
arrays = game(loop(256, [lo('i'), *S, lo('i'), ('conv', 'v', 'i'), ('pop', 'self', 't', 'arr')], 0), loop(256, [*S, lo('i'), ('conv', 'v', 'i'), ('dup', 'i', 1), ('push.v', 'self', 't', 'arr'), ('pushi', 1), ('add', 'i', 'v'), ('pop', 'self', 't', 'arr', 'v', 'i')], 0), 1)
calls = game([('pushi', 0), put('a', 'i')], loop(200, [lo('i'), gt('a'), ('call', 'scr_mix', 2), put('a')], 0), 1,
    [('scr_mix', [('push.v', 'builtin', 'argument0'), ('push.v', 'builtin', 'argument1'), ('add', 'v', 'v'), ('push.d', 0.5), ('mul', 'd', 'v'), ('ret', 'v')])])
# 100 enemies: gravity, floor and wall checks, a timer, a small state choice, animation. Like ordinary platform-game code.
enemy = [gt('vsp'), ('push.d', 0.25), ('add', 'd', 'v'), put('vsp'), *I(6), *I(-6), gt('vsp'), ('call', 'clamp', 3), put('vsp'),
    gt('x'), gt('hsp'), ('add', 'v', 'v'), put('x'), gt('y'), gt('vsp'), ('add', 'v', 'v'), put('y'),
    gt('y'), ('pushi', 200), ('cmp', '>', 'i', 'v'), ('bf', 'air'), ('pushi', 200), put('y', 'i'), ('pushi', 0), put('vsp', 'i'), ('label', 'air'),
    gt('x'), ('pushi', 0), ('cmp', '<', 'i', 'v'), ('bt', 'turn'), gt('x'), ('push.v', 'builtin', 'room_width'), ('cmp', '>', 'v', 'v'), ('b', 'have'), ('label', 'turn'), ('pushi', 1), ('conv', 'i', 'b'), ('label', 'have'), ('bf', 'noturn'), gt('hsp'), ('neg', 'v'), put('hsp'), ('label', 'noturn'),
    gt('timer'), ('pushi', 1), ('sub', 'i', 'v'), put('timer'), gt('timer'), ('pushi', 0), ('cmp', '<=', 'i', 'v'), ('bf', 'wait'), ('pushi', 60), put('timer', 'i'), ('pushi', 1), gt('state'), ('sub', 'v', 'i'), put('state'), ('label', 'wait'),
    gt('state'), ('dup', 'v', 0), ('pushi', 0), ('cmp', '==', 'i', 'v'), ('bt', 's0'), ('dup', 'v', 0), ('pushi', 1), ('cmp', '==', 'i', 'v'), ('bt', 's1'), ('b', 'send'), ('label', 's0'), ('push.d', 0.1), put('image_speed', 'd'), ('b', 'send'), ('label', 's1'), ('push.d', 0.2), put('image_speed', 'd'), ('b', 'send'), ('label', 'send'), ('popz', 'v'),
    gt('hsp'), ('call', 'sign', 1), put('image_xscale'), *I(0), gt('x'), ('call', 'max', 2), lput('q')]
platform = game([('pushi', 0), put('vsp', 'i'), ('push.d', 1.5), put('hsp', 'd'), gt('id'), ('pushi', 60), ('mod', 'i', 'v'), put('timer'), ('pushi', 0), put('state', 'i')], enemy, 100)
idle = game([('pushi', 1), put('a', 'i')], [('exit', 'i')], 100)
g = Game(); g.room('r', ccode=g.code('start', [('exit', 'i')])); empty = g.build()
# text = "score: " + string(n) for 200 numbers, half of them with decimals: 400 strings of garbage a frame
gc = game([('pushi', 0), put('n', 'i')], loop(200, [gt('n'), ('push.d', 0.5), ('add', 'd', 'v'), put('n'), gt('n'), ('call', 'string', 1), ('push.s', 'score: '), ('add', 'v', 's'), put('text')], 0), 1)

def make_stress(types=32, each=3, nvar=24, scripts=96, solids=60):
    """Fills the data cache: every type has its own code and 24 variables per instance, instances are mixed by type,
    96 different scripts are called, and every eighth type loops over all solids."""
    g = Game(); insts = []
    for k in range(scripts):
        c = []
        for j in range(6): c += [('push.v', 'builtin', 'argument0'), ('pushi', k + j), ('add', 'i', 'v'), ('push.d', 0.5 + k / 512), ('mul', 'd', 'v'), lput('t%d' % ((k + j) % 7))]
        g.scripts.append(('scr%d' % k, g.code('gml_Script_scr%d' % k, [*c, lo('t%d' % (k % 7)), ('ret', 'v')])))
    solid = g.obj('solid', [(0, 0, g.code('solid', [('pushi', 0), put('hit', 'i')]))])
    for k in range(types):
        nm = lambda v: 'v%d_%d' % (k % 6, (v * 7 + k) % nvar); step = []
        for v in range(6): step += [gt(nm(v)), ('push.d', 0.25 * (k + 1)), ('add', 'd', 'v'), put(nm(v)), gt(nm(v)), ('pushi', 200 + k), ('cmp', '>', 'i', 'v'), ('bf', 'a%d' % v), ('pushi', 0), put(nm(v), 'i'), ('label', 'a%d' % v)]
        for c in range(3): step += [gt(nm(c)), ('call', 'scr%d' % ((k * 2 + c * 31) % scripts), 1), put(nm(c))]
        if k % 8 == 0: step += [('pushi', solid), ('pushenv', 'w1'), ('label', 'w0'), gt('x'), ('push.v', 'other', 'x'), ('cmp', '>', 'v', 'v'), ('bf', 'w1'), gt('hit'), ('pushi', 1), ('add', 'i', 'v'), put('hit'), ('label', 'w1'), ('popenv', 'w0')]
        create = [x for v in range(nvar) for x in (('pushi', v), put('v%d_%d' % (k % 6, v), 'i'))]
        draw = [gt('x'), ('pushi', 4), ('sub', 'i', 'v'), lput('left'), gt('y'), ('pushi', 4), ('sub', 'i', 'v'), lput('top')]
        g.obj('o%d' % k, [(0, 0, g.code('c%d' % k, create)), (3, 0, g.code('s%d' % k, step)), (8, 0, g.code('d%d' % k, draw))])
    for r in range(each): insts += [(solid + 1 + k, 16 * k, 16 * r, 100000 + len(insts) + k) for k in range(types)]
    insts += [(solid, 16 * (j % 40), 200, 100000 + len(insts) + j) for j in range(solids)]
    g.room('r', insts); return g.build()
stress = make_stress()
if __name__ == '__main__':
    with open(sys.argv[1], 'w', newline='\n') as f:
        f.write('/* made by tests/bench_games.py */\n#include <stdint.h>\n')
        all_games = (('empty', empty), ('idle', idle), ('arith', arith), ('arrays', arrays), ('calls', calls), ('platform', platform), ('stress', stress), ('gc', gc))
        f.write('#define GAMES %s\n' % ' '.join('GAME(%s)' % n for n, b in all_games))
        for n, b in all_games:
            f.write('static const uint8_t game_%s[%d] __attribute__((aligned(8))) = {%s};\n' % (n, len(b), ','.join(map(str, b))))
            open(os.path.join(os.path.dirname(sys.argv[1]) or '.', n + '.win'), 'wb').write(b)
