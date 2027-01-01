#!/usr/bin/env python3
"""Package the speed test or the game runtime for an Analogue Pocket SD card.

    python package.py ELF OUTPUT_FOLDER [--app speed|runtime] [--variant os20|os25|os30] [--game "Title=file.win" ...]

--app runtime (core name Runtime2D) takes games: each becomes one menu entry with its own save file.
A game can bring up to two more files (separate sounds): --game "Title=data.win,music.ogg,audiogroup1.dat".
It also gets an entry called "Your Game", which looks for data.win.

Creates OUTPUT_FOLDER/dist (Cores, Platforms, Assets, INSTALL.txt) and
OUTPUT_FOLDER/<author>.<core>_<version>_<date>.zip with the same contents. The output
folder must not exist yet. Nothing is written anywhere else.

The os20 and os25 packages use their own core and platform names (GMSpeed20,
GMSpeed25), so they can sit on one card next to the default os30 package. The
SDK keeps each bitstream on its own platform so the Pocket reloads the FPGA.
"""
import argparse
import hashlib
import json
import shutil
import struct
import sys
import tempfile
import zipfile
from pathlib import Path

AUTHOR = "EmDav"
VERSION = "0.4.17"
DATE = "2027-01-01"      # date_release: change it together with VERSION
YEAR = "2026"             # of the platform, as the openFPGA Library has it: it stays
URL = "https://github.com/emdavfpga-code/openFPGA-Runtime2D"
APPS = {"speed": ("GMSpeed", "gmspeed", "Script speed test"),
        "runtime": ("Runtime2D", "gmrt", "GameMaker-compatible runtime")}
NAME, APP, DESCRIPTION = APPS["speed"]
GAMES = []                                  # (title, file, save name, extra files)

HERE = Path(__file__).resolve().parent
SDK = HERE / "sdk"
TEMPLATES = SDK / "src/sdk/platforms/pocket/templates"
RUNTIME = SDK / "runtime"
# Menu definition that ships with this runtime; the template copy is older.
INTERACT = SDK / "dist/sdk/Cores/ThinkElastic.openfpgaOS3D/interact.json"
NOTICES = ("NOTICE", "LICENSE", "src/sdk/musl/COPYRIGHT")

CORE_NAMES = {}


class PackageError(Exception):
    pass


def need(condition, message):
    if not condition:
        raise PackageError(message)


def write_text(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


def write_json(path, data):
    write_text(path, json.dumps(data, indent=4) + "\n")


def load_json(path):
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise PackageError(f"{path}: {error}") from error


def check_elf(path):
    """Apply the header checks the openfpgaOS app loader makes."""
    need(path.is_file(), f"ELF not found: {path}")
    with path.open("rb") as source:
        head = source.read(52)
    need(len(head) == 52 and head[:4] == b"\x7fELF", f"{path} is not an ELF file")
    need(head[4:6] == b"\x01\x01", f"{path} is not a 32-bit little-endian ELF")
    kind, machine = struct.unpack_from("<HH", head, 16)
    need(machine == 243, f"{path} is not a RISC-V ELF")
    need(kind in (2, 3), f"{path} is not a linked program (ELF type {kind})")


def runtime_file(name):
    """Return a runtime file after checking it against runtime/MANIFEST."""
    want = None
    for line in (RUNTIME / "MANIFEST").read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[1] == "./" + name:
            want = parts[0]
    path = RUNTIME / name
    need(want, f"runtime/MANIFEST has no entry for {name}")
    need(path.is_file(), f"missing runtime file: {path}")
    need(hashlib.md5(path.read_bytes()).hexdigest() == want,
         f"{path} does not match runtime/MANIFEST")
    return path


def build(dist, elf, variant):
    core_name = CORE_NAMES[variant]
    core_id = f"{AUTHOR}.{core_name}"
    platform = core_name.lower()
    core_dir = dist / "Cores" / core_id
    common = dist / "Assets" / platform / "common"
    tokens = {
        "APP": APP, "NAME": core_name, "SHORT": core_name, "AUTHOR": AUTHOR,
        "PLATFORM": platform, "VERSION": VERSION, "BITSTREAM": variant,
        "DATE": DATE, "YEAR": YEAR,
    }

    def template(name):
        text = (TEMPLATES / name).read_text(encoding="utf-8")
        for key, value in tokens.items():
            text = text.replace("{{" + key + "}}", value)
        need("{{" not in text, f"template {name} has a field this script does not know")
        return json.loads(text)

    core = template("core.json")
    core["core"]["metadata"]["description"] = DESCRIPTION
    core["core"]["metadata"]["url"] = URL
    write_json(core_dir / "core.json", core)
    # The Pocket allows at most four extensions per slot; the template lists more
    # for the data slots, which this app does not use. All slots stay, because
    # the OS and the bitstream may depend on their order.
    data = template("data.json")
    for slot in data["data"]["data_slots"]:
        slot["extensions"] = slot["extensions"][:4]
        if GAMES and slot["id"] == 4:
            slot["name"], slot["extensions"] = "Game data", ["win", "dat"]
        if GAMES and slot["id"] in (5, 6):
            slot["name"], slot["extensions"] = "Companion file" if slot["id"] == 5 else "Extra file", ["dat", "ogg", "wav"]
    write_json(core_dir / "data.json", data)
    for name in ("input", "video", "audio", "variants"):
        write_json(core_dir / f"{name}.json", template(f"{name}.json"))
    write_json(core_dir / "interact.json", load_json(INTERACT))
    write_json(dist / "Platforms" / f"{platform}.json", template("platform.json"))
    # What the openFPGA Library reads besides the required files.
    write_json(core_dir / "updaters.json", {"declare_ai": ["Claude"]})
    shutil.copyfile(HERE / "art/icon.bin", core_dir / "icon.bin")
    if GAMES:
        write_text(core_dir / "info.txt", (HERE / "info.txt").read_text(encoding="utf-8").replace("{platform}", platform))
        (dist / "Platforms/_images").mkdir()
        shutil.copyfile(HERE / "art/platform.bin", dist / "Platforms/_images" / f"{platform}.bin")

    # Only the OS, its config and the app: no sound bank (7), no saves (10-19).
    instance = template("instance.json")
    slots = instance["instance"]["data_slots"]
    base = [s for s in slots if s["id"] in (1, 2, 3)]
    for title, source, save, extra in GAMES or [(APP, None, None, [])]:
        instance["instance"]["data_slots"] = list(base)
        if save:
            instance["instance"]["data_slots"] += [{"id": 4, "filename": save + ".win" if source else "data.win"}, *({"id": 5 + i, "filename": f.name} for i, f in enumerate(extra)), {"id": 10, "filename": save + ".sav"}, {"id": 11, "filename": save + "log.sav"}]
        write_json(dist / "Assets" / platform / core_id / f"{title}.json", instance)
        if source:
            common.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, common / f"{save}.win")
        for file in extra:
            need(not (common / file.name).exists(), f"two games bring a file called {file.name}")
            shutil.copyfile(file, common / file.name)

    # Do not add a VARIANT line. loader.bin looks for "=" followed by "os30" in
    # this file and then picks core id 1, but this package only has core id 0.
    write_text(common / f"{APP}.ini", f"[os]\nELF={APP}.elf\nARGS=\n")
    shutil.copyfile(elf, common / f"{APP}.elf")
    shutil.copyfile(runtime_file("pocket/os.bin"), common / "os.bin")
    for name in (f"{variant}.rbf_r", "loader.bin"):
        shutil.copyfile(runtime_file("pocket/" + name), core_dir / name)

    text = (f"{core_name}\n{'=' * len(core_name)}\n\n{DESCRIPTION}\n"
            f"Version: {VERSION}\nBitstream: {variant}\n\n"
            "Installation:\n"
            "1. Extract this ZIP to the root of the Analogue Pocket SD card\n"
            "2. Merge with the existing folders if asked\n"
            f"3. Open {core_name} from the openFPGA menu\n"
            + (f"4. To run your own game: export it from GameMaker for Windows with the GMS2 VM\n"
               f"   output as a zip, and copy its data.win to\n   Assets/{platform}/common/data.win.\n"
               "   Then choose Your Game. Better, and needed for games with separate music:\n"
               "   prepare the game with tools/addgame.py, which makes its menu entry too.\n"
               "   Select + L shows the speed. Only use games you have the right to run.\n" if GAMES else "") + "\n"
            f"Source, help and credits: {URL}\n"
            "Licence: GPL-3.0 (LICENSE in the source). Bundled parts keep their own licences, see below.\n")
    for name in NOTICES:
        notice = (SDK / name).read_text(encoding="utf-8")
        text += f"\n\nBundled component notice: {name}\n\n{notice}"
    write_text(dist / "INSTALL.txt", text)


def check(dist, variant):
    """Re-read the finished tree and check that its parts agree."""
    for path in dist.rglob("*.json"):
        data = load_json(path)
        if path.parent.name != "Platforms" and path.name != "updaters.json":
            root = next(iter(data.values()))
            need(root.get("magic") == "APF_VER_1", f"{path}: wrong magic")

    core_dir, = (dist / "Cores").iterdir()
    core = load_json(core_dir / "core.json")["core"]
    meta = core["metadata"]
    need(core_dir.name == f"{meta['author']}.{meta['shortname']}",
         "core folder name does not match author and shortname")
    for key, most in (("shortname", 31), ("author", 31), ("description", 63), ("url", 63), ("version", 31)):
        need(0 < len(meta[key]) <= most, f"core.json {key} is empty or longer than {most}")
    need((core_dir / "icon.bin").stat().st_size == 36 * 36 * 2, "wrong icon size")
    for image in dist.glob("Platforms/_images/*.bin"):
        need(image.stat().st_size == 521 * 165 * 2, "wrong platform image size")
    need(len(core["cores"]) == 1 and core["cores"][0]["id"] == 0,
         "expected exactly one core entry with id 0")
    entry = core["cores"][0]
    need(entry["filename"] == f"{variant}.rbf_r", "core.json names the wrong bitstream")
    for name in (entry["filename"], entry["chip32_vm"]):
        need(len(name) <= 15, f"file name too long for core.json: {name}")
        need((core_dir / name).is_file(), f"missing {name}")
    # A normal RBF has 6A 6A 6A 6A after its FF padding; reversed bits give 56.
    bitstream = (core_dir / entry["filename"]).read_bytes()
    need(bitstream.lstrip(b"\xff")[:4] == b"\x56" * 4, "bitstream is not bit-reversed")

    platform, = meta["platform_ids"]
    need((dist / "Platforms" / f"{platform}.json").is_file(), "missing platform JSON")

    assets = dist / "Assets" / platform
    known = {s["id"]: s for s in load_json(core_dir / "data.json")["data"]["data_slots"]}
    instances = list((assets / core_dir.name).glob("*.json"))
    need(len(instances) == max(1, len(GAMES)), "wrong number of instance JSON files")
    all_used = [load_json(i)["instance"]["data_slots"] for i in instances]
    for used in all_used:
        need([s["id"] for s in used if s["id"] not in (5, 6)] == ([1, 2, 3, 4, 10, 11] if GAMES else [1, 2, 3]), "instance uses the wrong slots")
    for slot in [s for used in all_used for s in used]:
        name = slot["filename"]
        need(Path(name).suffix[1:] in known[slot["id"]]["extensions"],
             f"slot {slot['id']} does not accept {name}")
        need(len(name) <= 23, f"file name too long for openfpgaOS: {name}")
        need(slot["id"] in (10, 11) or name == "data.win" or (assets / "common" / name).is_file(), f"missing asset {name}")
    need(b"=os30" not in (assets / "common" / f"{APP}.ini").read_bytes(),
         "the .ini would make loader.bin pick a core that does not exist")


def make_zip(dist, target):
    files = sorted(p for p in dist.rglob("*") if p.is_file())
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in files:
            archive.write(path, path.relative_to(dist).as_posix())
    with zipfile.ZipFile(target) as archive:
        need(archive.testzip() is None and len(archive.namelist()) == len(files),
             "the ZIP did not verify")


def main():
    if sys.argv[1:] == ["--print-version"]:
        print(VERSION)
        return
    parser = argparse.ArgumentParser(description="Package an app for the Analogue Pocket.")
    parser.add_argument("elf", type=Path)
    parser.add_argument("output", type=Path, help="new folder to create")
    parser.add_argument("--variant", choices=("os20", "os25", "os30"), default="os30")
    parser.add_argument("--app", choices=tuple(APPS), default="speed")
    parser.add_argument("--game", action="append", default=[], metavar="TITLE=FILE")
    args = parser.parse_args()
    global NAME, APP, DESCRIPTION
    NAME, APP, DESCRIPTION = APPS[args.app]
    CORE_NAMES.update({"os30": NAME, "os25": NAME + "25", "os20": NAME + "20"})
    need(args.app == "runtime" or not args.game, "--game needs --app runtime")
    if args.app == "runtime":
        for text in args.game:
            title, _, names = text.partition("=")
            name, *extra = names.split(",")
            extra = [Path(e) for e in extra]
            need(len(extra) <= 2 and all(e.is_file() for e in extra), f"bad extra files: {text}")
            save = "".join(c for c in title.lower() if c.isalnum())[:16]
            need(title and save and not set(title) & set('<>:"/\\|?*') and Path(name).is_file(), f"bad --game: {text}")
            need(Path(name).read_bytes()[:4] == b"FORM", f"{name} is not a GameMaker data file")
            need(save not in [g[2] for g in GAMES] + ["yourgame"], f"two games would share the name {save}")
            GAMES.append((title, Path(name), save, extra))
        GAMES.append(("Your Game", None, "yourgame", []))

    output = args.output.resolve()
    need(not output.exists(), f"output folder already exists: {output}")
    check_elf(args.elf)
    output.parent.mkdir(parents=True, exist_ok=True)
    # Build beside the target, so a failure never leaves a half-made package.
    with tempfile.TemporaryDirectory(dir=output.parent, prefix=".package-") as temp:
        work = Path(temp) / "out"
        dist = work / "dist"
        build(dist, args.elf, args.variant)
        check(dist, args.variant)
        zip_name = f"{AUTHOR}.{CORE_NAMES[args.variant]}_{VERSION}_{DATE}.zip"
        make_zip(dist, work / zip_name)
        work.rename(output)
    print(f"Created {output / 'dist'}\nCreated {output / zip_name}")


if __name__ == "__main__":
    try:
        main()
    except PackageError as error:
        sys.exit(f"error: {error}")
