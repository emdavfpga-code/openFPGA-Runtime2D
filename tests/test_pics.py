"""The picture file: same pictures as from data.win, and damaged files are refused or only leave pictures out. Usage: python3 tests/test_pics.py [data.win]"""
import os, random, subprocess, sys, tempfile
from pathlib import Path
R = Path(__file__).resolve().parent.parent
T = Path(tempfile.mkdtemp()); win = T / "data.win"; bad = 0
def ok(c, s):
    global bad; print(("ok: " if c else "FAIL: ") + s); bad |= not c
if len(sys.argv) > 1: win.write_bytes(Path(sys.argv[1]).read_bytes())
else: subprocess.run([sys.executable, str(R / "tests/demo_game.py"), str(win)], check=True, stdout=subprocess.DEVNULL)
def run(exe, pics, shot, frames="120"):
    e = {**os.environ, "GMRUN_WHOLE": "0", "ASAN_OPTIONS": "detect_leaks=0:allocator_may_return_null=1"}
    if pics: e["GMRUN_PICS"] = str(pics)
    return subprocess.run([str(R / "build" / exe), "run", str(win), frames, "50000000", str(shot)], capture_output=True, text=True, errors="replace", env=e)
p = T / "p.dat"; r = subprocess.run([str(R / "build/gmrun-check"), "pics", str(win), str(p)], capture_output=True, text=True, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"}); ok(r.returncode == 0, "picture file made: " + (r.stdout + r.stderr).strip()[-120:])
a = run("gmrun", None, T / "a.ppm"); 
for x in ("gmrun", "gmrun32", "gmrun-check"):
    b = run(x, p, T / "b.ppm"); ok(b.returncode == a.returncode and (T / "a.ppm").read_bytes() == (T / "b.ppm").read_bytes(), f"{x}: same picture as without it")
d = p.read_bytes(); q = T / "q.dat"
def refused(s, name): q.write_bytes(s); b = run("gmrun-check", q, T / "c.ppm"); ok(b.returncode == 1 and "picture file:" in b.stderr, name + ": " + b.stderr.strip()[-60:])
refused(d[:40], "cut in the header"); refused(d[:90], "cut in the lists"); refused(b"EMPX" + d[4:], "other file"); refused(d[:8] + b"\1\0\0\0" + d[12:], "other game"); refused(d[:70] + bytes([d[70] ^ 1]) + d[71:], "damaged lists")
npage, nc, no = (int.from_bytes(d[i:i+4], "little") for i in (12, 16, 20)); base = 64 + npage * 20 + nc * 20 + no * 8; rnd = random.Random(5); crash = 0; n = 40
for i in range(n):          # damaged pictures: no crash, the game goes on
    s = bytearray(d)
    for _ in range(rnd.choice((1, 5, 200))): s[rnd.randrange(base, len(s))] = rnd.randrange(256)
    if i % 8 == 0: s = s[:rnd.randrange(base, len(s))]
    q.write_bytes(s); b = run("gmrun-check", q, T / "c.ppm", "20"); crash += "Sanitizer" in b.stderr or "runtime error" in b.stderr or b.returncode not in (0, 1)
ok(not crash, f"{n} files with damaged pictures, {crash} crashes")
sys.exit(bad)
