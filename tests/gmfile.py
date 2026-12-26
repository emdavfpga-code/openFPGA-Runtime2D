"""Builds small data.win files from hand-written bytecode, following docs/format-notes.md.
It shares its source with the loader, so passing tests show the two agree with the notes,
not that the notes agree with GameMaker."""
import struct
TYPES = dict(d=0, f=1, i=2, l=3, b=4, v=5, s=6, e=15)
OPS = dict(conv=7, mul=8, div=9, rem=10, mod=11, add=12, sub=13, neg=0x11, shl=0x13, shr=0x14, ret=0x9C, exit=0x9D, popz=0x9E)
OPS.update({'and': 14, 'or': 15, 'xor': 16, 'not': 0x12})
BR = dict(b=0xB6, bt=0xB7, bf=0xB8, pushenv=0xBA, popenv=0xBB)
CMP = {'<': 1, '<=': 2, '==': 3, '!=': 4, '>=': 5, '>': 6}
SCOPE = dict(self=-1, other=-2, all=-3, glob=-5, builtin=-6, local=-7, stack=-9, arg=-15, static=-16)
PUSHV = dict(local=0xC1, glob=0xC2, builtin=0xC3)
REF = dict(arr=0x00, st=0x80, var=0xA0, mpush=0x10, mpop=0x90)

class Game:
    def __init__(s, v23=False):
        s.pages, s.tpags, s.fonts, s.backs, s.roomx, s.sprx, s.sounds = [], [], [], [], {}, {}, []
        s.lines, s.pers = [], set(); s.real, s.level = False, 6; s.v23, s.strings, s.codes, s.scripts, s.globs, s.objects, s.rooms, s.sprites = v23, [], [], [], [], [], [], []
        s.seqs, s.curves = [], []                       # see seq and curve in build
        s.phys = {}                                 # object name: dict of physics settings; a room: roomx['phys'] = (gravity x, y, metres per pixel)
        s.shaders = []                              # (name, vertex text, fragment text)
    def s(s, t):
        if t not in s.strings: s.strings.append(t)
        return s.strings.index(t)
    def code(s, name, ins, parent=None, label=None):
        s.codes.append((name, ins, parent, label)); return len(s.codes) - 1
    def obj(s, name, events=(), parent=-100, sprite=-1, visible=1):
        s.objects.append((name, events, parent, sprite, visible)); return len(s.objects) - 1
    def room(s, name, insts=(), ccode=-1): s.rooms.append((name, insts, ccode)); return len(s.rooms) - 1

    # pictures: page = (w, h, RGBA bytes); tpag = (sx, sy, sw, sh, tx, ty, tw, th, ow, oh, page)
    def sprite(s, name, w, h, frames, ox=0, oy=0, box=None, kind=0, masks=()): s.sprites.append((name, w, h, len(frames))); s.sprx[name] = (frames, ox, oy, box or (0, 0, w-1, h-1), kind, masks); return len(s.sprites) - 1

    def assemble(s, ins, var, fun):
        out, labels, fix, adr = bytearray(), {}, [], []
        w = lambda op, t1=0, t2=0, ex=0: out.extend(struct.pack('<I', op << 24 | t2 << 20 | t1 << 16 | ex & 0xFFFF))
        for i in ins:
            op, a = i[0], i[1:]; at = len(out)
            if op == 'label': labels[a[0]] = at
            elif op == 'pushi': w(0x84, 15, 0, a[0])
            elif op == 'push.d': w(0xC0, 0); out.extend(struct.pack('<d', a[0]))
            elif op == 'push.i': w(0xC0, 2); out.extend(struct.pack('<i', a[0]))
            elif op == 'push.lab': w(0xC0, 2); adr.append((len(out), a[0])); out.extend(b'\xff' * 4)
            elif op == 'push.l': w(0xC0, 3); out.extend(struct.pack('<q', a[0]))
            elif op == 'push.s': w(0xC0, 6); out.extend(struct.pack('<I', s.s(a[0])))
            elif op == 'push.fn': w(0xC0, 2); fun.setdefault(a[0], []).append(at); out.extend(bytes(4))
            elif op in ('push.v', 'pop'):            # scope, name, ref kind; pop also: source type, 'i' for compound order
                sc, nm = a[0], a[1]; ref = REF[a[2] if len(a) > 2 else 'var']; n = SCOPE.get(sc, sc)
                if op == 'push.v': w(PUSHV.get(sc, 0xC0) if ref != 0 else 0xC0, 5, 0, n)
                else: w(0x45, TYPES[a[4] if len(a) > 4 else 'v'], TYPES[a[3] if len(a) > 3 else 'v'], n)
                var.setdefault(nm, []).append((at, ref)); out.extend(bytes(4))
            elif op == 'popswap': w(0x45, 15, 5, a[0])
            elif op == 'dup': w(0x86, TYPES[a[0]], 0, a[1] | (0x8000 | a[2] << 11 if len(a) > 2 else 0))
            elif op == 'cmp': w(0x15, TYPES[a[1]], TYPES[a[2]], CMP[a[0]] << 8)
            elif op == 'call': w(0xD9, 2, 0, a[1]); fun.setdefault(a[0], []).append(at); out.extend(bytes(4))
            elif op == 'callv': w(0x99, 5, 0, a[0])
            elif op == 'ext': w(0xFF, 15, 0, a[0])
            elif op == 'popenv_break': w(0xBB); out[at:at+3] = b'\0\0\xF0'
            elif op in BR: fix.append((at, BR[op], a[0])); out.extend(bytes(4))
            else: w(OPS[op], TYPES[a[0]] if a else 5, TYPES[a[1]] if len(a) > 1 else 0)
        for at, op, l in fix: out[at:at+4] = struct.pack('<I', op << 24 | (labels[l] - at) // 4 & 0x7FFFFF)
        for at, l in adr:
            if l: out[at:at+4] = struct.pack('<I', labels[l])
        return out, labels

    def build(s):
        d = bytearray(b'FORM\0\0\0\0'); sfix = []; P = struct.pack
        def u(*x): d.extend(P('<%di' % len(x), *[(k + 2**31) % 2**32 - 2**31 for k in x]))
        def st(t): sfix.append((len(d), s.s(t))); u(0)
        def begin(n): d.extend(n + bytes(4)); return len(d)
        def end(p):
            while len(d) % 16: d.append(0)
            d[p-4:p] = P('<I', len(d) - p)
        def here(at): d[at:at+4] = P('<I', len(d))
        def plist(items, f):
            u(len(items)); t = len(d); u(*[0] * len(items))
            for i, x in enumerate(items): here(t + 4*i); f(x)
        pfix = []                                       # (position, tpag index)
        def tp(i): pfix.append((len(d), i)); u(0)
        next_id = max([k[3] for r in s.rooms for k in r[1]] + [99999]) + 1
        p = begin(b'GEN8'); d.extend(bytes([1, 17 if s.v23 else 16, 0, 0])); st('test'); st('Default'); u(next_id, 0, 0); d.extend(bytes(16)); st('test'); u(2 if s.v23 else 1, 0, 0, 0 if s.v23 else 9999, 640, 480, 0, 0); d.extend(bytes(24)); st('Test game'); d.extend(bytes(16)); u(0, 0)
        u(len(s.rooms), *range(len(s.rooms)))
        if s.v23: d.extend(bytes(40) + P('<f', 60) + bytes(20))
        end(p)
        fl = lambda *x: d.extend(P('<%df' % len(x), *x))
        def channels(c):                                # [(name, type, iterations, [(x, value, handle in x, y, handle out x, y)])]
            u(1, len(c))
            for nm, ty, it, pts in c: st(nm); u(ty, it, len(pts)); [fl(*q, *[0] * (6 - len(q))) for q in pts]
        def strings(l):                                 # messages and moments: [(time, [strings])]
            u(len(l))
            for at, x in l: fl(at, 1); u(0, 0, 1, 0, len(x)); [st(i) for i in x]
        def track(t):                                   # dict: model, name, prop, keys, subs, lerp, traits, create, own. keys: (time, length, stretch, [(channel, value[, curve])])
            m = t['model']; st('GM%sTrack' % m); st(t.get('name', '')); u(t.get('prop', 0), t.get('traits', 0), t.get('create', 0), 0, len(t.get('own', [])), len(t.get('subs', [])))
            for c in t.get('own', []): st('GMAnimCurve'); st(c[0]); channels(c[1])
            for x in t.get('subs', []): track(x)
            if m in ('Group', 'ClipMask'): return
            if m in ('Real', 'Colour'): u(t.get('lerp', 1))
            u(len(t.get('keys', [])))
            for k in t.get('keys', []):
                fl(*k[:2]); u(k[2], 0, len(k[3]))
                for c in k[3]:                          # curve: nothing, a number (ACRV) or a list of channels
                    u(c[0])
                    if m == 'Text': st(c[1]); u(*c[2:]); continue
                    fl(c[1]) if m == 'Real' else u(c[1])
                    if m == 'Audio': u(0, c[2])
                    if m in ('Real', 'Colour'): x = c[2] if len(c) > 2 else -1; (u(1, -1), channels(x)) if isinstance(x, list) else u(0, x)
        def seq(q):                                     # dict: name, mode, speed, unit, len, ox, oy, vol, size, msgs, tracks, moments
            st(q['name']); u(q.get('mode', 0)); fl(q.get('speed', 60)); u(q.get('unit', 0)); fl(q['len']); u(q.get('ox', 0), q.get('oy', 0)); fl(q.get('vol', 1)); fl(*q.get('size', ()))
            strings(q.get('msgs', [])); u(len(q.get('tracks', []))); [track(t) for t in q.get('tracks', [])]; u(0); strings(q.get('moments', []))
        if s.curves: p = begin(b'ACRV'); u(1); plist(s.curves, lambda c: (st(c[0]), channels(c[1]))); end(p)
        if s.seqs: p = begin(b'SEQN'); u(1); plist(s.seqs, seq); end(p)
        elif s.v23: p = begin(b'SEQN'); u(1, 0); end(p)
        p = begin(b'SPRT')
        def spr(x):
            if x[0] not in s.sprx: return spr0(x)
            fr, ox, oy, b, kind, masks = s.sprx[x[0]]; st(x[0]); u(x[1], x[2], b[0], b[2], b[3], b[1], 0, 0, 0, 0, kind, ox, oy)
            if s.v23: u(-1, 1, 0); d.extend(P('<f', 1)); u(1)
            u(len(fr))
            for f in fr: tp(f)
            u(len(masks))
            for m in masks: d.extend(m)
            while len(d) % 4: d.append(0)
        def spr0(x): st(x[0]); u(x[1], x[2], 0, x[1]-1, x[2]-1, 0, 0, 0, 0, 0, 0, 0, 0, x[3], *[0]*x[3])
        plist(s.sprites, spr); end(p)
        def scr(x): st(x[0]); u(x[1])
        p = begin(b'SOND')                             # (name, WAV bytes), stored inside the file
        def snd(x): st(x[1][0]); u(0x65); st('.wav'); st(x[1][0] + '.wav'); u(0); d.extend(P('<ff', 1, 1)); u(0, x[0])
        plist(list(enumerate(s.sounds)), snd); end(p)
        p = begin(b'BGND')
        def back(x):                                # (name, tpag[, tile w, h, border, columns, count])
            st(x[0]); u(0, 0, 0); tp(x[1])
            if len(x) > 2: u(2, x[2], x[3], x[4], x[4], x[5], 1, x[6], 0, 0, 0, *range(x[6]))
        plist(s.backs, back); end(p)
        if s.shaders:                               # GLSL ES only; the other languages are empty strings
            p = begin(b'SHDR'); plist(s.shaders, lambda x: (st(x[0]), u(1 | 1 << 31), st(x[1]), st(x[2]), st(''), st(''), st(''), st(''), u(0, 0, 3), st('in_Position'), st('in_Colour'), st('in_TextureCoord'), u(2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0))); end(p)
        p = begin(b'FONT')
        def font(x): st(x[0]); st(x[0]); u(12, 0, 0, 32, 127); tp(x[1]); d.extend(P('<ff', 1, 1)); u(0, *([0, 0] if s.v23 else [])); plist(x[2], lambda g: d.extend(P('<HHHHHhhH', *g, 0)))
        plist(s.fonts, font); end(p)
        p = begin(b'SCPT'); plist(s.scripts, scr); end(p)
        p = begin(b'GLOB'); u(len(s.globs), *s.globs); end(p)
        def obj(o):
            st(o[0]); u(o[3], o[4], 0, 0, 0, o[2], -1); h = s.phys.get(o[0]); fl_ = lambda *x: d.extend(P('<%df' % len(x), *x))
            if h: v = h.get('points', []); u(1, h.get('sensor', 0), h.get('shape', 1)); fl_(h.get('density', 0), h.get('bounce', 0)); u(h.get('group', 0)); fl_(h.get('ld', 0), h.get('ad', 0)); u(len(v)); fl_(h.get('friction', 0.2)); u(h.get('awake', 1), h.get('kinematic', 0)); [fl_(*q) for q in v]
            else: d.extend(bytes(80 - 32))
            lists = [[(k[1], k[2]) for k in o[1] if k[0] == t] for t in range(15)]
            def ev(e): u(e[0]); plist([e[1]], lambda c: (u(1, 603, 7, 0, 0, 1, 2), st(''), u(c, 1, -1, 0, 0, 0)))
            plist(lists, lambda l: plist(l, ev))
        def tline(l):                               # (name, [(step, code)])
            st(l[0]); u(len(l[1])); t = len(d); [u(k[0], 0) for k in l[1]]
            for i, k in enumerate(l[1]): here(t + 8*i + 4); plist([k[1]], lambda c: (u(1, 603, 7, 0, 0, 1, 2), st(''), u(c, 1, -1, 0, 0, 0)))
        if s.lines: p = begin(b'TMLN'); plist(s.lines, tline); end(p)
        p = begin(b'OBJT'); plist(s.objects, obj); end(p)
        def layer(l):                               # (name, id, type, depth, x, y, hs, vs, visible, data)
            st(l[0]); u(*l[1:4]); d.extend(P('<ffff', *l[4:8])); u(l[8]); x = l[9]
            if l[2] == 1: u(*x[:7]); d.extend(P('<ff', *x[7:9])); u(x[9])
            elif l[2] == 2: u(len(x), *x)
            elif l[2] == 4: u(*x[:3], *x[3])
            elif l[2] == 3:
                q = len(d); u(0, 0, 0); here(q); plist([], None); here(q+4)
                X_ = x if isinstance(x, dict) else dict(sprites=x); asset = lambda a: (st(a[0]), u(*a[1:4]), d.extend(P('<ff', *a[4:6])), u(a[6]), d.extend(P('<f', a[7])), u(a[8]), d.extend(P('<ff', *a[9:11])))
                plist(X_.get('sprites', []), asset); here(q+8); plist(X_.get('seqs', []), asset)
        def room(r):
            at = len(d); st(r[0]); st(''); u(*s.roomx.get(r[0], {}).get('size', (640, 480)), 60, r[0] in s.pers, 0, 0, r[2], 0); d.extend(bytes(16 + 32 + 8))
            X = s.roomx.get(r[0], {}); d[at+24:at+32] = P('<Ii', X.get('color', 0), 1 if 'color' in X else 0); d[at+36:at+40] = P('<I', 1 if X.get('views') else 0)
            here(at + 40); plist(X.get('backs', []), lambda b: u(*b))
            here(at + 44); plist(X.get('views', []), lambda b: u(*b))
            here(at + 52); plist(X.get('tiles', []), lambda b: (u(*b[:9]), d.extend(P('<ff', *b[9:11])), u(b[11])))
            q = X.get('phys')
            if q: d[at+56:at+88] = P('<iiiiifff', 1, 0, 0, 640, 480, *q)
            if s.v23: here(at + 88); plist(X.get('layers', []), layer)
            here(at + 48)
            def inst(x):
                u(x[1], x[2], x[0], x[3], -1); d.extend(P('<ff', 1, 1))
                if s.v23: d.extend(P('<fi', 1, 0))
                u(-1); d.extend(P('<f', 0)); u(-1)
            plist(list(r[1]), inst)
        p = begin(b'ROOM'); plist(s.rooms, room); end(p)
        var, fun, blob, info = {}, {}, bytearray(), []
        for name, ins, parent, label in s.codes:
            if parent is not None: info.append((name, info[parent][1], info[parent][2], info[parent][4][label], {})); continue
            v, f = {}, {}; b, lab = s.assemble(ins, v, f)
            for k, l in v.items(): var.setdefault(k, []).extend((at + len(blob), r) for at, r in l)
            for k, l in f.items(): fun.setdefault(k, []).extend(at + len(blob) for at in l)
            info.append((name, len(blob), len(b), 0, lab)); blob.extend(b)
        p = begin(b'CODE'); n = len(info); base = len(d) + 4 + 4*n + 20*n; base = (base + 3) & ~3
        def code(x): st(x[0]); u(x[2], 1 | 0 << 16); u(base + x[1] - len(d), x[3])
        plist(info, code); assert len(d) <= base; d.extend(bytes(base - len(d))); d.extend(blob); end(p)
        def chain(l, add, name):                        # l: (offset, high byte)
            for i, (at, r) in enumerate(l): nx = l[i+1][0] - at if i + 1 < len(l) else s.s(name); d[base+at+4:base+at+8] = P('<I', r << 24 | nx)
            return base + l[0][0] + add
        p = begin(b'VARI'); u(len(var), len(var), 1)
        for k, l in var.items(): st(k); u(-1, 0, len(l), chain(l, 0, k))
        while len(d) % 16: d.extend(bytes(4))
        end(p)
        p = begin(b'FUNC'); u(len(fun))
        for k, l in fun.items(): st(k); u(len(l), chain([(a, 0) for a in l], 4 if s.v23 else 0, k))
        u(0); end(p)
        import zlib
        p = begin(b'TPAG'); tpa = []; plist(s.tpags, lambda x: (tpa.append(len(d)), d.extend(P('<11H', *x)), d.extend(bytes(2)))); end(p)
        for at, i in pfix: d[at:at+4] = P('<I', tpa[i])
        def strings():
            p = begin(b'STRG')
            plist(list(s.strings), lambda t: (addr.append(len(d) + 4), d.extend(P('<I', len(t.encode())) + t.encode() + b'\0'), d.extend(bytes(-len(d) % 4))))
            end(p)
        addr = []
        if s.real: strings()                            # the order that GameMaker writes: strings, pictures, sounds
        p = begin(b'TXTR'); blobs = []; plist(s.pages, lambda x: (u(0), blobs.append(len(d)), u(0)))
        for at, (w, h, px) in zip(blobs, s.pages):
            c = lambda n, b: P('>I', len(b)) + n + b + P('>I', zlib.crc32(n + b)); here(at)
            d.extend(b'\x89PNG\r\n\x1a\n' + c(b'IHDR', P('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + c(b'IDAT', zlib.compress(b''.join(b'\0' + px[y*w*4:(y+1)*w*4] for y in range(h)), s.level)) + c(b'IEND', b''))
            while len(d) % 4: d.append(0)
        end(p)
        p = begin(b'AUDO'); plist(s.sounds, lambda x: (u(len(x[1])), d.extend(x[1]), d.extend(bytes(-len(d) % 4)))); end(p)
        if not s.real: strings()
        for at, k in sfix: d[at:at+4] = P('<I', addr[k])
        d[4:8] = P('<I', len(d) - 8); return bytes(d)
