"""Turns scripts in Python syntax into GameMaker bytecode for test games.
Names: _x is a local, g.x a global, anything else a variable of the instance (or built in). `with obj:` is GameMaker's with."""
import ast
OPS = {ast.Add: 'add', ast.Sub: 'sub', ast.Mult: 'mul', ast.Div: 'div', ast.FloorDiv: 'rem', ast.Mod: 'mod', ast.BitAnd: 'and', ast.BitOr: 'or', ast.BitXor: 'xor'}
CMP = {ast.Lt: '<', ast.LtE: '<=', ast.Eq: '==', ast.NotEq: '!=', ast.GtE: '>=', ast.Gt: '>'}
class C:
    n = 0
    def __init__(s, const): s.k, s.o = const, []
    def lab(s): C.n += 1; return 'L%d' % C.n
    def e(s, *i): s.o.append(i)
    def name(s, n): return ('local', n[1:]) if n.startswith('_') else ('self', n)
    def num(s, v):
        if isinstance(v, float) and v != int(v): s.e('push.d', v); s.e('conv', 'd', 'v')
        elif -32768 <= v < 32768: s.e('pushi', int(v)); s.e('conv', 'e', 'v')
        else: s.e('push.i', int(v)); s.e('conv', 'i', 'v')
    def ref(s, t, load):                            # leaves what push.v / pop needs on the stack; returns its operands
        if isinstance(t, ast.Name): return s.name(t.id)
        if isinstance(t, ast.Attribute):
            if isinstance(t.value, ast.Name) and t.value.id == 'g': return ('glob', t.attr)
            if isinstance(t.value, ast.Name) and t.value.id == 'other': s.e('pushi', -2)
            else: s.x(t.value); s.e('conv', 'v', 'i')
            return ('self', t.attr, 'st')
        if isinstance(t, ast.Subscript):
            if isinstance(t.value, ast.Attribute): s.e('pushi', -5); n = t.value.attr
            else: s.e('pushi', -7 if t.value.id.startswith('_') else -1); n = s.name(t.value.id)[1]
            s.x(t.slice); s.e('conv', 'v', 'i'); return ('self', n, 'arr')
        raise SyntaxError(ast.dump(t))
    def x(s, t):                                    # value on the stack as type v
        if isinstance(t, ast.Constant):
            if isinstance(t.value, str): s.e('push.s', t.value); s.e('conv', 's', 'v')
            else: s.num(t.value)
        elif isinstance(t, ast.Name) and t.id in s.k: s.num(s.k[t.id])
        elif isinstance(t, (ast.Name, ast.Attribute, ast.Subscript)): s.e('push.v', *s.ref(t, 1))
        elif isinstance(t, ast.BinOp): s.x(t.left); s.x(t.right); s.e(OPS[type(t.op)], 'v', 'v')
        elif isinstance(t, ast.UnaryOp) and isinstance(t.op, ast.USub):
            if isinstance(t.operand, ast.Constant): s.num(-t.operand.value)
            else: s.x(t.operand); s.e('neg', 'v')
        elif isinstance(t, (ast.UnaryOp, ast.Compare, ast.BoolOp)): s.b(t); s.e('conv', 'b', 'v')
        elif isinstance(t, ast.Call):
            for a in reversed(t.args): s.x(a)
            s.e('call', t.func.id, len(t.args))
        else: raise SyntaxError(ast.dump(t))
    def b(s, t):                                    # value on the stack as type b
        if isinstance(t, ast.Compare): s.x(t.left); s.x(t.comparators[0]); s.e('cmp', CMP[type(t.ops[0])], 'v', 'v')
        elif isinstance(t, ast.BoolOp):
            z, end, a = s.lab(), s.lab(), isinstance(t.op, ast.And)
            for v in t.values[:-1]: s.b(v); s.e('bf' if a else 'bt', z)
            s.b(t.values[-1]); s.e('b', end); s.e('label', z); s.e('pushi', 0 if a else 1); s.e('conv', 'e', 'b'); s.e('label', end)
        elif isinstance(t, ast.UnaryOp) and isinstance(t.op, ast.Not): s.b(t.operand); s.e('not', 'b')
        else: s.x(t); s.e('conv', 'v', 'b')
    def body(s, l): [s.st(i) for i in l]
    def st(s, t):
        if isinstance(t, ast.Assign):
            s.x(t.value); r = s.ref(t.targets[0], 0); s.e('pop', *r)
        elif isinstance(t, ast.AugAssign): s.st(ast.Assign([t.target], ast.BinOp(t.target, t.op, t.value)))
        elif isinstance(t, ast.If):
            a, z = s.lab(), s.lab(); s.b(t.test); s.e('bf', a); s.body(t.body)
            if t.orelse: s.e('b', z)
            s.e('label', a); s.body(t.orelse); s.e('label', z)
        elif isinstance(t, ast.While): a, z = s.lab(), s.lab(); s.e('label', a); s.b(t.test); s.e('bf', z); s.body(t.body); s.e('b', a); s.e('label', z)
        elif isinstance(t, ast.With): a, z = s.lab(), s.lab(); s.x(t.items[0].context_expr); s.e('conv', 'v', 'i'); s.e('pushenv', z); s.e('label', a); s.body(t.body); s.e('label', z); s.e('popenv', a)
        elif isinstance(t, ast.Raise): s.x(t.exc); s.e('call', '@@throw@@', 1); s.e('popz', 'v')
        elif isinstance(t, ast.Try):                # the order of the official compiler: try, catch, end or finally
            ca, end, past = s.lab(), s.lab(), s.lab(); h = t.handlers[0] if t.handlers else None
            s.e('push.lab', end); s.e('conv', 'i', 'v'); s.e('push.lab', ca if h else None); s.e('conv', 'i', 'v'); s.e('call', '@@try_hook@@', 2); s.e('popz', 'v'); s.body(t.body)
            if h: s.e('b', end); s.e('label', ca); s.e('pop', 'local', h.name[1:]); s.e('call', '@@try_unhook@@', 0); s.e('popz', 'v'); s.body(h.body); s.e('call', '@@finish_catch@@', 0); s.e('popz', 'v'); s.e('b', past)
            s.e('label', end); s.e('call', '@@try_unhook@@', 0); s.e('popz', 'v'); s.e('label', past)
            if t.finalbody: s.body(t.finalbody); s.e('call', '@@finish_finally@@', 0); s.e('popz', 'v'); nx = s.lab(); s.e('b', nx); s.e('label', nx)
        elif isinstance(t, ast.Expr): s.x(t.value); s.e('popz', 'v')
        elif isinstance(t, ast.Return): s.x(t.value) if t.value else s.num(0); s.e('ret', 'v')
        elif not isinstance(t, ast.Pass): raise SyntaxError(ast.dump(t))
def gml(src, **const):
    import textwrap
    c = C(const); c.body(ast.parse(textwrap.dedent(src)).body); return c.o
