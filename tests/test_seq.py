"""Sequences and animation curves. Pictures and numbers are worked out here from docs/sequence-notes.md and compared with the runtime's output."""
import math, os, random, re, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game; import minigml; from minigml import gml, ast
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1'); B = os.path.join(os.path.dirname(__file__), '..', 'build'); TMP = tempfile.mkdtemp(); W, H = 64, 48
RED, GREEN, BLUE, WHITE, BACK = (248, 0, 0), (0, 252, 0), (0, 0, 248), (248, 252, 248), (16, 32, 48)
q = lambda c: ((c[0] >> 3) * 255 // 31, (c[1] >> 2) * 255 // 63, (c[2] >> 3) * 255 // 31); gmcol = lambda c, a=255: c[0] | c[1] << 8 | c[2] << 16 | a << 24
# the page: four 8 x 8 squares. Sprite 0: 8 x 8 white; 1: the four colours as frames, one frame a step; 2: 8 x 4 red, origin in the middle; 3: green, origin (2, 1)
PAGE = (32, 8, b''.join(bytes((*(RED, GREEN, BLUE, (255, 255, 255))[x // 8], 255)) for y in range(8) for x in range(32)))
_ref = minigml.C.ref
def ref(s, t, load):                            # x.y for a struct x: as GameMaker 2.3 writes it, with -9 after the value
    if isinstance(t, ast.Attribute) and not (isinstance(t.value, ast.Name) and t.value.id == 'g'): s.x(t.value); s.e('pushi', -9); return ('self', t.attr, 'st')
    return _ref(s, t, load)
minigml.C.ref = ref
def T(model, keys=(), subs=(), **x): return dict(model=model, keys=list(keys), subs=list(subs), **x)
def real(prop, *keys, **x): return T('Real', [(k[0], 1, 0, [(c, *(v if isinstance(v, tuple) else (v,))) for c, v in enumerate(k[1:])]) for k in keys], prop=prop, **x)
ROT, ADD, MUL, POS, SCALE, ORG, SPEED, INDEX, GAIN = 8, 9, 10, 14, 15, 16, 17, 18, 5
def spr(i, *subs, at=0, len=100, **x): return T('Graphic', [(at, len, 0, [(0, i)])], subs, **x)
def game(seqs, step='', create='', on=(), curves=(), scripts='', other=(), create2='', draw='', end=''):
    g = Game(True); g.pages.append(PAGE); g.tpags += [(x, 0, 8, h, 0, 0, 8, h, 8, h, 0) for x, h in ((0, 8), (8, 8), (16, 8), (24, 8), (0, 4))]; g.seqs = list(seqs); g.curves = list(curves)
    g.sprite('white', 8, 8, [3]); g.sprite('four', 8, 8, [0, 1, 2, 3]); g.sprite('flat', 8, 4, [4], 4, 2); g.sprite('green', 8, 8, [1], 2, 1)
    for name, src in dict(scripts or {}).items(): g.scripts.append((name, g.code('gml_Script_' + name, gml(src))))
    g.code('nothing', gml('_a = 1')); ev = [(t, s, g.code('e%d_%d' % (t, s), gml(src))) for t, s, src in ((0, 0, create), (3, 0, step), (3, 2, end), (7, 76, create2), (8, 0, draw)) if src]
    g.obj('o', ev); g.obj('helper', [(t, s, g.code('h%d_%d' % (t, s), gml(src))) for t, s, src in other], sprite=2)
    g.roomx['r'] = dict(size=(W, H), layers=[('inst', 1, 2, 0, 0, 0, 0, 0, 1, [100000]), ('assets', 2, 3, 100, 0, 0, 0, 0, 1, dict(seqs=list(on))), ('front', 3, 3, 50, 0, 0, 0, 0, 1, []), ('colour', 6, 1, 400, 0, 0, 0, 0, 1, (1, 0, -1, 0, 0, 0, gmcol(BACK), 0, 0, 0))])
    g.room('r', [(0, 0, 0, 100000)]); return g
def place(i, x, y, xs=1, ys=1, col=0xFFFFFFFF, speed=1, head=0, rot=0): return ('q', i, x, y, xs, ys, col, speed, 1, head, rot)

class Pic:
    def __init__(s): s.p = [q(BACK)] * (W * H)
    def rect(s, x, y, w, h, c):
        for j in range(max(0, y), min(H, y + h)):
            for i in range(max(0, x), min(W, x + w)): s.p[j*W+i] = q(c)
        return s
    def turned(s, ax, ay, bx, by, cx, cy, w, h, c):         # w x h picture whose corner is at c, with the picture's x axis along a and its y axis along b
        det = ax * by - ay * bx
        for j in range(H):
            for i in range(W):
                X, Y = i + .5 - cx, j + .5 - cy; u, v = (X * by - Y * bx) / det, (Y * ax - X * ay) / det
                if 0 <= u < w and 0 <= v < h: s.p[j*W+i] = q(c)
        return s
cases = []
def pic(name, g, frames, p, slack=0): cases.append((name, g.build(), frames, p, None, slack))
def says(name, g, frames, lines): cases.append((name, g.build(), frames, None, [str(x) for x in lines], 0))

# ---------- playing and drawing. Speed 60 at 60 frames a second: after frame n the head is at n ----------
move = lambda *more, **x: [dict(name='a', len=20, tracks=[spr(0, real(POS, (0, 0, 0), (10, 20, 10)), *more)], **x)]
pic('from the room, moving', game(move(), on=[place(0, 10, 5)]), 4, Pic().rect(18, 9, 8, 8, WHITE))
pic('new layout with a width and a height', game(move(size=(1366, 768)), on=[place(0, 10, 5)]), 4, Pic().rect(18, 9, 8, 8, WHITE))
pic('without in-between values', game([dict(name='a', len=20, tracks=[spr(0, real(POS, (0, 0, 0), (3, 20, 10), (6, 1, 1), lerp=0))])], on=[place(0, 10, 5)]), 5, Pic().rect(30, 15, 8, 8, WHITE))
pic('half speed, starting at 4', game(move(), on=[place(0, 10, 5, speed=.5, head=4)]), 4, Pic().rect(22, 11, 8, 8, WHITE))
pic('30 frames a second', game(move(speed=30), on=[place(0, 10, 5)]), 8, Pic().rect(18, 9, 8, 8, WHITE))
pic('2 per game frame', game(move(speed=2, unit=1), on=[place(0, 10, 5)]), 2, Pic().rect(18, 9, 8, 8, WHITE))
pic('played once: stays at the end', game(move(), on=[place(0, 10, 5)]), 40, Pic().rect(30, 15, 8, 8, WHITE))
loop = [dict(name='a', len=10, mode=1, tracks=[spr(0, real(POS, (0, 0, 0), (10, 20, 10)))])]
def leave(pers):                                # room r, five frames in another room (with the same sequence), and back
    g = game(move(), create='n = 0\nq = layer_sequence_create("front", 0, 0, 0)', step='n += 1\nshow_debug_message(layer_sequence_get_headpos(q))\nif n == 3: room_goto(1)', on=[place(0, 10, 5)]); g.pers |= {'r'} if pers else set()
    g.obj('w', [(0, 0, g.code('wc', gml('n = 0'))), (3, 0, g.code('ws', gml('n += 1\nif n == 5: room_goto(0)')))]); g.roomx['r2'] = dict(size=(W, H), layers=[('inst', 11, 2, 0, 0, 0, 0, 0, 1, [100001]), ('assets', 12, 3, 100, 0, 0, 0, 0, 1, dict(seqs=[place(0, 0, 0)]))]); g.room('r2', [(2, 0, 0, 100001)]); return g
says('a persistent room keeps its sequences', leave(1), 12, [1, 2, 3, 4, 5, 6, 7])
says('another room starts them again', leave(0), 11, [1, 2, 3, 1, 2, 3])
pic('loop', game(loop, on=[place(0, 10, 5)]), 13, Pic().rect(16, 8, 8, 8, WHITE))
pic('back and forth', game([dict(loop[0], mode=2)], on=[place(0, 10, 5)]), 13, Pic().rect(24, 12, 8, 8, WHITE))
pic('back and forth, forward again', game([dict(loop[0], mode=2)], on=[place(0, 10, 5)]), 23, Pic().rect(16, 8, 8, 8, WHITE))
pic('key that begins later and ends', game([dict(name='a', len=20, tracks=[spr(0, at=5, len=3), spr(3, real(POS, (0, 20, 0)), at=2, len=4)])], on=[place(0, 10, 5)]), 6, Pic().rect(10, 5, 8, 8, WHITE))
pic('stretched key', game([dict(name='a', len=20, tracks=[T('Graphic', [(0, 1, 1, [(0, 0)]), (8, 1, 0, [(0, 3)])])])], on=[place(0, 10, 5)]), 7, Pic().rect(10, 5, 8, 8, WHITE))
# element scale 2, 3 and sequence origin (4, 2), sprite origin (2, 1), track scale 2, 1: corner = 20 + 2 * (5 - 2*2 - 4), 20 + 3 * (6 - 1 - 2)
pic('scales and origins', game([dict(name='a', len=20, ox=4, oy=2, tracks=[spr(3, real(POS, (0, 5, 6)), real(SCALE, (0, 2, 1)))])], on=[place(0, 20, 20, 2, 3)]), 1, Pic().rect(14, 29, 32, 24, GREEN))
pic('mirrored', game([dict(name='a', len=20, tracks=[spr(3, real(SCALE, (0, -1, 1)))])], on=[place(0, 20, 20)]), 1, Pic().rect(14, 19, 8, 8, GREEN))
pic('origin track', game([dict(name='a', len=20, tracks=[spr(0, real(ORG, (0, 4, 8)))])], on=[place(0, 20, 20)]), 1, Pic().rect(16, 12, 8, 8, WHITE))
# 90 degrees to the left: the picture's x axis goes up, its y axis to the right. Flat red sprite 8 x 4, origin (4, 2): covers 2 left and right, 4 up and down
pic('turned track', game([dict(name='a', len=20, tracks=[spr(2, real(ROT, (0, 90)))])], on=[place(0, 30, 20)]), 1, Pic().rect(28, 16, 4, 8, RED))
pic('turned element', game([dict(name='a', len=20, tracks=[spr(2, real(POS, (0, 10, 0)))])], on=[place(0, 30, 30, rot=90)]), 1, Pic().rect(28, 16, 4, 8, RED))
a = math.radians(30); C, S = math.cos(a), math.sin(a)       # a group turned 30 degrees holding a sprite moved by (12, 4) and turned another 15
a2 = math.radians(45); C2, S2 = math.cos(a2), math.sin(a2); X, Y = 25 + C * 12 + S * 4, 25 - S * 12 + C * 4; X -= C2 * 4 + S2 * 2; Y -= -S2 * 4 + C2 * 2
pic('group with a turned child', game([dict(name='a', len=20, tracks=[T('Group', [], [real(ROT, (0, 30)), spr(2, real(POS, (0, 12, 4)), real(ROT, (0, 15)))])])], on=[place(0, 25, 25)]), 1, Pic().turned(C2, -S2, S2, C2, X, Y, 8, 4, RED), 3)
kid = lambda tr: game([dict(name='a', len=20, tracks=[spr(3, real(POS, (0, 10, 10)), real(ORG, (0, 3, 3)), spr(0, real(POS, (0, 20, 5))), traits=tr)])], on=[place(0, 10, 0)])
pic('child: the origin of its parent does not count', kid(0), 1, Pic().rect(15, 6, 8, 8, GREEN).rect(40, 15, 8, 8, WHITE))
pic('child of a track with the ignore-origin mark', kid(1), 1, Pic().rect(15, 6, 8, 8, GREEN).rect(35, 11, 8, 8, WHITE))
pic('tracks are drawn first to last', game([dict(name='a', len=20, tracks=[spr(0), spr(3, real(POS, (0, 4, 4)))])], on=[place(0, 10, 10)]), 1, Pic().rect(10, 10, 8, 8, WHITE).rect(12, 13, 8, 8, GREEN))
pic('creation track only fills what is missing', game([dict(name='a', len=20, tracks=[spr(0, real(POS, (0, 9, 9)), real(POS, (0, 30, 30), create=1), real(SCALE, (0, 2, 2), create=1))])], on=[place(0, 0, 0)]), 1, Pic().rect(9, 9, 16, 16, WHITE))
four = lambda *subs, **x: game([dict(name='a', len=100, tracks=[spr(1, *subs)], **x)], on=[place(0, 10, 5)])
pic('frames of a sprite', four(), 6, Pic().rect(10, 5, 8, 8, BLUE))                          # head 6, 1 frame a step: 6 mod 4 = 2
pic('frames of a sprite in a slow sequence', four(speed=30), 6, Pic().rect(10, 5, 8, 8, BLUE))      # still one frame a step
pic('image_index track', four(real(INDEX, (0, 1))), 6, Pic().rect(10, 5, 8, 8, GREEN)); pic('image_speed track', four(real(SPEED, (0, .5))), 6, Pic().rect(10, 5, 8, 8, (248, 252, 248)))
col = lambda prop, *keys, **x: T('Colour', [(k, 1, 0, [(0, c)]) for k, c in keys], prop=prop, **x)
pic('colour track', game([dict(name='a', len=20, tracks=[spr(0, col(MUL, (0, gmcol((0, 0, 0))), (10, gmcol((248, 124, 0)))))])], on=[place(0, 10, 5)]), 5, Pic().rect(10, 5, 8, 8, (124, 62, 0)))
pic('colours of group, track and element', game([dict(name='a', len=20, tracks=[T('Group', [], [col(MUL, (0, gmcol((255, 128, 255)))), spr(0, col(MUL, (0, gmcol((255, 255, 128)))))])])], on=[place(0, 10, 5, col=gmcol((128, 255, 255)))]), 1, Pic().rect(10, 5, 8, 8, (128, 128, 128)))
pic('see-through', game([dict(name='a', len=20, tracks=[spr(0, col(MUL, (0, gmcol((255, 255, 255), 0))))])], on=[place(0, 10, 5)]), 1, Pic())
inner = dict(name='in', len=10, mode=1, ox=1, oy=2, tracks=[spr(3, real(POS, (0, 0, 0), (10, 10, 0)))])
# the outer key starts at 3, so at 15 the inner head is 12 = 2: x = 20 + 8 - 1 + 2 - 2 (sprite origin)
nest = [dict(name='out', len=50, tracks=[T('Sequence', [(3, 40, 0, [(0, 1)])], [real(POS, (0, 8, 6))])]), inner]
pic('sequence in a sequence', game(nest, on=[place(0, 20, 20)]), 15, Pic().rect(27, 23, 8, 8, GREEN))
pic('sequence at another speed in a sequence', game([nest[0], dict(inner, speed=30)], on=[place(0, 20, 20)]), 15, Pic().rect(31, 23, 8, 8, GREEN))
pic('a sequence that holds itself', game([dict(name='a', len=9, tracks=[spr(0), T('Sequence', [(0, 9, 0, [(0, 0)])] * 9, [real(POS, (0, 40, 0))])] * 3)], on=[place(0, 50, 5)]), 2, Pic().rect(50, 5, 8, 8, WHITE))
pic('mask group: the subject is drawn, the mask is not', game([dict(name='a', len=9, tracks=[T('ClipMask', [], [T('Group', [], [spr(3)], prop=12), T('Group', [], [spr(0)], prop=13)])])], on=[place(0, 10, 5)]), 1, Pic().rect(10, 5, 8, 8, WHITE))
order = game(move(), create='layer_sequence_create("front", 30, 20, 0)\nlayer_x("front", 5)'); order.roomx['r']['layers'][1] = ('assets', 2, 3, 20, 0, 0, 0, 0, 1, [('s', 3, 43, 26, 1, 1, 0xFFFFFFFF, 0, 0, 0, 0)])
pic('layer order and layer position', order, 1, Pic().rect(37, 21, 8, 8, WHITE).rect(41, 25, 8, 8, GREEN))
text = game([dict(name='a', len=20, tracks=[T('Text', [(0, 9, 0, [(0, 'AB', 0, 0, 0)])])])], on=[place(0, 10, 5)]); text.fonts.append(('f', 1, [(65, 0, 0, 5, 7, 6, 0), (66, 0, 0, 4, 7, 7, 1)]))
pic('text', text, 1, Pic().rect(10, 5, 5, 7, GREEN).rect(17, 5, 4, 7, GREEN))
text = game([dict(name='a', len=20, tracks=[T('Text', [(0, 9, 0, [(0, 'AB', 0, 2, 0, 0, 0)])])])], on=[place(0, 30, 5)]); text.fonts.append(('f', 1, [(65, 0, 0, 5, 7, 6, 0), (66, 0, 0, 4, 7, 7, 1)]))
pic('text, newer layout, to the right', text, 1, Pic().rect(17, 5, 5, 7, GREEN).rect(24, 5, 4, 7, GREEN))
# curves in tracks: x follows a line from 0 to 30 over the 10 frames of the key, y an ACRV curve
line = [('x', 0, 1, [(0, 0), (1, 30)])]
pic('curves in keys', game([dict(name='a', len=20, tracks=[spr(0, T('Real', [(0, 10, 0, [(0, 99, line), (1, 99, 0)])], prop=POS, own=[('c', line)]))])], curves=[('c', [('a', 0, 1, [(0, 0), (.5, 20), (1, 0)])])], on=[place(0, 5, 5)]), 4, Pic().rect(17, 21, 8, 8, WHITE))
pic('colour curve', game([dict(name='a', len=20, tracks=[spr(0, T('Colour', [(0, 10, 0, [(0, 0, [(n, 0, 1, [(0, v), (1, w)]) for n, v, w in (('a', 1, 1), ('r', 0, 1), ('g', 1, 1), ('b', 0, 0))])])], prop=MUL))])], on=[place(0, 5, 5)]), 5, Pic().rect(5, 5, 8, 8, (128, 255, 0)))

# ---------- instances ----------
inst = lambda *subs, at=0, len=100, **x: T('Instance', [(at, len, 0, [(0, 1)])], subs, **x)
pic('instance in a sequence', game([dict(name='a', len=50, tracks=[spr(0), inst(real(POS, (0, 0, 0), (10, 20, 10)), real(ROT, (0, 90))), spr(3, real(POS, (0, 12, 6)))])], on=[place(0, 10, 10)]), 5, Pic().rect(10, 10, 8, 8, WHITE).rect(18, 11, 4, 8, RED).rect(20, 15, 8, 8, GREEN))
pic('instance before its key', game([dict(name='a', len=50, tracks=[inst(at=9)])], on=[place(0, 10, 10)]), 5, Pic())
says('instance variables', game([dict(name='a', len=50, tracks=[inst(real(POS, (0, 0, 0), (10, 20, 10)), real(SCALE, (0, 2, -1)))])], on=[place(0, 10, 10)], step='''
n = n + 1
show_debug_message(instance_number(1))
with instance_find(1, 0): show_debug_message(x); show_debug_message(y); show_debug_message(image_xscale); show_debug_message(image_yscale); show_debug_message(in_sequence); show_debug_message(layer)
if n == 2: layer_sequence_pause(sequence_instance_of)
show_debug_message(in_sequence)''', create='''
n = 0
_i = layer_sequence_create("front", 0, 0, 0)
sequence_instance_of = _i
layer_sequence_destroy(_i)''', other=[(0, 0, 'show_debug_message("made")'), (1, 0, 'show_debug_message("gone")')]), 2, ['made', 1, 12, 11, 2, -1, 1, 2, 0, 1, 14, 12, 2, -1, 1, 2, 0])
says('life of an instance', game([dict(name='a', len=50, tracks=[inst()])], create='n = 0\nq = layer_sequence_create("front", 5, 6, 0)', step='''
n = n + 1
if n == 2: layer_sequence_pause(q)
if n > 1 and n < 5:
    with 1: show_debug_message(in_sequence)
if n == 3: layer_sequence_destroy(q)
show_debug_message(instance_exists(1) + 10)''', other=[(12, 0, 'show_debug_message("gone")')]), 4, [11, 1, 11, 0, 11, 'gone', 10])
says('another instance in its place', game([dict(name='a', len=50, tracks=[inst(real(POS, (0, 7, 8)))])], create='''
n = 0
h = instance_create_depth(1, 2, 0, 1)
q = layer_sequence_create("front", 5, 6, 0)
sequence_instance_override_object(layer_sequence_get_instance(q), 1, h)''', step='''
n = n + 1
show_debug_message(instance_number(1))
show_debug_message(h.x + h.y)
if n == 2: layer_sequence_destroy(q)
if n == 3: show_debug_message(h.in_sequence)'''), 3, [1, 26, 1, 26, 1, 26, 0])

# ---------- functions ----------
says('playing and asking', game([dict(name='walk', len=10, tracks=[spr(0)]), dict(name='two', len=7, mode=2, ox=3, oy=4, vol=.5, speed=30)], create='n = 0\nq = layer_sequence_create("front", 5, 6, 0)', step='''
n = n + 1
show_debug_message(layer_sequence_get_headpos(q))
if n == 1:
    show_debug_message(layer_sequence_exists("front", q)); show_debug_message(layer_sequence_exists("inst", q)); show_debug_message(layer_sequence_exists("front", 5)); show_debug_message(layer_sequence_get_x(q) + layer_sequence_get_y(q)); show_debug_message(layer_sequence_get_length(q)); show_debug_message(layer_sequence_is_paused(q))
    layer_sequence_headpos(q, 8); layer_sequence_angle(q, 45); layer_sequence_xscale(q, 3); show_debug_message(layer_sequence_get_angle(q) + layer_sequence_get_xscale(q)); layer_sequence_speedscale(q, 0.5)
if n == 2: layer_sequence_pause(q); show_debug_message(layer_sequence_is_paused(q))
if n == 3: layer_sequence_play(q); layer_sequence_speedscale(q, 2)
if n == 5: show_debug_message(layer_sequence_is_finished(q)); layer_sequence_play(q); layer_sequence_headdir(q, -4)
if n == 7: show_debug_message(layer_sequence_is_finished(q)); show_debug_message(layer_sequence_get_headdir(q)); layer_sequence_play(q); show_debug_message(layer_sequence_get_headpos(q))
if n == 8:
    layer_sequence_headpos(q, 99); show_debug_message(layer_sequence_get_headpos(q)); layer_sequence_destroy(q); show_debug_message(layer_sequence_exists("front", q)); show_debug_message(layer_sequence_get_headpos(q)); show_debug_message(layer_sequence_create("front", 0, 0, 9)); show_debug_message(layer_sequence_create("none", 0, 0, 0))
    show_debug_message(sequence_exists(1)); show_debug_message(sequence_exists(2)); _s = sequence_get(1); show_debug_message(_s.name); show_debug_message(_s.length + _s.loopmode * 100 + _s.xorigin * 1000 + _s.yorigin * 10000); show_debug_message(_s.playbackSpeed); show_debug_message(_s.volume)'''), 8,
    [1, 1, 0, 0, 11, 10, 0, 48, '8.50', 1, '8.50', 10, 10, 1, 0, 0, 1, -1, 9, 7, 10, 0, -1, -1, -1, 1, 0, 'two', 43207, 30, '0.50'])
says('structs', game(loop + [dict(name='b', len=5)], on=[], create='n = 0\nq = layer_sequence_create("front", 5, 6, 0)\ni = layer_sequence_get_instance(q)', step='''
n = n + 1
show_debug_message(i.headPosition)
if n == 1: show_debug_message(i.elementID == q); show_debug_message(i.sequence.name); show_debug_message(i.sequence == sequence_get(0)); show_debug_message(i.paused); i.headPosition = 6; i.speedScale = 2; show_debug_message(layer_sequence_get_headpos(q))
if n == 2: i.headDirection = -1
if n == 3: _s = i.sequence; _s.loopmode = 0; _s.playbackSpeed = 300
if n == 4: show_debug_message(i.finished); show_debug_message(layer_sequence_is_finished(q)); i.sequence = sequence_get(1); show_debug_message(layer_sequence_get_length(q))'''), 4, [1, 1, 'a', 1, 0, 6, 8, 6, 0, 1, 1, 10])
says('messages', game([dict(name='a', len=4, mode=1, msgs=[(0, ['zero']), (2, ['two', 'again']), (3, ['three'])], moments=[(1, ['hit'])], tracks=[T('Sequence', [(1, 2, 0, [(0, 1)])])]), dict(name='b', len=2, msgs=[(0, ['inner'])])], create='q = layer_sequence_create("front", 5, 6, 0)', step='show_debug_message("step")',
    create2='show_debug_message(ds_map_find_value(event_data, "message"))\nif ds_map_find_value(event_data, "event_type") != "sequence event" or ds_map_find_value(event_data, "element_id") != q: show_debug_message("wrong")', scripts=dict(hit='show_debug_message("moment")\nshow_debug_message(headPosition)')), 5,
    ['zero', 'step', 'inner', 'moment', 2, 'step', 'two', 'again', 'step', 'three', 'step', 'zero', 'step'])
says('messages back and forth', game([dict(name='a', len=3, mode=2, msgs=[(k, [str(k)]) for k in range(3)])], on=[place(0, 0, 0)], step='show_debug_message("-")', create2='show_debug_message(ds_map_find_value(event_data, "message"))'), 7, ['0', '-', '1', '-', '2', '-', '2', '-', '1', '-', '0', '-', '0', '-'])
def wav(n): import struct; return b'RIFF' + struct.pack('<I', 36 + n * 2) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, 8000, 16000, 2, 16) + b'data' + struct.pack('<I', n * 2) + bytes(n * 2)
g = game([dict(name='a', len=20, vol=.5, tracks=[T('Audio', [(2, 3, 0, [(0, 0, 1)])], [real(GAIN, (0, .5))])])], on=[place(0, 0, 0)], step='show_debug_message(audio_is_playing(0))'); g.sounds.append(('s', wav(80000))); says('sound', g, 6, [0, 1, 1, 1, 0, 0])
g = game([dict(name='a', len=4, mode=1, tracks=[T('Audio', [(1, 3, 0, [(0, 0, 0)])])])], create='q = layer_sequence_create("front", 5, 6, 0)\nn = 0', step='n = n + 1\nshow_debug_message(audio_is_playing(0))\nif n == 6: layer_sequence_pause(q)\nif n == 7: layer_sequence_play(q)\nif n == 8: layer_sequence_destroy(q)'); g.sounds.append(('s', wav(80000))); says('sound in a loop, paused, removed', g, 9, [1, 1, 1, 0, 1, 1, 0, 1, 0])
# memory: structs held only by the module must live through many collections
says('memory cleaning', game(loop, curves=[('c', line)], create='q = layer_sequence_create("front", 5, 6, 0)\n_s = layer_sequence_get_instance(q)\n_s.extra = string_upper("keep")\n_c = animcurve_get(0)\n_c.extra = string_upper("this")\nn = 0', step='''
_i = 0
while _i < 3000: _s = array_create(20, 0); _i = _i + 1
n = n + 1
if n == 12: _s = layer_sequence_get_instance(q); show_debug_message(_s.extra); _s = animcurve_get(0); show_debug_message(_s.extra); show_debug_message(_s.name)'''), 12, ['KEEP', 'THIS', 'c'])

# ---------- curves on their own. The curve is cut into straight pieces: 'iterations' of them for a smooth one, twice that for a Bezier one ----------
def pieces(ty, it, pts):
    r = []
    if ty == 0: return [(p[0], p[1]) for p in pts]
    if ty == 2:
        for a, b in zip(pts, pts[1:]):
            c = [(a[0], a[1]), (a[0] + a[4], a[1] + a[5]), (b[0] + b[2], b[1] + b[3]), (b[0], b[1])]
            for k in range(2 * it): t = k / (2 * it); r.append(tuple(sum(math.comb(3, i) * (1-t)**(3-i) * t**i * c[i][d] for i in range(4)) for d in (0, 1)))
        return r + [pts[-1][:2]]
    lo, hi = min(p[1] for p in pts), max(p[1] for p in pts); sc = hi - lo if hi - lo > 1 else 1; P = [(p[0], (p[1] - lo) / sc) for p in pts]; P = [P[0]] + P + [P[-1]]
    for i in range(len(P) - 3):                 # Barry and Goldman's pyramid, knots by the square root of the distance; 0.1 for points that coincide
        q4 = P[i:i+4]; t = [0]
        for a, b in zip(q4, q4[1:]): t.append(t[-1] + (math.sqrt(math.dist(a, b)) or .1))
        for k in range(it):
            T_ = t[1] + (t[2] - t[1]) * k / it; l = [list(p) for p in q4]
            mix = lambda a, b, ta, tb: [((tb - T_) * u + (T_ - ta) * v) / (tb - ta) for u, v in zip(a, b)]
            A = [mix(l[j], l[j+1], t[j], t[j+1]) for j in range(3)]; B_ = [mix(A[j], A[j+1], t[j], t[j+2]) for j in range(2)]; x, y = mix(B_[0], B_[1], t[1], t[2]); r.append((x, y * sc + lo))
    return r + [pts[-1][:2]]
def look(ps, x):
    x = min(1, max(0, x))
    if x <= ps[0][0]: return ps[0][1]
    for a, b in zip(ps, ps[1:]):
        if a[0] <= x < b[0]: return a[1] + (b[1] - a[1]) * (x - a[0]) / (b[0] - a[0])
    return ps[-1][1]
CH = [('line', 0, 1, [(0, 1), (.25, 3), (1, -2)]), ('smooth', 1, 8, [(0, 0), (.3, 10), (.6, 4), (1, 20)]), ('small', 1, 5, [(.1, .2), (.5, .9), (.9, .3)]), ('bezier', 2, 6, [(0, 0, 0, 0, .2, 5), (.5, 8, -.1, 3, .1, -3), (1, 1, -.3, 0, 0, 0)]), ('one', 0, 1, [(.5, 7)]), ('none', 0, 1, [])]
XS = [-1, 0, .07, .13, .25, .31, .5, .55, .66, .8, .97, 1, 3]; want, src = [], ''
for i, c in enumerate(CH):
    for x in XS: want.append(round(look(pieces(*c[1:]), x) * 1000) if c[3] else 0); src += '_c = animcurve_get_channel(1, %d)\nshow_debug_message(round(animcurve_channel_evaluate(_c, %r) * 1000))\n' % (i, float(x))
cases.append(('curves', game([], curves=[('zero', line), ('all', CH)], create=src).build(), 1, None, want, 1))
says('curve structs', game([], curves=[('zero', line), ('all', CH)], create='''
_c = animcurve_get(1); show_debug_message(_c.name); show_debug_message(animcurve_exists(1)); show_debug_message(animcurve_exists(2)); show_debug_message(animcurve_exists(_c)); show_debug_message(animcurve_get(7)); show_debug_message(animcurve_get_channel_index(_c, "small")); show_debug_message(animcurve_get_channel_index(1, "nope")); show_debug_message(animcurve_get_channel(1, 99))
_h = animcurve_get_channel(_c, "smooth"); show_debug_message(_h.name); show_debug_message(_h.type); show_debug_message(_h.iterations); show_debug_message(array_length(_h.points)); _p = _h.points; _q = _p[1]; show_debug_message(_q.value); show_debug_message(_q.posx)
_n = animcurve_channel_new(); _n.points = _p; show_debug_message(animcurve_channel_evaluate(_n, 0.15)); _n.type = 1; _n.iterations = 1; show_debug_message(animcurve_channel_evaluate(_n, 0.15))'''), 1, ['all', 1, 0, 1, -1, 2, -1, -1, 'smooth', 1, 8, 4, 10, '0.30', 5, 5])

# events that a script puts on the sequence struct
g = game(loop, create='_s = sequence_get(0)\n_s.event_create = 1\nadd(_s)\nn = 0\nq = layer_sequence_create("front", 5, 6, _s)', step='n = n + 1\nshow_debug_message("object")\nif n == 2: layer_sequence_destroy(q)', scripts={'say_' + k: 'show_debug_message("%s")\nshow_debug_message(headPosition)' % k for k in ('create', 'begin', 'step', 'end', 'destroy')})
add = []
for var, fn in (('create', 'create'), ('step_begin', 'begin'), ('step', 'step'), ('step_end', 'end'), ('destroy', 'destroy')): add += [('push.fn', 'say_' + fn), ('conv', 'i', 'v'), ('pushi', -16), ('conv', 'e', 'v'), ('call', 'method', 2), ('push.v', 'arg', 'argument0'), ('pushi', -9), ('pop', 'self', 'event_' + var, 'st')]
g.scripts.append(('add', g.code('gml_Script_add', add + [('exit', 'i')])))
says('events of a sequence', g, 3, ['create', 0, 'step', 1, 'object', 'end', 1, 'begin', 1, 'step', 2, 'object', 'destroy', 2, 'object'])

def run(exe, path, *a): return subprocess.run([os.path.join(B, exe), 'run', path, *map(str, a)], capture_output=True, text=True, errors='replace', timeout=60)
def check(a):
    (n, (name, data, frames, p, want, slack)), exe = a; path = os.path.join(TMP, '%s-%d.win' % (exe, n)); out = path + '.ppm'; open(path, 'wb').write(data); r = run(exe, path, frames, 9000000, out)
    if r.returncode or 'missing function' in r.stderr or not os.path.exists(out): return '%s [%s]: %s' % (name, exe, r.stdout[-300:] + r.stderr[-900:])
    if want is not None:
        got = r.stdout.split('\n')[:-1]
        if slack: bad = len(got) != len(want) or [(i, w, g) for i, (w, g) in enumerate(zip(want, got)) if abs(int(g) - w) > slack]
        else: bad = got != want
        return '%s [%s]: wanted %s\n   got %s %s' % (name, exe, want, got, bad if slack else '') if bad else None
    d = open(out, 'rb').read().split(b'\n', 3); assert d[1] == b'%d %d' % (W, H), d[1]; px = d[3]; bad = []
    for i, e in enumerate(p.p):
        c = tuple(px[i*3:i*3+3])
        if any(abs(u - v) > 9 for u, v in zip(c, e)): bad.append((i % W, i // W, e, c))      # 9: one step of a 5-bit colour
    return '%s [%s]: %d wrong pixels, first (x, y, expected, got): %s' % (name, exe, len(bad), bad[:4]) if len(bad) > slack else None
stop = time.time() + float(os.environ.get('SEQ_FUZZ_SECONDS', 12)); victims = [c for c in cases if b'SEQN' in c[1]]
def damaged(seed):
    if time.time() > stop: return 0
    r = random.Random(seed); name, data, frames = victims[seed % len(victims)][:3]; d = bytearray(data); spans = []
    for t in (b'SEQN', b'ACRV'):
        i = d.find(t); n = int.from_bytes(d[i+4:i+8], 'little') if i > 0 else 0
        if n >= 16: spans.append((i + 8, n))
    for _ in range(r.choice((1, 1, 2, 4, 12))):
        o, n = r.choice(spans); k = o + r.randrange(n // 4) * 4; words = (0, 1, 2, 3, 0xFFFFFFFF, 0x7FFFFFFF, 0x7FC00000, 0x7F800000, 0xBF800000, 0x4F000000, n // 4, len(d) - 2, o, k)
        d[k:k+4] = (r.choice(words) if r.random() < .6 else int.from_bytes(d[o+r.randrange(n//4)*4:][:4], 'little') if r.random() < .7 else r.randrange(2**32)).to_bytes(4, 'little')
    path = os.path.join(TMP, 'd%d.win' % seed); open(path, 'wb').write(d)
    try: q_ = run('gmrun-check', path, frames, 300000)
    except subprocess.TimeoutExpired: return 'damaged file %s (%s): too slow' % (path, name)
    if q_.returncode not in (0, 1) or 'Sanitizer' in q_.stderr or 'runtime error' in q_.stderr: return 'damaged file %s (%s): %s' % (path, name, q_.stderr[:1500])
    os.unlink(path); return 1
FUNCS = re.findall(r'\{"([a-z_]+)",', open(os.path.join(os.path.dirname(__file__), '..', 'src', 'seq.c'), encoding='utf8').read().split('bi_seq[]')[1])
def strange(seed):                              # every function with arguments that make no sense: an error is fine, a crash is not
    r = random.Random(seed); g = game([dict(nest[0], tracks=nest[0]['tracks'] + [inst()]), inner], curves=[('c', line)], draw='draw_self()' if seed % 3 else '')
    vals = ['q', 'q', 'q', '_i', '_i', '_s', '_c', '_h', '0', '1', '-1', '-5', '2', '100000', '99999999999.5', '1.5', '"front"', '""', '"a"', '_a', '"nan"']
    lines = ['_a = array_create(3, 0)', '_i = layer_sequence_get_instance(q)', '_s = sequence_get(1)', '_c = animcurve_get(0)', '_h = animcurve_get_channel(0, 0)', '_h.points = _a' if seed % 2 else '_s.length = -4', '_i.sequence = _c' if seed % 5 else '_i.sequence = _s', '_i.headPosition = 99999999999.5' if seed % 7 else '_s.loopmode = 9']
    lines += ['%s(%s)' % (r.choice(FUNCS), ', '.join(r.choice(vals) for _ in range(4))) for _ in range(5)]
    e = g.objects[0]; g.objects[0] = (e[0], [(0, 0, g.code('c', gml('q = layer_sequence_create("front", 1, 2, 0)'))), (3, 0, g.code('s', gml('\n'.join(lines))))], *e[2:])
    path = os.path.join(TMP, 's%d.win' % seed); open(path, 'wb').write(g.build()); q_ = run('gmrun-check', path, 3, 300000)
    return 'strange arguments %s: %s' % (lines, q_.stderr[:1200]) if q_.returncode not in (0, 1) or 'Sanitizer' in q_.stderr or 'runtime error' in q_.stderr else None
if __name__ == '__main__':
    with ThreadPoolExecutor(3) as ex:
        res = list(ex.map(check, [(c, e) for c in enumerate(cases) for e in ('gmrun', 'gmrun32', 'gmrun-check')])); stop = time.time() + float(os.environ.get('SEQ_FUZZ_SECONDS', 12)); fz = list(ex.map(damaged, range(20000))); res += list(ex.map(strange, range(300)))
    bad = [r for r in res if r]; crash = [r for r in fz if isinstance(r, str)]; print('\n'.join(bad + crash[:4]))
    print('%d of %d sequence checks passed\n%d damaged files tried, %d failures' % (len(res) - len(bad), len(res), len([r for r in fz if r]), len(crash))); sys.exit(bool(bad or crash))
