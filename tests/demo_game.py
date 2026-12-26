"""A small platform game made from scratch for this project: usable as a demo on the Pocket and as a whole-system test.
Usage: demo_game.py OUT.win"""
import math, os, struct, sys
sys.path.insert(0, os.path.dirname(__file__)); from gmfile import Game; from minigml import gml
PAL = {'.': (0, 0, 0, 0), 'k': (24, 20, 37, 255), 'w': (248, 248, 248, 255), 'r': (228, 59, 68, 255), 'y': (254, 231, 97, 255), 'o': (247, 118, 34, 255), 'g': (62, 137, 72, 255), 'l': (99, 199, 77, 255), 'b': (0, 153, 219, 255), 'd': (115, 62, 57, 255), 'n': (184, 111, 80, 255), 'u': (18, 78, 137, 255)}
ART = [  # player x2, coin x3, enemy x2, ground, grass, brick, hill
"""...kkkkkk...|..kbbbbbbk..|.kbbbbbbbbk.|.kbbwwbwwbk.|.kbbwkbwkbk.|.kbbbbbbbbk.|.kbbbbbbbbk.|..kbbbbbbk..|..kyyyyyyk..|.kbbbbbbbbk.|kbkbbbbbbkbk|kbkbbbbbbkbk|.kkbbbbbbkk.|..kbbkkbbk..|..kbbkkbbk..|..kkkkkkkk..""",
"""...kkkkkk...|..kbbbbbbk..|.kbbbbbbbbk.|.kbbwwbwwbk.|.kbbwkbwkbk.|.kbbbbbbbbk.|.kbbbbbbbbk.|..kbbbbbbk..|..kyyyyyyk..|.kbbbbbbbbk.|.kbkbbbbkbk.|.kbkbbbbkbk.|..kbbbbbbkk.|.kbbkkkbbbk.|kbbk...kbbk.|kkkk...kkkk.""",
"""...kkkk...|..kyyyyk..|.kyywyyyk.|kyywyyyyyk|kyywyyyyok|kyywyyyyok|kyywyyyyok|.kyyyyyok.|..kyyook..|...kkkk...""",
"""....kk....|...kyyk...|..kywyyk..|..kywyok..|..kywyok..|..kywyok..|..kywyok..|..kyyyok..|...kyok...|....kk....""",
"""....kk....|....kyk...|....kyk...|....kyk...|....kyk...|....kyk...|....kyk...|....kyk...|....kyk...|....kk....""",
"""....kkkkkk....|..kkrrrrrrkk..|.krrrrrrrrrrk.|krrwwrrrrwwrrk|krrwkrrrrkwrrk|krrrrrrrrrrrrk|krrrkkkkkkrrrk|krrrrrrrrrrrrk|.krrrrrrrrrrk.|..kkkkkkkkkk..|..krk....krk..|.kkkk....kkkk.""",
"""....kkkkkk....|..kkrrrrrrkk..|.krrrrrrrrrrk.|krrwwrrrrwwrrk|krrwkrrrrkwrrk|krrrrrrrrrrrrk|krrrkkkkkkrrrk|krrrrrrrrrrrrk|.krrrrrrrrrrk.|..kkkkkkkkkk..|...krk..krk...|..kkkk..kkkk..""",
"""nnnnnnnndnnnnnnn|nnnnnnnnnnnnnnnn|nndnnnnnnnnnndnn|nnnnnnnnnnnnnnnn|nnnnnndnnnnnnnnn|nnnnnnnnnnnnnnnn|dnnnnnnnnnndnnnn|nnnnnnnnnnnnnnnn|nnnndnnnnnnnnnnn|nnnnnnnnnnnnnnnd|nnnnnnnnndnnnnnn|nnnnnnnnnnnnnnnn|nndnnnnnnnnnnnnn|nnnnnnnnnnnnndnn|nnnnnnndnnnnnnnn|nnnnnnnnnnnnnnnn""",
"""llllllllllllllll|lgllllglllllglll|llllllllllllllll|gglllgggllgglllg|ggglggnggggggggg|nggggnnnggnnggnn|nnggnnnnnnnnnnnn|nnnnnnnnnndnnnnn|nndnnnnnnnnnnnnn|nnnnnnnnnnnnnnnn|nnnnnndnnnnnndnn|nnnnnnnnnnnnnnnn|nnnnnnnnndnnnnnn|dnnnnnnnnnnnnnnn|nnnnnnnnnnnnnnnn|nnnnndnnnnnnnnnn""",
"""kkkkkkkkkkkkkkkk|knnnnnnknnnnnnnk|knnnnnnknnnnnnnk|knnnnnnknnnnnnnk|kkkkkkkkkkkkkkkk|knnnknnnnnnknnnk|knnnknnnnnnknnnk|knnnknnnnnnknnnk|kkkkkkkkkkkkkkkk|knnnnnnknnnnnnnk|knnnnnnknnnnnnnk|knnnnnnknnnnnnnk|kkkkkkkkkkkkkkkk|knnnknnnnnnknnnk|knnnknnnnnnknnnk|kkkkkkkkkkkkkkkk"""]
LEVEL = """
........................................
........................................
........................................
.................o.o.o..................
........................................
................BBBBBBB............o....
..........o............................
.........BBB..........................BB
..................E.........o..........
..o..............BBBBB.....BBB....E.....
.BBB..............................BBBBB.
.......o.....o...........................
P...........BBB......E........o.o.......
GGGGGGGGG..GGGGGGGGGGGGGG..GGGGGGGGGGGGG
DDDDDDDDD..DDDDDDDDDDDDDD..DDDDDDDDDDDDD""".strip().split('\n')
def tone(notes, rate=22050):                    # (frequency, seconds): a soft square wave as a WAV file
    s = []
    for f, t in notes: n = int(rate * t); s += [int(7000 * (1 if math.sin(2 * math.pi * f * i / rate) > 0 else -1) * (1 - i / n)) if f else 0 for i in range(n)]
    d = struct.pack('<%dh' % len(s), *s); return b'RIFF' + struct.pack('<I', 36 + len(d)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16) + b'data' + struct.pack('<I', len(d)) + d
def make():
    g = Game(True); px = bytearray(128 * 128 * 4); at = []; x = y = 0
    for a in ART:                                   # put the pictures on one page
        rows = a.split('|'); w, h = len(rows[0]), len(rows); assert all(len(r) == w for r in rows), a
        if x + w > 128: x, y = 0, y + 18
        for j, r in enumerate(rows):
            for i, c in enumerate(r): o = ((y + j) * 128 + x + i) * 4; px[o:o+4] = bytes(PAL[c])
        at.append((x, y, w, h)); x += w + 2
    ts = 60                                         # tile set: empty, dirt, grass, brick side by side
    for k, a in enumerate((7, 8, 9)):
        sx, sy = at[a][:2]
        for j in range(16):
            for i in range(16): s = ((sy + j) * 128 + sx + i) * 4; o = ((ts + j) * 128 + 16 * (k + 1) + i) * 4; px[o:o+4] = px[s:s+4]
    for j in range(32):                             # far hills, 64 wide so they repeat
        for i in range(64): top = 16 + 9 * math.sin(i * math.pi / 32) + 4 * math.sin(i * math.pi / 8); o = ((90 + j) * 128 + i) * 4; px[o:o+4] = bytes((38, 92, 66, 255) if j > top else (0, 0, 0, 0))
    g.pages.append((128, 128, bytes(px)))
    def tp(r): g.tpags.append((*r, 0, 0, r[2], r[3], r[2], r[3], 0)); return len(g.tpags) - 1
    T = [tp(a) for a in at]
    sp_player = g.sprite('spr_player', 12, 16, T[0:2], 6, 16, (2, 1, 9, 15)); sp_coin = g.sprite('spr_coin', 10, 10, [T[2], T[3], T[4], T[3]], 5, 5); sp_enemy = g.sprite('spr_enemy', 14, 12, T[5:7], 7, 12); sp_block = g.sprite('spr_block', 16, 16, [T[7]]); sp_hill = g.sprite('spr_hill', 64, 32, [tp((0, 90, 64, 32))]); g.sprite('spr_tiles', 64, 16, [tp((0, ts, 64, 16))])
    g.backs.append(('ts_ground', len(g.tpags) - 1, 16, 16, 0, 4, 4))
    names = ['o_block', 'o_coin', 'o_enemy', 'o_player', 'o_game']; K = {n: i for i, n in enumerate(names)}; K.update(snd_jump=0, snd_coin=1, snd_hurt=2)
    code = lambda n, s: g.code('gml_Object_' + n, gml(s, **K))
    g.obj('o_block', sprite=sp_block, visible=0)
    g.obj('o_coin', [(0, 0, code('o_coin_Create', 'image_speed = 0.15\nbase = y')), (3, 0, code('o_coin_Step', 'y = base + sin((g.time + x) / 12) * 2'))], sprite=sp_coin)
    g.obj('o_enemy', [(0, 0, code('o_enemy_Create', 'hspeed = 0.5\nimage_speed = 0.1')), (3, 0, code('o_enemy_Step', '''
        if place_meeting(x + hspeed * 8, y, o_block) or not place_meeting(x + hspeed * 16, y + 2, o_block):
            hspeed = -hspeed'''))], sprite=sp_enemy)
    g.obj('o_player', [(0, 0, code('o_player_Create', 'vsp = 0\nhsp = 0\nsafe = 0\nimage_speed = 0')), (3, 0, code('o_player_Step', '''
        _pad = 0
        if not keyboard_check(39) and not keyboard_check(37):
            _pad = gamepad_is_connected(0)
        _move = (keyboard_check(39) or (_pad and gamepad_button_check(0, 32784))) - (keyboard_check(37) or (_pad and gamepad_button_check(0, 32783)))
        _jump = keyboard_check_pressed(90) or keyboard_check_pressed(38) or (_pad and gamepad_button_check_pressed(0, 32769))
        hsp = lerp(hsp, _move * 2, 0.25)
        if abs(hsp) < 0.05:
            hsp = 0
        vsp = min(vsp + 0.25, 5)
        _ground = place_meeting(x, y + 1, o_block)
        if _ground and _jump:
            vsp = -5.2
            audio_play_sound(snd_jump, 1, 0)
        if place_meeting(x + hsp, y, o_block):
            while not place_meeting(x + sign(hsp), y, o_block):
                x = x + sign(hsp)
            hsp = 0
        x = clamp(x + hsp, 6, room_width - 6)
        if place_meeting(x, y + vsp, o_block):
            y = round(y)
            while not place_meeting(x, y + sign(vsp), o_block):
                y = y + sign(vsp)
            vsp = 0
        y = y + vsp
        if _move != 0:
            image_xscale = _move
        image_index = (g.time // 6) % 2 * (_move != 0)
        safe = max(safe - 1, 0)
        if y > room_height + 20:
            x = xstart
            y = ystart
            vsp = 0
            g.lives -= 1
            audio_play_sound(snd_hurt, 1, 0)
        camera_set_view_pos(0, clamp(x - 160, 0, room_width - 320), 0)''')),
        (4, K['o_coin'], code('o_player_Collision_o_coin', '''
        g.score += 1
        audio_play_sound(snd_coin, 1, 0)
        with other_id():
            instance_destroy()'''.replace('with other_id():\n            instance_destroy()', 'instance_destroy(other.id)'))),
        (4, K['o_enemy'], code('o_player_Collision_o_enemy', '''
        if vsp > 0.5 and y < other.y - 4:
            vsp = -4
            instance_destroy(other.id)
            g.score += 5
            audio_play_sound(snd_coin, 1, 0)
        else:
            if safe == 0:
                safe = 60
                g.lives -= 1
                vsp = -3
                audio_play_sound(snd_hurt, 1, 0)''')),
        (8, 0, code('o_player_Draw', 'if safe % 8 < 4:\n    draw_self()'))], sprite=sp_player)
    g.obj('o_game', [(0, 0, code('o_game_Create', '''
        g.time = 0
        g.score = 0
        g.lives = 3
        ini_open("demo.ini")
        g.best = ini_read_real("demo", "best", 0)
        ini_close()''')), (3, 0, code('o_game_Step', '''
        g.time += 1
        if g.lives <= 0 or instance_number(o_coin) == 0:
            if g.score > g.best:
                ini_open("demo.ini")
                ini_write_real("demo", "best", g.score)
                ini_close()
            room_restart()''')), (8, 64, code('o_game_DrawGUI', '''
        draw_set_alpha(0.5)
        draw_set_color(0)
        draw_rectangle(0, 0, 319, 13, 0)
        draw_set_alpha(1)
        draw_set_color(16777215)
        draw_text(4, 3, "SCORE " + string(g.score) + "  LIVES " + string(g.lives) + "  BEST " + string(g.best))
        draw_set_halign(2)
        draw_text(316, 3, "EMDAV 2D RUNTIME DEMO")
        draw_set_halign(0)'''))], visible=1)
    inst, iid = [(K['o_game'], 0, 0, 100000)], 100001; cols, rows = 40, 15; tiles = []
    for j, r in enumerate(LEVEL):
        r = r.ljust(cols, '.')[:cols]
        for i, c in enumerate(r):
            tiles.append({'D': 1, 'G': 2, 'B': 3}.get(c, 0)); o = {'G': 0, 'B': 0, 'o': 1, 'E': 2, 'P': 3}.get(c)
            if o is not None: X, Y = {0: (i*16, j*16), 1: (i*16+8, j*16+8)}.get(o, (i*16+8, j*16+16)); inst.append((o, X, Y, iid)); iid += 1
    g.roomx['rm_demo'] = dict(size=(640, 240), views=[[1, 0, 0, 320, 240, 0, 0, 320, 240, 0, 0, -1, -1, -1]], layers=[('Instances', 1, 2, 0, 0, 0, 0, 0, 1, [k[3] for k in inst]), ('Tiles', 2, 4, 100, 0, 0, 0, 0, 1, (0, cols, rows, tiles)), ('Hills', 3, 1, 200, 0, 176, 0, 0, 1, (1, 0, sp_hill, 1, 0, 0, 0xFFFFFFFF, 0, 0, 0)), ('Sky', 4, 1, 300, 0, 0, 0, 0, 1, (1, 0, -1, 0, 0, 0, 0xFFE8B070, 0, 0, 0))])
    g.room('rm_demo', inst); g.sounds = [('snd_jump', tone([(330, .05), (440, .05), (550, .08)])), ('snd_coin', tone([(988, .06), (1319, .22)])), ('snd_hurt', tone([(220, .1), (165, .1), (110, .2)]))]
    return g
def big():                                      # the same game with 40 MB of pictures that nothing draws, in the usual order
    import random; r = random.Random(1); g = make(); g.real, g.level = True, 0; g.pages += [(1024, 1024, r.randbytes(1 << 22)) for _ in range(10)]; return g
if __name__ == '__main__': open(sys.argv[1], 'wb').write((big if len(sys.argv) > 2 else make)().build())
