"""Pixel tests for drawing. Each picture is worked out here in plain Python and compared with the runtime's output."""
import math, os, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1'); B = os.path.join(os.path.dirname(__file__), '..', 'build'); TMP = tempfile.mkdtemp(); W, H = 64, 48
col = lambda x, y: (x * 8 + 128 & 255, y * 8 + 64 & 255, (x ^ y) * 8 & 255)          # every pixel of the test page is different
PAGE = (32, 32, b''.join(bytes((*col(x, y), 255 if (x + y) % 5 else 0)) for y in range(32) for x in range(32)))
SOLID = (32, 32, b''.join(bytes((*col(x, y), 255)) for y in range(32) for x in range(32)))
def q(c): r, g, b = c; return ((r >> 3) * 255 // 31, (g >> 2) * 255 // 63, (b >> 3) * 255 // 31)
def gmcol(c): return c[0] | c[1] << 8 | c[2] << 16

class Pic:
    def __init__(s, w=W, h=H, c=(0, 0, 0)): s.w, s.h, s.p = w, h, [q(c)] * (w * h)
    def set(s, x, y, c):
        if 0 <= x < s.w and 0 <= y < s.h: s.p[y * s.w + x] = q(c)
    def rect(s, x0, y0, x1, y1, c): [s.set(x, y, c) for y in range(y0, y1) for x in range(x0, x1)]
    def image(s, page, tp, m):                  # m maps the centre of a target pixel to image coordinates
        sx, sy, sw, sh, tx, ty = tp[:6]
        for y in range(s.h):
            for x in range(s.w):
                u, v = m(x + .5, y + .5); u, v = math.floor(u) - tx, math.floor(v) - ty
                if 0 <= u < sw and 0 <= v < sh:
                    i = ((sy + v) * page[0] + sx + u) * 4
                    if page[2][i+3]: s.set(x, y, page[2][i:i+3])
def sprmap(px, py, ox, oy, xs=1, ys=1, rot=0):
    a = math.radians(rot); c, n = round(math.cos(a), 9), round(math.sin(a), 9)
    return lambda x, y: (((x - px) * c - (y - py) * n) / xs + ox, ((x - px) * n + (y - py) * c) / ys + oy)

V = lambda x: [('push.d', float(x)), ('conv', 'd', 'v')] if x != int(x) or abs(x) > 30000 else [('pushi', int(x)), ('conv', 'e', 'v')]
def call(f, *a):                                # a: numbers or strings
    r = []
    for x in reversed(a): r += [('push.s', x), ('conv', 's', 'v')] if isinstance(x, str) else V(x)
    return r + [('call', f, len(a)), ('popz', 'v')]
TP = (4, 6, 10, 9, 1, 2, 10, 9, 13, 14, 0)      # trimmed: 10 x 9 pixels inside a 13 x 14 picture
def scene(body, v23=False, gui=(), page=PAGE):
    g = Game(v23); g.pages.append(page); g.tpags.append(TP); g.tpags.append((0, 0, 32, 32, 0, 0, 32, 32, 32, 32, 0)); g.sprite('s', 13, 14, [0], 3, 4); g.sprite('tiles', 32, 32, [1])
    ev = [(8, 0, g.code('draw', body))] + ([(8, 64, g.code('gui', list(gui)))] if gui else []); g.obj('o', ev); return g
def room(g, **x): g.roomx['r'] = x; g.room('r', [(0, 0, 0, 100000)]); g.rooms[-1] = ('r', [(0, 0, 0, 100000)], -1); return g
cases = []
def case(name, g, pic): cases.append((name, g.build(), pic))
import gmfile
_b = Game.build
def build(s):                                   # rooms of 64 x 48
    d = bytearray(_b(s)); i = d.index(b'ROOM') + 8; n = int.from_bytes(d[i:i+4], 'little')
    for k in range(n): p = int.from_bytes(d[i+4+4*k:i+8+4*k], 'little'); d[p+8:p+16] = W.to_bytes(4, 'little') + H.to_bytes(4, 'little')
    return bytes(d)
Game.build = build

for name, a in {'plain': (20, 20), 'left edge': (-4, 10), 'corner': (60, 44), 'double': (20, 15, 2, 2), 'mirrored': (30, 20, -1, 1), 'upside down': (30, 25, 1, -1), 'turned 90': (30, 25, 1, 1, 90), 'turned 180': (30, 25, 1, 1, 180), 'turned 270, wide': (30, 25, 2, 1, 270), 'turned 37': (30.3, 25.2, 1.7, 1.3, 37), 'half size': (30, 25, .5, .5), 'mirrored, left edge': (5, 10, -1, 1), 'mirrored, right corner': (66, 44, -1, 1), 'top edge': (30, -3), 'just outside': (-9, 10), 'between pixels': (20.5, 15.25), 'mirrored between pixels': (20.4, 15.75, -1, 1)}.items():
    x, y, xs, ys, r = (*a, 1, 1, 0)[:5] if len(a) == 2 else (*a, 0)[:5]
    p = Pic(); p.image(PAGE, TP, sprmap(x, y, 3, 4, xs, ys, r)); case('sprite ' + name, room(scene(call('draw_sprite_ext', 0, 0, x, y, xs, ys, r, 0xFFFFFF, 1))), p)
p = Pic(c=(8, 16, 24)); p.image(PAGE, TP, sprmap(20, 20, 3, 4)); case('draw_sprite, room colour', room(scene(call('draw_sprite', 0, 0, 20, 20)), color=gmcol((8, 16, 24))), p)
def cut(x, y): return lambda a, b: (a - x + 3, b - y + 4) if 0 <= a - x < 6 and 0 <= b - y < 5 else (-9, -9)
p = Pic(); p.image(PAGE, TP, cut(12, 13)); case('sprite part', room(scene(call('draw_sprite_part', 0, 0, 3, 4, 6, 5, 12, 13))), p)
p = Pic(); p.image(PAGE, TP, lambda x, y: ((x - 5) * 13 / 39, (y - 3) * 14 / 28)); case('stretched', room(scene(call('draw_sprite_stretched', 0, 0, 5, 3, 39, 28))), p)
p = Pic(); p.image(PAGE, TP, lambda x, y: ((x - 7 + 3) % 13, (y - 5 + 4) % 14)); case('tiled', room(scene(call('draw_sprite_tiled', 0, 0, 7, 5))), p)
R = gmcol((248, 0, 0)); set_ = call('draw_set_color', R)
p = Pic(); p.rect(5, 6, 21, 13, (248, 0, 0)); case('rectangle', room(scene(set_ + call('draw_rectangle', 5, 6, 20, 12, 0))), p)
p = Pic(); p.rect(5, 6, 21, 13, (248, 0, 0)); p.rect(6, 7, 20, 12, (0, 0, 0)); case('outline', room(scene(set_ + call('draw_rectangle', 5, 6, 20, 12, 1))), p)
p = Pic(); [p.set(3 + i, 4 + i, (248, 0, 0)) for i in range(11)]; case('diagonal line', room(scene(set_ + call('draw_line', 3, 4, 13, 14))), p)
p = Pic(); p.rect(0, 9, 64, 10, (248, 0, 0)); case('long line', room(scene(set_ + call('draw_line', -500, 9, 900, 9))), p)
g = scene(set_ + call('draw_set_font', 0) + call('draw_set_halign', 2) + call('draw_text', 40, 10, 'AB') + call('draw_set_halign', 0) + call('draw_text', 2, 30, 'BA'), page=SOLID)
g.fonts.append(('f', 1, [(65, 0, 0, 5, 7, 6, 0), (66, 8, 0, 4, 7, 7, 1)])); p = Pic()
def tint(x, y): c = col(x, y); return (((c[0] >> 3 << 3) * 248 // 255), 0, 0)
def letter(px, py, gx, w):
    for y in range(7):
        for x in range(w): c = col(gx + x, y); p.set(px + x, py + y, (c[0] * 248 // 255, 0, 0))
letter(27, 10, 0, 5); letter(34, 10, 8, 4); letter(3, 30, 8, 4); letter(9, 30, 0, 5); case('text, right and left', room(g), p)
# a view of 32 x 24 at (8, 4) shown in a 640 x 480 window: drawn at 32 x 24
g = room(scene(call('draw_sprite', 0, 0, 20, 14), gui=set_ + call('draw_rectangle', 0, 0, 319, 239, 0)), views=[[1, 8, 4, 32, 24, 0, 0, 640, 480, 0, 0, -1, -1, -1]])
p = Pic(32, 24); p.image(PAGE, TP, sprmap(12, 10, 3, 4)); p.rect(0, 0, 16, 12, (248, 0, 0)); case('view and GUI layer', g, p)
# surface: half red, drawn back twice
g = scene(call('surface_create', 10, 10) + call('surface_set_target', 1) + call('draw_clear_alpha', 0, 0) + set_ + call('draw_rectangle', 0, 0, 4, 9, 0) + call('surface_reset_target') + call('draw_clear', gmcol((0, 0, 248))) + call('draw_surface', 1, 3, 4) + call('draw_surface_ext', 1, 30, 10, 2, 1, 0, gmcol((255, 255, 255)), 1) + call('surface_free', 1))
p = Pic(c=(0, 0, 248)); p.rect(3, 4, 8, 14, (248, 0, 0)); p.rect(30, 10, 40, 20, (248, 0, 0)); case('surface', room(g), p)
p = Pic(c=(0, 0, 248)); [p.p.__setitem__(y * W + x, 'half') for y in range(6, 13) for x in range(5, 21)]
case('half transparent', room(scene(call('draw_clear', gmcol((0, 0, 248))) + set_ + call('draw_set_alpha', .5) + call('draw_rectangle', 5, 6, 20, 12, 0))), p)
p = Pic(c=(80, 80, 80)); p.rect(5, 6, 21, 13, (184, 80, 80)); case('add', room(scene(call('draw_clear', gmcol((80, 80, 80))) + call('draw_set_color', gmcol((104, 0, 0))) + call('gpu_set_blendmode', 1) + call('draw_rectangle', 5, 6, 20, 12, 0) + call('gpu_set_blendmode', 0))), p)
# a plain colour layer replaces the clearing of the screen, but only when it covers everything
for name, al, view, c in (('colour layer', 255, None, (200, 100, 48)), ('see-through colour layer', 0x80, None, 'half'), ('colour layer in part of the window', 255, [1, 0, 0, 32, 48, 32, 0, 32, 48, 0, 0, -1, -1, -1], None)):
    g = scene(call('draw_point', -5, -5), True); g.roomx['r'] = dict(layers=[('inst', 1, 2, 0, 0, 0, 0, 0, 1, [100000]), ('colour', 6, 1, 400, 0, 0, 0, 0, 1, (1, 0, -1, 0, 0, 0, al << 24 | gmcol((248, 0, 248) if c == 'half' else (200, 100, 48)), 0, 0, 0))])
    if view: g.roomx['r']['views'] = [view]
    g.room('r', [(0, 0, 0, 100000)]); p = Pic(c=c if c and c != 'half' else (0, 0, 0))
    if c == 'half': p.p = ['half'] * (W * H)
    if view: p.rect(32, 0, 64, 48, (200, 100, 48))
    case(name, g, p)
# split screen: two views side by side; the instance is seen by both, cut off at the edge between them, also after drawing to a surface
g = scene(call('surface_create', 4, 4) + call('surface_set_target', 1) + call('draw_clear', 0) + call('surface_reset_target') + call('surface_free', 1) + call('draw_sprite', 0, 0, 30, 20) + call('draw_sprite', 0, 0, 70, 20))
p = Pic()
for x0, vx in ((0, 0), (32, 45)):
    q_ = Pic(32, 48); q_.image(PAGE, TP, sprmap(30 - vx, 20, 3, 4)); q_.image(PAGE, TP, sprmap(70 - vx, 20, 3, 4))
    for y in range(48): p.p[y*64+x0:y*64+x0+32] = q_.p[y*32:y*32+32]
case('split screen', room(g, views=[[1, 0, 0, 32, 48, 0, 0, 32, 48, 0, 0, -1, -1, -1], [1, 45, 0, 32, 48, 32, 0, 32, 48, 0, 0, -1, -1, -1]]), p)
# GameMaker 2 layers: colour, repeated background, tiles with every turn, a sprite asset, then the instance on top
def layers():
    g = scene(set_ + call('draw_point', 1, 1), True, page=SOLID); g.backs.append(('ts', 1, 8, 8, 0, 4, 16)); words = [0, 5, 6 | 1 << 28, 7 | 1 << 29, 9 | 1 << 30, 10 | 3 << 28, 11 | 5 << 28, 12 | 6 << 28, 13 | 7 << 28, 5, 0, 5]
    g.roomx['r'] = dict(layers=[('inst', 1, 2, 0, 0, 0, 0, 0, 1, [100000]), ('spr', 2, 3, 100, 0, 0, 0, 0, 1, [('a', 0, 50, 20, 1, 1, 0xFFFFFFFF, 0, 0, 0, 0)]), ('tiles', 3, 4, 200, 2, 1, 0, 0, 1, (0, 4, 3, words)), ('back', 5, 1, 300, 0, 30, 0, 0, 1, (1, 0, 0, 1, 0, 0, 0xFFFFFFFF, 0, 0, 0)), ('colour', 6, 1, 400, 0, 0, 0, 0, 1, (1, 0, -1, 0, 0, 0, 0xFF000000 | gmcol((16, 32, 48)), 0, 0, 0))])
    g.room('r', [(0, 0, 0, 100000)]); p = Pic(c=(16, 32, 48)); p.image(SOLID, TP, lambda x, y: ((x + 3) % 13, y - 30 + 4))
    for i, w in enumerate(words):
        t = w & 0x7FFFF
        for y in range(8):
            for x in range(8):
                if not t: continue
                u, v = x, y                       # target pixel back to tile pixel: undo the turn, then the flips
                if w >> 30 & 1: u, v = v, 7 - u
                if w >> 28 & 1: u = 7 - u
                if w >> 29 & 1: v = 7 - v
                p.set(2 + i % 4 * 8 + x, 1 + i // 4 * 8 + y, col(t % 4 * 8 + u, t // 4 * 8 + v))
    p.image(SOLID, TP, sprmap(50, 20, 3, 4)); p.set(1, 1, (248, 0, 0)); return g, p
g, p = layers(); case('GameMaker 2 layers', g, p)

def check(a):
    (name, data, pic), exe = a; path = os.path.join(TMP, '%s-%d.win' % (exe, abs(hash(name)))); out = path + '.ppm'; open(path, 'wb').write(data)
    r = subprocess.run([os.path.join(B, exe), 'run', path, '2', '5000000', out], capture_output=True, text=True, errors='replace', timeout=60)
    if r.returncode or not os.path.exists(out): return False, name, exe, r.stdout[-300:] + r.stderr[-800:]
    d = open(out, 'rb').read(); hd, px = d.split(b'\n', 3)[:3], d.split(b'\n', 3)[3]; w, h = map(int, hd[1].split())
    if (w, h) != (pic.w, pic.h): return False, name, exe, 'size %dx%d, expected %dx%d' % (w, h, pic.w, pic.h)
    bad = []
    for i, e in enumerate(pic.p):
        c = tuple(px[i*3:i*3+3])
        if e == 'half': ok = abs(c[0] - 124) <= 9 and c[1] == 0 and abs(c[2] - 124) <= 9
        else: ok = c == e
        if not ok: bad.append((i % w, i // w, e, c))
    return not bad or (name == 'sprite turned 37' and len(bad) <= 6), name, exe, '%d wrong pixels, first (x, y, expected, got): %s %s' % (len(bad), bad[:4], r.stdout[-200:])
fails = 0
with ThreadPoolExecutor(4) as ex:
    res = list(ex.map(check, [(c, e) for c in cases for e in ('gmrun', 'gmrun32', 'gmrun-check')]))
for ok, n, e, m in res:
    if not ok: fails += 1; print('FAIL %s [%s]: %s' % (n, e, m))
print('%d of %d drawing checks passed' % (len(res) - fails, len(res))); sys.exit(fails != 0)
