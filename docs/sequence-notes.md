# Sequences and animation curves: file layouts, playback and choices

Written 2026-12-23, in our own words, from public sources. No code was copied.
**Nothing here was checked against a real game file.** Test a real GameMaker export with a sequence before trusting it.

| Tag | Meaning | Weight |
|---|---|---|
| [UMT] | UndertaleModTool data model (GPL-3.0): `UndertaleSequence`, `UndertaleAnimationCurve`, `UndertaleChunks`, `UndertaleRoom` | Strong for layouts |
| [H5] | GameMaker's own HTML5 runner, published by YoYo Games: `yySequence.js`, `yyAnimCurve.js`, `yyRoom.js`, `Function_Layers.js`, `_GameMaker.js` | Strong for behaviour, but the native runner can differ |
| [MAN] | Official manual | Official |
| [US] | Our choice or guess | None |

`str`, `bool32`, `ptr`, `f32` are as in format-notes.md. "Simple list" = u32 count, then the items without pointers.
[UMT] and [H5] were read through a tool that summarises pages, so a detail marked with one of them can still be a misreading.

## 1. ACRV: animation curves (2.3+)

Chunk: zeros up to a multiple of 4, u32 version = 1, then a pointer list of curves. [UMT]

| Curve | Channel | Point |
|---|---|---|
| str name (not in a curve inside a key) | str name | f32 x |
| u32 graph type, unused | u32 type: 0 linear, 1 smooth, 2 Bezier | f32 value |
| simple list of channels | u32 iterations | from 2.3.1: f32 x, y of the handle before; f32 x, y of the handle after |
| | simple list of points | in 2.3.0: one u32 = 0 instead (12 bytes a point, not 24) |

### 1.1 Telling the layouts apart [US]

The version in the file is not enough (format-notes.md 2.3). We read an entry with each layout and take the first one that uses all the space up to the next entry (less than 16 bytes left), otherwise the first that fits without an impossible value. The same is done for sequences.

### 1.2 Value of a channel at x [H5]

- x is limited to 0..1. Before the first point: the first value. After the last: the last.
- **Linear:** straight lines.
- **Smooth:** centripetal Catmull-Rom, by the pyramid of Barry and Goldman. Knot step = square root of the distance (0.1 for points that coincide); the first and last points count twice. Before this, values are moved to start at 0 and, if their range is more than 1, divided by it. Each part is cut into `iterations` straight pieces of equal knot time. x is kept inside the part.
- **Bezier:** handles are relative to their point. Each part is cut into 2 x `iterations` straight pieces of equal curve time.
- We find the right piece by halving and keep no table, so a curve costs only its points. A curve whose x runs backwards can give another value than GameMaker.

## 2. SEQN: sequences (2.3+)

Chunk: may be empty. Otherwise as ACRV: zeros to a multiple of 4, u32 version = 1, pointer list. [UMT]

### 2.1 Sequence [UMT]

| Order | Type | Meaning |
|---|---|---|
| 1 | str | name |
| 2 | u32 | 0 once, 1 loop, 2 back and forth |
| 3 | f32 | playback speed |
| 4 | u32 | speed unit: 0 frames per second, 1 frames per game frame |
| 5 | f32 | length in frames |
| 6, 7 | i32 | origin x, y |
| 8 | f32 | volume |
| 9, 10 | f32 | width, height: only from 2024.13 |
| 11 | list of keys | broadcast messages. Value: simple list of str |
| 12 | list of tracks | section 2.2, no pointers |
| 13 | list | {i32 id, str function}: event functions |
| 14 | list of keys | moments. Value: simple list of str, taken as function names |

UNCONFIRMED: what the ids in 13 mean. We skip that list, so events set in the editor do not run. Events that a script sets do (section 4).

### 2.2 Track [UMT]

| Order | Type | Meaning |
|---|---|---|
| 1 | str | kind, for example `GMGraphicTrack` |
| 2 | str | name |
| 3 | i32 | property: 5 gain, 6 pitch, 7 falloff, 8 rotation, 9 blend add, 10 blend multiply, 12 mask, 13 subject, 14 position, 15 scale, 16 origin, 17 image speed, 18 image index, 20 frame size, 21 to 23 character, line and paragraph spacing; 0 = none. [H5] goes on to 48 |
| 4 | u32 | bit 0: children ignore the origin |
| 5 | bool32 | creation track |
| 6, 7, 8 | u32 | number of tags, owned curves, sub-tracks |
| 9 | i32 each | tags. In [H5] a tag can hide or disable a track. UNCONFIRMED how that looks in the file, so we skip them |
| 10 | each | str `GMAnimCurve`, then a curve with its name |
| 11 | each | sub-tracks, the same way |
| 12 | | keys, depending on the kind. Group and ClipMask tracks have none |

### 2.3 Keys [UMT]

Zeros to a multiple of 4. Real, Colour and AudioEffect tracks: u32 interpolation (0 none, 1 linear). Then a simple list of keys:
f32 time, f32 length, bool32 stretch, bool32 disabled, simple list of {i32 channel, value}.

| Kind (`GM...Track`) | Value |
|---|---|
| Graphic, Instance, Sequence, Particle | i32 asset number (sprite, object, sequence, particle system) |
| Audio | i32 sound, u32 0, i32 1 = loop |
| Real, AudioEffect | f32 value, then a curve reference |
| Colour | u32 colour 0xAABBGGRR, then a curve reference |
| Bool, SpriteFrames | i32 |
| String | str |
| Text (2022.2+) | str text, bool32 wrap, u32 alignment (low byte left to right 0, 1, 2, next byte top to bottom), i32 font. From 2024.14 also i32 wrap mode and i32 origin (0 to 9) |

Curve reference: bool32 inside; if 1, i32 = -1 and a curve without a name; if 0, i32 ACRV number, -1 = none.

### 2.4 Sequences in a room

Asset layer, third pointer: pointer list of 44-byte entries: format-notes.md 5.1. [UMT]
Speed goes to `speedScale` and frame to the head position. [H5] The speed unit there is ignored. [US]

## 3. Playback

### 3.1 The head [H5]

- Every game frame: head += direction x `speedScale` x speed (divided by the game speed for unit 0). The first frame already moves it.
- **Once:** at the length or beyond: head = length, finished. Backwards: at 0 or below: head = 0, finished. The last picture stays.
- **Loop:** head = head mod length. **Back and forth:** mirrored at the ends, and the direction turns.
- Order in a frame: sequence begin step events, begin step, alarms, input, **sequences move**, messages, moments, sequence step events, step, motion, collisions, sequence end step events, end step, draw. [H5]

### 3.2 Values

- A key is on from its time up to, but not including, time + length. A stretched key lasts until the next key, or to the end. The last key is also on at the very end of the sequence. [H5]
- Before the first key: the first value. A key longer than 1 holds its value to time + length (colours: one less). Between keys: a straight line, or the earlier value without interpolation. [H5]
- With a curve, the key's own value is ignored: x = (head - time) / length. The curve channel is the key's channel, at most the last one. Colour curves: channels 0 to 3 are alpha, red, green, blue, each 0..1. [H5]
- A creation track counts only if no other track sets the same property. [H5]

### 3.3 Tracks

- Order: first track first, so later ones cover it; a track before its children. [H5]
- Place of a track: move by position, turn (positive = left), scale, take away the origin; then the same of its parent. The origin of a sprite or an inner sequence is added to the track's own. Children do not feel the origin of their parent, unless the "ignore" bit is set. [H5]
- Colour = (product of multiply + sum of add) x colour of the element, the same for alpha. Gain and pitch multiply, image index adds. [H5]
- Sprite frame: the image index track (kept inside the frames), or the time since the key began at the sprite's own speed. An image speed track replaces that time by the sum of the speeds; for keys longer than 64 frames we add 64 samples. [H5, sampling US]
- **Instances** are made just before the first move of the sequence, one for each key, at the depth of the layer. They follow position, scale, angle, and colour if there is one, are drawn at their place in the sequence, and only while their key is on. They go when the element goes. [H5]
- **Sounds** start when their key begins, stop when it ends, at a pause and at the finish, and start again when the sequence loops. Volume = sequence volume x gains. [H5]

### 3.4 A sequence in a sequence [H5]

Inner head = time since the key began x (inner speed / outer speed), then section 3.1. Our choice: the inner origin does count for the inner tracks.

### 3.5 Messages and moments

- Messages with last head <= time < head fire (backwards: head <= time < last), so one at 0 fires in the first frame. [H5; the exact edges are US]
- For each string: `event_data` = map with `event_type` "sequence event", `element_id`, `message`; then `event_broadcast_message` of sequences, then Other event 76 of all instances. [H5, MAN; the number 76 is in `Globals.js`]
- Moments come after all messages. The function gets the sequence instance as `self` and as its argument. [H5]

## 4. Functions and structs

- Return values for bad elements (-1) and the rules of play, pause, head position and direction: [H5]. `sequence_get` of a missing sequence is an error. [US]
- Sequence instance struct: `headPosition`, `headDirection`, `speedScale` and `sequence` can be written; `paused`, `finished`, `elementID` are for reading; `activeTracks` is always empty.
- Sequence struct: `loopmode`, `playbackSpeed`, `playbackSpeedType`, `length`, `volume`, `xorigin`, `yorigin` can be written, and `event_create`, `event_destroy`, `event_clean_up`, `event_step_begin`, `event_step`, `event_step_end`, `event_broadcast_message` can be set. `tracks` is for reading and has only `name`, `type`, `tracks`, `visible`, `enabled`.
- Curves of the game are read-only: a changed point has no effect. Curves made with `animcurve_create`, `animcurve_channel_new` and `animcurve_point_new` work, but have no Bezier handles (lines instead).

## 5. Simplified or missing

- A slanted picture (uneven scale above a turned track) is drawn without the slant.
- Masks: the subject is drawn whole. Text: only alignment, frame size and line spacing. The text origin (2024.14) and text effects are ignored.
- Missing: particles, audio effects, falloff, nine-slice, `sequence_create`, `sequence_track_new`, `sequence_keyframe_new`, `sequence_get_objects`, the async event, `drawn_by_sequence`, messages in sprites.

## 6. Limits for damaged files [US]

Every count is checked against the bytes left. All sequences and curves together may take 12 times the size of the two chunks. Tracks nest 24 deep, playback 32 levels (an inner sequence counts 4), and an element visits at most 20,000 tracks a frame and keeps at most 256 instances and sounds. A sequence that cannot be read exists, but is empty.
