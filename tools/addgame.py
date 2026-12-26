#!/usr/bin/env python3
"""Prepare a GameMaker game for the Runtime2D core.

    python3 addgame.py GAME [--title "Name"] [--short name] [--save name] [--out FOLDER] [--variant os20|os25|os30]
    python3 addgame.py GAME --check          only look, write nothing

GAME: the folder of a Windows, Linux or Android game (or a ZIP of it), or its data.win.
Only use games you have the right to use. The result is for your own SD card: it contains the game.

It writes OUT/Assets/..., to be merged with the SD card that already holds the core:
  common/SHORT.win         the game's data file, unchanged
  common/SHORT.dat         the companion file: extra files, sounds as ADPCM, settings (docs/companion-file.md)
  common/SHORTpic.dat      the picture file: every picture on its own, quick to unpack
  EmDav.Runtime2D../Title.json   the menu entry, with a save file and a log of its own
Needs gcc and ffmpeg (WSL Ubuntu: sudo apt install build-essential ffmpeg).
"""
import argparse, json, os, re, shutil, struct, subprocess, sys, tempfile, zipfile, zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
DATA = ("data.win", "game.unx", "game.ios", "game.droid")
SOUND = {".ogg", ".wav", ".mp3"}
SKIP = {".exe", ".dll", ".so", ".win", ".unx", ".ios", ".droid", ".dex", ".apk", ".cdx", ".pdb", ".bat", ".sh", ".lnk", ".url", ".mp4", ".webm", ".avi", ".zip", ".sav", ".html", ".pdf", ".icns", ".ico"}
FX_LONGEST = 1 << 20            # sounds up to this decoded size stay in memory, packed
FX_ALL = 6 << 20                # and this much of them together; the longest ones stream from the card instead
FILES_ALL = 8 << 20
ALIGN = 1024


class Problem(Exception):
    pass


def need(ok, why):
    if not ok:
        raise Problem(why)


class Game:
    """What the tool has to know about a data.win; the runtime itself reads the rest."""
    def __init__(self, path):
        self.path = Path(path)
        self.d = d = self.path.read_bytes()
        need(d[:4] == b"FORM", f"{self.path.name} is not a GameMaker data file")
        self.chunk, o = {}, 8
        while o + 8 <= len(d):
            n = self.u32(o + 4)
            self.chunk[d[o:o+4].decode("latin1")] = (o + 8, n)
            o += 8 + n
        need("GEN8" in self.chunk, "the data file has no general information")
        code = self.chunk.get("CODE", (0, 0))
        need(code[1] >= 4 and self.u32(code[0]), "this game was exported with YYC: its scripts are PC machine code and cannot run here. Only games exported with the VM work")
        g = self.chunk["GEN8"][0]
        self.bytecode = d[g + 1]
        self.name = self.text(self.u32(g + 40)) if self.u32(g + 40) else self.text(self.u32(g + 4))
        self.version = struct.unpack_from("<4I", d, g + 44)
        self.groups = self.u32(self.chunk["AGRP"][0]) if self.chunk.get("AGRP", (0, 0))[1] >= 4 else 0
        self.sounds = self.read_sounds()

    def u32(self, o):
        return struct.unpack_from("<I", self.d, o)[0] if 0 <= o <= len(self.d) - 4 else 0

    def text(self, p):
        return self.d[p:p + self.u32(p - 4)].decode("utf-8", "replace") if 4 <= p < len(self.d) else ""

    def read_sounds(self):
        """[(name, file, streamed, group, number)], groups as src/snd.c counts them"""
        o, n = self.chunk.get("SOND", (0, 0))
        base = 1 if self.version[0] < 2 and self.version[3] < 1250 else 0
        out = []
        for i in range(self.u32(o) if n >= 4 else 0):
            p = self.u32(o + 4 + 4 * i)
            if not p:
                continue
            flags = self.u32(p + 4)
            group = struct.unpack_from("<i", self.d, p + 28)[0] if flags & 0x64 == 0x64 else 0
            out.append((self.text(self.u32(p)), self.text(self.u32(p + 12)), not flags & 3, group if group > base else 0, struct.unpack_from("<i", self.d, p + 32)[0]))
        return out


def bank(d, start, size):
    """the sounds of an AUDO chunk: list of bytes"""
    n = struct.unpack_from("<I", d, start)[0]
    need(4 + 4 * n <= size, "a damaged sound bank")
    out = []
    for p in struct.unpack_from(f"<{n}I", d, start + 4):
        k = struct.unpack_from("<I", d, p)[0] if p and p + 4 <= len(d) else 0
        out.append(d[p + 4:p + 4 + k] if p + 4 + k <= len(d) else b"")
    return out


def find_audo(d):
    o = 8
    while d[:4] == b"FORM" and o + 8 <= len(d):
        n = struct.unpack_from("<I", d, o + 4)[0]
        if d[o:o+4] == b"AUDO":
            return o + 8, n
        o += 8 + n
    return None


def length(d):
    """frames in a sound, counted as the runtime does; 0 = ask ffmpeg"""
    if d[:4] == b"OggS":
        p = d.rfind(b"OggS", max(0, len(d) - 131072))
        while p > 0:
            if struct.unpack_from("<I", d, p + 10)[0] == 0 and struct.unpack_from("<I", d, p + 6)[0]:
                return struct.unpack_from("<I", d, p + 6)[0]
            p = d.rfind(b"OggS", max(0, len(d) - 131072), p)
    if d[:4] == b"RIFF":
        o, fmt = 12, None
        while o + 8 <= len(d):
            n = struct.unpack_from("<I", d, o + 4)[0]
            n = min(n, len(d) - o - 8)
            if d[o:o+4] == b"fmt " and n >= 16:
                fmt = struct.unpack_from("<HHIIHH", d, o + 8)
            if d[o:o+4] == b"data" and fmt and fmt[0] in (1, 0xFFFE) and fmt[5] in (8, 16):
                return n // (fmt[1] * fmt[5] // 8)
            o += 8 + n + (n & 1)
    return 0


def encode(job):
    """-> (channels, rate, align, frames, ADPCM blocks) or an error text"""
    name, d, folder = job
    src, dst = folder / f"{name}.in", folder / f"{name}.wav"
    src.write_bytes(d)
    try:
        r = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries", "stream=channels", "-of", "csv=p=0", str(src)], capture_output=True, text=True)
        ch = int((r.stdout.split() or ["0"])[0].strip(",") or 0)
        if not ch:
            return "ffmpeg does not know this kind of sound"
        frames = length(d)
        if not frames:
            raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(src), "-map", "a:0", "-f", "s16le", "-"], capture_output=True).stdout
            frames = len(raw) // (2 * ch)
        # the encoder leaves out what does not fill a block: silence behind the end keeps the end
        r = subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(src), "-map", "a:0", "-ac", str(min(ch, 2)), "-af", f"apad=pad_len={4 * ALIGN}", "-c:a", "adpcm_ima_wav", "-block_size", str(ALIGN), str(dst)], capture_output=True, text=True)
        if r.returncode:
            return "ffmpeg: " + (r.stderr.strip().split("\n") or ["?"])[-1][:120]
        w = dst.read_bytes()
        o, fmt, data = 12, None, None
        while o + 8 <= len(w):
            n = struct.unpack_from("<I", w, o + 4)[0]
            if w[o:o+4] == b"fmt ":
                fmt = struct.unpack_from("<HHIIHHHH", w, o + 8)
            if w[o:o+4] == b"data":
                data = w[o + 8:o + 8 + n]
            o += 8 + n + (n & 1)
        tag, c, rate, _, align, _, _, spb = fmt
        if tag != 0x11 or align != ALIGN or spb != (align - 4 * c) * 2 // c + 1:
            return "the encoder gave an unexpected format"
        blocks = -(-frames // spb)
        if not frames or len(data) < blocks * align:
            return "the sound is empty or damaged"
        return c, rate, align, frames, data[:blocks * align]
    finally:
        for f in (src, dst):
            f.unlink(missing_ok=True)


def pack(d):
    z = zlib.compressobj(9, zlib.DEFLATED, -15)
    return z.compress(d) + z.flush()


def lazy_file(d, rule, texts):
    """Move the long texts inside a JSON file out of it, see lazy() in src/data.c"""
    tail = d[len(d.rstrip(b"\0")):]
    top = json.loads(d[:len(d) - len(tail)])
    for key, v in top.items():
        if isinstance(v, str) and len(v) >= rule.get("longer-than", 200):
            short = {}
            if rule.get("keep"):
                inner = json.loads(v)
                short = {k: inner[k] for k in rule["keep"] if k in inner}
            need(len(texts) < 99999, "too many long texts")
            top[key] = f"~LZ{len(texts):05d}:" + (json.dumps(short, separators=(",", ":"), ensure_ascii=False) if rule.get("keep") else "")
            texts.append(v.encode())
    return json.dumps(top, separators=(",", ":"), ensure_ascii=False).encode() + tail


def write_pak(path, game, files, texts, sounds, conf):
    """files: {name: bytes}; sounds: [(group, number, name, (ch, rate, align, frames, data))]"""
    names, blob = bytearray(b"\0"), bytearray()

    def name(s):
        at = len(names)
        names.extend(s.encode() + b"\0")
        return at
    files = {**files, "~config": "\n".join(f"{k}={v}" for k, v in conf.items()).encode()}
    ft, tt = b"", b""
    for k, v in files.items():
        z = pack(v)
        ft += struct.pack("<4I", name(k), len(blob), len(z), len(v))
        blob += z
    for v in texts:
        z = pack(v)
        tt += struct.pack("<3I", len(blob), len(z), len(v))
        blob += z
    while len(blob) % 4:
        blob += b"\0"
    while len(names) % 4:
        names += b"\0"
    rows = [(g, n, name(s) if g == -1 else 0, e) for g, n, s, e in sounds]
    while len(names) % 4:
        names += b"\0"
    # short sounds first and together
    fx, total = set(), 0
    for i in sorted(range(len(rows)), key=lambda i: len(rows[i][3][4])):
        c, _, _, frames, data = rows[i][3]
        if frames * c * 2 > FX_LONGEST or total + len(data) > FX_ALL:
            break
        fx.add(i)
        total += len(data)
    head = 64 + len(ft) + len(tt) + 36 * len(rows) + len(names) + len(blob)
    at = start = (head + 511) & ~511
    place = {}
    for i in sorted(fx) + [i for i in range(len(rows)) if i not in fx]:
        if i not in fx:
            at = (at + 511) & ~511
        place[i] = at
        at += len(rows[i][3][4])
    need(at < 1 << 31, "the companion file would be larger than 2 GB")
    st = b"".join(struct.pack("<ii5I4H", g, n, nm, place[i], len(e[4]), e[3], e[1], e[0], e[2], (e[2] - 4 * e[0]) * 2 // e[0] + 1, int(i in fx)) for i, (g, n, nm, e) in enumerate(rows))
    st_size = struct.calcsize("<ii5I4H")
    body = ft + tt + st + names + blob
    assert len(st) == st_size * len(rows) and st_size == 36
    with open(path, "wb") as f:
        f.write(b"EMPK" + struct.pack("<10I", 1, len(files), len(texts), len(rows), len(names), len(blob), zlib.crc32(body), game, start, total).ljust(60, b"\0"))
        f.write(body)
        for i, p in place.items():
            f.write(b"\0" * (p - f.tell()))
            f.write(rows[i][3][4])
    return {"in memory": len(body) + total, "short": len(fx), "long": len(rows) - len(fx), "size": at}


def collect(folder, game):
    """extra files and sounds of the game folder"""
    files, sounds, banks, left = {}, {}, {}, []
    for p in sorted(folder.rglob("*")):
        if not p.is_file() or p == game.path:
            continue
        ext, key = p.suffix.lower(), p.name.lower()
        m = re.fullmatch(r"audiogroup(\d+)\.dat", key)
        if m:
            banks[int(m[1])] = p
        elif ext in SOUND:
            need(key not in sounds, f"two sound files are called {p.name}")
            sounds[key] = p
        elif ext in SKIP or p.name.startswith(".") or p.stat().st_size > FILES_ALL:
            left.append(p.name)
        elif key in files:
            left.append(str(p.relative_to(folder)) + " (same name as another file)")
        else:
            files[key] = p
    return {p.name: p for p in files.values()}, {p.name: p for p in sounds.values()}, banks, left


def runner():
    r = subprocess.run(["make", "-s", "-C", str(ROOT), "build/gmrun"], capture_output=True, text=True)
    need(r.returncode == 0, "the test program could not be built: " + r.stderr[-300:])
    return str(ROOT / "build/gmrun")


def profile_of(game):
    for p in sorted((HERE / "profiles").glob("*.json")):
        q = json.loads(p.read_text(encoding="utf-8"))
        if game.name in q["games"]:
            return p.stem, q
    return None, {}


def work(a, tmp):
    src = Path(a.game)
    need(src.exists(), f"{src} does not exist")
    if zipfile.is_zipfile(src):
        with zipfile.ZipFile(src) as z:
            need(sum(i.file_size for i in z.infolist()) < 4 << 30, "the ZIP is too large")
            for i in z.infolist():
                need(not os.path.isabs(i.filename) and ".." not in Path(i.filename.replace("\\", "/")).parts, "the ZIP has unsafe file names")
                if Path(i.filename).suffix.lower() not in {".exe", ".dll", ".so", ".dex"}:
                    z.extract(i, tmp / "zip")
        src = tmp / "zip"
    if src.is_dir():
        found = [p for n in DATA for p in sorted(src.rglob(n))]
        need(found, "no data.win in there. If the game is a single .exe file, run it once and look for data.win in its temporary folder, or open the .exe with 7-Zip")
        need(len(found) == 1, "several games in there, choose one: " + ", ".join(str(p.parent) for p in found))
        win = found[0]
    else:
        win = src
    game = Game(win)
    print(f"Game: {game.name}, made with GameMaker {'.'.join(map(str, game.version))}, bytecode {game.bytecode}")
    pname, prof = profile_of(game)
    if pname:
        print(f"Using the settings in profiles/{pname}.json")
    run = runner()
    r = subprocess.run([run, "info", str(win)], capture_output=True, text=True)
    need(r.returncode == 0, "the runtime cannot open this game: " + (r.stderr.strip() or "unknown reason"))
    missing = [l.strip() for l in r.stdout.splitlines() if l.startswith("  ")]
    if missing:
        print(f"Functions the runtime does not have ({len(missing)}): {', '.join(missing[:30])}{' ...' if len(missing) > 30 else ''}")
        print("  The game stops or misbehaves only where it really needs one of them.")
    files, ext, banks, left = collect(win.parent, game)
    if a.check:
        print(f"Extra files: {len(files)}, sound files: {len(ext)}, sound banks: {len(banks)}")
        return

    data, texts = {n: p.read_bytes() for n, p in files.items()}, []
    for n in prof.get("lazy", {}).get("files", []):
        need(n in data, f"{n} is missing in the game folder")
        data[n] = lazy_file(data[n], prof["lazy"], texts)
    for n, v in prof.get("files", {}).items():
        data.setdefault(n, v.encode())
    need(sum(map(len, data.values())) < 48 << 20, "the game has too many extra files")

    jobs, who, used = [], [], {(g, n) for _, _, streamed, g, n in game.sounds if not streamed}
    names = {(g, n): s for s, _, streamed, g, n in game.sounds if not streamed}
    for g, d, (o, k) in [(0, game.d, game.chunk.get("AUDO", (0, 0)))] + [(g, d, find_audo(d) or (0, 0)) for g, d in ((g, p.read_bytes()) for g, p in banks.items())]:
        for n, s in enumerate(bank(d, o, k) if k >= 4 else []):
            if (g, n) in used and s:
                jobs.append((str(len(jobs)), s, tmp)); who.append((g, n, names[g, n]))
    for n, p in ext.items():
        jobs.append((str(len(jobs)), p.read_bytes(), tmp)); who.append((-1, 0, n))
    print(f"Packing {len(jobs)} sounds and {len(data)} files ...", flush=True)
    with ThreadPoolExecutor(max_workers=min(6, os.cpu_count() or 2)) as ex:
        made = list(ex.map(encode, jobs))
    sounds, bad = [], []
    for w, e in zip(who, made):
        sounds.append((*w, e)) if not isinstance(e, str) else bad.append(f"{w[2]}: {e}")
    for b in bad:
        print("  silent, " + b)

    title = a.title or prof.get("title") or game.name
    need(title and not re.search(r'[\\/:*?"<>|]', title) and len(title) < 40, "give the game a plain --title without \\ / : * ? \" < > |")
    short = a.short or prof.get("short") or re.sub(r"[^a-z0-9]", "", title.lower())[:14]
    need(re.fullmatch(r"[a-z0-9]{2,16}", short) and short not in ("data", "os", "gmrt"), "give the game a --short name of 2 to 16 small letters and digits")
    save = a.save or short
    need(re.fullmatch(r"[a-z0-9]{2,16}", save) and not save.endswith("log"), "give the save file a name of 2 to 16 small letters and digits")
    core = "Runtime2D" + {"os20": "20", "os25": "25", "os30": ""}[a.variant]
    out = Path(a.out) if a.out else ROOT / "games" / short
    need(not out.exists() or not any(out.iterdir()), f"{out} already exists. Delete it or choose another --out")
    common, menu = out / "Assets" / core.lower() / "common", out / "Assets" / core.lower() / f"EmDav.{core}"
    common.mkdir(parents=True); menu.mkdir(parents=True)
    shutil.copyfile(win, common / f"{short}.win")
    info = write_pak(common / f"{short}.dat", len(game.d), data, texts, sounds, prof.get("settings", {}))
    slots = [(1, "os.bin"), (2, "gmrt.ini"), (3, "gmrt.elf"), (4, short + ".win"), (5, short + ".dat"), (10, save + ".sav"), (11, short + "log.sav")]
    pics = common / f"{short}pic.dat"
    if prof.get("pictures", True):
        r = subprocess.run([run, "pics", str(win), str(pics)], capture_output=True, text=True, errors="replace")
        if r.returncode:
            pics.unlink(missing_ok=True)
            print("No picture file, so new areas may load slowly: " + (r.stderr.strip().split("\n") or ["?"])[-1])
        else:
            print("Picture file: " + r.stdout.strip().split("\n")[-1])
            slots.insert(5, (6, pics.name))
    (menu / f"{title}.json").write_text(json.dumps({"instance": {"magic": "APF_VER_1", "data_slots": [{"id": i, "filename": f} for i, f in slots]}}, indent=2) + "\n", encoding="utf-8")
    print(f"Companion file: {info['size'] / 1048576:.0f} MB; {info['short']} short sounds and the extra files stay in memory ({info['in memory'] / 1048576:.1f} MB), {info['long']} long ones play from the card")
    if left:
        print(f"Left out ({len(left)}): {', '.join(left[:12])}{' ...' if len(left) > 12 else ''}")

    test = tmp / "test"; test.mkdir()
    shutil.copyfile(win, test / "data.win")
    r = subprocess.run([run, "run", str(test / "data.win"), "600", "50000000"], capture_output=True, text=True, errors="replace", timeout=600, env={**os.environ, "GMRUN_WHOLE": "0", "GMRUN_PAK": str(common / f"{short}.dat"), **({"GMRUN_PICS": str(pics)} if pics.exists() else {})})
    why = [l for l in r.stderr.splitlines() if "error" in l]
    print("Test on this PC: " + ("the game starts and its first 600 ticks run" if r.returncode == 0 else "the game stops at the start: " + (why[-1] if why else r.stderr.strip()[-200:] or f"exit {r.returncode}")))
    print(f"Done: {out}\nCopy its Assets folder to the SD card that has the {core} core, then choose \"{title}\" there.")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("game"); p.add_argument("--title"); p.add_argument("--short"); p.add_argument("--save", help="share the save file with other games: chapters that read each other's saves get the same name"); p.add_argument("--out"); p.add_argument("--check", action="store_true")
    p.add_argument("--variant", choices=("os20", "os25", "os30"), default="os20")
    a = p.parse_args()
    try:
        for t in ("ffmpeg", "ffprobe", "make", "gcc"):
            need(shutil.which(t), f"{t} is not installed (WSL Ubuntu: sudo apt install build-essential ffmpeg)")
        with tempfile.TemporaryDirectory() as t:
            work(a, Path(t))
    except Problem as e:
        sys.exit(f"Cannot use this game: {e}")


if __name__ == "__main__":
    main()
