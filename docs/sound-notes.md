# Sound: file layouts, built-ins and design

Written 2026-12-23. Tags as in format-notes.md: [UMT] UndertaleModTool sources (GPL-3.0, read for facts only, no code copied),
[MAN] the official manual. `src/third_party/stb_vorbis.c` 1.25 is by Sean Barrett: MIT or public domain, text at the end of that file.
**Nothing here was checked against a real game file.** Confidence is that of the source.

## 1. SOND (pointer list) [UMT, strong]

| Offset | Type | Meaning |
|---|---|---|
| 0 | str | name |
| 4 | u32 | flags: 0x1 embedded, 0x2 compressed, 0x64 normal audio system. 0x64 alone = streamed from its own file |
| 8 | str | type, for example `.wav` |
| 12 | str | file |
| 16 | u32 | effects (old system) |
| 20 | f32 | volume |
| 24 | f32 | pitch. Many tools write 0; [UMT] is not sure what it means. We use 0 as 1 |
| 28 | i32 | audio group. Without flag 0x64 this is a preload flag |
| 32 | i32 | place in the AUDO list of that group |
| 36 | f32 | length in seconds, only from GM 2024.6. We detect it by entries at least 40 bytes apart |

- Streamed sounds: [UMT]'s exporter looks for the sound name plus `.ogg`. We try that, then `file`, then `file` plus `.ogg`. Streamed entries still hold an AUDO place; it means nothing.
- Group 0 is the main file. Before 1.0.1250 or so the main file is group 1 [UMT, exact version unknown].

## 2. AGRP and AUDO [UMT, strong]

- **AGRP:** pointer list of {str name}; from 2024.14 also {str path}. We detect the path by entries 8 bytes apart.
- Group N is in `audiogroup<N>.dat`, or at the path. That file is a FORM with an AUDO chunk.
- **AUDO:** pointer list of {u32 length, bytes}, padded to 4. The contents are a whole WAV or Ogg file (MP3 on some platforms: not supported).

## 3. Choices

| Subject | Choice |
|---|---|
| Playing-sound ids | from 400000, counting up to 16,000,000 and round again: never a sound number, and exact in a 32-bit real |
| `audio_create_stream` ids | from 300000 |
| Memory limit | `SND_MEM`, 6 MB for decoded sounds and decoders. The sound unused for longest goes first. Not counted: the game file, loaded groups, streamed files |
| Short sound | `SND_SHORT`, up to 512 KB decoded (2.9 s stereo or 5.9 s mono at 44.1 kHz). Decoded in pieces of 1024 frames while it plays for the first time, then kept |
| Longer sound | own decoder and one piece of 1024 frames. A Vorbis decoder needs 155 to 225 KB |
| 16-bit WAV | played from the file in memory, no copy |
| Streamed file | the whole compressed file in memory while it plays; one unused file is kept |
| Voices | 32 at most, whatever `audio_channel_num` asks. When full, the lowest priority stops, the oldest among equals; a sound less important than all of them returns -1 |
| Volume | master x group x sound x playing sound x emitter, at most 4. It changes in a straight line inside each block of 256 frames |
| Host that never calls `snd_mix` | `snd_frame` moves the clock, so sounds still end |

## 4. Built-ins

Argument orders, optional arguments, and what a sound id or a playing-sound id means: [MAN]. Also from [MAN]: a paused sound counts as playing;
`audio_channel_num` stops everything; a sound's own track position is where later plays start; loops restart at 0; the falloff model is "none" unless changed.

Simplified: positions and falloff are stored but not heard (right only for the falloff model "none", and without left and right); listener functions do nothing.
`audio_group_load` finishes at once and returns false if the file is missing. UNCONFIRMED: that freeing an emitter stops its sounds.
Missing: asynchronous events (group loaded, playback ended), queues, sync groups, buffers, recording, effects.

## 5. Decoders

- IMA and Microsoft ADPCM follow the published step and coefficient tables. ffmpeg rounds IMA differently (up to 29 of 32768 in our test); Microsoft ADPCM is identical.
- stb_vorbis is included at the end of snd.c, works inside one block of memory, and gets float sine and cosine: with the library's double versions the start of a sound cost 27 million instructions, now 6 million.
- Its assertions are off, so a damaged file gives silence or noise, not a stop.
