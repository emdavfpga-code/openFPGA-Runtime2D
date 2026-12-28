# EmDav 2D Runtime

Runs GameMaker games from their `data.win` file, on a PC and on the Analogue Pocket (through openfpgaOS). Plain C11, written from `docs/format-notes.md`; no code taken from other GameMaker projects. The Ogg decoder `src/third_party/stb_vorbis.c` is public domain / MIT. The openfpgaOS kit in `pocket/sdk` has its own licences.

Only use it with games you have the right to run.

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

Games in the first one become menu entries, each with its own save. "Your Game" looks for `Assets/runtime2d/common/data.win`. `--variant os20` uses the faster CPU. OUT must not exist yet. Finished packages are in `packages/`.

Buttons act as a gamepad and as keys: D-pad = arrows, A = Z, B = X, X = C, Y = Space, L = A, R = S, Select = Shift, Start = Enter. Select + L shows the speed.

## Releases

Packages follow the rules of the [openFPGA Library](https://github.com/openfpga-library/analogue-pocket), as collected in [openfpga-library-skill](https://github.com/mattpannella/openfpga-library-skill).

1. Raise `VERSION` and `DATE` in `pocket/package.py` and `VERSION_TEXT` in `pocket/gmrt/main.c`.
2. Try it: run the workflow "Pocket package" by hand. It builds the core and checks the ZIP without releasing anything.
3. Push a tag with the same version, such as `v0.4.14`. The workflow then makes a GitHub release with one ZIP, `EmDav.Runtime2D20_VERSION_DATE.zip`. Never replace a released ZIP: make a new version.

`sh tools/library/check.sh FILE.zip` and `sh tools/library/validate.sh FILE.zip` do the same checks on a PC (the second one needs Node.js). The platform is `runtime2d20`, category Computer. `pocket/art/make_art.py` draws the icon and the platform picture. MRA files are for arcade ROMs, so this core has none. Claude helped to write this core, which `updaters.json` says as well.

## Add a game

The core is the same for every game; a game is only data. In Windows, drag the game's folder (or its ZIP) onto `Add-Game.cmd`, or in WSL:

    python3 tools/addgame.py GAME_FOLDER              prepare it: games/NAME/Assets
    python3 tools/addgame.py GAME_FOLDER --check      only look whether it can run

Then merge the new `Assets` folder with the SD card that holds the core. The tool says when a game cannot run (YYC exports) and which functions are missing, packs the extra files, turns all sounds into ADPCM (a quarter of the size), makes the menu entry with its own save and log, and runs the first 600 ticks on the PC. `--variant` has to match the core package (`os20` is the default). The result contains the game: keep it for yourself.

Most games need no settings. A game that does gets a small file in `tools/profiles/`, see `gato-roboto.json` and `docs/companion-file.md`.

If a game misbehaves on the Pocket, play on for ten seconds, quit from the Pocket menu, and read `Saves/runtime2d20/common/NAMElog.sav` on the card: it is plain text. Select + L shows the speed. Select + R turns off leaving out pictures in slow scenes.

## Big games

Game files longer than a third of the memory (about 16 MB) are read piece by piece: the scripts, rooms and lists stay in memory, pictures and sounds come from the card when needed. `GMRUN_WHOLE=0 build/gmrun run ...` does the same on the PC. Pages with more than 256 colours are cut into their sprites, each with its own palette. Things to know:

- When the pictures do not all fit, a new page has to be unpacked during the game: about 0.5 to 3 seconds for 2048x2048 pixels, by instruction counts.
- This needs the usual order inside the file (pictures and sounds last). Other files are loaded whole and must fit.
- Without a companion file, a sound of several MB is read in one go when it starts.

## Limits

- Tried with two real games: Gato Roboto (its own builds up to D16 were played on a Pocket) and Undertale. Version 0.4.1 ran both on a Pocket, and 0.4.2 (picture file, shorter pauses) ran Undertale there. Version 0.4.3 (faster drawing and doors) ran both there. Version 0.4.4 (music after the options page) ran Gato Roboto there. Version 0.4.5 (repeated sounds share one unpacked copy, faster text) ran Undertale there. Version 0.4.6 (faster rooms with hundreds of objects, a second picture is left out when one is not enough to catch up) ran Gato Roboto there. Version 0.4.7 (no slow pictures after a door, short delays are made up for, a log with the speed of each place) ran Gato Roboto there. Version 0.4.8 (shorter pause when a game saves, faster rooms with very many objects, pictures left out as soon as a game falls behind) has not run on a real Pocket yet. Version 0.4.9 (DELTARUNE chapters 1 to 5 as five games, rooms of very large games stay on the card, packed saves, several missing functions) ran DELTARUNE chapter 1 there, slowly. Version 0.4.10 (faster see-through full-screen layers, up to nine pictures in a row left out when each takes very long, so that the game keeps its speed) ran its opening at 20 of 30 there. Version 0.4.11 (stacks of see-through layers worked out together, with the same picture) ran that opening at 30 of 30 there, but stopped in the car scene of DELTARUNE. Version 0.4.12 (GameMaker 2 order of drawing at the same depth, the screen keeps the size of the first room, fixed tiles kept as one picture) played on from there into the classroom at 30 of 30. Version 0.4.13 (backgrounds kept with the tiles, also while the camera stands between two pixels, faster text boxes and see-through layers) has not run on a real Pocket yet. Details marked unconfirmed in `docs/` may be wrong.
- DELTARUNE: prepare each `chapterN_windows` folder as its own game and give them all `--save deltarune`, so that they share one save. The chapter menu itself is not used. Videos are passed over, effects made with vertex buffers are missing, and a shader over a very large area is computed in blocks of 2 x 2 or 4 x 4 pixels. The tower fight late in chapter 5 is far too slow.
- YYC exports cannot work: their scripts were turned into machine code for a PC and are not in `data.win`. The program says so when it sees one.
- Not done: networking, 3D, matrices and vertex buffers, `font_add`, `game_save` / `game_load`, changing rooms before they start (`room_add`, `room_instance_add`), audio sync groups. `gmrun info` lists what a game needs.
- Physics: rooms with GameMaker's physics work, with shapes, joints and collision events. About 30 moving bodies fit in 60 frames per second; 60 run at about 40. No liquids or soft bodies (`physics_particle_*`). It is our own engine, so things fall and bounce a little differently than in GameMaker. See `docs/physics-notes.md`.
- Shaders: GLSL ES only. Shaders that only change colours cost little; ones that work pixel by pixel (blur, waves) are fine for sprites but far too slow for the full screen at 60 frames per second. Vertex shaders cannot move corners.
- Sequences: no particles, no masks, no slanted pictures; events set in the sequence editor do not run (messages and moments do). `sequence_create` is not there.
- Pictures loaded during play (`sprite_add`, `sprite_create_from_surface` and so on): PNG only, no web addresses. They stay in memory until deleted and may use three quarters of the picture memory. Automatic boxes and smoothing are guesses.
- Particles: made with `part_*` and `effect_*` functions; particle systems from the 2023 editor are not read. The looks of the built-in shapes and effects are guesses.
- Simplified: gradients, rounded rectangles, textures on free shapes, rotated views, sound position and distance effects.
- Saves of one game share 256 KB.
