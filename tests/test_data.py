"""Tests for src/data.c and src/collide.c: known answers, plus random comparison of collision results with a slow reference.
Runs in build/gmrun, gmrun32 and gmrun-check. Files and input need a host that supplies them, so a small one is compiled here."""
import math, os, random, re, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE); from gmfile import Game
B = os.path.join(HERE, '..', 'build'); SRC = os.path.join(HERE, '..', 'src'); TMP = tempfile.mkdtemp(); P = struct.pack
os.environ.setdefault('ASAN_OPTIONS', 'detect_leaks=0:allocator_may_return_null=1')

# ---- small expression language: numbers and strings are constants, lists are code that leaves one value ----
def val(x):
    if isinstance(x, list): return x
    if isinstance(x, str): return [('push.s', x), ('conv', 's', 'v')]
    if isinstance(x, bool): return [('pushi', int(x)), ('conv', 'e', 'b'), ('conv', 'b', 'v')]
    if isinstance(x, int) and -32768 <= x < 32768: return [('pushi', x), ('conv', 'e', 'v')]
    return [('push.d', x), ('conv', 'd', 'v')]
class Call:
    def __getattr__(s, n): return lambda *a: [i for x in reversed(a) for i in val(x)] + [('call', n, len(a))]
c = Call(); do = lambda e: e + [('popz', 'v')]
V = lambda n: [('push.v', 'self', n)]
setv = lambda n, e: val(e) + [('pop', 'self', n)]
show = lambda e: do(c.show_debug_message(c.string(e)))
arr = lambda *a: getattr(c, '@@NewGMLArray@@')(*a)
fn = lambda n: [('push.fn', n), ('conv', 'i', 'v')]
undef = [('call', '@@NullObject@@', 0)]
A0, A1 = [('push.v', 'arg', 'argument0')], [('push.v', 'arg', 'argument1')]
op = lambda o, a, b: val(a) + val(b) + [(o, 'v', 'v')]
cmp = lambda o, a, b: val(a) + val(b) + [('cmp', o, 'v', 'v'), ('conv', 'b', 'v')]
f8 = lambda e: c.string_format(e, 1, 4)

lines = lambda rows: [x for e, w in rows for x in (show(e) if w is not None else e)]       # print the rows that have an answer

cases = []
def table(name, rows, v23=True, setup=(), funcs={}, exe=('gmrun', 'gmrun32', 'gmrun-check'), frames=1):
    """rows: (code, wanted text or None). One game, one line of output for each wanted text."""
    g = Game(v23); body = []
    for k, e in funcs.items(): body += [('b', 'after' + k), ('label', k), *e, ('ret', 'v'), ('exit', 'i'), ('label', 'after' + k)]
    if funcs:
        p = g.code('gml_GlobalScript_lib', body); g.globs.append(p)
        for k in funcs: g.code('gml_Script_' + k, None, p, k)
    main = [i for r in setup for i in r]
    main += lines(rows)
    g.room('r', ccode=g.code('main', main)); cases.append((name, g.build(), [w for _, w in rows if w is not None], frames, exe, [e for e, w in rows if w is not None]))
s = setv

# ---- data structures ----
L, M, G, Q = V('L'), V('M'), V('G'), V('Q')
table('lists', [(s('L', c.ds_list_create()), None), (do(c.ds_list_add(L, 5, 'b', 3, 'a')), None), (c.ds_list_size(L), '4'), (c.ds_list_find_value(L, 1), 'b'), (c.ds_list_find_value(L, 9), 'undefined'), (c.ds_list_find_index(L, 3), '2'), (c.ds_list_find_index(L, 'zz'), '-1'),
    (do(c.ds_list_sort(L, 1)), None), (c.ds_list_find_value(L, 0), '3'), (c.ds_list_find_value(L, 2), 'a'), (do(c.ds_list_sort(L, 0)), None), (c.ds_list_find_value(L, 0), 'b'), (do(c.ds_list_insert(L, 1, 'new')), None), (c.ds_list_find_value(L, 1), 'new'), (do(c.ds_list_delete(L, 0)), None), (c.ds_list_find_value(L, 0), 'new'),
    (do(c.ds_list_set(L, 6, 9)), None), (c.ds_list_size(L), '7'), (c.ds_list_find_value(L, 5), '0'), (do(c.ds_list_replace(L, 6, 8)), None), (c.ds_list_find_value(L, 6), '8'), (c.ds_list_set_post(L, 6, 10), '8'), (c.ds_list_find_value(L, 6), '10'),
    (s('K', c.ds_list_create()), None), (do(c.ds_list_copy(V('K'), L)), None), (c.ds_list_size(V('K')), '7'), (do(c.ds_list_clear(L)), None), (c.ds_list_empty(L), '1'), (c.ds_exists(L, 2), '1'), (do(c.ds_list_destroy(L)), None), (c.ds_exists(L, 2), '0'), (c.ds_list_create(), '0'), (c.ds_list_create(), '2'),
    (do(c.ds_list_read(V('K'), c.ds_list_write(V('K')))), None), (c.ds_list_size(V('K')), '7'), (c.ds_list_find_value(V('K'), 0), 'new'), (c.ds_list_find_value(V('K'), 6), '10')], v23=False)
table('maps', [(s('M', c.ds_map_create()), None), (do(c.ds_map_set(M, 'one', 1)), None), (do(c.ds_map_set(M, 2, 'two')), None), (do(c.ds_map_set(M, 0.5, 'half')), None), (c.ds_map_add(M, 'one', 7), '0'), (c.ds_map_add(M, 'four', 4), '1'), (c.ds_map_find_value(M, 'one'), '1'), (c.ds_map_find_value(M, 2), 'two'), (c.ds_map_find_value(M, 0.5), 'half'), (c.ds_map_find_value(M, 'x'), 'undefined'),
    (c.ds_map_exists(M, 2), '1'), (c.ds_map_size(M), '4'), (c.ds_map_find_first(M), 'one'), (c.ds_map_find_next(M, 'one'), '2'), (c.ds_map_find_last(M), 'four'), (c.ds_map_find_next(M, 'four'), 'undefined'), (c.ds_map_find_previous(M, 0.5), '2'), (do(c.ds_map_delete(M, 2)), None), (c.ds_map_find_next(M, 'one'), '0.50'), (c.ds_map_exists(M, 2), '0'),
    (c.ds_map_keys_to_array(M), '[ one,0.50,four ]'), (c.ds_map_values_to_array(M), '[ 1,half,4 ]'), (s('K', c.ds_map_create()), None), (do(c.ds_map_copy(V('K'), M)), None), (do(c.ds_map_read(M, c.ds_map_write(V('K')))), None), (c.ds_map_find_value(M, 'four'), '4'), (c.ds_map_size(M), '3'), (do(c.ds_map_clear(M)), None), (c.ds_map_empty(M), '1'), (c.ds_map_find_first(M), 'undefined')])
def bigmap():                                   # insert 3000 keys, delete every third, look all up
    top = lambda l, n: [*setv('i', 0), ('label', l)], lambda l: [*V('i'), ('pushi', 1), ('add', 'e', 'v'), ('pop', 'self', 'i'), *V('i'), ('push.i', 3000), ('cmp', '<', 'i', 'v'), ('bt', l)]
    a, e = top; key = c.string(op('mul', V('i'), 7))
    return [(s('M', c.ds_map_create()), None), ([*a('p', 0), *do(c.ds_map_set(M, key, V('i'))), *do(c.ds_map_set(M, V('i'), 1)), *e('p')], None), (c.ds_map_size(M), '6000'), ([*a('q', 0), *op('rem', op('add', V('i'), 0), 1), ('popz', 'v'), *V('i'), ('pushi', 3), ('mod', 'e', 'v'), ('pushi', 0), ('cmp', '==', 'e', 'v'), ('bf', 'n'), *do(c.ds_map_delete(M, key)), ('label', 'n'), *e('q')], None), (c.ds_map_size(M), '5000'),
        (setv('sum', 0), None), ([*a('r', 0), *c.ds_map_exists(M, key), ('conv', 'v', 'b'), ('bf', 'm'), *op('add', V('sum'), c.ds_map_find_value(M, key)), ('pop', 'self', 'sum'), ('label', 'm'), *e('r')], None), (V('sum'), str(sum(i for i in range(3000) if i % 3)))]
table('large map', bigmap())
def nestmap():
    return [(s('M', c.json_decode('{"a": [1, 2.5, {"b": "x\\ny\\u00e9"}], "t": true, "n": null, "e": []}')), None), (s('L', c.ds_map_find_value(M, 'a')), None), (c.ds_list_find_value(L, 1), '2.50'), (c.ds_map_find_value(c.ds_list_find_value(L, 2), 'b'), 'x\nyé'), (c.ds_map_find_value(M, 't'), '1'), (c.ds_map_find_value(M, 'n'), 'undefined'), (c.ds_list_is_map(L, 2), '1'), (c.ds_map_is_list(M, 'a'), '1'),
        (c.json_encode(M), '{ "a": [ 1.0, 2.5, { "b": "x\\nyé" } ], "t": true, "n": null, "e": [  ] }'), (do(c.ds_map_destroy(M)), None), (c.ds_exists(L, 2), '0'), (c.ds_exists(0, 1), '0'), (c.json_decode('{"a": [1, }'), '-1'), (c.ds_exists(0, 2), '0'), (s('M', c.json_decode('[3]')), None), (c.ds_list_find_value(c.ds_map_find_value(M, 'default'), 0), '3'),
        (s('K', c.ds_map_create()), None), (s('L', c.ds_list_create()), None), (do(c.ds_list_add(L, 'q')), None), (do(c.ds_map_add_list(V('K'), 'l', L)), None), (c.json_encode(V('K')), '{ "l": [ "q" ] }')]
table('json with data structures', nestmap())
table('stack, queue, priority', [(s('S', c.ds_stack_create()), None), (do(c.ds_stack_push(V('S'), 1, 2, 3)), None), (c.ds_stack_pop(V('S')), '3'), (c.ds_stack_top(V('S')), '2'), (c.ds_stack_size(V('S')), '2'), (s('Q', c.ds_queue_create()), None), *[(do(c.ds_queue_enqueue(Q, i, i + 100)), None) for i in range(6)], (c.ds_queue_dequeue(Q), '0'), (c.ds_queue_dequeue(Q), '100'), (c.ds_queue_head(Q), '1'), (c.ds_queue_tail(Q), '105'),
    *[x for i in range(9) for x in ((do(c.ds_queue_dequeue(Q)), None), (do(c.ds_queue_enqueue(Q, 'n%d' % i)), None))], (c.ds_queue_head(Q), '105'), (c.ds_queue_size(Q), '10'), (c.ds_queue_tail(Q), 'n8'), (do(c.ds_queue_clear(Q)), None), (c.ds_queue_dequeue(Q), 'undefined'),
    (s('R', c.ds_priority_create()), None), *[(do(c.ds_priority_add(V('R'), n, p)), None) for n, p in (('c', 3), ('a', 1), ('e', 5), ('b', 2), ('b2', 2))], (c.ds_priority_find_min(V('R')), 'a'), (c.ds_priority_delete_min(V('R')), 'a'), (c.ds_priority_delete_min(V('R')), 'b'), (c.ds_priority_delete_max(V('R')), 'e'), (c.ds_priority_find_priority(V('R'), 'c'), '3'), (do(c.ds_priority_change_priority(V('R'), 'c', 1)), None), (c.ds_priority_find_min(V('R')), 'c'), (do(c.ds_priority_delete_value(V('R'), 'c')), None), (c.ds_priority_size(V('R')), '1'),
    (do(c.ds_priority_read(V('R'), c.ds_priority_write(V('R')))), None), (c.ds_priority_find_max(V('R')), 'b2')], v23=False)
table('grids', [(s('G', c.ds_grid_create(4, 3)), None), (c.ds_grid_get(G, 0, 0), '0'), (do(c.ds_grid_set(G, 1, 2, 7)), None), (c.ds_grid_get(G, 1, 2), '7'), (c.ds_grid_get(G, 4, 0), 'undefined'), (do(c.ds_grid_set_region(G, 0, 0, 1, 1, 2)), None), (do(c.ds_grid_add_region(G, 1, 1, 9, 9, 10)), None), (c.ds_grid_get_sum(G, 0, 0, 3, 2), '75'), (c.ds_grid_get_max(G, 0, 0, 3, 2), '17'), (c.ds_grid_get_min(G, 0, 0, 3, 2), '0'), (c.ds_grid_get_mean(G, 0, 0, 1, 0), '2'),
    (c.ds_grid_value_exists(G, 0, 0, 3, 2, 17), '1'), (c.ds_grid_value_x(G, 0, 0, 3, 2, 17), '1'), (c.ds_grid_value_y(G, 0, 0, 3, 2, 17), '2'), (do(c.ds_grid_multiply(G, 1, 2, 2)), None), (c.ds_grid_get(G, 1, 2), '34'), (do(c.ds_grid_resize(G, 5, 4)), None), (c.ds_grid_get(G, 1, 2), '34'), (c.ds_grid_get(G, 4, 3), '0'), (c.ds_grid_width(G), '5'), (c.ds_grid_height(G), '4'),
    (do(c.ds_grid_clear(G, 0)), None), (do(c.ds_grid_set_disk(G, 2, 2, 1, 1)), None), (c.ds_grid_get_sum(G, 0, 0, 4, 3), '5'), (c.ds_grid_get_disk_sum(G, 2, 2, 1.5), '5'), *[(do(c.ds_grid_set(G, 0, y, k)), None) for y, k in enumerate((3, 1, 2, 1))], *[(do(c.ds_grid_set(G, 1, y, y)), None) for y in range(4)], (do(c.ds_grid_sort(G, 0, 1)), None), *[(c.ds_grid_get(G, 1, y), k) for y, k in enumerate('1320')],
    (do(c.ds_grid_set_grid_region(G, G, 1, 0, 1, 3, 2, 1)), None), *[(c.ds_grid_get(G, 2, y), k) for y, k in ((1, '1'), (2, '3'), (3, '2'))], (s('K', c.ds_grid_create(1, 1)), None), (do(c.ds_grid_read(V('K'), c.ds_grid_write(G))), None), (c.ds_grid_get(V('K'), 2, 2), '3'), (do(c.ds_grid_copy(G, V('K'))), None), (c.ds_grid_width(G), '5'), (do(c.ds_grid_destroy(G)), None), (c.ds_exists(G, 5), '0')], v23=False)

# ---- strings ----
table('strings', [(c.string_replace('abcabc', 'b', 'XX'), 'aXXcabc'), (c.string_replace_all('abcabc', 'bc', '-'), 'a-a-'), (c.string_count('aa', 'aaaaa'), '2'), (c.string_insert('ZZ', 'héllo', 3), 'héZZllo'), (c.string_format(3.14159, 5, 2), '    3.14'), (c.string_format(1234, 8, 0), '    1234'), (c.string_format(-2.5, 1, 3), '-2.500'), (c.string_repeat('ab', 3), 'ababab'), (c.string_repeat('ab', -1), ''),
    (c.string_digits('a1b2é3'), '123'), (c.string_letters('a1b2C'), 'abC'), (c.string_lettersdigits('a-1!'), 'a1'), (c.string_last_pos('l', 'héllo'), '4'), (c.string_pos_ext('b', 'abcb', 2), '4'), (c.string_pos_ext('b', 'abcb', 0), '2'), (c.string_last_pos_ext('b', 'abcb', 3), '2'), (c.string_byte_at('é', 1), '195'), (c.string_byte_length('é'), '2'), (c.string_ord_at('aéb', 2), '233'), (c.string_ord_at('a', 5), '-1'), (c.ansi_char(233), 'é'), (c.ansi_char(0x20AC), '€'), (c.ansi_char(65), 'A'),
    (c.string_trim('  a b\t\n'), 'a b'), (c.string_trim_start('  a '), 'a '), (c.string_trim('xxabx', arr('x')), 'ab'), (c.string_split('a,b,,c', ','), '[ a,b,,c ]'), (c.string_split('a,b,,c', ',', 1), '[ a,b,c ]'), (c.string_split('a,b,,c', ',', 0, 1), '[ a,b,,c ]'), (c.array_length(c.string_split('a,b,,c', ',', 0, 1)), '2'), (c.string_split_ext('a,b;c', arr(',', ';')), '[ a,b,c ]'), (c.string_join('-', 'a', 1, 'b'), 'a-1-b'), (c.string_join_ext('-', arr(1, 2, 3, 4), 1, 2), '2-3'), (c.string_concat('a', 2), 'a2'),
    (c.string_ext('{1}+{0} {x} {9}', arr('a', 5)), '5+a {x} {9}'), (c.string_starts_with('hello', 'he'), '1'), (c.string_ends_with('hello', 'lo'), '1'), (c.string_ends_with('lo', 'hello'), '0'), (c.string_hash_to_newline('a#b\\#c'), 'a\nb#c'), (c.base64_encode('hello!!'), 'aGVsbG8hIQ=='), (c.base64_decode('aGVsbG8hIQ=='), 'hello!!'), (c.base64_encode('é'), 'w6k='), (c.base64_decode('w6k='), 'é')])

# ---- arrays and structs ----
AR = V('ar'); F = {'twice': op('mul', A0, 2), 'odd': cmp('==', op('mod', A0, 2), 1), 'plus': op('add', A0, A1), 'down': op('sub', A1, A0), 'note': [*op('add', [('push.v', 'glob', 'seen')], A0), ('pop', 'glob', 'seen'), *undef], 'Vec': [*A0, ('pop', 'self', 'vx'), *undef]}
table('arrays', [(s('ar', arr(3, 1, 2)), None), (do(c.array_sort(AR, 1)), None), (AR, '[ 1,2,3 ]'), (do(c.array_sort(AR, fn('gml_Script_down'))), None), (AR, '[ 3,2,1 ]'), (do(c.array_sort(AR, False)), None), (AR, '[ 3,2,1 ]'), (do(c.array_insert(AR, 1, 'x', 'y')), None), (AR, '[ 3,x,y,2,1 ]'), (do(c.array_delete(AR, 1, 2)), None), (AR, '[ 3,2,1 ]'), (do(c.array_delete(AR, -1, 1)), None), (AR, '[ 3,2 ]'), (do(c.array_resize(AR, 4)), None), (AR, '[ 3,2,0,0 ]'), (do(c.array_set(AR, 5, 9)), None), (AR, '[ 3,2,0,0,0,9 ]'),
    (c.array_get(AR, 5), '9'), (do(c.array_copy(AR, 1, AR, 0, 3)), None), (AR, '[ 3,3,2,0,0,9 ]'), (do(c.array_copy(AR, 6, arr(7, 8), 0, 2)), None), (AR, '[ 3,3,2,0,0,9,7,8 ]'), (c.array_contains(AR, 9), '1'), (c.array_get_index(AR, 3), '0'), (c.array_get_index(AR, 3, 1), '1'), (c.array_get_index(AR, 77), '-1'), (c.array_first(AR), '3'), (c.array_last(AR), '8'), (c.array_reverse(AR), '[ 8,7,9,0,0,2,3,3 ]'), (c.array_equals(arr(1, arr('a')), arr(1, arr('a'))), '1'), (c.array_equals(arr(1), arr(2)), '0'), (c.array_unique(AR), '[ 3,2,0,9,7,8 ]'), (c.array_concat(arr(1), arr(2, 3)), '[ 1,2,3 ]'),
    (c.array_map(arr(1, 2, 3), fn('gml_Script_twice')), '[ 2,4,6 ]'), (c.array_filter(arr(1, 2, 3), fn('gml_Script_odd')), '[ 1,3 ]'), (c.array_reduce(arr(1, 2, 3), fn('gml_Script_plus')), '6'), (c.array_reduce(arr(1, 2, 3), fn('gml_Script_plus'), 10), '16'), (c.array_any(arr(2, 3), fn('gml_Script_odd')), '1'), (c.array_all(arr(2, 3), fn('gml_Script_odd')), '0'), (c.array_find_index(arr(2, 3), fn('gml_Script_odd')), '1'), (c.array_create_ext(3, fn('gml_Script_twice')), '[ 0,2,4 ]'),
    ([*val(0), ('pop', 'glob', 'seen'), *do(c.array_foreach(arr(5, 6, 7), fn('gml_Script_note'), 1))], None), ([('push.v', 'glob', 'seen')], '13'), (c.method_call(fn('gml_Script_plus'), arr(4, 5)), '9')], funcs=F)
table('structs', [(s('o', c.json_parse('{"a": 1, "x": [1, {"zz": -2.5e1}], "s": "q\\"\\\\", "t": false}')), None), (c.struct_get(V('o'), 'a'), '1'), (c.variable_struct_exists(V('o'), 'zz'), '0'), (c.variable_struct_exists(V('o'), 'x'), '1'), (c.struct_get(c.array_get(c.struct_get(V('o'), 'x'), 1), 'zz'), '-25'), (c.struct_names_count(V('o')), '4'), (c.struct_get(V('o'), 's'), 'q"\\'), (do(c.struct_set(V('o'), 'fresh', 5)), None), (c.struct_get(V('o'), 'fresh'), '5'), (do(c.struct_remove(V('o'), 'a')), None), (c.struct_exists(V('o'), 'a'), '0'), (c.struct_get(V('o'), 'a'), 'undefined'), (c.array_length(c.struct_get_names(V('o'))), '4'),
    (s('p', c.json_parse(c.json_stringify(V('o'), 1))), None), (c.struct_get(V('p'), 's'), 'q"\\'), (c.json_stringify(c.json_parse('{"k":[1,2.25,true,null,"é\\t\\u0001",{}]}')), '{"k":[1.0,2.25,true,null,"é\\t\\u0001",{}]}'), (c.json_stringify(c.json_parse('{"k":[1]}'), True), '{\n  "k": [\n    1.0\n  ]\n}'), (c.json_stringify(0.1), '0.1'), (c.json_stringify(1e20), '1e+20'), (c.json_stringify([('push.l', 5), ('conv', 'l', 'v')]), '5'),
    (s('v', getattr(c, '@@NewGMLObject@@')(fn('gml_Script_Vec'), 6)), None), (c.instanceof(V('v')), 'Vec'), (c.is_instanceof(V('v'), fn('gml_Script_Vec')), '1'), (c.instanceof(V('o')), 'struct'), (c.struct_get_from_hash(V('v'), c.variable_get_hash('vx')), '6'), (s('w', c.variable_clone(V('v'))), None), (do(c.struct_set(V('w'), 'vx', 1)), None), (c.struct_get(V('v'), 'vx'), '6'),
    (do(c.variable_global_set('made', 3)), None), (c.variable_global_get('made'), '3'), ([*val(0), ('pop', 'glob', 'seen'), *do(c.struct_foreach(c.json_parse('{"a":2}'), fn('gml_Script_keep')))], None), ([('push.v', 'glob', 'seen')], 'a2'),
    (c.is_nan(op('div', 0, 0)), '1'), (c.is_infinity(op('div', 1, 0)), '1'), (c.is_numeric('1'), '0'), (c.is_int64([('push.l', 5), ('conv', 'l', 'v')]), '1'), (c.is_int32(1.5), '0')], funcs={**F, 'keep': [*op('add', A0, c.string(A1)), ('pop', 'glob', 'seen'), *undef]})
def inst():
    g = Game(True); o = g.obj('o'); I = 100000
    rows = [(c.variable_instance_get(I, 'x'), '5'), (do(c.variable_instance_set(I, 'hspeed', 3)), None), (c.variable_instance_get(I, 'speed'), '3'), (do(c.variable_instance_set(I, 'brand_new', 'v')), None), (c.variable_instance_get(I, 'brand_new'), 'v'), (c.variable_instance_exists(I, 'brand_new'), '1'), (c.variable_instance_exists(I, 'nope'), '0'), (c.variable_instance_exists(5, 'x'), '0'), (c.variable_instance_get_names(I), '[ brand_new ]')]
    g.room('r', [(o, 5, 6, I)], g.code('r', lines(rows)))
    cases.append(('instance variables', g.build(), [w for _, w in rows if w], 1, ('gmrun', 'gmrun32', 'gmrun-check'), [e for e, w in rows if w]))
inst()

# ---- maths and colours ----
table('maths', [(f8(c.arccos(0.5)), '1.0472'), (f8(c.arcsin(1)), '1.5708'), (f8(c.darctan(1)), '45.0000'), (f8(c.darctan2(-1, 0)), '-90.0000'), (f8(c.dtan(45)), '1.0000'), (f8(c.darccos(0)), '90.0000'), (f8(c.darcsin(0.5)), '30.0000'), (c.log2(8), '3'), (f8(c.log10(1000)), '3.0000'), (f8(c.logn(3, 9)), '2.0000'), (c.dot_product(1, 2, 3, 4), '11'), (c.mean(1, 2, 6), '3'), (c.median(5, 1, 9), '5'), (c.median(4, 1, 3, 2), '2'), (c.angle_difference(10, 350), '20'), (c.angle_difference(350, 10), '-20'), (c.angle_difference(725, 0), '5'),
    (c.point_in_rectangle(5, 5, 0, 0, 5, 5), '1'), (c.point_in_rectangle(6, 5, 0, 0, 5, 5), '0'), (c.point_in_circle(3, 4, 0, 0, 5), '1'), (c.point_in_triangle(1, 1, 0, 0, 4, 0, 0, 4), '1'), (c.point_in_triangle(3, 3, 0, 0, 4, 0, 0, 4), '0'), (c.rectangle_in_rectangle(1, 1, 2, 2, 0, 0, 5, 5), '1'), (c.rectangle_in_rectangle(1, 1, 9, 2, 0, 0, 5, 5), '2'), (c.rectangle_in_rectangle(6, 6, 9, 9, 0, 0, 5, 5), '0'), (c.rectangle_in_circle(-1, -1, 1, 1, 0, 0, 2), '1'), (c.point_distance_3d(0, 0, 0, 2, 3, 6), '7'),
    (cmp('==', c.randomize(), c.random_get_seed()), '1'), (c.make_color_rgb(1, 2, 3), str(1 | 2 << 8 | 3 << 16)), (c.make_colour_hsv(0, 255, 255), '255'), (c.make_color_hsv(85, 255, 255), str(255 << 8)), (c.make_color_hsv(170, 255, 200), str(200 << 16)), (c.make_color_hsv(9, 0, 77), str(77 * 0x10101)), (c.color_get_red(0x030201), '1'), (c.colour_get_green(0x030201), '2'), (c.color_get_blue(0x030201), '3'), (c.color_get_hue(0xFF0000), '170'), (c.color_get_saturation(0x0000FF), '255'), (c.color_get_value(0x102030), '48'), (c.merge_color(0, 0xFFFFFF, 0.5), str(127 * 0x10101)), (c.merge_colour(5, 9, 0), '5'),
    (c.date_get_year(c.date_create_datetime(2024, 2, 29, 12, 0, 0)), '2024'), (c.date_get_month(c.date_create_datetime(2024, 2, 29, 12, 0, 0)), '2'), (c.date_get_day(c.date_create_datetime(2024, 2, 29, 12, 0, 0)), '29'), (c.date_get_hour(c.date_create_datetime(2024, 2, 29, 12, 0, 0)), '12'), (c.date_get_weekday(c.date_create_datetime(2024, 2, 29, 12, 0, 0)), '4'), (c.floor(c.date_create_datetime(1970, 1, 1, 0, 0, 0)), '25569'), (cmp('>', c.get_timer(), 0), '1'), (c.game_get_speed(0), '60'), (do(c.game_set_speed(30, 0)), None), (c.game_get_speed(1), '33333.33' ), (c.parameter_count(), '0')])
cases[-1][2][-2] = ('33333.33', '33333.34', '33333.332')

def held():                                     # structures keep strings and arrays alive while 2000 strings a step are thrown away
    g = Game(True); cr = g.code('c', [*setv('L', c.ds_list_create()), *setv('M', c.ds_map_create()), *do(c.ds_list_add(L, op('add', 'li', 'st'), arr(op('add', 'ar', 'r')))), *do(c.ds_map_set(M, op('add', 'k', 'ey'), op('add', 'va', 'l')))])
    st = g.code('s', [('pushi', 2000), ('label', 't'), *setv('q', op('add', 'abcdefgh', 'ijkl')), ('pushi', 1), ('sub', 'e', 'i'), ('dup', 'i', 0), ('bt', 't'), ('popz', 'i'), *show(c.string_concat(c.ds_list_find_value(L, 0), c.array_get(c.ds_list_find_value(L, 1), 0), c.ds_map_find_value(M, 'key')))])
    g.room('r', [(g.obj('o', [(0, 0, cr), (3, 0, st)]), 0, 0, 100000)]); return g.build()
cases.append(('values in structures stay alive', held(), ['listarrval'] * 40, 40, ('gmrun', 'gmrun32', 'gmrun-check'), []))
for n, e, m in (('missing list', c.ds_list_size(3), 'ds_list 3 does not exist'), ('bad json', c.json_parse('{"a":'), 'json_parse'), ('array index', c.array_get(arr(1), 4), 'out of range')): cases.append(('error: ' + n, (g := Game(True), g.room('r', ccode=g.code('m', show(e))), g.build())[2], m, 1, ('gmrun', 'gmrun-check'), []))

# ---- collisions: games with masks ----
class MaskGame(Game):
    """masks: for each sprite (kind, l, t, r, b, ox, oy, [bitmaps]) or None. Records are rewritten in a chunk added at the end."""
    masks, solid, optn, crop = {}, (), None, False
    def build(s):
        d = bytearray(super().build()); u32 = lambda o: struct.unpack_from('<I', d, o)[0]; at, ch = 8, {}
        while at < len(d): ch[bytes(d[at:at+4])] = at + 8; at += 8 + u32(at + 4)
        if s.crop: d[ch[b'GEN8']+44:ch[b'GEN8']+52] = P('<II', 2024, 6)
        x = bytearray(); base = len(d) + 8
        for i, m in s.masks.items():
            k, l, t, r, b, ox, oy, bm = m; p = u32(ch[b'SPRT'] + 4 + 4*i); w, h = s.sprites[i][1:3]; d[ch[b'SPRT']+4+4*i:ch[b'SPRT']+8+4*i] = P('<I', base + len(x))
            x += P('<15i', u32(p), w, h, l, r, b, t, 0, 0, 0, 0, k, ox, oy, len(bm)) + bytes(4 * len(bm)) + P('<I', len(bm))
            for q in bm:
                rows = [row[l:r+1] for row in q[t:b+1]] if s.crop else q
                for row in rows: v = int(''.join(map(str, row)).ljust((len(row) + 7) // 8 * 8, '0'), 2); x += v.to_bytes((len(row) + 7) // 8, 'big')
            x += bytes(-len(x) % 4)
        for i in s.solid: p = u32(ch[b'OBJT'] + 4 + 4*i); d[p+12:p+16] = P('<I', 1)
        d += b'TMSK' + P('<I', len(x)) + x
        if s.optn is not None: d += b'OPTN' + P('<IIIIII', 24, 0x80000000, 2, s.optn, 0, 0) + bytes(4)
        d[4:8] = P('<I', len(d) - 8); return bytes(d)
R = random.Random(7)
def rndsprite():
    w, h = R.choice((5, 12, 33)), R.choice((4, 9, 17)); k = R.choice((0, 1, 1, 1, 2)); l, t = R.randrange(3), R.randrange(3); r, b = w - 1 - R.randrange(2), h - 1 - R.randrange(2)
    fill = R.choice((.08, .3, .7)); bm = [[[int(R.random() < fill and l <= x <= r and t <= y <= b) for x in range(w)] for y in range(h)] for _ in range(R.choice((1, 3)))]
    return w, h, (k, l, t, r, b, R.choice((0, w // 2, w)), R.choice((0, h // 2, -3)), bm)
class Ref:                                      # slow, separate version of the rule: which pixels does a sprite cover?
    def __init__(s, sp, x, y, xs, ys, an, fr, e):
        (s.k, s.l, s.t, s.r, s.b, s.ox, s.oy, s.bm), s.x, s.y, s.xs, s.ys, s.e = sp, x, y, xs, ys, e; q = math.radians(an); s.c, s.s = (round(math.cos(q)), round(math.sin(q))) if an % 90 == 0 else (math.cos(q), math.sin(q))
        s.m = s.bm[int(fr) % len(s.bm)]; c = [((a - s.ox) * xs, (b - s.oy) * ys) for a in (s.l, s.r + 1) for b in (s.t, s.b + 1)]; X = [x + a * s.c + b * s.s for a, b in c]; Y = [y - a * s.s + b * s.c for a, b in c]
        s.box = min(X), min(Y), max(X), max(Y); s.turn = an % 360 != 0
    def one(s, u, v): return s.l <= u <= s.r and s.t <= v <= s.b and (s.k == 2 or s.m[v][u])
    def at(s, px, py):                          # (surely covered, perhaps covered)
        u, v, e = px + .5, py + .5, s.e; bx = lambda e: s.box[0] <= u + e and u - e < s.box[2] and s.box[1] <= v + e and v - e < s.box[3]
        if s.k == 0 or (s.k == 2 and not s.turn): return bx(-e), bx(e)
        in0, in1 = bx(-e), bx(e); u += 1/512 - s.x; v += 1/512 - s.y;       # ties go the same way as for the box
        a = (u * s.c - v * s.s) / s.xs + s.ox; b = (u * s.s + v * s.c) / s.ys + s.oy; k = [s.one(math.floor(a + i), math.floor(b + j)) for i in (-e, e) for j in (-e, e)]; return all(k) and in0, any(k) and in1
    def pixels(s): return [(x, y, *q) for y in range(math.floor(s.box[1]) - 1, math.ceil(s.box[3]) + 1) for x in range(math.floor(s.box[0]) - 1, math.ceil(s.box[2]) + 1) if (q := s.at(x, y))[1]]
def verdict(pairs): pairs = list(pairs); return True if any(p for p, _ in pairs) else None if any(q for _, q in pairs) else False
def masktest(n, crop):
    g = MaskGame(crop); g.crop = crop; sp = [rndsprite() for _ in range(12)]; g.masks = {i: q[2] for i, q in enumerate(sp)}; g.sprites = [('s%d' % i, w, h, 1) for i, (w, h, _) in enumerate(sp)]; a, b = g.obj('a'), g.obj('b'); IB = 100001
    code, want = [('pushi', a), ('pushenv', 'e'), ('label', 'b'), *setv('res', '')], ''; notes = []
    for i in range(n):
        exact = i % 2; pr = []
        for who in 0, 1:
            ang = R.choice((0, 0, 90, 180, 270, 360, -90)) if exact else R.choice((0, R.randrange(-400, 400)))
            sc = (1, 1, 1, 1, -1, 2, .5, -2) if exact else (1, -1, .7, 1.3, -1.9, 3)
            pr.append(dict(sprite_index=R.randrange(12), x=R.randrange(-80, 80) / 4 , y=R.randrange(-60, 60) / 4, image_xscale=R.choice(sc), image_yscale=R.choice(sc), image_angle=ang, image_index=R.choice((0, 1.75, 5))))
        r = [Ref(sp[q['sprite_index']][2], q['x'], q['y'], q['image_xscale'], q['image_yscale'], q['image_angle'], q['image_index'], 0 if exact else 5e-3) for q in pr]
        for who in 0, 1:
            for k, v in pr[who].items():
                if who == 0 and k in 'xy': continue
                code += setv(k, v) if who == 0 else [*val(v), ('push.i', IB), ('pop', 'self', k, 'st')]
        pb = r[1].pixels(); x, y = R.randrange(-15, 15), R.randrange(-15, 15); w, h = R.randrange(12), R.randrange(12); X, Y = x + w, y + h; e = 0 if exact else 5e-3
        tests = [(c.place_meeting(pr[0]['x'], pr[0]['y'], R.choice((b, IB, -3))), verdict((s1 and q[0], q[1]) for px, py, s1, m1 in pb if (q := r[0].at(px, py))[1])),
            (c.collision_rectangle(x, y, X, Y, b, True, True), verdict((q, m) for px, py, q, m in pb if x <= px <= X and y <= py <= Y)),
            (c.position_meeting(x + .25, y + .75, b), verdict((q, m) for px, py, q, m in pb if px == x and py == y))]
        rad = R.randrange(1, 9)
        if r[1].k == 1 or (r[1].k == 2 and r[1].turn): tests.append((c.collision_circle(x, y, rad, b, True, True), verdict((q, m) for px, py, q, m in pb if (px - x)**2 + (py - y)**2 <= rad * rad)))
        def line():                             # a hit needs a covered pixel on the line; two pixels of covered length must be a hit
            x2, y2 = R.randrange(-15, 15) + .5, R.randrange(-15, 15) + .5; S = {(q[0], q[1]): q for q in pb}; n = 40 * int(max(abs(x2 - x - .5), abs(y2 - y - .5), 1)); h = [S.get((math.floor(x + .5 + (x2 - x - .5) * i / n), math.floor(y + .5 + (y2 - y - .5) * i / n))) for i in range(n + 1)]
            run = best = 0
            for q in h: run = run + 1 if q and q[2] else 0; best = max(best, run)
            near = any((px + i, py + j) in S for px, py in {(math.floor(x + .5 + (x2 - x - .5) * i / n), math.floor(y + .5 + (y2 - y - .5) * i / n)) for i in range(n + 1)} for i in (0,) for j in (0,))
            return c.collision_line(x + .5, y + .5, x2, y2, b, True, True), True if best > 80 else None if near else False
        tests.append(line())
        for k, w_ in tests: code += setv('res', op('add', V('res'), c.string(cmp('>=', k, 1)))); want += '?' if w_ is None else str(int(w_)); notes.append((k[-1][1], k[:-1][:14:2] if 'place' not in k[-1][1] else '', pr, [sp[q['sprite_index']][2][:7] for q in pr]))
    code += [*show(V('res')), ('label', 'e'), ('popenv', 'b')]; g.room('r', [(a, 0, 0, 100000), (b, 0, 0, IB)], g.code('r', code)); cases.append(('masks against the reference, set %d%s' % (len(cases), ', cropped' if crop else ''), g.build(), [want], 1, ('gmrun', 'gmrun32', 'gmrun-check'), notes))
for i in range(3): masktest(500, False)
masktest(400, True)

def world(v23=True):                            # sizes 16x16; wall family: wall <- brick; coin apart
    g = MaskGame(v23); g.sprites = [('s', 16, 16, 1), ('big', 64, 8, 1)]; w = g.obj('wall', sprite=0); b = g.obj('brick', parent=w, sprite=0); k = g.obj('coin', sprite=0); p = g.obj('player', sprite=0); return g, w, b, k, p
def queries():
    g, w, b, k, p = world(); g.solid = (w,); i = 100000; rows = [(c.place_meeting(16, 0, w), '0'), (c.place_meeting(16.4, 0, w), '0'), (c.place_meeting(16.6, 0, w), '1'), (c.place_meeting(17, 0, w), '1'), (c.place_meeting(17, 0, b), '0'), (c.place_meeting(90, 0, w), '1'), (c.instance_place(90, 0, w), str(i+2)), (c.instance_place(17, 0, i+2), '-4'), (c.place_meeting(17, 0, arr(k, w)), '1'), (c.place_meeting(17, 0, arr(k, b)), '0'), (c.place_meeting(0, 0, p), '0'), (c.place_meeting(0, 0, -3), '0'), (c.place_meeting(17, 0, -4), '0'),
        (c.place_free(90, 0), '1'), (c.place_free(17, 0), '0'), (c.place_empty(90, 0), '0'), (c.place_empty(200, 200), '1'), (c.instance_position(5, 5, p), str(i)), (c.instance_position(5, 5, w), '-4'), (c.position_empty(500, 5), '1'), (c.collision_point(32, 0, w, 0, 1), str(i+1)), (c.collision_point(48, 0, w, 0, 1), '-4'), (c.collision_point(5, 5, -3, 0, 1), '-4'), (c.collision_line(0, 5, 200, 5, b, 0, 1), str(i+2)), (c.collision_line(0, 16, 200, 16, b, 0, 1), '-4'), (c.collision_circle(20, 8, 12, w, 0, 1), str(i+1)), (c.collision_circle(20, 8, 11.5, w, 0, 1), '-4'), (c.collision_ellipse(0, -100, 32, 100, w, 0, 1), str(i+1)),
        (c.distance_to_object(w), '17'), (c.distance_to_object(b), '85'), (c.distance_to_point(15, 20), '5'), (c.instance_nearest(150, 0, -3), str(i+3)), (c.instance_furthest(150, 0, w), str(i+1)), (c.instance_nearest(0, 0, k), str(i+3)), (c.instance_nearest(0, 0, 99), '-4'), (setv('L', c.ds_list_create()), None), (c.collision_rectangle_list(120, 0, 0, 10, -3, 0, 1, L, 1), '2'), (c.ds_list_find_value(L, 0), str(i+1)), (c.instance_place_list(90, 0, -3, L, 0), '1'), (c.ds_list_size(L), '3'),
        (do(c.move_contact_solid(0, 100)), None), (V('x'), '16'), (do(c.move_contact_all(0, 100)), None), (V('x'), '16'), (setv('x', 34), None), (do(c.move_outside_solid(180, 100)), None), (V('x'), '16'), (setv('hspeed', 3), None), (do(c.move_bounce_solid(0)), None), (V('hspeed'), '-3'), (setv('x', 21), None), (do(c.move_snap(16, 16)), None), (V('x'), '16'), (c.place_snapped(16, 16), '1'), (do(c.motion_set(90, 2)), None), (V('vspeed'), '-2'), (do(c.motion_add(0, 2)), None), (f8(V('speed')), '2.8284'), (f8(V('direction')), '45.0000'), (do(c.move_towards_point(16, 50, 4)), None), (V('vspeed'), '4'), (setv('x', -20), None), (do(c.move_wrap(1, 1, 16)), None), (V('x'), '652'),
        (setv('x', 0), None), (c.mp_linear_step(3, 4, 2, 1), '0'), (f8(V('x')), '1.2000'), (c.mp_linear_step(3, 4, 20, 1), '1'), (V('y'), '4'), (setv('x', 14), None), (setv('direction', 0), None), (c.mp_potential_step(100, 4, 4, 0), '0'), (cmp('<', V('x'), 17), '1'),
        (setv('n', c.instance_create_depth(300, 300, 0, k)), None), (c.place_meeting(300, 300, k), '1'), (do(c.instance_destroy(V('n'))), None), (c.place_meeting(300, 300, k), '0'), (setv('image_angle', 90), None), (setv('image_xscale', 2), None), (setv('x', 0), None), (setv('y', 0), None), (c.variable_instance_get(-1, 'bbox_top'), '-32'), (c.variable_instance_get(-1, 'bbox_right'), '15'), (c.variable_instance_get(-1, 'bbox_bottom'), '-1')]
    g.room('r', [(p, 0, 0, i), (w, 32, 0, i+1), (b, 100, 0, i+2), (k, 140, 0, i+3)], g.code('r', [('pushi', p), ('pushenv', 'e'), ('label', 'b'), *lines(rows), ('label', 'e'), ('popenv', 'b')]))
    exe = ('gmrun', 'gmrun32', 'gmrun-check'); want = [q for _, q in rows if q is not None]; cases.append(('collision queries', g.build(), want, 1, exe, [e for e, q in rows if q is not None]))
    g.optn = 0x04000000; q = list(want); q[1] = '1'; cases.append(('collision queries, 2022 rules', g.build(), q, 1, exe, []))
queries()
say = lambda t: show(c.string_concat(t, ' ', V('id'), ' ', [('push.v', 'other', 'id')]))
def events():
    g, w, b, k, p = world(); i = 100000; ev = lambda o, *l: g.objects.__setitem__(o, (g.objects[o][0], l, *g.objects[o][2:]))
    ev(p, (4, w, g.code('pw', say('wall'))), (4, b, g.code('pb', say('brick')))); ev(k, (4, p, g.code('kp', [*say('coin'), *do(c.instance_destroy())])), (4, k, g.code('kk', say('coins')))); q = g.obj('hero', parent=p, sprite=0)
    g.room('r', [(q, 0, 0, i), (w, 8, 0, i+1), (b, 0, 8, i+2), (k, 4, 4, i+3), (k, 6, 6, i+4), (w, 16, 0, i+5)]); I = str
    # object order: coin (2) before hero (4). Coin i+3 meets coin i+4 (both sides), then hero; coin i+4 likewise
    # coin i+3: partners in order of object number then age: coins, then hero
    cases.append(('collision events', g.build(), ['coins 100003 100004', 'coins 100004 100003', 'coin 100003 100000', 'coin 100004 100000', 'wall 100000 100001', 'brick 100000 100002', 'wall 100000 100001', 'brick 100000 100002'], 2, ('gmrun', 'gmrun32', 'gmrun-check'), []))
    for sol, want in ((True, ['4', '8', '8', '8']), (False, ['4', '8', '12', '16'])):
        g, w, b, k, p = world(); g.solid = (b,) if sol else (); st = g.code('e', show(V('x'))); g.objects[p] = ('player', ((4, w, g.code('n', [])), (0, 0, g.code('c', setv('hspeed', 4))), (3, 2, st)), -100, 0, 1); g.room('r', [(p, 0, 0, i), (b, 26, 0, i+1)]); cases.append(('solid wall' if sol else 'wall that is not solid', g.build(), want, 4, ('gmrun', 'gmrun-check'), []))
events()
def crowd(n, seed):                             # every pair must get its events once: compare with trying all pairs
    r = random.Random(seed); g, w, b, k, p = world(); add = g.code('add', [*setv('cnt', op('add', V('cnt'), 1)), *setv('sum', op('add', V('sum'), op('sub', [('push.v', 'other', 'id')], 100000.0)))]); zero = g.code('z', [*setv('cnt', 0), *setv('sum', 0)]); end = g.code('end', show(c.string_concat(V('id'), ' ', V('cnt'), ' ', V('sum')))); base = ((0, 0, zero), (3, 2, end)); ev = {w: (), b: (), k: (k, p), p: (w,)}
    for o in ev: g.objects[o] = (g.objects[o][0], base + tuple((4, t, add) for t in ev[o]), g.objects[o][2], 1 if o == b else 0, 1)
    l = [(r.choice((w, b, k, k, p)), r.randrange(0, 400), r.randrange(0, 400), 100000 + i) for i in range(n)]; g.room('r', l); par = {b: w}; want = []
    for o, x, y, i in l:
        hit = [j - 100000 for q, X, Y, j in l if j != i and (q in ev[o] or par.get(q) in ev[o]) and x < X + (64 if q == b else 16) and X < x + (64 if o == b else 16) and y < Y + (8 if q == b else 16) and Y < y + (8 if o == b else 16)]; want.append('%d %d %d' % (i, len(hit), sum(hit)))
    cases.append(('all pairs, %d instances' % n, g.build(), want, 1, ('gmrun', 'gmrun32', 'gmrun-check'), []))
crowd(12, 1); crowd(150, 2); crowd(400, 3)

def churn():                                    # the object index must follow creation, destruction, restarts and memory collection
    g, w, b, k, p = world(); G = ('push.v', 'glob', 'n'); mk = lambda o: do(c.instance_create_depth(0, 0, 0, o))
    st = g.code('s', [G, ('pushi', 1), ('add', 'e', 'v'), ('pop', 'glob', 'n'), *mk(b), *mk(k), *mk(w), *do(c.instance_destroy(c.instance_find(w, 1))), *do(c.ds_list_clear(0)), *show(cmp('==', c.collision_rectangle_list(0, 0, 9, 9, w, 0, 1, 0, 0), c.instance_number(w))), *show(cmp('==', c.ds_list_size(0), c.instance_number(w))), *do(c.string_length(c.string_repeat('x', 300000))), G, ('pushi', 7), ('mod', 'e', 'v'), ('pushi', 0), ('cmp', '==', 'e', 'v'), ('bf', 'z'), *do(c.room_restart()), ('label', 'z')])
    s_ = g.obj('spawner', [(3, 0, st)], sprite=0); g.globs.append(g.code('gml_GlobalScript_i', [*do(c.ds_list_create()), *val(0), ('pop', 'glob', 'n')])); g.room('r', [(s_, 0, 0, 100000), (w, 0, 0, 100001), (b, 0, 0, 100002), (w, 0, 0, 100003)]); cases.append(('object index under churn', g.build(), ['1'] * 240, 120, ('gmrun', 'gmrun32', 'gmrun-check'), []))
churn()

# ---- files and input: compiled with a host that keeps files in memory ----
HOST = r'''
#include "gm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static struct { char n[256]; uint8_t *d; uint32_t len; } F[32]; static int nf;
static int at(const char *n) { for (int i = 0; i < nf; i++) if (F[i].d && !strcmp(F[i].n, n)) return i; return -1; }
static uint8_t *load(const char *n, uint32_t *l) { int i = at(n); if (i < 0) return 0; uint8_t *p = malloc(F[i].len + 1); memcpy(p, F[i].d, F[i].len); *l = F[i].len; return p; }
static int save(const char *n, const void *d, uint32_t l) { int i = at(n); if (i < 0) { i = nf++; strcpy(F[i].n, n); } else free(F[i].d); F[i].d = malloc(l + 1); memcpy(F[i].d, d, l); F[i].len = l; return 0; }
static int del(const char *n) { int i = at(n); if (i < 0) return 1; free(F[i].d); F[i].d = 0; return 0; }
static const Plat plat = { load, save, del }; static void say(const char *s) { puts(s); }
int main(int c, char **v) {
    static Gm g; static Vm vm; FILE *f = fopen(v[1], "rb"); fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f); uint8_t *d = malloc(n); if (fread(d, 1, n, f) != (size_t)n) return 2;
    save("data/in.txt", "first\r\n 12.5 7\nlast", 19); if (gm_load(&g, d, n) || vm_init(&vm, &g)) { puts(g.err); return 1; }
    vm.print = say; if (c < 4) vm.plat = &plat; if (vm_start(&vm)) { puts(vm.err); return 1; }
    for (int i = 0; i < atoi(v[2]); i++) { Input *k = &vm.in; k->pressed[65] = i == 0; k->held[65] = i < 3; k->released[65] = i == 3; k->pad_present = 1; k->pad = i == 1 ? 1u << PAD_LEFT : 0; k->pad_pressed = i == 1 ? 1u << PAD_A : 0; k->axis[1] = i ? -0.5f : 0.1f; k->mheld = i == 2 ? 4 : 0; k->mx = 11 + i; if (vm_frame(&vm) < 0) { puts(vm.err); return 1; } }
    return 0; }
'''
def hostgames():
    g = Game(True); W = 'C:\\games\\x\\save.ini'; T, BU = V('t'), V('bu'); big = 'a\n[s]\nk = "v 1" \n; no\nn=2.5\n[z]\nq=1\n'
    rows = [(do(c.ini_open_from_string(big)), None), (c.ini_read_string('s', 'k', '-'), 'v 1'), (c.ini_read_real('s', 'n', 0), '2.50'), (c.ini_read_real('s', 'none', 4), '4'), (c.ini_section_exists('z'), '1'), (c.ini_key_exists('z', 'k'), '0'), (do(c.ini_close()), None),
        (c.file_exists(W), '0'), (do(c.ini_open(W)), None), (do(c.ini_write_string('a', 'name', 'Bo')), None), (do(c.ini_write_real('a', 'hp', 1.5)), None), (do(c.ini_write_real('b', 'gone', 1)), None), (do(c.ini_section_delete('b')), None), (do(c.ini_write_string('a', 'x', 'y')), None), (do(c.ini_key_delete('a', 'x')), None), (c.ini_close(), '[a]\r\nname="Bo"\r\nhp="1.500000"\r\n'), (c.file_exists('save.ini'), '1'), (do(c.ini_open('save.ini')), None), (c.ini_read_real('a', 'hp', 0), '1.50'), (do(c.ini_close()), None),
        (c.file_text_open_read('nope.txt'), '-1'), (setv('t', c.file_text_open_read('./data\\in.txt')), None), (c.file_text_read_string(T), 'first'), (c.string_length(c.file_text_readln(T)), '2'), (c.file_text_read_real(T), '12.50'), (c.file_text_read_real(T), '7'), (do(c.file_text_readln(T)), None), (c.file_text_eof(T), '0'), (c.file_text_read_string(T), 'last'), (c.file_text_eof(T), '1'), (do(c.file_text_close(T)), None),
        (setv('t', c.file_text_open_write('o.txt')), None), (do(c.file_text_write_string(T, 'hey')), None), (do(c.file_text_writeln(T)), None), (do(c.file_text_write_real(T, 0.25)), None), (do(c.file_text_close(T)), None), (setv('t', c.file_text_open_append('o.txt')), None), (do(c.file_text_write_string(T, '!')), None), (do(c.file_text_close(T)), None), (setv('t', c.file_text_open_read('o.txt')), None), (c.file_text_readln(T), 'hey\r\n'), (c.file_text_readln(T), ' 0.25!'), (do(c.file_text_close(T)), None), (c.file_rename('o.txt', 'p.txt'), '1'), (c.file_exists('o.txt'), '0'), (c.file_delete('p.txt'), '1'), (c.file_delete('p.txt'), '0'),
        (setv('bu', c.buffer_create(2, 1, 1)), None), *[(do(c.buffer_write(BU, t, v)), None) for t, v in ((1, 200), (2, -3), (4, -300), (5, 70000), (7, 0.5), (8, 1.25), (9, -2.5), (10, 1), (11, 'zé'), (12, 9), (13, 'end'))], (c.buffer_tell(BU), str(1+1+2+4+2+4+8+1+4+8+3)), (do(c.buffer_save(BU, 'b.bin')), None), (do(c.buffer_delete(BU)), None), (c.buffer_exists(BU), '0'), (c.buffer_load('none'), '-1'), (setv('bu', c.buffer_load('b.bin')), None), *[(c.buffer_read(BU, t), v) for t, v in ((1, '200'), (2, '-3'), (4, '-300'), (5, '70000'), (7, '0.50'), (8, '1.25'), (9, '-2.50'), (10, '1'), (11, 'zé'), (12, '9'))],
        (c.buffer_seek(BU, 0, 1), '1'), (c.buffer_read(BU, 1), '253'), (do(c.buffer_poke(BU, 0, 1, 65)), None), (c.buffer_peek(BU, 0, 1), '65'), (do(c.buffer_fill(BU, 0, 1, 66, 3)), None), (c.buffer_base64_encode(BU, 0, 3), 'QkJC'), (setv('b2', c.buffer_base64_decode('QUJD')), None), (c.buffer_get_size(V('b2')), '3'), (do(c.buffer_copy(V('b2'), 0, 3, BU, 1)), None), (c.buffer_peek(BU, 1, 1), '65'), (c.string(c.buffer_crc32(V('b2'), 0, 3)), str(__import__('zlib').crc32(b'ABC'))), (setv('fx', c.buffer_create(2, 0, 4)), None), (c.buffer_write(V('fx'), 5, 1), '-1')]
    keys = lambda *k: show(c.string_concat(*[x for q in k for x in (q, ' ')])); n = c.keyboard_check
    clr = [*V('f'), ('pushi', 1), ('cmp', '==', 'e', 'v'), ('bf', 'x'), *do(c.keyboard_clear(65)), ('label', 'x')]
    st = g.code('s', [*keys(n(65), n(1), n(0), c.keyboard_check_pressed(65), c.keyboard_check_released(65), c.gamepad_button_check(0, 32783), c.gamepad_button_check_pressed(0, 32769), c.gamepad_axis_value(0, 32786), c.mouse_check_button(3), op("sub", c.device_mouse_x(0), V("mouse_x"))), *clr, *setv('f', op('add', V('f'), 1))])
    cr = g.code('c', [*setv('f', 0), *do(c.gamepad_set_axis_deadzone(0, .2))]); g.room('r', [(g.obj('o', [(0, 0, cr), (3, 0, st)]), 0, 0, 100000)], g.code('m', lines(rows)))
    # the key is cleared in the second frame while held: it stays up until pressed again
    want = [w for _, w in rows if w is not None] + ['1 1 0 1 0 0 0 0 0 0 ', '1 1 0 0 0 1 1 -0.50 0 0 ', '0 0 1 0 0 0 0 -0.50 1 0 ', '0 0 1 0 1 0 0 -0.50 0 0 ']
    q = Game(True); nr = [(c.file_exists('a'), '0'), (do(c.ini_open('a')), None), (do(c.ini_write_real('a', 'b', 1)), None), (c.ini_read_real('a', 'b', 0), '1'), (do(c.ini_close()), None), (c.file_text_open_read('a'), '-1'), (c.buffer_load('a'), '-1'), (c.file_delete('a'), '0')]; q.room('r', ccode=q.code('m', lines(nr)))
    return [('files, buffers, input', g.build(), want, 4, ()), ('no file system', q.build(), [w for _, w in nr if w is not None], 1, ('none',))]

# ---- strange arguments: any answer or clean error is fine, a memory error is not ----
def strange(seed):
    r = random.Random(seed); names = strange.names; g = MaskGame(True); g.sprites = [('s', 16, 16, 1)]; g.masks = {0: (1, 0, 0, 15, 15, 0, 0, [[[1] * 16] * 16])}; o = g.obj('o', sprite=0); body = [('b', 'x'), ('label', 'f'), *val(1), ('ret', 'v'), ('exit', 'i'), ('label', 'x')]; g.globs.append(g.code('gml_GlobalScript_l', body)); g.code('gml_Script_f', None, g.globs[0], 'f')
    n = lambda: r.choice((0, 0, 0, 1, 1, 2, 3, 5, -1, -2, -3, -5, 0.5, 16, 100000, 100001, 32769, 3000000000.0, -3000000000.0, 1e300, float('nan'), float('inf')))
    def arg(): k = r.random(); return n() if k < .62 else r.choice(('', 'a', 'x', 'é,b,c', '{"a":[1,{"b":2}]}', '[s]\nk=1', '2F01000001000000', 'QUJD')) if k < .78 else V('ar') if k < .86 else V('st') if k < .9 else fn('gml_Script_f') if k < .95 else undef
    code = [*do(c.ds_grid_create(3, 2))]
    for k in 'list', 'map', 'stack', 'queue', 'priority': code += do(getattr(c, 'ds_%s_create' % k)())
    code += [*do(c.ds_list_add(0, 1, 'a', 2)), *do(c.ds_map_set(0, 'a', 1)), *do(c.ds_priority_add(0, 'p', 1)), *do(c.ds_queue_enqueue(0, 1, 2)), *do(c.ds_stack_push(0, 1)), *do(c.buffer_create(8, r.randrange(4), r.choice((1, 4)))), *do(c.file_text_open_from_string('1 a\nb')), ('pushi', o), ('pushenv', 'e'), ('label', 'b'), *setv('ar', arr(1, 'b', arr(2))), *setv('st', c.json_parse('{"a":1,"b":[2]}'))]
    for _ in range(4): code += show(getattr(c, r.choice(names))(*[arg() for _ in range(r.choice((1, 2, 3, 5, 9, 9)))]))
    g.room('r', [(o, 0, 0, 100000), (o, 8, 8, 100001)], g.code('r', code + [('label', 'e'), ('popenv', 'b')])); path = os.path.join(TMP, 'x%d' % seed, 'g.win'); os.mkdir(os.path.dirname(path)); open(path, 'wb').write(g.build())
    try: q = subprocess.run([os.path.join(B, 'gmrun-check'), 'run', path, '2', '100000'], capture_output=True, encoding='utf8', errors='replace', timeout=30)
    except subprocess.TimeoutExpired: return 'strange arguments %d: no end (%s)' % (seed, path)
    m = re.search(r'runtime error.*|ERROR: .*(\n.*)*? in [a-z_0-9]+ [^ ]*src.*', q.stderr); return 'strange arguments %d: %s (%s)' % (seed, m[0][-300:] if m else q.returncode, path) if m or q.returncode not in (0, 1) else None
strange.names = sorted(set(re.findall(r'\{"([a-z_0-9]+)",', open(os.path.join(SRC, 'data.c'), encoding='utf8').read())) | set(re.findall(r'\bE\(([a-z_]+)\)', open(os.path.join(SRC, 'collide.c'), encoding='utf8').read())))

def report(name, exe, want, out, err, code, exprs=()):
    if isinstance(want, str): return None if want in err and code == 1 else '%s [%s]: wanted the error "%s", got %s %s' % (name, exe, want, out[-300:], err[-1500:])
    text = '\n'.join(w if isinstance(w, str) else w[0] for w in want).replace('\r', ''); got = out.replace('\r', '')
    for w in want:                              # alternatives for numbers that depend on precision
        if isinstance(w, tuple): text = next((text.replace(w[0], a) for a in w if a in got), text)
    if len(want) == 1 and '?' in text and len(got.strip()) == len(text): got = ''.join('?' if t == '?' else o for t, o in zip(text, got.strip()))
    if code == 0 and got.rstrip('\n') == text.rstrip('\n'): return None
    if len(want) == 1 and len(got.strip()) == len(text) == len(exprs): k = [i for i in range(len(text)) if text[i] != got[i]]; return '%s [%s]: %d wrong of %d; the first: wanted %s\n   %s' % (name, exe, len(k), len(text), text[k[0]], exprs[k[0]])
    a, b = text.split('\n'), got.split('\n'); i = next((i for i in range(max(len(a), len(b))) if a[i:i+1] != b[i:i+1]), 0)
    call = [e for e in exprs[i:i+1]]; return '%s [%s]: line %d: wanted %r, got %r\n   %s\n%s' % (name, exe, i, a[i:i+1], b[i:i+1], str(call)[:400], err[-1500:])
def run(a):
    (name, data, want, frames, _, exprs), exe = a; path = os.path.join(TMP, '%s-%d.win' % (exe, abs(hash(name)))); open(path, 'wb').write(data)
    r = subprocess.run([os.path.join(B, exe), 'run', path, str(frames), '9000000'], capture_output=True, text=True, errors='replace', timeout=60, encoding='utf8'); return report(name, exe, want, r.stdout, r.stderr, r.returncode, exprs)
def host(a):
    n, flags = a; src = os.path.join(TMP, 'host.c'); exe = os.path.join(TMP, 'host-' + n); files = [os.path.join(SRC, f) for f in sorted(os.listdir(SRC)) if f.endswith('.c') and f != 'main.c']
    r = subprocess.run(['gcc', '-std=c11', '-I', SRC, *flags, '-o', exe, src, *files, '-lm'], capture_output=True, text=True)
    if r.returncode: return ['host %s does not compile: %s' % (n, r.stderr[-1500:])]
    out = []
    for name, data, want, frames, extra in hostgames():
        path = os.path.join(TMP, 'h%s%d.win' % (n, frames)); open(path, 'wb').write(data); q = subprocess.run([exe, path, str(frames), *extra], capture_output=True, encoding='utf8', errors='replace', timeout=60); out.append(report(name, 'host-' + n, want, q.stdout, q.stderr, q.returncode))
    return out
if __name__ == '__main__':
    open(os.path.join(TMP, 'host.c'), 'w').write(HOST); only = sys.argv[1:]
    with ThreadPoolExecutor(8) as ex:
        hs = [ex.submit(host, h) for h in (('real64', ['-O1']), ('real32', ['-O1', '-DGM_REAL32']), ('check', ['-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined']))] if not only else []
        res = list(ex.map(run, [(k, e) for k in cases for e in k[4] if not only or any(o in k[0] for o in only)])); res += [r for h in hs for r in h.result()]; res += list(ex.map(strange, range(int(os.environ.get('STRANGE', 600))))) if not only else []
    bad = [r for r in res if r]; print('\n'.join(bad)); print('%d of %d data and collision checks passed' % (len(res) - len(bad), len(res)))
    if any(k[0].startswith('masks') for k in cases): m = ''.join(k[2][0] for k in cases if k[0].startswith('masks')); print('%d mask comparisons, %d hits, %d too close to an edge to judge' % (len(m), m.count('1'), m.count('?')))
    sys.exit(bool(bad))
