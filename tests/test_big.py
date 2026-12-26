"""Big games: pages with more than 256 colours, files read piece by piece, little memory; then damaged files in that mode."""
import os, random, re, resource, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game; from minigml import gml
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1')
B = os.path.join(os.path.dirname(__file__), '..', 'build'); T = tempfile.mkdtemp(); R = random.Random(5); fails = []; n = 0
def ok(name, good, why=''):
    global n; n += 1
    if not good: fails.append(name); print('FAIL', name, why)
W = 256; page = bytearray(R.randbytes(W * W * 4))
for i in range(0, len(page), 4): page[i+3] = 255 if R.random() < .8 else 0
RECT = [(0, 0, 16, 16), (16, 0, 16, 16), (40, 3, 20, 30), (100, 50, 60, 40), (5, 60, 90, 70), (0, 0, 32, 32), (240, 240, 16, 16), (120, 60, 17, 9)]      # some overlap; two have more than 256 colours
def game(extra=0, real=True, size=512, tint=False):
    g = Game(True); g.real = real; g.level = 0; g.pages.append((W, W, bytes(page)))
    for k in range(extra): g.pages.append((size, size, R.randbytes(size * size * 4)))
    for i, (x, y, w, h) in enumerate(RECT): g.tpags.append((x, y, w, h, 0, 0, w, h, w, h, 0)); g.sprite('s%d' % i, w, h, [i], 0, 0)
    for k in range(extra): g.tpags.append((0, 0, 100, 100, 0, 0, 100, 100, 100, 100, k + 1)); g.sprite('b%d' % k, 100, 100, [len(RECT) + k], 0, 0)
    d = 'draw_clear(0)\n' + ''.join('draw_sprite(%d, 0, %d, %d)\n' % (i, *AT[i]) for i in range(len(RECT)))
    if tint: d += ''.join('draw_sprite_ext(%d, 0, 60, %d, 1.5, -0.7, %d, %d, 0.6)\n' % (i, 20 + 15 * i, 25 * i, R.randrange(1 << 24)) for i in range(len(RECT)))
    d += ''.join('draw_sprite(%d, 0, 700, 700)\n' % (len(RECT) + k) + 'draw_sprite(%d, 0, 210, %d)\n' % (len(RECT) + k, k * 3) for k in range(extra))
    g.roomx['r'] = dict(size=(320, 200), color=0); g.obj('o', [(8, 0, g.code('d', gml(d)))]); g.room('r', [(0, 0, 0, 100000)]); return g.build()
AT = [(0, 0), (20, 0), (40, 0), (0, 40), (70, 40), (65, 0), (170, 0), (170, 40)]
def run(exe, data, name, whole=None, mem=0, frames=2):
    p = os.path.join(T, name); open(p, 'wb').write(data); e = dict(os.environ); out = p + '.ppm'
    if whole is not None: e['GMRUN_WHOLE'] = str(whole)
    r = subprocess.run([os.path.join(B, exe), 'run', p, str(frames), '3000000', out], capture_output=True, text=True, errors='replace', timeout=60, env=e, preexec_fn=(lambda: resource.setrlimit(resource.RLIMIT_AS, (mem, mem))) if mem else None)
    pic = open(out, 'rb').read() if os.path.exists(out) else None
    for f in (p, out): os.path.exists(f) and os.unlink(f)
    return r, pic
want = bytearray(320 * 200 * 3)
for (x, y, w, h), (X, Y) in zip(RECT, AT):
    for j in range(h):
        for i in range(w):
            q = ((y + j) * W + x + i) * 4
            if page[q+3]: o = ((Y + j) * 320 + X + i) * 3; want[o:o+3] = bytes(((page[q] >> 3) * 255 // 31, (page[q+1] >> 2) * 255 // 63, (page[q+2] >> 3) * 255 // 31))
plain, plain_old, tint = game(), game(real=False), game(tint=True)
for exe in ('gmrun', 'gmrun32', 'gmrun-check'):
    for nm, d, lim in (('whole', plain, None), ('pieces', plain, 0), ('other order', plain_old, 0)):
        r, pic = run(exe, d, 'a', lim); got = pic.split(b'\n', 3)[3] if pic else b''; bad = [i for i in range(0, len(want), 3) if got[i:i+3] != want[i:i+3]] if pic else [-1]
        ok('many colours, %s [%s]' % (nm, exe), not bad and not r.returncode, '%d wrong, first at %s %s' % (len(bad), divmod(bad[0] // 3, 320) if bad else '', r.stdout[-200:] + r.stderr[-600:]))
    a, b = run(exe, tint, 'b'), run(exe, tint, 'b', 0); ok('turned and tinted [%s]' % exe, a[1] and a[1] == b[1] and not b[0].returncode, b[0].stderr[-600:])
big = game(40); assert len(big) > 40 << 20          # 40 pages of 1 MB, all of them drawn
full = run('gmrun32', big, 'c')
r, pic = run('gmrun32', big, 'c', 1 << 20, 32 << 20); ok('%d MB file with 32 MB of memory' % (len(big) >> 20), pic and pic == full[1] and not r.returncode, r.stdout[-300:] + r.stderr[-300:])
r, pic = run('gmrun32', big, 'c', None, 32 << 20); ok('message when it does not fit', r.returncode == 1 and 'more than there is' in r.stderr, r.stderr[-300:])
r, _ = run('gmrun-check', big[:len(big) // 2], 'c', 0); ok('file cut in half', r.returncode == 1 and 'cut short' in r.stderr, r.stderr[-300:])
# shaders: the same pictures, once on a page with few colours and once with noise in an unused corner, which cuts the page up
VS = 'uniform mat4 gm_Matrices[5];\nattribute vec3 in_Position; attribute vec4 in_Colour; attribute vec2 in_TextureCoord; varying vec2 v; varying vec4 k; void main() { gl_Position = gm_Matrices[4] * vec4(in_Position, 1.0); v = in_TextureCoord; k = in_Colour; }'
FS = lambda body: 'precision mediump float; uniform sampler2D gm_BaseTexture; uniform sampler2D other; uniform vec4 box; varying vec2 v; varying vec4 k; void main() { vec4 t = texture2D(gm_BaseTexture, v); ' + body + ' }'
SH = ['gl_FragColor = vec4(1.0 - t.r, t.g, t.b, t.a) * k;', 'gl_FragColor = vec4(v.x, v.y, t.b, 1.0);', 'vec4 s = vec4(0.0); for (int i = -1; i <= 1; i++) for (int j = -1; j <= 1; j++) s += texture2D(gm_BaseTexture, v + vec2(float(i), float(j)) / 64.0); gl_FragColor = s / 9.0;',
      'gl_FragColor = vec4(texture2D(other, fract(v * 2.0) / 2.0).rgb, 1.0);', 'vec2 p = (v - box.xy) / (box.zw - box.xy); gl_FragColor = vec4(p, t.b, 1.0);']
def shaded(noise, cache=0):
    g = Game(True); g.real = True
    for n in range(2):
        d = bytearray(64 * 64 * 4)
        for y in range(4, 28):
            for x in [*range(4, 28), *range(36, 60)]: q = (y * 64 + x) * 4; d[q:q+4] = bytes((x // 4 * 16, y // 4 * 32, 80 + 100 * n, 255))
        if noise:
            for y in range(40, 64):
                for x in range(64): q = (y * 64 + x) * 4; d[q:q+4] = R.randbytes(3) + b'\xff'
        g.pages.append((64, 64, bytes(d)))
        for x in (2, 32): g.tpags.append((x, 2, 30, 28, 0, 0, 30, 28, 30, 28, n)); g.sprite('p%d%d' % (n, x), 30, 28, [len(g.tpags) - 1], 0, 0)
    for i, b in enumerate(SH): g.shaders.append(('shd_%d' % i, VS, FS(b)))
    d = 'draw_clear(0)\nu = sprite_get_uvs(1, 0)\n'
    for i in range(len(SH)): d += 'shader_set(%d)\ntexture_set_stage(shader_get_sampler_index(%d, "other"), sprite_get_texture(2, 0))\nshader_set_uniform_f(shader_get_uniform(%d, "box"), array_get(u, 0), array_get(u, 1), array_get(u, 2), array_get(u, 3))\ndraw_sprite(0, 0, 5, %d)\ndraw_sprite_ext(1, 0, 60, %d, 1, 1, 0, 65535, 1)\ndraw_sprite_ext(1, 0, 120, %d, 1.5, 1.2, 20, 16777215, 1)\nshader_reset()\n' % (i, i, i, i * 38, i * 38, i * 38)
    g.roomx['r'] = dict(size=(200, 200), color=0); g.obj('o', [(8, 0, g.code('d', gml(d)))]); g.room('r', [(0, 0, 0, 100000)]); return g.build()
for exe in ('gmrun', 'gmrun32', 'gmrun-check'):
    r, a = run(exe, shaded(0), 's'); r2, b = run(exe, shaded(1), 's', 0); px = lambda z: z.split(b'\n', 3)[3] if z else b''
    bad = [i for i, (m, n_) in enumerate(zip(px(a), px(b))) if abs(m - n_) > 9]; used = [len(set(px(a)[i * 38 * 600 : (i + 1) * 38 * 600])) for i in range(5)]
    ok('shaders on a cut-up page [%s]' % exe, a and b and not bad and min(used) > 3 and 'cannot be used' not in r.stdout + r.stderr, '%d wrong, first %s; %s; %s' % (len(bad), divmod(bad[0] // 3, 200) if bad else '', used, (r.stdout + r2.stdout + r2.stderr)[-500:]))
base = game(3, size=40, tint=True); stop = time.time() + float(os.environ.get('FUZZ_SECONDS', 10)); spots = [m.start() for m in re.finditer(b'TXTR|AUDO|TPAG|STRG|IHDR|IDAT', base)]
def fuzz(i):
    if time.time() > stop: return None
    r = random.Random(i); d = bytearray(base)
    for _ in range(r.choice([1, 1, 2, 6])): at = r.choice(spots) + r.randrange(300) if r.random() < .8 else r.randrange(len(d)); at = min(at, len(d) - 4); d[at:at + 4] = r.choice([r.randbytes(4), b'\xff\xff\xff\xff', bytes(4), (int.from_bytes(d[at:at+4], 'little') + r.choice([1, -1, 4, 64, -64]) & 0xFFFFFFFF).to_bytes(4, 'little')])
    if r.random() < .1: d = d[:r.randrange(len(d))]
    try: q, _ = run('gmrun-check', bytes(d), 'z%d' % i, r.choice([0, 0, None]))
    except subprocess.TimeoutExpired: return 'timeout %d' % i
    if (q.returncode in (0, 1) or 'cannot write the picture' in q.stderr) and 'runtime error' not in q.stderr and 'Sanitizer' not in q.stderr: return ''
    return '%d: ' % i + next((l for l in q.stderr.splitlines() if 'runtime error' in l or 'SUMMARY' in l), 'code %d' % q.returncode)
with ThreadPoolExecutor(4) as ex: z = [x for x in ex.map(fuzz, range(20000)) if x is not None]
cr = [x for x in z if x]; print('%d of %d big-file checks passed\n%d damaged files, %d crashes' % (n - len(fails), n, len(z), len(cr))); [print(c) for c in cr[:6]]
sys.exit(bool(fails or cr))
