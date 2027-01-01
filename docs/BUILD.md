# Building

Plain C11, written from [format-notes.md](format-notes.md); no code taken from other GameMaker projects. Get the source together with the openfpgaOS kit:

```
git clone --recurse-submodules https://github.com/emdavfpga-code/openFPGA-Runtime2D.git
```

The FPGA file is the ready-made openfpgaOS one from that kit; nothing here needs Quartus.

## Build and test (WSL Ubuntu)

sh tests/go.sh              everything on the PC, including the Pocket app and damaged games
    sh tests/test_app.sh        the Pocket app with a stand-in for openfpgaOS
    sh pocket/build.sh          speed test and Pocket apps, compared with a RISC-V emulator
    sh tests/test_app_rv.sh     the Pocket app as RISC-V code must match the PC
    python3 tests/fuzz_demo.py  damaged games must not crash it

## PC program

build/gmrun info FILE       version, contents, and functions the game uses that are not written yet
    build/gmrun code FILE       list the bytecode
    build/gmrun run FILE [frames [instruction limit [picture.ppm [keys]]]]

`info` is the first thing to try on a new game. Keys look like `10+39,60-39`: hold the right arrow from frame 10 to 60.

## Pocket package (Windows Python)

python pocket/package.py build/pocket/gmrt.elf OUT --app runtime --game "Demo=build/demo/demo.win"
    python pocket/package.py build/pocket/gmspeed.elf OUT2

Games in the first one become menu entries, each with its own save. "Your Game" looks for `Assets/runtime2d/common/data.win`. `--variant os20` uses the faster CPU. OUT must not exist yet.

Buttons act as a gamepad and as keys: D-pad = arrows, A = Z, B = X, X = C, Y = Space, L = A, R = S, Select = Shift, Start = Enter. Select + L shows the speed.

## Releases

Packages follow the rules of the [openFPGA Library](https://github.com/openfpga-library/analogue-pocket), as collected in [openfpga-library-skill](https://github.com/mattpannella/openfpga-library-skill).

1. Raise `VERSION` and `DATE` in `pocket/package.py` and `VERSION_TEXT` in `pocket/gmrt/main.c`.
2. Try it: run the workflow "Pocket package" by hand. It builds the core and checks the ZIP without releasing anything.
3. Push a tag with the same version, such as `v0.4.17`, after rewriting `docs/RELEASE_NOTES.md`. The workflow then makes a GitHub release with those notes and one ZIP, `EmDav.Runtime2D20_VERSION_DATE.zip`. Never replace a released ZIP: make a new version.

`sh tools/library/check.sh FILE.zip` and `sh tools/library/validate.sh FILE.zip` do the same checks on a PC (the second one needs Node.js). The platform is `runtime2d20`, category Computer. `pocket/art/make_art.py` draws the icon and the platform picture. MRA files are for arcade ROMs, so this core has none. Claude helped to write this core, which `updaters.json` says as well.
