# The companion file (NAME.dat)

One file per game, made on the PC by `tools/addgame.py`, read by `src/pak.c`. It goes into slot 5 of the menu entry. A game without one still
runs, but then only from its data.win: no extra files, no separate music.

All numbers are little-endian 32-bit unless noted.

| Part | Contents |
|---|---|
| Header, 64 bytes | `EMPK`, version (1), number of files, long texts and sounds, bytes of names, bytes of packed data, CRC-32 of the tables up to the packed data's end, size of the data.win it belongs to, place and size of the short sounds |
| Files, 16 bytes each | name, place in the packed data, packed size, size |
| Long texts, 12 bytes each | place in the packed data, packed size, size |
| Sounds, 36 bytes each | group (-1 = a sound file, found by name), number in the group, name, place in this file, bytes, frames, rate, then 16-bit: channels, bytes per block, frames per block, flags (1 = short) |
| Names | text, each with a zero behind it |
| Packed data | raw deflate |
| Short sounds | one block, loaded at the start and kept in memory |
| Long sounds | each at a multiple of 512, streamed in pieces of 32 blocks |

Sounds are IMA ADPCM with the block layout of WAV files (1024 bytes a block): a quarter of the size of 16-bit samples. The runtime keeps three
pieces of each playing song in memory, about two seconds, and reads the next one in the background.

Everything up to the packed data's end stays in memory, so extra files need no card access while the game runs.

## Settings

The file `~config` holds lines `key=value`. All are optional; they come from `tools/profiles/*.json`.

| Key | Meaning |
|---|---|
| `crop` | show only this many middle columns of a wider picture |
| `place` | global variable that names the current place, for games that keep everything in one room (door times in the log) |
| `skip-after` | ticks in a room before pictures may be left out on slow scenes (120); -1 = never |
| `keys` | the only key codes the game gets, for A, B, X, Y, L, R, L2, R2, Select (and Start): for a game that gives the gamepad's buttons and the keys different jobs |
| `stray` | `object,holder,left,top,right,bottom,width,height,margin`: remove such objects once they are outside the place. The borders are variables of the holder; width and height are added to the right and bottom ones |
| `press-start` | `room,tick`: press Start once at that moment, unless Select is held |
| `lazy-short` | scripts that only need the short version of a long text |
| `file-volume` | scripts in which `audio_sound_get_gain` of a sound file gives the volume from the game file, not the last one set. For options pages that multiply the volume by itself for every picture |

## Long texts

A profile can name JSON files whose values are long texts (`lazy` in `gato-roboto.json`). Each one is replaced by `~LZ` + five digits + `:` + a short
version, and the full text stays packed until a script reads it with `ds_map_find_value`.

# The picture file (NAMEpic.dat)

Slot 6, optional, also made by `tools/addgame.py`, read by `src/pics.c`. Without it the runtime unpacks whole texture pages from data.win, which
can take seconds when a room needs new ones. With it each picture is unpacked on its own when it is first drawn.

| Part | Contents |
|---|---|
| Header, 64 bytes | `EMPC`, version (1), size of the data.win it belongs to, number of texture pages, pictures and page entries, bytes of data that stay in memory, CRC-32 of the three lists, size of the file |
| Pages, 20 bytes each | width and height (16-bit), first picture, number of pictures, first entry, number of entries |
| Pictures, 20 bytes each | x, y, width, height on the page (16-bit), place in the data, packed size, then 16-bit: number of colours, flags (1 = more than 256 colours, 2 = has alpha, 4 = not packed) |
| Entries, 8 bytes each | place of the page entry (TPAG) in data.win, picture number on that page; sorted for each page |
| Data | for each picture its colours (RGBA) and one LZ4 block: one byte per pixel, or RGB565 for all pixels and then their alpha. Small pictures come first and stay in memory, packed |

A profile with `"pictures": false` makes no picture file.
