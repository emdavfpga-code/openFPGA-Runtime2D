"""Shader tests. Generated games draw with GLSL ES text from a SHDR chunk; the expected pixels are worked out here in plain Python."""
import math, os, random, re, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game; from minigml import gml
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1'); B = os.path.join(os.path.dirname(__file__), '..', 'build'); TMP = tempfile.mkdtemp(); W, H = 64, 48
PRE_V = '''#define LOWPREC lowp
#define MATRIX_VIEW 0
#define MATRIX_PROJECTION 1
#define MATRIX_WORLD 2
#define MATRIX_WORLD_VIEW 3
#define MATRIX_WORLD_VIEW_PROJECTION 4
#define MATRICES_MAX 5
uniform mat4 gm_Matrices[MATRICES_MAX];
'''
PRE_F = '''precision mediump float;
#define LOWPREC lowp
uniform sampler2D gm_BaseTexture;
uniform bool gm_PS_FogEnabled;
uniform vec4 gm_FogColour;
uniform bool gm_AlphaTestEnabled;
uniform float gm_AlphaRefValue;
void DoAlphaTest(vec4 SrcColour) { if (gm_AlphaTestEnabled) { if (SrcColour.a <= gm_AlphaRefValue) { discard; } } }
void DoFog(inout vec4 SrcColour, float fogval) { if (gm_PS_FogEnabled) { SrcColour = mix(SrcColour, gm_FogColour, clamp(fogval, 0.0, 1.0)); } }
#define _YY_GLSLES_ 1
'''
VS = '''//
// Simple passthrough vertex shader
//
attribute vec3 in_Position;                  // (x,y,z)
//attribute vec3 in_Normal;                  // (x,y,z)     unused in this shader.
attribute vec4 in_Colour;                    // (r,g,b,a)
attribute vec2 in_TextureCoord;              // (u,v)
varying vec2 v_vTexcoord;
varying vec4 v_vColour;
void main()
{
    vec4 object_space_pos = vec4( in_Position.x, in_Position.y, in_Position.z, 1.0);
    gl_Position = gm_Matrices[MATRIX_WORLD_VIEW_PROJECTION] * object_space_pos;
    v_vColour = in_Colour;
    v_vTexcoord = in_TextureCoord;
}
'''
VSPOS = VS.replace('void main()', 'varying vec2 v_pos;\nvoid main()').replace('v_vColour = in', 'v_pos = in_Position.xy; v_vColour = in')
HEAD = 'varying vec2 v_vTexcoord;\nvarying vec4 v_vColour;\n'
TEX = 'texture2D( gm_BaseTexture, v_vTexcoord )'
# two pages: one with few colours (stored with a palette) and one with many
few = lambda x, y: ((x // 4) * 32 + 16 & 255, (y // 4) * 32 + 8 & 255, ((x // 4) ^ (y // 4)) * 32 + 4 & 255, 255 if (x // 4 + y // 4) % 5 else 0)
many = lambda x, y: (x * 8 + 4 & 255, y * 8 + 2 & 255, (x ^ y) * 8 & 255, 255 if (x + y) % 5 else 0)
# the picture reader keeps no colour for pixels that cannot be seen
_f, _m = few, many; few, many = (lambda x, y, f=f: f(x, y) if f(x, y)[3] else (0, 0, 0, 0) for f in (_f, _m))
page = lambda f: (32, 32, b''.join(bytes(f(x, y)) for y in range(32) for x in range(32)))
LUTP = [(248, 0, 0), (0, 248, 0), (0, 0, 248), (248, 248, 0), (0, 248, 248), (248, 0, 248), (128, 128, 128), (64, 200, 120)]
lutpage = (8, 2, b''.join(bytes((*(LUTP[x] if y == 0 else LUTP[7 - x]), 255)) for y in range(2) for x in range(8)))
import gmfile
_b = Game.build
def build(s):                                   # rooms of 64 x 48
    d = bytearray(_b(s)); i = d.index(b'ROOM') + 8; n = int.from_bytes(d[i:i+4], 'little')
    for k in range(n): p = int.from_bytes(d[i+4+4*k:i+8+4*k], 'little'); d[p+8:p+16] = W.to_bytes(4, 'little') + H.to_bytes(4, 'little')
    return bytes(d)
def game(fs, draw, pg=few, vs=VS, create='pass', extra=(), v23=False, views=None, pre=True):
    g = Game(v23); g.pages += [page(pg), lutpage]; g.tpags += [(0, 0, 32, 32, 0, 0, 32, 32, 32, 32, 0), (0, 0, 8, 2, 0, 0, 8, 2, 8, 2, 1)]; g.sprite('s', 32, 32, [0]); g.sprite('lut', 8, 2, [1])
    for i, (v, f) in enumerate([(vs, fs), *extra]): g.shaders.append(('shd_%d' % i, (PRE_V if pre else '') + v, (PRE_F if pre else '') + f))
    g.obj('o', [(0, 0, g.code('create', gml(create))), (8, 0, g.code('draw', gml(draw)))]); g.roomx['r'] = dict(color=0x503020, **(dict(views=views) if views else {})); g.room('r', [(0, 0, 0, 100000)]); return build(g)
BG = (0x20, 0x30, 0x50)
cases = []                                      # name, file, picture function or None, text in the output, tolerance in steps of the screen format
def case(name, data, want=None, out=(), tol=1): cases.append((name, data, want, out, tol + ('full colour' in name)))       # such pages may be kept in the colours of the screen: one step more
def mix(a, b, t): return tuple(x + (y - x) * t for x, y in zip(a, b))
def clamp(x, a=0., b=1.): return min(max(x, a), b)
def fetch(pg, x, y): return tuple(c / 255 for c in pg(int(clamp(x, 0, 31)), int(clamp(y, 0, 31))))
def quad(pg, f, x0=8, y0=6, sx=1, sy=1, bg=BG):       # f(texel, u, v, x, y) gives r, g, b, a; u, v in texture pixels
    def want(x, y):
        u, v = (x + .5 - x0) / sx, (y + .5 - y0) / sy
        if not (0 <= u < 32 and 0 <= v < 32): return bg
        r = f(fetch(pg, u, v), u, v, x, y)
        if r is None: return bg
        a = clamp(r[3]); return tuple(clamp(c) * 255 * a + b * (1 - a) for c, b in zip(r, bg))
    return want
SPR = 'shader_set(0)\n%sdraw_sprite(0, 0, 8, 6)\nshader_reset()'
def both(name, body, f, draw=SPR % '', create='pass', tol=1, head='', force=True, **k):
    """the same shader on a page with a palette, on one without, and once more written so that it must run for every pixel"""
    fs = HEAD + head + 'void main()\n{\n' + body + '\n}\n'; slow = HEAD + head + 'void main()\n{\n' + body + '\ngl_FragColor.r += step( 5.0, v_vTexcoord.x );\n}\n'
    for pn, pg in (('palette', few), ('full colour', many)):
        case('%s, %s' % (name, pn), game(fs, draw, pg, create=create, **k), quad(pg, f), tol=tol)
        if force: case('%s, %s, every pixel' % (name, pn), game(slow, draw, pg, create=create, **k), quad(pg, f), tol=tol)

both('pass', 'gl_FragColor = v_vColour * %s;' % TEX, lambda t, u, v, x, y: t, tol=0)
both('no prologue', 'gl_FragColor = v_vColour * %s;' % TEX, lambda t, u, v, x, y: t, tol=0, pre=False)
both('tint', 'gl_FragColor = v_vColour * %s;' % TEX, lambda t, u, v, x, y: (t[0] * 200 / 255, t[1] * 100 / 255, t[2] * 50 / 255, t[3] * .5), draw='shader_set(0)\ndraw_sprite_ext(0, 0, 8, 6, 1, 1, 0, %d, 0.5)\nshader_reset()' % (200 | 100 << 8 | 50 << 16), tol=2)
def grey(t, *a): g = .299 * t[0] + .587 * t[1] + .114 * t[2]; return (g, g, g, t[3])
both('grey', 'vec4 c = %s; float g = dot(c.rgb, vec3(0.299, 0.587, 0.114)); gl_FragColor = v_vColour * vec4(g, g, g, c.a);' % TEX, grey)
U = 'u = shader_get_uniform(0, "u_flash")\nw = shader_get_uniform(0, "u_col")\n'
both('flash', 'vec4 c = %s; c.rgb = mix(c.rgb, u_col, u_flash); gl_FragColor = c;' % TEX, lambda t, *a: (*mix(t[:3], (1, .5, 0), .75), t[3]), head='uniform float u_flash;\nuniform vec3 u_col;\n', create=U, draw=SPR % 'shader_set_uniform_f(u, 0.75)\nshader_set_uniform_f(w, 1, 0.5, 0)\n')
# palette swap with uniform arrays
SW = 'uniform vec3 u_from[4];\nuniform vec3 u_to[4];\n'
frm = [tuple(c / 255 for c in few(x * 4, 8)[:3]) for x in range(4)]; to = [(1, 0, 0), (0, 1, 0), (0, 0, 1), (1, 1, 1)]
def swap(t, *a):
    for p, q in zip(frm, to):
        if math.dist(p, t[:3]) < .01: return (*q, t[3])
    return t
arr = lambda n, l: '%s = array_create(12)\n' % n + ''.join('%s[%d] = %r\n' % (n, i, round(float(x), 6)) for i, x in enumerate(l))
both('palette swap, uniform arrays', 'vec4 c = %s;\nfor (int i = 0; i < 4; i++) { if (distance(c.rgb, u_from[i]) < 0.01) { c.rgb = u_to[i]; break; } }\ngl_FragColor = c;' % TEX, swap, head=SW, create=arr('p', sum(frm, ())) + arr('q', sum(to, ())),
     draw=SPR % 'shader_set_uniform_f_array(shader_get_uniform(0, "u_from"), p)\nshader_set_uniform_f_array(shader_get_uniform(0, "u_to[0]"), q)\n')
# palette swap with a second texture, from a sprite and from a surface
def lut(row): return lambda t, *a: (*(c / 255 for c in (LUTP[int(t[0] * 7.99)] if row == 0 else LUTP[7 - int(t[0] * 7.99)])), t[3])
LB = 'vec4 c = %s; vec4 p = texture2D( u_pal, vec2( c.r * 0.99875, u_row ) ); gl_FragColor = vec4( p.rgb, c.a );' % TEX; LH = 'uniform sampler2D u_pal;\nuniform float u_row;\n'
for row in (0, 1): both('palette texture, row %d' % row, LB, lut(row), head=LH, create='s = shader_get_sampler_index(0, "u_pal")\nu = shader_get_uniform(0, "u_row")\n', draw=SPR % ('texture_set_stage(s, sprite_get_texture(1, 0))\nshader_set_uniform_f(u, %r)\n' % (row * .5 + .25)))
both('palette surface', LB, lut(0), head=LH, create='s = shader_get_sampler_index(0, "u_pal")\nu = shader_get_uniform(0, "u_row")\nq = surface_create(8, 2)\n', draw='surface_set_target(q)\ndraw_clear_alpha(0, 1)\ndraw_sprite(1, 0, 0, 0)\nsurface_reset_target()\n' + SPR % 'texture_set_stage(s, surface_get_texture(q))\nshader_set_uniform_f(u, 0.25)\n')
# neighbours: outline and blur, with texel sizes from the script
OH = 'uniform vec2 u_px;\n'; OC = 'u = shader_get_uniform(0, "u_px")\nt = sprite_get_texture(0, 0)\n'; OD = SPR % 'shader_set_uniform_f(u, texture_get_texel_width(t), texture_get_texel_height(t))\n'
def outline(pg): return lambda t, u, v, x, y: t if t[3] > 0 else (1, 1, 1, 1) if max(fetch(pg, u + d, v + e)[3] for d, e in ((1, 0), (-1, 0), (0, 1), (0, -1))) > 0 else (0, 0, 0, 0)
def blur(pg): return lambda t, u, v, x, y: tuple(sum(fetch(pg, u + d, v + e)[k] for d in (-1, 0, 1) for e in (-1, 0, 1)) / 9 for k in range(4))
for pn, pg in (('palette', few), ('full colour', many)):
    case('outline, ' + pn, game(HEAD + OH + 'void main() { vec4 c = %s; float a = 0.0; a = max(a, texture2D(gm_BaseTexture, v_vTexcoord + vec2(u_px.x, 0.0)).a); a = max(a, texture2D(gm_BaseTexture, v_vTexcoord - vec2(u_px.x, 0.0)).a);\n a = max(a, texture2D(gm_BaseTexture, v_vTexcoord + vec2(0.0, u_px.y)).a); a = max(a, texture2D(gm_BaseTexture, v_vTexcoord - vec2(0.0, u_px.y)).a); if (c.a == 0.0 && a > 0.0) c = vec4(1.0); gl_FragColor = c; }' % TEX, OD, pg, create=OC), quad(pg, outline(pg)))
    case('blur, ' + pn, game(HEAD + OH + '#define R 1\nvoid main() { vec4 s = vec4(0.0); for (int x = -R; x <= R; x++) for (int y = -R; y <= R; ++y) s += texture2D(gm_BaseTexture, v_vTexcoord + u_px * vec2(float(x), float(y))); gl_FragColor = s / 9.0; }', OD, pg, create=OC), quad(pg, blur(pg)), tol=2)
wave = lambda pg: lambda t, u, v, x, y: fetch(pg, (u / 32 + math.sin(v / 32 * 12 + 1.5) * .05) * 32, v)
case('wave', game(HEAD + 'uniform float u_t;\nvoid main() { vec2 p = v_vTexcoord; p.x += sin(p.y * 12.0 + u_t) * 0.05; gl_FragColor = v_vColour * texture2D(gm_BaseTexture, p); }', SPR % 'shader_set_uniform_f(shader_get_uniform(0, "u_t"), 1.5)\n', many), quad(many, wave(many)))
case('twice the size', game(HEAD + 'void main() { gl_FragColor = vec4(v_vTexcoord, 0.5, 1.0); }', 'shader_set(0)\ndraw_sprite_ext(0, 0, -6, -4, 2, 1.5, 0, 16777215, 1)\nshader_reset()'), quad(few, lambda t, u, v, x, y: (u / 32, v / 32, .5, 1), -6, -4, 2, 1.5))
case('positions, passed on', game(HEAD + 'varying vec2 v_pos;\nvoid main() { gl_FragColor = vec4(v_pos.x / 64.0, v_pos.y / 48.0, 0.0, 1.0); }', SPR % '', vs=VSPOS), quad(few, lambda t, u, v, x, y: ((x + .5) / 64, (y + .5) / 48, 0, 1)))
case('positions in a view', game(HEAD + 'varying vec2 v_pos;\nvoid main() { gl_FragColor = vec4(v_pos.x / 64.0, v_pos.y / 48.0, 0.0, 1.0); }', SPR % '', vs=VSPOS, views=[[1, 5, 3, 64, 48, 0, 0, 64, 48, 0, 0, -1, -1, -1]]), quad(few, lambda t, u, v, x, y: ((x + 5.5) / 64, (y + 3.5) / 48, 0, 1), 3, 3))
case('gl_FragCoord', game(HEAD + 'void main() { vec4 c = %s; if (mod(floor(gl_FragCoord.y), 2.0) == 1.0) discard; gl_FragColor = vec4(gl_FragCoord.x / 64.0, c.g, 0.0, 1.0); }' % TEX, SPR % ''), quad(few, lambda t, u, v, x, y: None if y % 2 else ((x + .5) / 64, t[1], 0, 1)))
case('texture position turned over and scaled', game('varying vec2 a, b;\nvarying mediump vec4 v_c;\nvoid main() { gl_FragColor = vec4(a, b.y, 1.0) * v_c; }', SPR % '', vs='attribute vec3 in_Position; attribute vec4 in_Colour; attribute vec2 in_TextureCoord;\nuniform float k; varying vec2 a, b; varying vec4 v_c; void main() { gl_Position = gm_Matrices[MATRIX_PROJECTION] * (gm_Matrices[MATRIX_WORLD_VIEW] * vec4(in_Position, 1.0)); a = vec2(1.0) - in_TextureCoord; b = in_Position.xy / vec2(64.0, 48.0); v_c = vec4(in_Colour.rgb * 0.5 + 0.5, in_Colour.a); }'), quad(few, lambda t, u, v, x, y: (1 - u / 32, 1 - v / 32, (y + .5) / 48, 1)))
case('moved by the vertex shader', game(HEAD + 'void main() { gl_FragColor = %s; }' % TEX, SPR % '', vs=VS.replace('v_vColour =', 'gl_Position.x += 0.5; v_vColour =')), quad(few, lambda t, *a: t), out=[('vertex shader moves the corners', 1)], tol=0)
# shapes and letters use a white picture
case('rectangle', game(HEAD + 'uniform vec4 c;\nvoid main() { gl_FragColor = v_vColour * %s * c; }' % TEX, 'shader_set(0)\nshader_set_uniform_f(shader_get_uniform(0, "c"), 0.5, 1, 0.25, 1)\ndraw_set_color(16777215)\ndraw_rectangle(8, 6, 39, 37, 0)\nshader_reset()'), quad(few, lambda *a: (.5, 1, .25, 1)))
case('rectangle, by position', game(HEAD + 'varying vec2 v_pos;\nvoid main() { gl_FragColor = vec4(fract(v_pos / 16.0), v_vColour.b, 1.0); }', 'shader_set(0)\ndraw_set_color(16711680)\ndraw_rectangle(8, 6, 39, 37, 0)\nshader_reset()', vs=VSPOS), quad(few, lambda t, u, v, x, y: ((x + .5) / 16 % 1, (y + .5) / 16 % 1, 1, 1)))
# only the wanted surface and mode
case('to a see-through surface, added', game(HEAD + 'void main() { gl_FragColor = vec4(%s.rgb * 0.5, 1.0); }' % TEX, 'surface_set_target(q)\ndraw_clear_alpha(0, 0)\nshader_set(0)\ndraw_sprite(0, 0, 0, 0)\nshader_reset()\nsurface_reset_target()\ngpu_set_blendmode(1)\ndraw_surface(q, 8, 6)\ngpu_set_blendmode(0)', create='q = surface_create(32, 32)'), lambda x, y: tuple(b + (c * 127.5 if 8 <= x < 40 and 6 <= y < 38 else 0) for b, c in zip(BG, fetch(few, x - 8, y - 6))), tol=2)
case('surface through a shader', game(HEAD + 'void main() { vec4 c = %s; gl_FragColor = vec4(1.0 - c.rgb, 1.0); }' % TEX, 'surface_set_target(q)\ndraw_clear_alpha(0, 1)\ndraw_sprite(0, 0, 0, 0)\nsurface_reset_target()\nshader_set(0)\ndraw_surface(q, 8, 6)\nshader_reset()', create='q = surface_create(32, 32)'), quad(few, lambda t, *a: (*(1 - c * (t[3] > 0) for c in t[:3]), 1)))
# a uniform that picks a branch; the same shader several times with different numbers in one frame
SWB = 'uniform int u_mode;\nvoid main() { vec4 c = %s;\nif (u_mode == 1) c.rgb = 1.0 - c.rgb; else if (u_mode == 2) { c = vec4(v_vTexcoord, 0.0, 1.0); } else c.rgb = c.gbr; gl_FragColor = c; }' % TEX
for m, f in ((0, lambda t, *a: (t[1], t[2], t[0], t[3])), (1, lambda t, *a: (1 - t[0], 1 - t[1], 1 - t[2], t[3])), (2, lambda t, u, v, x, y: (u / 32, v / 32, 0, 1))):
    for pn, pg in (('palette', few), ('full colour', many)): case('branch %d, %s' % (m, pn), game(HEAD + SWB, SPR % 'shader_set_uniform_i(u, 2)\ndraw_sprite(0, 0, 60, 6)\nshader_set_uniform_i(u, 0)\ndraw_sprite(0, 0, 60, 6)\nshader_set_uniform_i(u, %d)\n' % m + '\ndraw_sprite(0, 0, 60, 60)', pg, create='u = shader_get_uniform(0, "u_mode")'), lambda x, y, f=f, pg=pg: quad(pg, f)(x, y) if x < 60 else None)
case('two shaders in turn', game(HEAD + 'void main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }', 'shader_set(0)\ndraw_sprite(0, 0, 8, 6)\nshader_set(1)\ndraw_sprite(0, 0, 8, 6)\nshader_reset()\nshow_debug_message(shader_get_name(1))\nshow_debug_message(shader_current())', extra=[(VS, HEAD + 'void main() { gl_FragColor = vec4(0.0, %s.g, 1.0, 1.0); }' % TEX)]), quad(few, lambda t, *a: (0, t[1], 1, 1)), out=[('shd_1', 2)])
# language: each line is worked out for the numbers x = 0.25 .. 11.75 (one per screen row) and shown as value / 8 + 0.5
x_ = lambda y: (y + .5) / 4
EX = [('sin(x)', math.sin), ('cos(x)', math.cos), ('tan(x * 0.1)', lambda x: math.tan(x * .1)), ('asin(x / 12.0)', lambda x: math.asin(x / 12)), ('acos(x / 12.0)', lambda x: math.acos(x / 12)), ('atan(x)', math.atan), ('atan(x - 5.0, 2.0 - x)', lambda x: math.atan2(x - 5, 2 - x)), ('pow(x, 0.5)', math.sqrt), ('pow(2.0, x * 0.1)', lambda x: 2 ** (x * .1)), ('exp(-x)', lambda x: math.exp(-x)), ('log(x)', math.log), ('exp2(x * 0.1)', lambda x: 2 ** (x * .1)), ('log2(x)', math.log2), ('sqrt(x)', math.sqrt), ('inversesqrt(x)', lambda x: x ** -.5), ('abs(x - 6.0) - 3.0', lambda x: abs(x - 6) - 3),
 ('sign(x - 6.0)', lambda x: (x > 6) - (x < 6)), ('floor(x) * 0.25', lambda x: math.floor(x) * .25), ('ceil(x) * 0.25', lambda x: math.ceil(x) * .25), ('fract(-x)', lambda x: -x % 1), ('mod(x, 3.0)', lambda x: x % 3), ('mod(-x, 3.0)', lambda x: -x % 3), ('min(x, 2.0)', lambda x: min(x, 2)), ('max(1.0, x * 0.25)', lambda x: max(1, x / 4)), ('clamp(x, 1.0, 3.0)', lambda x: clamp(x, 1, 3)), ('mix(1.0, -1.0, x / 12.0)', lambda x: 1 - x / 6), ('step(4.0, x)', lambda x: float(x >= 4)), ('smoothstep(2.0, 9.0, x)', lambda x: (lambda t: t * t * (3 - 2 * t))(clamp((x - 2) / 7))),
 ('length(vec2(x, 3.0)) * 0.25', lambda x: math.hypot(x, 3) / 4), ('distance(vec3(x, 1.0, 2.0), vec3(1.0)) * 0.25', lambda x: math.hypot(x - 1, 1) / 4), ('dot(vec2(x, 1.0), vec2(0.25, -1.0))', lambda x: x / 4 - 1), ('cross(vec3(x, 1.0, 0.0), vec3(0.0, 1.0, 0.0)).z * 0.25', lambda x: x / 4), ('normalize(vec2(x, 2.0)).x', lambda x: x / math.hypot(x, 2)), ('reflect(vec2(x, 1.0), vec2(0.0, 1.0)).y', lambda x: -1), ('refract(normalize(vec2(x, -1.0)), vec2(0.0, 1.0), 0.5).x', lambda x: .5 * x / math.hypot(x, 1)), ('faceforward(vec2(x * 0.25), vec2(1.0), vec2(1.0)).x', lambda x: -x / 4),
 ('radians(x * 10.0)', lambda x: math.radians(x * 10)), ('degrees(x * 0.01)', lambda x: math.degrees(x * .01)), ('x > 3.0 && x < 5.0 || x > 10.0 ? 1.0 : -1.0', lambda x: 1 if 3 < x < 5 or x > 10 else -1), ('(x > 3.0) ^^ (x > 5.0) ? 1.0 : 0.0', lambda x: float((x > 3) != (x > 5))), ('float(int(x) / 3)', lambda x: int(x) // 3), ('float(int(-x) / 3)', lambda x: -(int(x) // 3)), ('float(bool(floor(x)))', lambda x: float(x >= 1)), ('any(lessThan(vec2(x, 9.0), vec2(4.0))) ? 1.0 : 0.0', lambda x: float(x < 4)), ('all(greaterThanEqual(vec2(x, 9.0), vec2(4.0))) ? 1.0 : 0.0', lambda x: float(x >= 4)),
 ('(not(equal(vec2(floor(x), 1.0), vec2(1.0)))).x ? 1.0 : 0.0', lambda x: float(math.floor(x) != 1)), ('vec4(x, 1.0, 2.0, 3.0).wzyx.w * 0.25', lambda x: x / 4), ('swz(x)', lambda x: x / 4 - 1), ('(mat2(1.0, 2.0, 3.0, 4.0) * vec2(x, 1.0)).y * 0.1', lambda x: (2 * x + 4) / 10), ('(vec2(x, 1.0) * mat2(1.0, 2.0, 3.0, 4.0)).y * 0.1', lambda x: (3 * x + 4) / 10), ('(mat3(2.0) * mat3(x))[1][1] * 0.1', lambda x: x / 5), ('mat2(x)[0].y', lambda x: 0), ('arr(int(x))', lambda x: [3, 1, -2, .5][min(int(x), 3)]), ('loops(x)', lambda x: min(int(x), 5) * .5), ('early(x)', lambda x: -1 if x < 2 else 1 if x < 6 else 3), ('io(x)', lambda x: x / 4 + 1),
 ('SQ(x + 1.0) * 0.02', lambda x: (x + 1) ** 2 * .02), ('count_(x)', lambda x: 3 - (int(x) in (0, 1, 2))), ('0x10 == 16 ? 1.5 : 0.0', lambda x: 1.5), ('1e1 * .1 + 2. * 1.5E-1', lambda x: 1.3), ('whl(x)', lambda x: 2 ** min(int(x), 3) / 4), ('float(5 / 2) + float(-7 / 2)', lambda x: -1), ('gm(x)', lambda x: 1), ('U4[int(mod(x, 4.0))]', lambda x: [1, -1, 2, .25][int(x % 4)])]
FUN = '''uniform float U4[4];
#define SQ(v) ((v) * (v))
#if defined(GL_ES) && (SQ(2) == 4) && !defined(NOPE)
const float ONE = 1.0;
#elif 1
broken here
#else
broken too
#endif
#ifndef GL_ES
more broken
#endif
float swz(float x) { vec4 v = vec4(0.0); v.zx = vec2(x, 4.0); v.w -= v.x; v.xy = v.zw; return (v.r + v.g) * 0.25; }
float arr(int i) { float a[4]; a[0] = 3.0; a[1] = 1.0; a[2] = -2.0; a[3] = 0.5; if (i > 3) i = 3; return a[i]; }
float loops(float x) { float s = 0.0; for (int i = 0; i < 9; i++) { if (i == 7) continue; if (float(i) + 1.0 > x || i >= 5) break; s += 0.5; } return s; }
float early(float x) { if (x < 2.0) return -1.0; for (int i = 0; i < 3; i++) { if (x < 6.0) return ONE; } return 3.0; }
void add(inout float a, const in float b, out float c) { a += b; c = 1.0; }
float io(float x) { float r = x * 0.25, q; { float r = 9.0; r++; } add(r, 0.5, q); return r + q * 0.5; }
int cnt; float count_(float x) { cnt = 0; for (int i = 0; i < 4; i++) { if (int(x) == i && i < 3) continue; cnt++; } return float(cnt) - 1.0; }
float whl(float x) { float r = 1.0; int i = 0; while (i < 3 && i < int(x)) { r *= 2.0; i += 1; } return r / 4.0; }
float gm(float x) { vec4 c = vec4(x); DoAlphaTest(c); DoFog(c, x); return c == vec4(x) ? 1.0 : 0.0; }
'''
N = 32
for part in range(0, len(EX), N):
    ex = EX[part:part+N]; body = 'void main() { float x = gl_FragCoord.y * 0.25; int k = int(gl_FragCoord.x * 0.5); float r = 0.0;\n' + ''.join('if (k == %d) r = %s;\n' % (i, e) for i, (e, f) in enumerate(ex)) + 'gl_FragColor = vec4(vec3(r / 8.0 + 0.5), 1.0); }'
    def want(x, y, ex=ex): r = ex[x // 2][1](x_(y)) if x // 2 < len(ex) else 0; return (clamp(r / 8 + .5) * 255,) * 3
    case('language %d' % part, game(HEAD + FUN + body, 'shader_set(0)\nshader_set_uniform_f(shader_get_uniform(0, "U4"), 1, -1, 2, 0.25)\ndraw_sprite_ext(0, 0, 0, 0, 2, 2, 0, 16777215, 1)\nshader_reset()'), want)
# script side
case('functions', game(HEAD + 'uniform float a; void main() { gl_FragColor = vec4(a); }', '''
if (done == 0):
    done = 1; _u = sprite_get_uvs(1, 0)
    show_debug_message(string(shader_is_compiled(0)) + string(shaders_are_supported()) + string(shader_current()) + string(shader_get_uniform(0, "no")) + string(shader_get_sampler_index(0, "no")) + string(shader_get_sampler_index(0, "gm_BaseTexture")) + string(asset_get_index("shd_0")))
    show_debug_message("uvs " + string(_u[0]) + " " + string(_u[2]) + " " + string(_u[3]) + " " + string(_u[6]) + " " + string(array_length_1d(_u)) + " " + string(texture_get_texel_width(sprite_get_texture(0, 0)) * 64))
    shader_set(0); shader_set_uniform_f(shader_get_uniform(0, "a"), 0); show_debug_message("now " + string(shader_current())); shader_reset(); shader_set_uniform_f(-1, 3); shader_set_uniform_f(5000, 3); shader_set_uniform_f_array(1, _u); shader_set(-1); shader_set(77); texture_set_stage(1, 12345); texture_set_stage(99, 1)
''', create='done = 0'), out=[('11-1-1-100', 1), ('uvs 0 1 1 1 8 2', 1), ('now 0', 1)])
# text that cannot be used: one message with the name and the line, normal drawing
OK = HEAD + 'void main() { gl_FragColor = %s; }' % TEX
BAD = {'unknown name': ('void main() {\n gl_FragColor = vec4(foo); }', 2, 'foo'), 'missing ;': ('void main() {\n float a = 1.0\n gl_FragColor = vec4(a); }', 3, "';'"), 'types': ('void main() {\n\n vec3 a = vec4(1.0);\n gl_FragColor = vec4(a, 1.0); }', 3, 'types'), 'no main': ('float a() { return 1.0; }', 0, 'main'), 'function': ('void main() { gl_FragColor = vec4(1.0);\n gl_FragColor.r = nope(1.0); }', 2, 'nope'), 'recursion': ('float f(float x) { return f(x); }\nvoid main() { gl_FragColor = vec4(f(1.0)); }', 1, 'too deep'),
 'endless': ('void main() { float a = 0.0;\n for (int i = 0; i < 5; i += 0) a += 1.0; gl_FragColor = vec4(a); }', 2, 'rounds'), 'brackets': ('void main() { gl_FragColor = vec4(' + '(' * 500 + '1.0' + ')' * 500 + '); }', 1, 'nested'), 'unfinished': ('void main() { if (true) { gl_FragColor = vec4(1.0);', 1, 'missing'), 'huge list': ('float a[100000000];\nvoid main() { }', 1, 'size'), 'define bomb': (''.join('#define A%d A%d A%d A%d A%d\n' % (i + 1, i, i, i, i) for i in range(20)) + 'float A20;\nvoid main() { }', -1, 'too'), 'self define': ('#define X X + 1.0\nvoid main() { gl_FragColor = vec4(X); }', 2, 'X'),
 'big work': ('void main() { float a = 0.0;\n' + 'for (int i = 0; i < 900; i++) ' * 3 + 'a += float(i) * gl_FragCoord.x; gl_FragColor = vec4(a); }', 0, 'too'), 'index': ('uniform float a[3];\nvoid main() { gl_FragColor = vec4(a[3]); }', 2, 'outside'), 'odd character': ('void main() {\n @ }', 2, 'character'), 'no #endif': ('#if 1\nvoid main() { }', 0, '#endif'), '#error': ('\n#error no\nvoid main() { }', 2, '#error'), 'empty': ('', 0, 'no GLSL'), 'varying': ('varying float zz;\nvoid main() { }', 1, 'zz')}
def line(text, l): return (r'shader shd_0 .*fragment shader, ' + ('line %d: ' % l if l > 0 else '') + '.*' + re.escape(text))
for n, (t, l, m) in BAD.items(): case('broken: ' + n, game(t, 'show_debug_message(shader_is_compiled(0) + 40)\n' + SPR % '', pre=False), quad(few, lambda t, *a: t), out=[(re.compile(line(m, l)), 1), ('40', 2)], tol=0)
case('broken vertex shader', game(OK, SPR % '', vs=VS.replace('v_vColour = in', 'v_vColour = out_')), quad(few, lambda t, *a: t), out=[(re.compile('shader shd_0 .*vertex shader, line 22: .*out__Colour'), 1)], tol=0)

def run(exe, path, out=None): return subprocess.run([os.path.join(B, exe), 'run', path, '2', '3000000'] + ([out] if out else []), capture_output=True, text=True, errors='replace', timeout=60)
def check(a):
    (name, data, want, texts, tol), exe = a; path = os.path.join(TMP, '%s-%d.win' % (exe, abs(hash(name)))); out = path + '.ppm'; open(path, 'wb').write(data); r = run(exe, path, out)
    if r.returncode or not os.path.exists(out): return False, name, exe, r.stdout[-300:] + r.stderr[-900:]
    for t, n in texts:
        k = sum(bool(t.search(l)) if hasattr(t, 'search') else t in l for l in r.stdout.splitlines())
        if k != n: return False, name, exe, 'text %r found %d times, not %d, in: %s' % (t, k, n, r.stdout[:600])
    if not texts and 'shader shd' in r.stdout: return False, name, exe, r.stdout[:500]
    if not want: return True, name, exe, ''
    px = open(out, 'rb').read().split(b'\n', 3)[3]; bad = []
    for y in range(H):
        for x in range(W):
            w = want(x, y); i = (y * W + x) * 3
            if w is None: continue
            got = (px[i] * 31 + 128) // 255, (px[i+1] * 63 + 128) // 255, (px[i+2] * 31 + 128) // 255; exp = tuple(clamp(c, 0, 255) for c in w)
            if tol == 0: good = got == (int(exp[0] + .5) >> 3, int(exp[1] + .5) >> 2, int(exp[2] + .5) >> 3)
            else: good = all(abs(g - e / s) <= .999 + (tol - .999) * (2 if s == 4 else 1) + (.5 if s == 4 else 0) for g, e, s in zip(got, exp, (8.226, 4.048, 8.226)))
            if not good: bad.append((x, y, exp, got))
    return len(bad) <= (6 if name.startswith(('wave', 'language')) else 0), name, exe, '%d wrong pixels, first (x, y, expected, got): %s' % (len(bad), bad[:5])
if __name__ == '__main__':
    fails = 0; t0 = time.time(); only = sys.argv[1] if len(sys.argv) > 1 else ''
    with ThreadPoolExecutor(3) as ex:
        res = list(ex.map(check, [(c, e) for c in cases if only in c[0] for e in ('gmrun', 'gmrun32', 'gmrun-check')]))
        for ok, n, e, m in res:
            if not ok: fails += 1; print('FAIL %s [%s]: %s' % (n, e, m))
        print('%d of %d shader checks passed in %.0f s' % (len(res) - fails, len(res), time.time() - t0))
        # damaged shaders: a message or a picture is fine, a crash, a memory error or a long wait is not
        src = [c[1] for c in cases if c[0].split(',')[0] in ('language 0', 'language 32', 'blur', 'outline', 'palette swap', 'branch 2', 'palette texture', 'texture position turned over and scaled', 'gl_FragCoord', 'rectangle')]
        words = [b'for', b'(', b')', b'{', b'}', b';', b'vec4', b'mat4', b'float', b'[9]', b'[k]', b'99999999', b'1e38', b'0.0', b'/', b'*', b'-', b'if', b'return', b'break;', b'discard;', b'\n#define a a(', b'\n#if ', b'\n#endif\n', b'x', b'=', b'==', b'gm_Matrices', b'while(true)', b'++', b'.xyzw', b'?', b':', b',']
        stop = time.time() + float(os.environ.get('SHADER_FUZZ_SECONDS', 8))
        def fuzz(i):
            if time.time() > stop: return None
            r = random.Random(i); d = bytearray(src[i % len(src)]); texts = [m.start() for m in re.finditer(rb'void main', bytes(d))]
            if r.random() < .15:                    # the chunk itself
                p = d.index(b'SHDR'); [d.__setitem__(slice(q, q + 4), r.choice((0, 1, 2**32 - 1, 2**31 - 1, r.randrange(len(d)), r.randrange(2**32))).to_bytes(4, 'little')) for q in [p + 4 + 4 * r.randrange(24)]]
            else:
                for _ in range(r.choice((1, 1, 2, 4, 12))):
                    p = max(0, r.choice(texts) + r.randrange(-300, 1500)); end = d.find(b'\0', p)
                    if end - p < 20: continue
                    k = r.random(); w = r.choice(words)
                    if k < .3: d[p] = r.randrange(1, 256)
                    elif k < .7: d[p:p+len(w)] = w
                    else: n = r.randrange(1, 20); q = p + r.randrange(0, max(1, end - p - n)); d[q:q+n] = d[p:p+n]
            path = os.path.join(TMP, 'fuzz%d.win' % i); open(path, 'wb').write(d); t = time.time()
            try: q = run('gmrun-check', path)
            except subprocess.TimeoutExpired: return i, 'too slow', path
            if q.returncode in (0, 1) and 'Sanitizer' not in q.stderr and 'runtime error' not in q.stderr and time.time() - t < 20: os.unlink(path); return i, None, time.time() - t
            return i, q.stderr[:1500] or 'took %.0f s' % (time.time() - t), path
        out = [x for x in ex.map(fuzz, range(100000)) if x]; crash = [x for x in out if x[1]]; print('%d damaged shaders tried, %d crashes, slowest %.1f s' % (len(out), len(crash), max([x[2] for x in out if not x[1]] + [0])))
        for i, m, p in crash[:5]: print('  ', p, m[:1200])
    sys.exit(bool(fails or crash))
