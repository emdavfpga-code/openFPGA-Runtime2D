"""Sprites and backgrounds made while the game runs: loading, strips, surfaces, copies, masks, saving, deleting, damaged files.
Pictures are worked out here in Python. "code => text" prints a value and says what it must be. Everything runs in the three
builds, with the game file in memory and read piece by piece."""
import os, random, re, resource, shutil, struct, subprocess, sys, tempfile, time, zlib
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game; import minigml, ast, textwrap
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1')
B = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'build'); TMP = tempfile.mkdtemp(); R = random.Random(9); W, H = 96, 64
def gml(src, want):
    out = []
    for l in textwrap.dedent(src).split('\n'):
        m = re.match(r'(\s*)(.*?) => (.*)$', l); out.append('%sshow_debug_message(string(%s))' % (m[1], m[2]) if m else l)
        if m: want.append(m[3])
    c = minigml.C({}); c.body(ast.parse('\n'.join(out)).body); return c.o
q = lambda c: ((c[0] >> 3) * 255 // 31, (c[1] >> 2) * 255 // 63, (c[2] >> 3) * 255 // 31)
class Im:                                       # list of RGBA tuples
    def __init__(s, w, h, f): s.w, s.h = w, h; s.p = [f(x, y) for y in range(h) for x in range(w)] if callable(f) else f
    def at(s, x, y): return s.p[y * s.w + x]
    def cut(s, x, y, w, h): return Im(w, h, lambda i, j: s.at(x + i, y + j) if 0 <= x + i < s.w and 0 <= y + j < s.h else (0,) * 4)
    def key(s, k=None): k = k or s.at(0, s.h - 1); return Im(s.w, s.h, lambda x, y: (0,) * 4 if s.at(x, y)[:3] == k[:3] else s.at(x, y))
    def size(s, w, h): return Im(w, h, lambda x, y: s.at(int((x + .5) * s.w / w), int((y + .5) * s.h / h)))
    def png(s, pal=False):
        raw = b''; cols = sorted(set(s.p))
        for y in range(s.h): raw += b'\0' + (bytes(cols.index(c) for c in s.p[y*s.w:(y+1)*s.w]) if pal else b''.join(map(bytes, s.p[y*s.w:(y+1)*s.w])))
        ch = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
        return b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', s.w, s.h, 8, 3 if pal else 6, 0, 0, 0)) + (ch(b'PLTE', b''.join(bytes(c[:3]) for c in cols)) + ch(b'tRNS', bytes(c[3] for c in cols)) if pal else b'') + ch(b'IDAT', zlib.compress(raw)) + ch(b'IEND', b'')
def unpng(d):                                   # what the runtime writes: rows without a filter
    assert d[:8] == b'\x89PNG\r\n\x1a\n'; at = 8; z = b''; pal = None
    while at < len(d):
        n, t = struct.unpack('>I4s', d[at:at+8]); b = d[at+8:at+8+n]; assert zlib.crc32(t + b) == struct.unpack('>I', d[at+8+n:at+12+n])[0], 'checksum'; at += 12 + n
        if t == b'IHDR': w, h, bits, ty = struct.unpack('>IIBB', b[:10])
        if t == b'PLTE': pal = [tuple(b[i:i+3]) for i in range(0, n, 3)]
        if t == b'tRNS': pal = [(*c, a) for c, a in zip(pal, b)]
        if t == b'IDAT': z += b
    r = zlib.decompress(z); k = 1 if ty == 3 else 4; p = []
    for y in range(h): l = r[y * (w*k+1):(y+1) * (w*k+1)]; assert l[0] == 0; p += [pal[i] for i in l[1:]] if k == 1 else [tuple(l[1+4*x:5+4*x]) for x in range(w)]
    return Im(w, h, p)
class Pic:
    def __init__(s, c=(0, 0, 0)): s.p = [q(c)] * (W * H)
    def put(s, im, X, Y, ox=0, oy=0):
        for y in range(im.h):
            for x in range(im.w):
                a, b, c = X + x - ox, Y + y - oy, im.at(x, y)
                if c[3] == 255 and 0 <= a < W and 0 <= b < H: s.p[b * W + a] = q(c)
        return s
CLEAR = (0,) * 4; few = Im(24, 9, lambda x, y: CLEAR if (x + y) % 5 == 0 or y == 0 else (x // 3 * 30, y * 20, 200, 255))      # three frames of 8 x 9
many = Im(32, 20, lambda x, y: (*R.randbytes(3), 255) if 3 <= x < 30 and y > 1 else CLEAR); block = Im(10, 6, lambda x, y: (255, 0, 255, 255) if x < 2 or y > 3 else (x * 20, 100, y * 30, 255))
page = Im(32, 32, lambda x, y: (x * 8, y * 8, (x ^ y) * 8, 255) if x < 16 or y > 4 else CLEAR); noisy = Im(64, 64, lambda x, y: page.at(x, y) if x < 32 and y < 32 else (*R.randbytes(3), 255))
FILES = {'few.png': few.png(), 'fewp.png': few.png(True), 'many.png': many.png(), 'block.png': block.png(), 'photo.jpg': b'\xff\xd8\xff\xe0' + bytes(50), 'cut.png': many.png()[:300], 'none.png': b'', 'mask.png': Im(8, 8, lambda x, y: (255,) * 4 if x == y else CLEAR).png(), 'grey.png': Im(4, 3, lambda x, y: (*[x * 80] * 3, 255)).png()}
def game(room, draw, want, v23=True, step='', objs=(), insts=(), pg=page):
    g = Game(v23); g.pages.append((pg.w, pg.h, b''.join(map(bytes, pg.p)))); g.tpags += [(0, 0, 16, 16, 0, 0, 16, 16, 16, 16, 0), (12, 2, 10, 12, 2, 1, 10, 12, 14, 15, 0), (4, 10, 14, 15, 0, 0, 14, 15, 14, 15, 0)]
    g.sprite('s0', 16, 16, [0], 1, 2); g.sprite('s1', 14, 15, [1, 2], 0, 0)
    if not v23: g.backs += [('b0', 0), ('b1', 2)]
    ev = [(0, 0, g.code('c', gml(room, want))), (8, 0, g.code('d', gml(draw, want)))] + ([(3, 0, g.code('st', gml(step, want)))] if step else [])
    g.roomx['r'] = dict(size=(W, H), color=0); g.obj('o', ev)
    for i, e in enumerate(objs): g.obj('p%d' % i, [(t, n, g.code('p%d_%d_%d' % (i, t, n), gml(s, []))) for (t, n), s in e.items()])
    g.room('r', [(0, 0, 0, 100000), *insts]); return g.build()
S0 = page.cut(0, 0, 16, 16); S1 = [Im(14, 15, lambda x, y: page.at(12 + x - 2, 2 + y - 1) if 2 <= x < 12 and 1 <= y < 13 else CLEAR), page.cut(4, 10, 14, 15)]
f = [few.cut(8 * i, 0, 8, 9) for i in range(3)]
cases = []
def case(name, room, draw, pic=None, frames=1, after=None, **k): w = []; cases.append((name, game(room, draw, w, **k), w, pic, frames, after)); 

# ---- loading ----
case('strips and origin', '''
    a = sprite_add("few.png", 3, 0, 0, 2, 3)
    b = sprite_add("fewp.png", 3, 0, 0, 0, 0)
    a => 2
    b => 3
    sprite_exists(a) => 1
    sprite_get_number(a) => 3
    sprite_get_width(a) => 8
    sprite_get_height(a) => 9
    sprite_get_xoffset(a) => 2
    sprite_get_bbox_top(a) => 1
    sprite_get_bbox_right(a) => 7
    sprite_add("missing.png", 1, 0, 0, 0, 0) => -1
    sprite_add("http://example.invalid/a.png", 1, 0, 0, 0, 0) => -1
    sprite_add("photo.jpg", 1, 0, 0, 0, 0) => -1
    sprite_add("cut.png", 1, 0, 0, 0, 0) => -1
    sprite_add("none.png", 1, 0, 0, 0, 0) => -1
    c = sprite_add("many.png", 1, 0, 0, 0, 0)
    c => 4
    ''', 'draw_sprite(a, 0, 10, 10)\ndraw_sprite(a, 4, 30, 10)\ndraw_sprite(b, 2, 40, 10)\ndraw_sprite(c, 0, 5, 30)\ndraw_sprite_ext(a, 1, 60, 10, -1, 1, 0, 16777215, 1)\ndraw_sprite_part(c, 0, 5, 5, 10, 8, 50, 30)',
    Pic().put(f[0], 10, 10, 2, 3).put(f[1], 30, 10, 2, 3).put(f[2], 40, 10).put(many, 5, 30).put(Im(8, 9, lambda x, y: f[1].at(7 - x, y)), 60 - 6, 10, 0, 3).put(many.cut(5, 5, 10, 8), 50, 30))
def smooth(im):
    def g(x, y):
        c = im.at(x, y); n = sum(im.at(x + i, y + j)[3] == 0 for i in (-1, 0, 1) for j in (-1, 0, 1) if 0 <= x + i < im.w and 0 <= y + j < im.h); a = c[3] - 32 * n; return (*c[:3], a) if c[3] and a > 0 else CLEAR
    return Im(im.w, im.h, g)
def same(im, want, bits=False): return (im.w, im.h) == (want.w, want.h) and all(a == b or (a[3] == b[3] == 0) or (bits and q(a) == q(b) and a[3] == b[3]) for a, b in zip(im.p, want.p))
sm = smooth(block.key())
case('clear colour and smooth edges', 'a = sprite_add("block.png", 1, 1, 0, 0, 0)\nb = sprite_add("block.png", 1, 1, 1, 0, 0)\nsprite_get_bbox_left(a) => 2\nsprite_get_bbox_bottom(a) => 3\nsprite_save(b, 0, "smooth.png") => 1\n', 'draw_sprite(a, 0, 3, 4)', Pic().put(block.key(), 3, 4), after=lambda rd: same(rd('smooth.png'), sm))
case('replace', 'sprite_replace(1, "few.png", 3, 0, 0, 4, 4) => 1\nsprite_get_name(1) => s1\na = sprite_add("few.png", 3, 0, 0, 0, 0)\nsprite_replace(a, "missing.png", 1, 0, 0, 0, 0) => 0\nsprite_replace(a, "block.png", 1, 0, 0, 0, 0) => 1\nsprite_get_number(a) => 1\nsprite_replace(77, "few.png", 1, 0, 0, 0, 0) => 0\nsprite_get_name(a) => __newsprite2',
    'draw_sprite(1, 1, 10, 10)\ndraw_sprite(a, 0, 40, 10)\ndraw_sprite(0, 0, 60, 20)', Pic().put(f[1], 10, 10, 4, 4).put(block, 40, 10).put(S0, 60, 20, 1, 2))
# ---- copies ----
case('copies, merging, deleting', '''
    a = sprite_duplicate(1)
    b = sprite_add("few.png", 3, 0, 0, 0, 0)
    d = sprite_duplicate(b)
    sprite_merge(a, b)
    sprite_get_number(a) => 5
    sprite_get_number(1) => 2
    sprite_merge(b, b)
    sprite_get_number(b) => 6
    e = sprite_duplicate(1)
    sprite_assign(e, d)
    sprite_get_width(e) => 8
    sprite_delete(d) => 1
    sprite_exists(d) => 0
    sprite_get_width(d) => 0
    sprite_delete(d) => 0
    sprite_duplicate(d) => -1
    ''', 'draw_sprite(a, 1, 0, 0)\ndraw_sprite(a, 3, 20, 0)\ndraw_sprite(b, 5, 40, 0)\ndraw_sprite(e, 1, 60, 0)\ndraw_sprite(d, 0, 70, 0)\ndraw_sprite(1, 0, 70, 20)', Pic().put(S1[1], 0, 0).put(f[1].size(14, 15), 20, 0).put(f[2], 40, 0).put(f[1], 60, 0).put(S1[0], 70, 20))
al = Im(4, 3, lambda x, y: (x * 80, x * 80, x * 80, 255)); blk8 = block.key()
case('alpha from a sprite', 'a = sprite_add("block.png", 1, 1, 0, 0, 0)\nb = sprite_add("grey.png", 1, 0, 0, 0, 0)\nsprite_set_alpha_from_sprite(a, b)\nsprite_save(a, 0, "a.png") => 1', 'x = 1', after=lambda rd: same(rd('a.png'), Im(10, 6, lambda x, y: (*blk8.at(x, y)[:3], al.size(10, 6).at(x, y)[0]) if blk8.at(x, y)[3] else CLEAR)))
# ---- surfaces, saving ----
SF = Im(40, 30, lambda x, y: S0.at(x - 3, y - 3) if 3 <= x < 19 and 3 <= y < 19 else (255, 0, 0, 255) if 20 <= x < 30 and 5 <= y < 25 else CLEAR)
case('surface to sprite to file and back', '''
    s = surface_create(40, 30)
    surface_set_target(s)
    draw_clear_alpha(0, 0)
    draw_sprite(0, 0, 4, 5)
    draw_set_color(255)
    draw_rectangle(20, 5, 29, 24, 0)
    surface_reset_target()
    a = sprite_create_from_surface(s, 2, 2, 30, 25, 0, 0, 1, 1)
    sprite_add_from_surface(a, s, 10, 0, 30, 25, 0, 0)
    sprite_add_from_surface(a, s, 0, 0, 15, 5, 0, 0)
    sprite_get_number(a) => 3
    sprite_get_bbox_left(a) => 0
    surface_save(s, "surf.png") => 1
    surface_save_part(s, "part.png", 5, 5, 20, 10) => 1
    surface_free(s)
    sprite_create_from_surface(s, 0, 0, 8, 8, 0, 0, 0, 0) => -1
    sprite_save(a, 1, "one.png") => 1
    sprite_save_strip(a, "strip.png") => 1
    b = sprite_add("strip.png", 3, 0, 0, 1, 1)
    c = sprite_add("many.png", 1, 0, 0, 0, 0)
    sprite_save(c, 0, "sub/many2.png") => 1
    sprite_save(1, 0, "game.png") => 1
    ''', 'draw_sprite(a, 0, 1, 1)\ndraw_sprite(a, 1, 33, 1)\ndraw_sprite(b, 1, 64, 1)\ndraw_sprite(b, 2, 1, 31)', Pic().put(SF.cut(2, 2, 30, 25), 0, 0).put(SF.cut(10, 0, 30, 25), 32, 0).put(SF.cut(10, 0, 30, 25), 63, 0).put(SF.cut(0, 0, 15, 5).size(30, 25), 0, 30),
    after=lambda rd: same(rd('surf.png'), SF, 1) and same(rd('part.png'), SF.cut(5, 5, 20, 10), 1) and same(rd('one.png'), SF.cut(10, 0, 30, 25), 1) and rd('strip.png').w == 90 and same(rd('sub/many2.png'), many, 1) and same(rd('game.png'), S1[0], 1))
case('the screen as a sprite', 'a = -1', 'if a < 0:\n    draw_sprite(0, 0, 10, 10)\n    a = sprite_create_from_surface(application_surface, 5, 5, 30, 30, 0, 0, 0, 0)\nelse:\n    draw_sprite(a, 0, 50, 20)', Pic().put(S0, 50 + 10 - 5 - 1, 20 + 10 - 5 - 2), frames=2)
# ---- masks and collisions ----
case('masks', '''
    a = sprite_add("mask.png", 1, 0, 0, 0, 0)
    sprite_index = 0
    mask_index = 0
    x = 0
    y = 0
    k = instance_create_depth(0, 0, 0, 1)
    k.sprite_index = a
    t = 0
    _i = 0
    while _i < 64:
        t += collision_point(_i // 1 % 8, floor(_i / 8), 1, 1, 0) != -4
        _i += 1
    t => 64
    sprite_collision_mask(a, 0, 0, 0, 0, 0, 0, 0, 0)
    t = 0
    _i = 0
    while _i < 64:
        t += collision_point(_i % 8, floor(_i / 8), 1, 1, 0) != -4
        _i += 1
    t => 8
    collision_point(3, 3, 1, 1, 0) != -4 => 1
    collision_point(3, 4, 1, 1, 0) != -4 => 0
    sprite_collision_mask(a, 0, 1, 0, 0, 0, 0, 3, 0)
    collision_point(0, 0, 1, 1, 0) != -4 => 0
    collision_point(0, 4, 1, 1, 0) != -4 => 1
    collision_point(4, 0, 1, 1, 0) != -4 => 1
    sprite_collision_mask(a, 0, 2, 2, 3, 5, 6, 1, 0)
    k.bbox_left => 2
    k.bbox_bottom => 6
    sprite_merge(a, 0)
    sprite_get_number(a) => 2
    sprite_collision_mask(a, 1, 1, 0, 0, 0, 0, 0, 0)
    collision_point(3, 4, 1, 1, 0) != -4 => 0
    k.image_index = 1
    collision_point(3, 4, 1, 1, 0) != -4 => 1
    b = sprite_duplicate(a)
    sprite_delete(a)
    collision_point(3, 4, 1, 1, 0) != -4 => 0
    place_meeting(0, 0, 1) => 0
    k.sprite_index = b
    collision_point(3, 4, 1, 1, 0) != -4 => 1
    k.image_number => 2
    sprite_collision_mask(1, 1, 0, 0, 0, 0, 0, 0, 0)
    k.sprite_index = 1
    k.image_index = 0
    collision_point(1, 5, 1, 1, 0) != -4 => 0
    collision_point(2, 5, 1, 1, 0) != -4 => 1
    '''.replace('_i // 1 % 8', '_i % 8'), 'draw_sprite(1, 0, 0, 0)', Pic().put(S1[0], 0, 0).put(S1[0], 0, 0), objs=[{(8, 0): 'x = 0'}])
# ---- deleted while instances, fonts, layers and particles use it ----
case('deleted while in use', '''
    a = sprite_add("few.png", 3, 0, 0, 0, 0)
    b = sprite_add("many.png", 1, 0, 0, 0, 0)
    sprite_index = a
    image_speed = 1
    fnt = font_add_sprite(a, 65, 1, 1)
    string_width_font = 0
    l = layer_create(50)
    el = layer_sprite_create(l, 30, 30, a)
    bg = layer_background_create(l, b)
    p = part_system_create()
    t = part_type_create()
    part_type_sprite(t, a, 1, 0, 0)
    part_particles_create(p, 50, 50, t, 3)
    n = 0
    ''', 'draw_self()\ndraw_set_font(fnt)\ndraw_text(5, 40, "ABC")\nn += 1\nif n == 2:\n    sprite_delete(a)\n    sprite_delete(b)\n    draw_self()\n    draw_text(5, 40, "ABC")\nif n == 3:\n    show_debug_message(sprite_exists(a))', Pic(), frames=5)
cases[-1][2].append('0')
case('layers, tiling and sprite fonts', 'a = sprite_add("few.png", 3, 0, 0, 0, 0)\nl = layer_create(50)\nbg = layer_background_create(l, a)\nlayer_background_htiled(bg, 1)\nfnt = font_add_sprite(a, 65, 0, 2)\ndraw_set_font(fnt)\nstring_width("AB") => 20\nm = layer_create(20)\nlayer_sprite_speed(layer_sprite_create(m, 40, 30, a), 0)\ne = layer_sprite_create(m, 80, 30, a)\nlayer_sprite_speed(e, 0)\nlayer_sprite_get_sprite(e) => 2', 'draw_set_color(16777215)\ndraw_text(5, 40, "CAB")\ndraw_sprite_stretched(a, 0, 60, 40, 16, 18)', None)
def tiled():
    p = Pic(); [p.put(f[0], x, 0) for x in range(0, W, 8)]; [p.put(f[k], 5 + 10 * i, 40) for i, k in enumerate((2, 0, 1))]; p.put(f[0].size(16, 18), 60, 40); p.put(f[0], 40, 30); return p.put(f[0], 80, 30)
cases[-1] = cases[-1][:3] + (tiled(),) + cases[-1][4:]
# ---- many rounds ----
case('thousands of rounds', '''
    s = surface_create(16, 16)
    _i = 0
    top = 0
    while _i < 4000:
        a = sprite_create_from_surface(s, 0, 0, 16, 16, 0, 0, 0, 0)
        sprite_add_from_surface(a, s, 0, 0, 16, 16, 0, 0)
        b = sprite_duplicate(a)
        sprite_collision_mask(b, 1, 0, 0, 0, 0, 0, 0, 0)
        top = max(top, b)
        sprite_delete(a)
        sprite_delete(b)
        _i += 1
    top < 200 => 1
    ''', 'draw_sprite(0, 0, 10, 10)', Pic().put(S0, 10, 10, 1, 2))
case('more than memory allows', '_i = 0\nok = 0\nwhile _i < 60:\n    a = background_create_color(1024, 1024, _i)\n    ok += a >= 0\n    _i += 1\nok < 60 => 1\nok > 5 => 1\nb = sprite_add("few.png", 3, 0, 0, 0, 0)', 'draw_sprite(0, 0, 10, 10)', Pic().put(S0, 10, 10, 1, 2))
# ---- asynchronous loading, shaders ----
w = []; g = None
def async_():
    w = []; g = Game(True); g.pages.append((32, 32, b''.join(map(bytes, page.p)))); g.roomx['r'] = dict(size=(W, H), color=0)
    g.obj('o', [(0, 0, g.code('c', gml('a = sprite_add_ext("few.png", 3, 1, 1, 1)\na => 0\nsprite_add_ext("missing.png", 1, 0, 0, 1) => -1', w))), (7, 60, g.code('e', gml('show_debug_message(string(ds_map_find_value(async_load, "id")) + " " + ds_map_find_value(async_load, "filename") + " " + string(ds_map_find_value(async_load, "status")))', w))), (8, 0, g.code('d', gml('draw_sprite(a, 1, 5, 5)', w)))])
    g.room('r', [(0, 0, 0, 100000)]); w += ['0 few.png 0', '-1 missing.png -1']; cases.append(('asynchronous loading', g.build(), w, Pic().put(f[1], 5, 5, 1, 1), 3, None))
async_()
def shader():
    VS = 'uniform mat4 gm_Matrices[5];\nattribute vec3 in_Position; attribute vec4 in_Colour; attribute vec2 in_TextureCoord; varying vec2 v; varying vec4 k; void main() { gl_Position = gm_Matrices[4] * vec4(in_Position, 1.0); v = in_TextureCoord; k = in_Colour; }'
    HEAD = 'precision mediump float; uniform sampler2D gm_BaseTexture; uniform sampler2D other; varying vec2 v; varying vec4 k; void main() { '
    w = []; g = Game(True); g.pages.append((32, 32, b''.join(map(bytes, page.p)))); g.roomx['r'] = dict(size=(W, H), color=0); g.shaders += [('swap', VS, HEAD + 'vec4 t = texture2D(gm_BaseTexture, v); gl_FragColor = vec4(t.b, t.g, t.r, t.a); }'), ('two', VS, HEAD + 'gl_FragColor = texture2D(other, v); }')]
    sq = Im(10, 6, lambda x, y: (x * 24, y * 40, 80, 255)); FILES['sq.png'] = sq.png(); sr = Im(10, 6, lambda x, y: (200, y * 40, x * 24, 255)); FILES['sr.png'] = sr.png()
    g.obj('o', [(0, 0, g.code('c', gml('a = sprite_add("sq.png", 1, 0, 0, 0, 0)\nb = sprite_add("sr.png", 1, 0, 0, 0, 0)\nu = sprite_get_uvs(a, 0)\nstring(array_get(u, 0)) + string(array_get(u, 1)) + string(array_get(u, 2)) + string(array_get(u, 3)) => 0011\nround(1 / texture_get_texel_width(sprite_get_texture(a, 0))) => 10\nn = 0', w))),
        (8, 0, g.code('d', gml('n += 1\nshader_set(0)\ndraw_sprite(a, 0, 5, 5)\nshader_set(1)\ntexture_set_stage(shader_get_sampler_index(1, "other"), sprite_get_texture(b, 0))\ndraw_sprite(a, 0, 25, 5)\nif n == 2:\n    h = sprite_get_texture(b, 0)\n    sprite_delete(b)\n    texture_set_stage(shader_get_sampler_index(1, "other"), h)\n    draw_sprite(a, 0, 45, 5)\n    b = sprite_add("sq.png", 1, 0, 0, 0, 0)\nshader_reset()', w)))])
    g.room('r', [(0, 0, 0, 100000)]); cases.append(('shaders', g.build(), w, Pic().put(Im(10, 6, lambda x, y: (80, y * 40, x * 24, 255)), 5, 5).put(sq, 25, 5), 3, None))
shader()
# ---- backgrounds ----
bk = page.cut(4, 10, 14, 15)
case('backgrounds', '''
    a = background_add("block.png", 1, 0)
    a => 2
    background_exists(a) => 1
    background_get_width(a) => 10
    background_add("missing.png", 0, 0) => -1
    b = background_duplicate(1)
    c = background_create_color(9, 5, 65280)
    d = background_duplicate(a)
    background_replace(0, "few.png", 0, 0) => 1
    background_get_width(0) => 24
    background_assign(c, a)
    e = background_create_colour(9, 5, 65280)
    s = surface_create(8, 8)
    surface_set_target(s)
    draw_clear(255)
    surface_reset_target()
    f = background_create_from_surface(s, 0, 0, 8, 8, 0, 0)
    background_delete(a) => 1
    background_exists(a) => 0
    background_get_width(a) => 0
    background_delete(1) => 1
    background_exists(1) => 0
    background_exists(99) => 0
    background_save(d, "bg.png") => 1
    background_create_color(7, 7, 0) => 2
    ''', 'draw_background(b, 0, 0)\ndraw_background(c, 20, 0)\ndraw_background(d, 32, 0)\ndraw_background(0, 44, 0)\ndraw_background(1, 70, 0)\ndraw_background_part(e, 0, 0, 5, 5, 70, 0)\ndraw_background(f, 80, 0)\ndraw_background_ext(d, 20, 30, -1, 1, 0, 16777215, 1)',
    Pic().put(bk, 0, 0).put(block.key(), 20, 0).put(block.key(), 32, 0).put(few, 44, 0).put(Im(5, 5, lambda x, y: (0, 255, 0, 255)), 70, 0).put(Im(8, 8, lambda x, y: (255, 0, 0, 255)), 80, 0).put(Im(10, 6, lambda x, y: block.key().at(9 - x, y)), 10, 30), v23=False, after=lambda rd: same(rd('bg.png'), block.key()))
case('a page with many colours', 'a = sprite_duplicate(1)\nb = sprite_add("few.png", 3, 0, 0, 0, 0)\nsprite_merge(a, b)\nsprite_merge(b, 1)\nsprite_get_number(b) => 5\nsprite_save_strip(1, "s.png") => 1', 'draw_sprite(a, 1, 0, 0)\ndraw_sprite(a, 0, 20, 0)\ndraw_sprite(b, 4, 40, 0)', Pic().put(S1[1], 0, 0).put(S1[0], 20, 0).put(S1[1].size(8, 9), 40, 0), pg=noisy, after=lambda rd: same(rd('s.png').cut(14, 0, 14, 15), S1[1], 1))

def run(exe, data, frames, whole, files, mem=0):
    d = tempfile.mkdtemp(dir=TMP); [open(os.path.join(d, n), 'wb').write(b) for n, b in files.items()]; p = os.path.join(d, 'g.win'); open(p, 'wb').write(data); e = dict(os.environ)
    if whole is not None: e['GMRUN_WHOLE'] = str(whole)
    r = subprocess.run([os.path.join(B, exe), 'run', p, str(frames), '30000000', p + '.ppm'], capture_output=True, text=True, errors='replace', timeout=100, env=e, preexec_fn=(lambda: resource.setrlimit(resource.RLIMIT_AS, (mem, mem))) if mem else None)
    pic = open(p + '.ppm', 'rb').read().split(b'\n', 3)[3] if os.path.exists(p + '.ppm') else b''; return d, r, pic
def check(j):
    (name, data, want, pic, frames, after), exe, whole = j; tag = '%s [%s%s]' % (name, exe, '' if whole is None else ', pieces'); d, r, got = run(exe, data, frames, whole, FILES); err = ''
    lines = [l for l in r.stdout.splitlines() if not re.search(r': (there is no|this picture|only PNG|not enough|the file|the picture|this surface|cut|PNG|not a|unknown|.*ends|.*short|.*damaged)', l)]
    if r.returncode or 'missing function' in r.stderr: err = r.stderr[-900:]
    elif lines != want: k = next((i for i, (a, b) in enumerate(zip(lines + [None], want + [None])) if a != b), 0); err = 'line %d: got %s, want %s' % (k, lines[k:k+2], want[k:k+2])
    elif pic:
        bad = [i for i in range(W * H) if tuple(got[3*i:3*i+3]) != pic.p[i]] if len(got) == W * H * 3 else [0]
        if bad: i = bad[0]; err = '%d pixels differ, first (%d, %d): got %s, want %s' % (len(bad), i % W, i // W, tuple(got[3*i:3*i+3]), pic.p[i])
    if not err and after:
        try: err = '' if after(lambda n: unpng(open(os.path.join(d, 'save', n), 'rb').read())) else 'a saved picture is different'
        except Exception as x: err = 'saved picture: %r' % x
    shutil.rmtree(d); return tag, err
jobs = [(c, e, w) for c in cases for e in ('gmrun', 'gmrun32', 'gmrun-check') for w in (None, 0)]
with ThreadPoolExecutor(6) as ex: res = list(ex.map(check, jobs))
fails = [(t, e) for t, e in res if e]; [print('FAIL', t, e) for t, e in fails]
# memory after many rounds must not depend on the number of rounds
def rounds(n): w = []; return game('s = surface_create(64, 64)\n_i = 0\nwhile _i < %d:\n    a = sprite_create_from_surface(s, 0, 0, 64, 64, 0, 0, 0, 0)\n    sprite_collision_mask(a, 0, 0, 0, 0, 0, 0, 0, 0)\n    b = sprite_add("few.png", 3, 0, 0, 0, 0)\n    sprite_merge(b, a)\n    k = background_create_color(50, 50, 1)\n    background_delete(k)\n    sprite_delete(a)\n    sprite_delete(b)\n    _i += 1' % n, 'x = 1', w)
def peak(n): d = tempfile.mkdtemp(dir=TMP); open(d + '/few.png', 'wb').write(FILES['few.png']); open(d + '/g.win', 'wb').write(rounds(n)); r = subprocess.run([sys.executable, '-c', 'import resource,subprocess,sys; r=subprocess.run(sys.argv[1:],capture_output=True); print(r.returncode, resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss)', os.path.join(B, 'gmrun32'), 'run', d + '/g.win', '1', '30000000'], capture_output=True, text=True); return [int(x) for x in r.stdout.split()]
a, b = peak(200), peak(8000); extra = 1
if a[0] or b[0] or b[1] > a[1] + 600: fails.append(1); print('FAIL memory grows with the number of rounds: %s, %s KB' % (a, b))
# damaged pictures and little memory: any answer is fine, a crash is not
fz = game('a = sprite_add("p.png", 3, 1, 1, 0, 0)\nb = background_add("p.png", 0, 0)\nif a >= 0:\n    sprite_collision_mask(a, 1, 0, 0, 0, 0, 0, 0, 9)\n    sprite_merge(a, 1)\n    sprite_set_alpha_from_sprite(a, 0)\n    sprite_save_strip(a, "o.png")\n    c = sprite_add("o.png", 4, 0, 0, 0, 0)\n    sprite_delete(a)', 'draw_sprite(a, 1, 3, 3)\ndraw_sprite(0, 0, 40, 40)', []); stop = time.time() + float(os.environ.get('FUZZ_SECONDS', 10))
odd = [-1, 0, 1, 2, 3, 7, 1000000000, -1000000000, 3e9 + .5, -3e9 - .5, 0.5, '"few.png"', '""', 'application_surface', '-3']; NAMES = re.findall(r'\{"(\w+)",', open(os.path.join(B, '..', 'src', 'spr.c')).read())
def fuzz(i):
    if time.time() > stop: return None
    r = random.Random(i)
    if i % 3 == 2: s = '\n'.join('%s(%s)' % (r.choice(NAMES), ', '.join(str(r.choice(odd)) for _ in range(9))) for _ in range(12)); data = game('try_ = 0', s, [], v23=bool(i & 1)); fl = dict(FILES)
    else:
        d = bytearray(FILES[r.choice(['few.png', 'fewp.png', 'many.png', 'block.png'])]); data = fz
        for _ in range(r.choice([0, 1, 1, 3])): at = r.randrange(8, len(d) - 4); d[at:at + 4] = r.choice([r.randbytes(4), b'\xff' * 4, bytes(4)])
        if r.random() < .2: d = d[:r.randrange(len(d))]
        fl = {'p.png': bytes(d)}
    try: d, p, _ = run('gmrun-check', data, 2, r.choice([None, 0]), fl)
    except subprocess.TimeoutExpired: return 'timeout %d' % i
    shutil.rmtree(d)
    return '' if p.returncode in (0, 1) and 'runtime error' not in p.stderr and 'Sanitizer' not in p.stderr else '%d: ' % i + next((l for l in p.stderr.splitlines() if 'runtime error' in l or 'SUMMARY' in l), 'code %d' % p.returncode)
with ThreadPoolExecutor(4) as ex: z = [x for x in ex.map(fuzz, range(20000)) if x is not None]
low = game('_i = 0\nwhile _i < 400:\n    a = sprite_add("many.png", 1, 0, 0, 0, 0)\n    sprite_merge(a, 0)\n    b = background_create_color(900, 900, _i)\n    _i += 1', 'draw_sprite(0, 0, 9, 9)', []); lows = 0
for mb in range(6, 30, 3):
    d, p, _ = run('gmrun32', low, 2, 0, FILES, mb << 20); extra += 1
    if p.returncode < 0: fails.append(1); print('FAIL with %d MB of memory: code %d' % (mb, p.returncode))
cr = [x for x in z if x]; print('%d of %d sprite checks passed\n%d damaged pictures and strange calls, %d crashes' % (len(res) + extra - len(fails), len(res) + extra, len(z), len(cr))); [print(c) for c in cr[:8]]
shutil.rmtree(TMP, ignore_errors=True); sys.exit(bool(fails or cr))
