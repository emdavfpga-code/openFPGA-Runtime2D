# GameMaker data.win container and VM bytecode: format reference

Written 2026-12-23 from public sources, in our own words, for an independent C loader and interpreter.
Nothing here was checked against a real game file. Test every table with bounds checks before trusting it.

## 0. How to read this document

Source tags:

| Tag | Meaning | Weight |
|---|---|---|
| [UMT] | UndertaleModTool library and wiki (GPL-3.0). Reads and rewrites many real files. | Strong for layouts |
| [UA] | Underanalyzer (MPL-2.0). A decompiler plus a compiler written to match the official one. | Strong for instruction patterns |
| [BS] | Butterscotch (AGPL-3.0). An independent runner. | Good, but a reimplementation |
| [MAN] | Official GameMaker manual, help centre, release notes | Official |
| [TOM] | Community notes on tomat.dev (older, bytecode 14 and 15) | Cross-check only |

- **UNCONFIRMED** = no source confirms it. **DISAGREE** = sources differ.
- An untagged layout is from [UMT]. An untagged runtime behaviour is from [BS].
- `bc` = bytecode version. `GM x.y` = GameMaker version as detected in section 2.3.
- `str` = u32 string pointer (section 1.4). `bool32` = 4-byte 0 or 1. `f32`/`f64` = IEEE floats. `ptr` = u32 absolute file offset.
- Offsets are decimal unless written with 0x.

Suggested first target: **bc17, GM 2.3 or later, no YYC**. Reject bc13/14 at first.

---

## 1. Container

### 1.1 Chunks

All values are little-endian. A chunk is:

| Offset | Size | Meaning |
|---|---|---|
| 0 | 4 | ASCII name |
| 4 | 4 | u32 payload length (does not include these 8 bytes) |
| 8 | length | payload |

The file is one outer chunk named `FORM`. Its length is the file size minus 8. All other chunks are inside it, one after another. `GEN8` is first.

Known names: GEN8 OPTN LANG EXTN SOND AGRP SPRT BGND PATH SCPT GLOB GMEN SHDR FONT TMLN OBJT ROOM UILR DAFL EMBI TPAG TGIN CODE VARI FUNC STRG TXTR AUDO ACRV SEQN TAGS FEAT FEDS PSEM PSYS.

Skip unknown chunks by length. Index all chunks first, then parse; pointers cross chunk borders.

### 1.2 Alignment

| Where | Rule |
|---|---|
| Between chunks | GameMaker 2.x, and 1.x with build 9999 or later: zero padding so the next chunk starts on a 16-byte file offset. The last chunk is not padded. The padding is **counted in the chunk length**. Some platforms use 4 or 1 instead of 16. |
| STRG records | Each starts on a 4-byte boundary. The chunk is padded to 0x80. |
| SPRT entries | 4 |
| BGND entries | 8 in GameMaker 2 |
| TXTR image blobs | Start on 0x80; chunk end padded to 4 |
| AUDO entries | 4, except after the last |

A loader does not need these rules if it follows chunk lengths and pointers.

### 1.3 Lists

| Kind | Layout |
|---|---|
| Pointer list | u32 count, then count x ptr, then the objects. Each ptr is an absolute file offset. |
| Simple list | u32 count, then the items inline |

In GM 2024.11 and later a pointer in a list can be **0**, for an asset that was removed. Keep the slot so indexes stay correct.

Resources refer to each other by i32 index into the matching list. -1 means none.

### 1.4 Strings

A string record is: u32 byte length (no terminator counted), the UTF-8 bytes, then one zero byte.

- A `str` field points at the **first character**, not at the length. The length is at pointer minus 4.
- Pointer 0 means null.
- **Exception:** bytecode that pushes a string holds an **index into the STRG list**, not a pointer.

STRG is a pointer list. Its pointers go to the **record start** (the length field), so a `str` value equals the STRG pointer plus 4.

---

## 2. GEN8

### 2.1 Fields (offsets from payload start)

| Offset | Type | Meaning |
|---|---|---|
| 0 | u8 | 1 = debugger disabled |
| 1 | u8 | **bytecode version** |
| 2 | u16 | padding |
| 4 | str | file name |
| 8 | str | config name |
| 12 | u32 | last instance id (first free id for new instances) |
| 16 | u32 | last tile id |
| 20 | u32 | game id |
| 24 | 16 bytes | GUID |
| 40 | str | game name |
| 44, 48, 52, 56 | u32 x4 | major, minor, release, build |
| 60, 64 | u32 x2 | default window width, height |
| 68 | u32 | info flags (2.2) |
| 72 | u32 | licence CRC32 |
| 76 | 16 bytes | licence MD5 |
| 92 | u64 | timestamp (Unix time) |
| 100 | str | display name |
| 104 | u64 | active targets |
| 112 | u64 | function classifications |
| 120 | i32 | Steam app id |
| 124 | u32 | debugger port. Only bc14 and later |
| 128 | u32 + n x i32 | **room order**: count, then ROOM indexes. At 124 in bc13 |

After the room order, only when major is 2 or more: i64, then 4 x i64 (integrity values), f32 game speed in FPS, bool32 allow statistics, 16-byte GUID.

**First room = room order entry 0.** `room_goto_next` and `room_goto_previous` move in this order, not in ROOM order. In GameMaker 2 use the FPS here for the game speed.

DISAGREE: [TOM] puts the MD5 before the CRC32. [UMT] puts the CRC32 first. Use [UMT]. A loader can ignore both.

### 2.2 Info flags

| Bit | Meaning | Bit | Meaning |
|---|---|---|---|
| 0x1 | fullscreen | 0x100 | vertex sync 3 |
| 0x2, 0x4 | vertex sync 1, 2 | 0xE00 | studio version field |
| 0x8 | interpolate pixels | 0x1000 | Steam enabled |
| 0x10 | keep aspect ratio | 0x2000 | save in app data |
| 0x20 | show cursor | 0x4000 | borderless window |
| 0x40 | resizable | 0x8000 | JavaScript mode |
| 0x80 | screen key | 0x10000 | run from IDE |

Later bits: 0x20000 transparent background, 0x40000 swap mode discard.

### 2.3 Finding the version

**The version stored in GEN8 is not enough.** Modern files store 2.0.0.0, and bytecode stays at 17 from GameMaker 2.2.1 onward [UMT]. Real version checks look at structure. Start from the GEN8 version, then raise it with each test that passes.

By chunk presence:

| Chunk found | At least |
|---|---|
| TGIN | 2.2.1 |
| SEQN | 2.3 |
| FEDS | 2.3.6 |
| FEAT | 2022.8 |
| PSEM | 2023.2 (not on the LTS branch) |
| UILR | 2024.13 |

By structure:

| Test | At least |
|---|---|
| Sprite special version field is 3 | 2.3.2 |
| Extended opcode -10 appears | 2.3.7 |
| Room layers have effect fields | 2022.1 |
| TXTR entries are 16 bytes apart | 2022.3 |
| BZ2 texture has no `BZh` at blob offset 8 | 2022.5 |
| OBJT has the extra "managed" field | 2022.5 (removed again in 2026.1) |
| Extended opcode with an Int32 operand (-11) | 2023.8 |
| BGND field at 52 is not 0 | 2023.8 |
| Tile layer data is run-length coded | 2024.2 |
| New asset type ids, tile data aligned to 4 | 2024.4 |
| Sprite masks are bounding-box size | 2024.6 |
| FUNC has no code-locals list | 2024.8 |
| Null pointers in pointer lists | 2024.11 |
| Changed AGRP and FONT layout | 2024.14 |
| BGND entry has separation fields | 2024.14.1 |
| `dup` with type Int16 and swap bit | 2024.14.4 |

There is no known version field that replaces these tests. Code LTS (2022.0) and monthly branches as separate cases where the table says so.

### 2.4 OPTN (useful parts only)

New format starts with the i32 marker 0x80000000, then i32 2, then u64 option flags. Useful flags:

| Flag | Meaning |
|---|---|
| 0x20000000 | array **copy-on-write** enabled |
| 0x80000000 | legacy string-to-number conversion |
| 0x100000000 | legacy "other" behaviour |

After the fixed fields there is a simple list of constants (str name, str value). Fixed fields in between were read only in outline: treat their exact offsets as UNCONFIRMED.

---

## 3. Graphics chunks

### 3.1 SPRT (pointer list)

| Offset | Type | Meaning |
|---|---|---|
| 0 | str | name |
| 4, 8 | u32 | width, height |
| 12, 16, 20, 24 | i32 | bounding box: **left, right, bottom, top** (this order) |
| 28, 32, 36 | bool32 | transparent, smooth, preload |
| 40 | u32 | bounding box mode |
| 44 | u32 | collision kind: 0 rectangle, 1 precise, 2 rotated rectangle |
| 48, 52 | i32 | origin x, y |
| 56 | i32 | -1 = extended form (below). Any other value = the frame count of the simple form |

Extended form:

| Offset | Type | Meaning |
|---|---|---|
| 60 | u32 | special version: 1, 2 or 3 |
| 64 | u32 | type: 0 normal, 1 SWF, 2 Spine, 3 vector |
| 68 | f32 | playback speed (major 2+) |
| 72 | u32 | speed unit (major 2+): 0 = frames per second, 1 = frames per game frame |
| next | i32 | sequence offset, if special version is 2 or more |
| next | i32 | nine-slice offset, if special version is 3 or more |
| next | | for type 0: frame list, then masks |

Frame list: u32 count, count x ptr to **TPAG** entries.

Masks: u32 mask count, then each mask as rows of `(w+7)/8` bytes, `h` rows. 1 bit per pixel, **most significant bit = leftmost pixel** [BS]. The whole group is padded to 4 bytes. Mask size:

- Before GM 2024.6: full sprite width and height.
- From GM 2024.6: `right-left+1` by `bottom-top+1`, placed at (left, top).

If there are fewer masks than frames, use `frame mod mask count` [BS].

Nine-slice block: i32 left, top, right, bottom; bool32 enabled; 5 x i32 tile modes (0 stretch, 1 repeat, 2 mirror, 3 blank repeat, 4 hide).

### 3.2 TPAG (pointer list, 22-byte entries)

| Offset | Type | Meaning |
|---|---|---|
| 0, 2, 4, 6 | u16 | source x, y, w, h on the texture page |
| 8, 10, 12, 14 | u16 | target x, y, w, h inside the original image |
| 16, 18 | u16 | original image w, h |
| 20 | i16 | texture page index (TXTR) |

To draw: put the source rectangle at (target x, target y) inside an image of the original size. If target size differs from source size, scale. The removed border is transparent.

### 3.3 TXTR (pointer list)

Fields in order. Fields are only present from the version shown.

| Type | Meaning | From |
|---|---|---|
| u32 | scaled flag | all |
| u32 | generated mip count | 2.0.6 |
| u32 | texture block size | 2022.3 |
| i32 x3 | width, height, index in group | 2022.9 |
| ptr | image blob; 0 = the page is in an external file | all |

External file name: `<group directory>/<group name>_<index in group><extension>`, with values from TGIN.

Blob formats, by first bytes:

| First bytes | Format | Layout |
|---|---|---|
| 89 50 4E 47 | PNG | Walk PNG chunks to IEND to find the end |
| `fioq` | GameMaker QOI | magic, u16 w, u16 h, u32 compressed length, data |
| `2zoq` | BZ2 of the above | magic, u16 w, u16 h, [u32 unpacked length, from 2022.5], bzip2 stream. The result is a complete `fioq` blob |
| `DDS ` | DDS | standard |

**GameMaker QOI is not standard QOI.** Start: r=g=b=0, a=255, 64-entry colour table of zeros. Table slot = `(r xor g xor b xor a) and 63`. After every operation except a run, store the current colour in its slot. Output RGBA.

| First byte bits | Bytes | Action |
|---|---|---|
| 00iiiiii | 1 | colour = table[i] |
| 010nnnnn | 1 | current pixel, plus n extra repeats |
| 011nnnnn + 8 bits | 2 | same with n = 13-bit value + 32 |
| 10rrggbb | 1 | add signed 2-bit r, g, b differences |
| 110rrrrr ggggbbbb | 2 | add signed differences: r 5 bits, g 4, b 4 |
| 1110rrrr rgggggbb bbbaaaaa | 3 | add signed 5-bit r, g, b, a differences |
| 1111rgba | 1 + set bits | each set bit (8=r, 4=g, 2=b, 1=a) replaces that channel with a following byte |

The signed fields are plain two's complement (standard QOI uses a bias). Channel sums wrap at 8 bits. Check this against a known picture first.

### 3.4 TGIN (2.2.1+)

i32 version 1, then a pointer list. Entry: str name; from 2022.9 also str directory, str extension, i32 load type; then ptrs to simple lists of i32: texture pages, sprites, Spine sprites (gone from 2023.1 non-LTS), fonts, tilesets.

### 3.5 BGND (pointer list)

| Offset | Type | Meaning |
|---|---|---|
| 0 | str | name |
| 4, 8, 12 | bool32 | transparent, smooth, preload |
| 16 | ptr | TPAG entry (0 = none) |

In GameMaker 2 these are tilesets and continue:

| Offset | Type | Meaning |
|---|---|---|
| 20 | u32 | always 2 |
| 24, 28 | u32 | tile width, height |
| (32, 36) | u32 | tile separation x, y. **Only from 2024.14.1**; later offsets then move by 8 |
| 32, 36 | u32 | output border x, y |
| 40 | u32 | columns |
| 44 | u32 | frames per tile (N) |
| 48 | u32 | tile count |
| 52 | i32 | source sprite id (2023.8+), else 0 |
| 56 | i64 | frame length in microseconds |
| 64 | u32[] | tile count x N ids: the animation frames of each tile |

A tile in the picture occupies `tile + 2 x border` in each direction. Tile n is at column `n mod columns`, row `n div columns`; its pixels start one border in.

---

## 4. OBJT (pointer list)

| Offset | Type | Meaning |
|---|---|---|
| 0 | str | name |
| 4 | i32 | sprite id |
| 8 | bool32 | visible |
| (12) | bool32 | "managed". **Only 2022.5 up to before 2026.1**; everything below then moves by 4 |
| 12 | bool32 | solid |
| 16 | i32 | depth (not used by GameMaker 2: layers set depth) |
| 20 | bool32 | persistent |
| 24 | i32 | parent object id. **-100 = none** |
| 28 | i32 | mask sprite id, -1 = use the sprite |
| 32, 36 | bool32 | uses physics, sensor |
| 40 | u32 | shape: 0 circle, 1 box, 2 custom |
| 44, 48 | f32 | density, restitution |
| 52 | u32 | group |
| 56, 60 | f32 | linear, angular damping |
| 64 | u32 | vertex count V |
| 68 | f32 | friction |
| 72, 76 | bool32 | awake, kinematic |
| 80 | 8 x V | vertices (f32 x, f32 y) |
| next | list | events |

DISAGREE: [TOM] says the parent is -1 for none. Treat every negative value as none.

**Events** are nested pointer lists. Outer list: one entry per event type, the list position is the type number. Read the count (it grew over time). Each entry is a pointer list of events:

| Offset | Type | Meaning |
|---|---|---|
| 0 | u32 | subtype |
| 4 | pointer list | actions |

Action, 56 bytes:

| Offset | Meaning | Usual | Offset | Meaning | Usual |
|---|---|---|---|---|---|
| 0 | library id | 1 | 28 | str action name | |
| 4 | action id | 603 | 32 | **i32 CODE id** | |
| 8 | kind | 7 | 36 | argument count | 1 |
| 12 | use relative | 0 | 40 | who | -1 |
| 16 | is question | 0 | 44 | relative | 0 |
| 20 | use apply-to | 1 | 48 | is not | 0 |
| 24 | exe type | 2 | 52 | zero | 0 |

Compiled games have the whole event in one CODE entry, so normally there is one action. An event missing from an object comes from the parent chain. `event_inherited` calls the parent event.

### 4.1 Event types

| No. | Type | Subtype |
|---|---|---|
| 0 | Create | 0 |
| 1 | Destroy | 0 |
| 2 | Alarm | 0-11 |
| 3 | Step | 0 normal, 1 begin, 2 end |
| 4 | Collision | the other object's id |
| 5 | Keyboard (held) | Windows virtual key code; 0 no key, 1 any key |
| 6 | Mouse | below |
| 7 | Other | below |
| 8 | Draw | below |
| 9, 10 | Key press, key release | as Keyboard |
| 11 | Trigger (old) | |
| 12 | Clean Up | 0 |
| 13 | Gesture | |
| 14 | Pre-Create (object variables) | 0 |

- **Draw:** 0 Draw, 64 GUI, 65 Resize, 72 Begin, 73 End, 74 GUI Begin, 75 GUI End, 76 Pre, 77 Post.
- **Mouse:** 0-2 left/right/middle held, 3 no button, 4-6 pressed, 7-9 released, 10 enter, 11 leave, 50-58 the same as 0-2 and 4-9 but global (exact order inside 50-58 UNCONFIRMED), 60 wheel up, 61 wheel down.
- **Other:** 0 outside room, 1 room boundary, 2 game start, 3 game end, 4 room start, 5 room end, 6 no more lives, 7 animation end, 8 path end, 9 no more health, 10-25 user events 0-15, 40-47 outside view 0-7, 50-57 view boundary 0-7, 58 animation update, 59 animation event.
- **Other, async:** 60 image loaded, 61 sound loaded, 62 HTTP, 63 dialog, 66 in-app purchase, 67 cloud, 68 networking, 69 Steam, 70 social, 71 push notification, 72 save/load, 73 audio recording, 74 audio playback, 75 system.

DISAGREE: an old wiki page starts the view ranges at 41 and 51. The current [UMT] code uses 40 and 50.

---

## 5. ROOM (pointer list)

| Offset | Type | Meaning |
|---|---|---|
| 0, 4 | str | name, caption |
| 8, 12 | u32 | width, height |
| 16 | u32 | speed (steps per second; GameMaker 1. In 2 use GEN8) |
| 20 | bool32 | persistent |
| 24 | u32 | background colour |
| 28 | bool32 | draw background colour |
| 32 | i32 | room creation CODE id, -1 none |
| 36 | u32 | flags: 1 views enabled, 2 clear view background, 4 do not clear display buffer, 0x10000 GM 2.3, 0x20000 GameMaker 2, 0x40000 GM 2024.13+ |
| 40 | ptr | backgrounds (pointer list) |
| 44 | ptr | views (pointer list, 8 items) |
| 48 | ptr | instances (pointer list) |
| 52 | ptr | tiles (pointer list) |
| (56) | ptr | instance creation order: simple list of u32 instance ids. **Only 2024.13+**; the rest then moves by 4 |
| 56 | bool32 | physics world |
| 60, 64, 68, 72 | u32 | world top, left, right, bottom |
| 76, 80 | f32 | gravity x, y |
| 84 | f32 | metres per pixel |
| 88 | ptr | layers (pointer list; major 2+) |
| 92 | ptr | sequences (simple list; 2.3+) |

Colours have red in the low byte: `0xAABBGGRR`.

**Background (GameMaker 1), 40 bytes:** bool32 enabled, bool32 foreground, i32 BGND id, i32 x, i32 y, i32 tile x, i32 tile y, i32 speed x, i32 speed y, bool32 stretch.

**View, 56 bytes:** bool32 enabled; i32 view x, y, w, h; i32 port x, y, w, h; u32 border x, y; i32 speed x, y; i32 object id to follow (-1 none).

**Instance:**

| Order | Type | Meaning | Present |
|---|---|---|---|
| 1, 2 | i32 | x, y | all |
| 3 | i32 | object id | all |
| 4 | u32 | instance id | all |
| 5 | i32 | creation CODE id | all |
| 6, 7 | f32 | scale x, y | all |
| 8, 9 | f32, i32 | image speed, image index | GM 2.2.2.302+ |
| 10 | u32 | colour; top byte = alpha [BS] | all |
| 11 | f32 | rotation | all |
| 12 | i32 | pre-create CODE id | bc16+ |

Use the distance between instance pointers to check the record size.

**Legacy tile, 48 bytes:** i32 x, y; i32 BGND id (a **SPRT** id in GameMaker 2); i32 source x, y; u32 w, h; i32 depth; u32 instance id; f32 scale x, y; u32 colour.

### 5.1 Layers (GameMaker 2+)

| Order | Type | Meaning |
|---|---|---|
| 1 | str | name |
| 2 | u32 | layer id |
| 3 | u32 | type |
| 4 | i32 | depth |
| 5, 6 | f32 | x, y offset |
| 7, 8 | f32 | horizontal, vertical speed |
| 9 | bool32 | visible |
| 10-12 | | **2022.1+**: bool32 effect enabled, str effect type, simple list of {i32 kind (0 real, 1 colour, 2 sampler), str name, str value} |
| next | | data by type |

| Type | Data |
|---|---|
| 0 path | none |
| 1 background | bool32 visible, bool32 foreground, i32 **SPRT** id (-1 = colour only), bool32 tile h, bool32 tile v, bool32 stretch, u32 colour, f32 first frame, f32 animation speed, u32 speed unit |
| 2 instances | u32 count, count x u32 instance ids (match the room instance list) |
| 3 assets | ptrs to pointer lists, in order: legacy tiles; sprites; sequences (2.3+); nine-slices (2.3 only, gone in 2.3.2); particle systems (2023.2+ non-LTS); text items (2024.6+) |
| 4 tiles | i32 BGND id, u32 columns, u32 rows, tile words |
| 6 effect | before 2022.1: str type and property list. Later: none |
| 7 path v2 | 2024.13+ |

Sprite and sequence assets, 44 bytes: str name, i32 asset id, i32 x, i32 y, f32 scale x, f32 scale y, u32 colour, f32 animation speed, u32 speed unit, f32 frame, f32 rotation.

**Tile word:** bits 0-18 tile index (0 = empty), bit 28 mirror (left-right), bit 29 flip (up-down), bit 30 rotate 90 degrees clockwise [BS].

**Tile data:** row by row. Before 2024.2: columns x rows u32 words. From 2024.2, run-length coded. Read a byte n:

- n >= 128: read one u32 and repeat it `(n and 127) + 1` times.
- n < 128: read n u32 words as they are.

Stop at columns x rows words. An extra run (byte 0x81 and word 0xFFFFFFFF) can follow; ignore it. From 2024.4 the data is padded to 4 bytes.

---

## 6. Code chunks

A **YYC game has no bytecode**: CODE, VARI and FUNC have length 0 (bc16 and older) or are absent (bc17). Detect this and stop with a clear message.

### 6.1 SCPT, GLOB, GMEN

- **SCPT:** pointer list of {str name, i32 CODE id}. In 2.3+, if bit 31 is set and the value is not -1, the script is a constructor; the id is the low 31 bits.
- **GLOB:** simple list of i32 CODE ids. Run them at global scope, in order, before the first room. In 2.3+ they declare functions, so they are required.
- **GMEN:** same shape, for game end.

### 6.2 CODE (pointer list)

bc14 and older: str name, u32 length, then the bytecode inline.

bc15 and later, 20 bytes:

| Offset | Type | Meaning |
|---|---|---|
| 0 | str | name |
| 4 | u32 | bytecode length in bytes |
| 8 | u16 | local variable count |
| 10 | u16 | argument count; bit 15 is a flag, mask it off |
| 12 | i32 | bytecode address **relative to this field** (field file offset + value) |
| 16 | u32 | start offset inside the bytecode |

**2.3+ child functions:** a function inside a script or event has its own CODE entry. It shares the parent's bytecode address and length and has a non-zero start offset. Start there. The parent jumps over the child body.

Branches use the shared bytecode block, so keep one program counter base per block.

### 6.3 VARI

bc14 and older: 12-byte entries (str name, u32 occurrences, ptr first address) to the end of the chunk. No header.

bc15 and later: header of 3 x u32 (variable count 1, variable count 2, largest local count), then 20-byte entries to the end of the chunk:

| Offset | Type | Meaning |
|---|---|---|
| 0 | str | name |
| 4 | i32 | instance type (section 7.4) |
| 8 | i32 | variable id. -6 = built-in |
| 12 | u32 | occurrences |
| 16 | i32 | file address of the first use, -1 = never used |

Ids: global and instance variables share one id pool. Locals have their own pool. In bc15/16 a local id is its slot number. In bc17 with 2.3+ it is **not**: map ids to slots yourself [BS]. More than one entry can have the same id.

**Simple safe choice:** ignore the file ids. Intern variable names, and key every variable by name within its scope.

### 6.4 FUNC

bc14 and older: 12-byte entries (str name, u32 occurrences, ptr first address) to the end.

bc15 and later: simple list of the same 12-byte entry (address -1 = unused). Then a simple list of code locals: {u32 count, str code name, count x {u32 index, str local name}}. In 2.3+ this index is a string id, not a slot. **GM 2024.8 removed the code locals list.** Check for remaining bytes.

Resolve a function by name: first your built-in table, then CODE. User functions use the CODE name in 2.3+ (prefix `gml_Script_`; script body code uses `gml_GlobalScript_`). Before 2.3 the FUNC name is the script name in SCPT, and CODE is `gml_Script_` + name (this last mapping is from general knowledge, UNCONFIRMED; use SCPT to get the CODE id).

### 6.5 Reference chains (linking)

Each instruction that names a variable or function has a u32 operand. In the file it holds a link to the next use, not the variable.

| Bits of operand | Meaning |
|---|---|
| 0-26 | distance **in bytes** to the next use. In the last use: STRG index of the name |
| 27-31 | variable reference type (section 7.5), as the top bits of the high byte |

Method: `a = first address; repeat occurrences times: patch at a; a = a + distance`.

| | First address points to |
|---|---|
| VARI, all versions | the **instruction word**; the operand is at +4 |
| FUNC before 2.3 | the instruction word; the operand is at +4 |
| FUNC from 2.3 | the **operand** itself |

- Read the distance before you overwrite the operand. Do not follow the link of the last use.
- Extended opcode -11 (function references): the high byte holds the asset type, so only the low **24** bits are the distance.
- In 2.3+ the chains also go through `push.i` instructions. A `push.i` in a **FUNC** chain pushes a function. A `push.i` in a **VARI** chain pushes a variable hash.
- bc13/14: bit 30 of a variable operand marks an old `globalvar` [BS].
- DISAGREE: [TOM] says the distance is in 4-byte blocks with 24 bits. [UMT] and [BS] use bytes. Use bytes. [UMT] masks 27 bits; [BS] uses 24 bits for the pushref case only.

After linking, store your own index in a side table or decoded instruction. Do not lose the reference type.

---

## 7. Instruction encoding (bc15, 16, 17)

### 7.1 Word layout

| Bits | Meaning |
|---|---|
| 31-24 | opcode |
| 23-20 | type 2 |
| 19-16 | type 1 |
| 15-0 | extra: i16 value, instance type, argument count, or dup size. For `cmp`, bits 15-8 = comparison kind |

Then an operand of 0, 4 or 8 bytes. All branch distances count 4-byte words.

| Instruction | Operand bytes |
|---|---|
| push forms, type 1 Double or Int64 | 8 |
| push forms, type 1 Int32, Float, Bool, String, Variable | 4 |
| push forms, type 1 Int16; `pushi` | 0 (value in extra) |
| `pop` | 4; **0 if type 1 is Int16** (swap form) |
| `call` | 4 |
| extended (0xFF) | 4 if type 1 is Int32, else 0 |
| all others | 0 |

### 7.2 Opcodes

| Hex | Name | Hex | Name | Hex | Name |
|---|---|---|---|---|---|
| 07 | conv | 11 | neg | 9E | popz |
| 08 | mul | 12 | not | B6 | b |
| 09 | div (`/`) | 13 | shl | B7 | bt |
| 0A | rem (GML **`div`**) | 14 | shr | B8 | bf |
| 0B | mod (`%`) | 15 | cmp | BA | pushenv |
| 0C | add | 45 | pop | BB | popenv |
| 0D | sub | 84 | pushi | C0 | push |
| 0E | and | 86 | dup | C1 | pushloc |
| 0F | or | 99 | callv (2.3+) | C2 | pushglb |
| 10 | xor | 9C | ret | C3 | pushbltn |
| | | 9D | exit | D9 | call |
| | | | | FF | extended (break) |

**Name trap:** opcode 0A is called "rem" but does the GML `div` operator (integer division).

bc13/14 to bc15 opcode map:

| Old | New |
|---|---|
| 03-10 | 07-14 (add 4) |
| 11-16 | `cmp`, kind = old - 0x10 |
| 41 | 45 |
| 82 | 86 |
| 9D, 9E, 9F | 9C, 9D, 9E |
| B7, B8, B9 | B6, B7, B8 |
| BB, BC | BA, BB |
| C0 | the only push; with type Int16 it equals `pushi` |
| DA | D9 |

### 7.3 Type codes and stack size

| Code | Type | Bytes on stack |
|---|---|---|
| 0 | Double | 8 |
| 1 | Float | 4 |
| 2 | Int32 | 4 |
| 3 | Int64 | 8 |
| 4 | Bool | 4 |
| 5 | Variable (a full typed value) | **16** |
| 6 | String | 4 |
| 7 | Instance (obsolete) | - |
| 15 | Int16 | pushes a 4-byte Int32 |

Codes 8 delete, 9 undefined, 10 unsigned int exist in the list but are not expected.

**The byte sizes matter.** `dup` counts bytes, and the compiler mixes 4-byte and 16-byte items. If you use one slot per value, store the byte size (or the type code) in each slot and turn byte counts into slot counts.

### 7.4 Comparison kinds and instance types

Comparison: 1 `<`, 2 `<=`, 3 `==`, 4 `!=`, 5 `>=`, 6 `>`.

| Value | Instance type | Value | Instance type |
|---|---|---|---|
| >= 0 | object index (or unused) | -6 | built-in |
| -1 | self | -7 | local |
| -2 | other | -9 | stacktop: the real instance is a Variable on the stack |
| -3 | all | -15 | argument (2.3+) |
| -4 | noone | -16 | static (2.3+) |
| -5 | global | | |

An instance number of 100000 or more on the stack is an instance id. Lower non-negative numbers are object indexes.

### 7.5 Variable reference types (high byte of operand)

| Value | Name | Meaning |
|---|---|---|
| 0x00 | array | index and instance are on the stack |
| 0x80 | stacktop | instance is on the stack |
| 0xA0 | normal | instance type is in `extra` |
| 0xE0 | room instance | `extra` + 100000 = instance id |
| 0x10 | multi-push (2.3+) | get a sub-array, for a read chain |
| 0x90 | multi-push-pop (2.3+) | get a sub-array, for a write chain |

---

## 8. Stack behaviour

Notation: `before -> after`, top of stack on the **right**.

### 8.1 Arithmetic, logic, compare, conv

- Binary: `left right -> result`. Result = left op right. **Type 1 is the right (top) value, type 2 is the left value.** The compiler evaluates left first.
- Unary `neg`, `not`: `a -> result`, type 1 = type. `not.b` is logical. `not` on integers is bitwise.
- `conv`: `a -> a'`, **from type 1 to type 2**.
- `cmp`: result is Bool.

Result type [UA]. Give each side a rank: Variable 2; Double and Int64 1; Int32, Bool, String 0. The higher rank wins. On equal rank, the smaller type code wins. Exceptions:

- `cmp` gives Bool.
- `/`, `-`, `mod`, and, or, xor, shifts with a String side give Double.

DISAGREE: [BS] marks the result with type 2 only. The [UA] rule matches what the compiler expects for later `conv` and `dup`, so use it.

Conversions the compiler inserts [UA]:

| Operator | Conversion before it |
|---|---|
| `+ - * div mod` | Bool to Int32 |
| `/` | anything except Double and Variable to Double |
| `&& \|\| ^^`, `!` | to Bool |
| `<< >>` | to Int64 |
| `& \| ^` | Variable and Double to Int64; Bool and String to Int32 |
| `~` | Variable and Double to Int64 (older versions may use Int32) |

`&&` and `||` short-circuit with branches in normal files; `^^` uses `xor.b`.

Constants: a whole number that fits 16 bits uses `pushi`; 32 bits uses `push.i`; larger uses `push.l`; a fraction uses `push.d`. So `1.0` becomes an integer.

### 8.2 Push

| Form | Effect |
|---|---|
| `push` constant | `-> value` |
| `push.s` | `-> string`; operand = STRG index |
| `push.v` normal | `-> value` from the instance in `extra` |
| `push.v` normal, extra -9 (2.3+) | `inst -> value`; inst is a Variable |
| `push.v` stacktop | `inst -> value` |
| `push.v` array | `inst index -> value` |
| `pushloc`, `pushglb`, `pushbltn` | same as `push.v` for local, global, built-in |

**Instance on the stack:** normally an Int32. In 2.3+ it can be the Int32 **-9**; then pop **one more** item, a Variable that holds the real instance, struct or object:

- stacktop: `[ref] -9 -> value`
- array: `[ref] -9 index -> value`

Built-in variables such as `x` are normally read with `push.v self.x`. Only built-in globals (`room`, `score`) use `pushbltn`.

### 8.3 Pop (store)

`pop.v.T`: type 1 = destination, type 2 = type of the value on the stack.

| Form | Stack |
|---|---|
| normal | `value ->` |
| stacktop, type 1 = Variable | `value inst ->` |
| array, type 1 = Variable | `value inst index ->` |
| stacktop, **type 1 = Int32** | `inst value ->` |
| array, **type 1 = Int32** | `inst index value ->` |

Type 1 = Int32 is used for `+=`, `++` and similar. **It only changes the order; it is not a type conversion.** `inst` can again be `[ref] -9`.

[BS] turns stored Int32 values into reals for a normal store. Whether the native runner does this is UNCONFIRMED. Keep Int64 as Int64.

**Swap form, type 1 = Int16** (before 2.3, for `a.b++` and `a[i]++` used as a value):

| extra | Before -> after |
|---|---|
| 5 | `inst v1 v2 -> v2 inst v1` |
| 6 | `inst index v1 v2 -> v2 inst index v1` |

This moves the saved result below the values that the store needs.

### 8.4 Arrays before 2.3

A 2D index becomes one number: **`row * 32000 + column`**. The compiler emits: row, conv to Int32, extended -1, push 32000, `mul.i.i`, column, conv to Int32, extended -1, `add.i.i`. A 1D index is row 0. So `a[1,5]` and index 32005 are the same item. GML before 2.3 also has an array **height** (rows) and a length for each row.

### 8.5 Arrays from 2.3

`a[i]` alone still uses the array reference form. `a[i][j]...` uses chains:

1. `inst i` then `push.v` with type 0x10 (read) or 0x90 (write) `->` array reference of `a[i]`
2. for each middle index: `ref k`, extended -4 `->` sub-array reference
3. last index: extended -2 (read) or -3 (write)

In [BS], `pushloc`/`pushglb`/`pushbltn` with 0x10/0x90 push the whole array and pop nothing.

For writes (0x90), missing sub-arrays are created. In 2.3+ `a[i, j]` means `a[i][j]`. New items between the old end and a new index become 0 (UNCONFIRMED here; check the manual page for arrays).

### 8.6 Dup

**Normal** (bit 15 of extra clear): copy the top `(n + 1) x size(type 1)` bytes, order kept. n = low byte (bc16 and older), low 15 bits (bc17, [BS]).

| Common code | Copies |
|---|---|
| `dup.v 0` | one value |
| `dup.i 0` | instance number |
| `dup.i 1` or `dup.l 0` | instance and index (8 bytes) |
| `dup.i 4` | Variable + one Int32 (20 bytes) |
| `dup.i 5` | Variable + two Int32 (24 bytes) |

**Swap** (2.3+, bit 15 set). Bits 0-10 = top size T, bits 11-14 = bottom size B, in units of type 1. The top T units move **below** the next B units: `bottom top -> top bottom`. Nothing is copied. If T is 0 it does nothing.

Example: `dup.i 4 6` turns `inst index v1 v2` into `v2 inst index v1`.

**Swap with type Int16** (`dup.e`, 2024.14.4+): the unit is Variable (16 bytes) and the two fields **trade places**: bits 11-14 = top size, bits 0-10 = bottom size [UA]. DISAGREE: [BS] has no special case. Use [UA].

[UA] reads the low field as 7 or 8 bits, [BS] as 11 bits. Real values are small, so both give the same result.

### 8.7 Branches

Target = address of **this** instruction + signed 23-bit value (bits 0-22) x 4. Bit 23 is a separate flag: mask it off, then sign-extend from bit 22. bc14 uses a signed 24-bit value. A target equal to the code length means return.

- `b`: always.
- `bt`, `bf`: `cond ->`, jump if true / false. The value is a Bool or an Int32.

`repeat` keeps its counter on the stack: dup, compare `<= 0`, `bt` to end, body, push 1, `sub.i.i`, dup, [conv to Bool in some versions], `bt` to body, `popz.i`. `switch` keeps its value on the stack: per case `dup`, push case value, `cmp ==`, `bt`; then `popz` at the end.

### 8.8 With loops

`pushenv` : `target ->`. Target is Int32; if it is -9, pop one more Variable [UA, BS].

1. Save the current self and other.
2. Collect the matching instances: object index (including child objects), instance id, -1 self, -2 other, -3 all, -4 none, or a struct.
3. If none, jump to the branch target, which is the matching `popenv`. That `popenv` must then do nothing except clean up.
4. Else other = old self, self = first instance. Continue.

`popenv`: if instances remain, set self to the next one and jump back to the target (the loop body start). Else restore self and other and continue with the next instruction.

`popenv` with low 24 bits **0xF00000**: leave the loop at once. Drop the saved state, restore self and other, no jump. Used for `break`, `return`, `exit` inside `with`.

Skip instances that were destroyed or deactivated during the loop. Take a snapshot at the start; instances created inside the loop are not visited.

Iteration order in [BS]: `all` forward; an object target with more than two instances in reverse. This is one project's finding about the native runner. The manual says instance order is not guaranteed.

### 8.9 Calls

`call.i`, extra = argument count: `argN-1 ... arg1 arg0 -> result`. All are Variables. Arg0 is on top.

The compiler pushes arguments in reverse, so **the last argument is evaluated first** [UA]. The manual agrees: VM right to left, YYC left to right [MAN].

`callv.v` (2.3+), extra = argument count: `argN-1 ... arg0 inst func -> result`. Func is on top. Inst becomes self unless func is a method with its own bound self.

`ret.v`: `value -> `(leaves the function; caller receives value). `exit.i`: leaves with no value. Function without a return value: **undefined** [MAN]; before 2.3.1 it was 0 [BS]. `popz`: `a ->`.

On return, throw away everything the function left on the stack.

User function frame: `argument0`-`argument15` are named built-ins; higher ones use the `argument` array. Missing arguments are undefined [MAN]. Locals start undefined. A plain script function gets the caller's self and other.

### 8.10 Extended opcodes (0xFF)

`extra` = i16 number. In bc16 and older, 0xFF is only a marker; ignore it (index check -1 may still be applied).

| No. | Name | Stack | Meaning |
|---|---|---|---|
| -1 | chkindex | `i -> i` | error if i < 0 or i >= 32000 |
| -2 | pushaf | `ref i -> value` | read array item |
| -3 | popaf | `value ref i ->` | write array item |
| -4 | pushac | `ref i -> ref2` | go into a sub-array |
| -5 | setowner | `id ->` | current array owner id, for copy-on-write |
| -6 | isstaticok | `-> bool` | true if this function's static block already ran |
| -7 | setstatic | `->` | mark the static block as done |
| -8 | savearef | no change | save array reference (see note) |
| -9 | restorearef | no change | restore array reference |
| -10 | isnullish | `v -> v bool` | true if v is undefined or pointer_null (2.3.7+) |
| -11 | pushref | `-> v` | push an asset or function reference; 4-byte operand (2023.8+) |

- **isnullish keeps the value.** A [UA] comment says it pops. But the [UA] compiler emits: value, -10, `bf` end, `popz.v`, right side. This only balances if the value stays. [UMT] and [BS] agree.
- **savearef/restorearef** appear in `a[i][j] += x`: `ref i`, `dup.i 4`, -8, -2, x, op, -9, `dup.i 4 5` (swap), -3. The swap already puts the value under `ref i`, so with a normal stack both can do nothing. This follows [BS].
- **setowner:** if copy-on-write is off in OPTN, treat arrays as references. If on: when a write goes to an array with a different owner id, copy it first. The exact native rule is UNCONFIRMED.

**pushref operand:** high byte = type, low 24 bits = index. For a script type the low bits are a FUNC chain and give a function; for all others, the asset index.

| Type | From 2024.4 | 2023.8 to 2024.3 |
|---|---|---|
| 0 | object | object |
| 1 | sprite | sprite |
| 2 | sound | sound |
| 3 | room | room |
| 4 | path | background |
| 5 | script | path |
| 6 | font | script |
| 7 | timeline | font |
| 8 | shader | timeline |
| 9 | sequence | - |
| 10 | animation curve | shader |
| 11 | particle system | sequence |
| 12 | tilemap ([BS] only) | animation curve |
| 13 | tileset | particle system |
| 14 | room instance | room instance |
| 15 | particle instance ([BS] only) | - |

Before 2023.8 an asset name in code is a plain integer.

### 8.11 Compiler patterns in 2.3+

These internal functions are called by name through FUNC. Your runtime must provide them.

| Function | Use |
|---|---|
| `@@This@@`, `@@Other@@`, `@@Global@@` | return self, other, global |
| `@@GetInstance@@` | 1 argument: turn an object or id into one instance |
| `@@NewGMLArray@@` | array literal; arguments are the items |
| `@@NewGMLObject@@` | `new`: arg0 = constructor, then its arguments. Returns the struct |
| `@@NullObject@@` | "no bound self", for constructors |
| `@@CopyStatic@@` | constructor inheritance: 1 argument, the parent function |
| `@@SetStatic@@` | start of a constructor, some versions |
| `@@try_hook@@` | arg0 = **catch** address, arg1 = **finally** address |
| `@@try_unhook@@` | remove the newest handler |
| `@@finish_catch@@`, `@@finish_finally@@` | end of catch / finally |
| `@@throw@@` | throw a value |
| `@@string@@` | template strings (behaviour not read; UNCONFIRMED) |
| `method` | arg0 = self to bind, arg1 = function |
| `static_get` | for `FunctionName.static_variable` |

`@@...@@` calls that return nothing useful are still followed by `popz.v`, so always push a result.

- **Function declaration:** `b` over the body; body; `exit`; then `push.i` function, `conv.i.v`, self to bind (`pushi -1` or -16, `conv.i.v`; or `@@NullObject@@()`), `call method 2`. If it has a name, `dup.v 0` and a store to self. At global scope, "self" is the global object.
- **Struct literal:** compiled as a hidden constructor and `@@NewGMLObject@@`.
- **Method call** `a.f(x)`: `a`, arguments, swap (`dup.v N 1`), `dup.v 0`, `push.v` with extra -9, `callv.v N`.
- **Static block:** -6, `bt` over it, block, -7. In older versions -7 comes before the block.
- **Try:** `push.i` finally address, conv, `push.i` catch address, conv, `call @@try_hook@@ 2`, `popz`. Addresses are byte offsets in the code block; -1 = no catch. On an exception: cut the stack to the depth at the hook, push the exception value as a Variable, jump to the catch address. The catch code stores it with `pop.v.v local`, then calls unhook. With no catch, jump to the finally address.
- **Return inside loops or try:** the value goes to a local named `$$$$temp$$$$`, the stack is cleaned, then the value is pushed again. Treat it as a normal local.

### 8.12 What differs between bytecode versions

| | bc14 | bc15 | bc16 | bc17 before 2.3 | bc17, 2.3+ |
|---|---|---|---|---|---|
| Opcode numbers | old | new | new | new | new + 99 |
| Code location | inline | separate block | separate | separate | separate, shared by child functions |
| VARI | 12 bytes | 20 bytes | 20 | 20 | 20 |
| Room instance pre-create id | no | no | yes | yes | yes |
| LANG chunk | no | no | yes | yes | yes |
| 0xFF | marker | marker | marker | -1 index check; others UNCONFIRMED | all |
| FUNC first address | instruction | instruction | instruction | instruction | operand |
| Swap | `pop` swap | `pop` swap | `pop` swap | `pop` swap | `dup` swap |

bc16 and bc15 instructions are the same as far as the sources show.

---

## 9. Semantics

### 9.1 Truth

| Value | True when | Source |
|---|---|---|
| real | **> 0.5** | [MAN], [BS] |
| Int32, Int64 | > 0 | [BS] |
| bool | not 0 | [BS] |
| undefined | never | [BS] |
| string | not empty | [BS]; UNCONFIRMED for native (it may be an error) |
| array | never | [BS]; UNCONFIRMED |
| struct, method | always | [BS] |

### 9.2 Comparison

- Epsilon default is **0.00001**. `math_set_epsilon` changes it. It applies to all six comparisons and to `sqrt` [MAN].
- In [BS]: if |a - b| <= epsilon, the numbers are equal. So `<` is false and `<=` is true for them. Exact edge handling (`<=` or `<`) UNCONFIRMED.
- Two Int32/Int64 values: compare exactly (UNCONFIRMED for native, but gives the same result).
- Strings: byte order, case sensitive.
- String against number: [BS] parses a number at the start of the string, else not equal. Official notes for 2024.8+ say this behaviour changed and has a "Legacy Number Conversion" option.
- undefined equals only undefined. Arrays, structs and methods compare by identity.

### 9.3 Conversion

| Conversion | Rule |
|---|---|
| real to Int32, Int64 | cut toward zero |
| Int64 to Int32 | keep the low 32 bits |
| real to string | whole number: no decimals. Else **2 decimals** [MAN] |
| real to bool | > 0.5 |
| string to real | numeric text. For other text native raises an error (UNCONFIRMED); [BS] gives a value |
| `round` | half to even [BS] |

Reals out of integer range: UNCONFIRMED. All GML reals are 64-bit doubles [MAN]. [BS] stores some instance fields (x, y, speed) as 32-bit floats.

### 9.4 Operators

| Operator | Rule |
|---|---|
| string + string | join [MAN] |
| string + number | **error** [MAN]. DISAGREE: [BS] converts to a number |
| `+ - *` | Int32 with Int32 stays Int32; Int64 with Int64 stays Int64; else double |
| string `*` number | [BS] repeats the string. UNCONFIRMED |
| `/` | double. Real / 0 = infinity, no error [MAN] |
| `/`, both integers | [MAN]: integer division, and an error for zero (`int64(5) / int64(2)` = 2). DISAGREE: [BS] always gives a double. Constants are converted to Double first, so this only matters for integer-typed variables |
| `div` | convert both to integers, then divide, cut toward zero. Zero = error [MAN]. The manual warns that a right side below 1 is an error, because it becomes 0 |
| `mod`, `%` | remainder with the sign of the left side. Zero = error [BS] |
| `& \| ^ ~ << >>` | 64-bit when the operands are Int64 (the compiler converts to Int64) [UA]. DISAGREE: [BS] uses 32-bit. Use 64-bit |

Shift counts of 64 or more, and negative counts: UNCONFIRMED.

### 9.5 Order of evaluation

- Binary operators: left, then right [UA].
- Call arguments: **last to first** in the VM [UA, MAN].
- Assignment `a[i] = v`: the value first, then the instance, then the index [UA].
- `a[i] += v`: instance and index first, then read, then v, then store [UA].

---

## 10. Event order

### 10.1 Game and room start

Official order when a room starts [MAN]:

1. For each instance, in the room's instance creation order: pre-create (object variables), **Create** event, instance creation code.
2. Game Start event (first room only).
3. Room creation code.
4. Room Start event.

Notes:

- Before all this, run GLOB code.
- [BS] first makes **all** instances, then runs their events. So a Create event can see later instances.
- [BS] runs, per instance: pre-create event, instance pre-create code, Create event, instance creation code.
- DISAGREE: [BS] runs the room creation code **before** Game Start. The manual puts it after. Follow the manual and test.
- Persistent instances that come from another room do not get Create again. They are placed after the room's own instances.
- A room change happens after the current step ends, not in the middle of an event. In [BS], after `room_goto`, remaining step and draw events are skipped for non-persistent instances. Then Room End, then the new room starts.
- Persistent rooms that are entered again run no Create or creation code.

### 10.2 One frame

| Step | Official [MAN] | [BS] detail |
|---|---|---|
| 1 | | save xprevious, yprevious |
| 2 | | advance image_index; Animation End event |
| 3 | | move scrolling backgrounds and layers |
| 4 | **Begin Step** | Begin Step |
| 5 | Timelines, time sources | (timelines come after keyboard in [BS]) |
| 6 | **Alarms** | per alarm number: count down, fire at 0, then set -1 |
| 7 | (not in the list) | keyboard, key press, key release, mouse |
| 8 | **Step** | Step |
| 9 | Movement and paths | friction, gravity, path (Path End event), then x += hspeed, y += vspeed |
| 10 | | outside room, view events, async events |
| 11 | **Collision** | Collision |
| 12 | **End Step** | End Step |
| 13 | | particles, view following, delete destroyed instances |
| 14 | **Draw** | below |

- The place of keyboard and mouse events comes only from [BS].
- [BS] notes that newer versions (at least 2024) send Animation End **between Step and movement**.
- An alarm set to 0 or below does not count. An alarm fires in the step when it reaches 0.
- All instances finish one event before the next event starts. Instances created during an event do not get that same event in that pass.
- Instance order in one event is not guaranteed [MAN]. [BS] uses creation order for most events and groups by object for some.

**Collision** [MAN, BS]: if either instance is solid, both go back to their previous position before the event. In [BS], after the event of a solid pair, both also move by hspeed and vspeed again. "Collision compatibility mode" changes this for GameMaker 2022+ projects. For each pair only the most specific matching event runs. [BS] processes objects by object index, then others by object index and instance id.

### 10.3 Draw

Order [MAN]: Pre-Draw, then **for each view** Draw Begin, Draw, Draw End, then Post-Draw, Draw GUI Begin, Draw GUI, Draw GUI End. (The per-view repeat is how views work in general; the manual page read here lists only the order.)

- **Highest depth first**, lowest depth last (on top) [MAN].
- Same depth in [BS]: GameMaker 2 uses layer order, then element order. GameMaker 1 draws tiles before instances, then older instances before newer.
- GameMaker 1: backgrounds first; foreground backgrounds last.
- An object with **no Draw event** draws its own sprite (`draw_self`). An object with a Draw event draws only what the event draws.
- An invisible instance gets no draw events [BS].

---

## 11. What current GameMaker produces

As of 2026-12. Official pages unless marked.

| Question | Answer | Status |
|---|---|---|
| Newest version seen | LTS 2026.1.1 (GMS2 runtime 30); beta 2026.100.0 | documented |
| Does the VM option still exist? | **Yes.** It is now named "GMS2 VM", next to "GMS2 YYC" | documented |
| VM for Windows **packages**, or only test runs? | Packages too. The manual lists zip and installer builds for Windows VM. The command line tool uses VM by default | documented |
| Extra tools for Windows VM? | None. YYC needs Visual Studio | documented |
| Can the free tier export it? | **Yes, for non-commercial use.** The free version has the same IDE and runtimes as Professional and builds for all non-console platforms. No time limit, watermark or splash screen | documented. No page says "free + VM" in one sentence, but the pages list no VM limit |
| Commercial use | Needs a Professional licence ($99.99 on the page read) | documented |
| Bytecode version number | **17** | from [UMT] (community), not official. No 2026 file was checked: UNCONFIRMED for 2026 |
| Does the format still change? | Yes. [UMT] has a check for 2026.1 (OBJT "managed" field removed) | community |
| Future of this format | The GMS2 runtime is feature complete. It gets SDK updates and critical fixes until at least Q1 2028 | documented |
| New runtime (GMRT) | Beta. Separate from the GMS2 runtime. It also has a "VM" mode, but its file and code formats are not known to be the same | format unknown |

Unknown: the official data file format. GameMaker does not document data.win.

**For our test files:** make a small project in the free version, choose Windows, "GMS2 VM", and package as zip. `data.win` is in the zip next to the executable (file name from general knowledge). Choose **GMS2 VM**, not GMRT and not YYC. This gives legal test files where we know the source.

---

## 12. Main risks, in order

1. Version detection. A wrong version moves fields. Check every pointer against its chunk, and check record sizes by pointer distance.
2. Byte counting in `dup` (4-byte and 16-byte items).
3. Result types after arithmetic (8.1), because `dup` and `popz` depend on them.
4. `pop` with type 1 = Int32 (order), and the -9 extra item.
5. Copy-on-write arrays: exact native rule not known.
6. Integer types against doubles in `/`, and 32-bit against 64-bit bit operations.
7. String and number mixing, which changed around 2024.8.
8. Room creation code before or after Game Start; Animation End position.

## 13. Not covered

SOND, AUDO, AGRP, FONT, PATH, SHDR, TMLN, SEQN, ACRV, EXTN, TAGS, FEDS, PSEM, PSYS, UILR, EMBI. Read those in the sources when needed. FONT and AGRP changed in 2024.14.

---

## 14. Sources

Community tools and notes:

- https://github.com/UnderminersTeam/UndertaleModTool (UndertaleModLib: Models, UndertaleChunks.cs, UndertaleLists.cs, UndertaleIO.cs, Util/QoiConverter.cs, Util/GMImage.cs)
- https://github.com/UnderminersTeam/UndertaleModTool/wiki (pages: Bytecode 17, bytecode version differences, changes in GameMaker Studio 2, corrections for GameMaker Studio 1.4, YYC games)
- https://github.com/UnderminersTeam/Underanalyzer (VMData.cs, VMConstants.cs, VMDataTypeExtensions.cs, Decompiler/AST/BlockSimulator.cs, Compiler/Bytecode/BytecodeContext.cs, Compiler/Nodes)
- https://github.com/ButterscotchRunner/Butterscotch (src/vm.c, vm.h, rvalue.h, runner.c, collision.h, vm_builtins.c)
- https://tomat.dev/undertale/unpacking-corrected
- https://tomat.dev/undertale/decompilation-corrected
- https://web.archive.org/web/20201230212259/https://github.com/donkeybonks/acolyte/wiki/Bytecode

Not available: https://pcy.ulyssis.be/undertale/ did not answer (the tomat.dev pages are copies of this material). A GitHub query for OpenGM-Developers returned no public repositories.

Official:

- https://manual.gamemaker.io/lts/en/The_Asset_Editors/Object_Properties/Event_Order.htm
- https://manual.gamemaker.io/monthly/en/GameMaker_Language/GML_Overview/Data_Types.htm
- https://manual.gamemaker.io/monthly/en/GameMaker_Language/GML_Overview/Expressions_And_Operators.htm
- https://manual.gamemaker.io/monthly/en/GameMaker_Language/GML_Overview/Script_Functions.htm
- https://manual.gamemaker.io/monthly/en/GameMaker_Language/GML_Reference/Maths_And_Numbers/Number_Functions/math_set_epsilon.htm
- https://manual.gamemaker.io/monthly/en/GameMaker_Language/GML_Reference/Strings/string.htm
- https://manual.gamemaker.io/monthly/en/Introduction/Compiling.htm
- https://manual.gamemaker.io/monthly/en/Settings/YoYo_Compiler.htm
- https://manual.gamemaker.io/monthly/en/Settings/Building_via_Command_Line.htm
- https://gamemaker.io/en/get
- https://gamemaker.io/en/help/articles/gamemaker-free-version
- https://gamemaker.io/en/help/articles/setting-up-for-windows
- https://gamemaker.io/en/blog/update-spring-2026
- https://releases.gamemaker.io/release-notes/2026/0
- https://releases.gamemaker.io/release-notes/2026/1.html
- https://releases.gamemaker.io/release-notes/2026/100
- https://releases.gamemaker.io/release-notes/2026/LTS22to26.html
- https://releases.gamemaker.io/release-notes/2026/GMRT_MS_22
