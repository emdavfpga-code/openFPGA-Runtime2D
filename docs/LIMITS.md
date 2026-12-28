# Limits in detail

The short version is in the [README](../README.md). Details marked unconfirmed in these notes may be wrong.

## What works and what does not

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

## Big games

Game files longer than a third of the memory (about 16 MB) are read piece by piece: the scripts, rooms and lists stay in memory, pictures and sounds come from the card when needed. `GMRUN_WHOLE=0 build/gmrun run ...` does the same on the PC. Pages with more than 256 colours are cut into their sprites, each with its own palette. Things to know:

- When the pictures do not all fit, a new page has to be unpacked during the game: about 0.5 to 3 seconds for 2048x2048 pixels, by instruction counts.
- This needs the usual order inside the file (pictures and sounds last). Other files are loaded whole and must fit.
- Without a companion file, a sound of several MB is read in one go when it starts.
