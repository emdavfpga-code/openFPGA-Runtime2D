"""Damaged copies of the demo game must never crash the runtime. Usage: fuzz_demo.py [seconds] [seed]"""
import os, random, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
sys.path.insert(0, os.path.dirname(__file__)); import demo_game
T = tempfile.mkdtemp(); good = demo_game.make().build(); exe = os.path.join(os.path.dirname(__file__), '..', 'build', 'gmrun-check'); end = time.time() + float(sys.argv[1] if len(sys.argv) > 1 else 20); seed = int(sys.argv[2]) if len(sys.argv) > 2 else random.randrange(1 << 30)
codes = {}
def one(k):
    if time.time() > end: return None
    r = random.Random(seed * 100003 + k); d = bytearray(good)
    for _ in range(r.choice((1, 1, 2, 5, 20))):
        p = r.randrange(8, len(d) - 4)
        m = r.randrange(4)
        if m == 0: d[p] ^= 1 << r.randrange(8)
        elif m == 1: d[p] = r.randrange(256)
        else: p &= ~3; d[p:p+4] = r.choice((0, 1, 0x7FFFFFFF, 0xFFFFFFFF, 0x80000000, r.randrange(len(d)), 65535)).to_bytes(4, 'little')
    f = os.path.join(T, '%d.win' % k); open(f, 'wb').write(d)
    try: x = subprocess.run([exe, 'run', f, '25', '300000', f + '.ppm', '2+39,5+90'], capture_output=True, timeout=8, cwd=T, env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:allocator_may_return_null=1'}); c, e = x.returncode, x.stderr
    except subprocess.TimeoutExpired: c, e = 'timeout', b''
    bad = c not in (0, 1, 2) or b'Sanitizer' in e or b'runtime error' in e
    if not bad: os.remove(f)
    if os.path.exists(f + '.ppm'): os.remove(f + '.ppm')
    return bad, f, c, e.decode(errors='replace')
n = nb = 0; seen = set()
ex = ThreadPoolExecutor(6)
if 1:
    for q in ex.map(one, range(20000)):
        if q is None: break
        n += 1; codes[q[2]] = codes.get(q[2], 0) + 1
        if q[0]:
            nb += 1; key = [l for l in q[3].splitlines() if 'SUMMARY' in l or 'runtime error' in l][:1]; key = str(key or q[2])
            if key not in seen: seen.add(key); print('FAIL', q[1], q[2], key, [l.strip()[:110] for l in q[3].splitlines() if '#' in l][:4])
print('demo fuzz: %d damaged files, %d crashes, results %s, seed %d' % (n, nb, codes, seed), flush=True); os._exit(nb > 0)
