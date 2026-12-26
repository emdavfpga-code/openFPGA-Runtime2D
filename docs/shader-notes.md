# Shaders: file format and how they are run

Written 2026-12-23 from public descriptions. Nothing here was checked against a real game file.

## 1. SHDR chunk

A pointer list like the others (format-notes.md 1.3): u32 count, then count file offsets. An offset can be 0 in newer files.
One entry, for bytecode 14 and later:

| Offset | Size | Meaning | Confidence |
|---|---|---|---|
| 0 | 4 | name (string pointer) | good [1] |
| 4 | 4 | language of the source, top bit always set: 1 GLSL ES, 2 GLSL, 3 HLSL9, 4 HLSL11, 5 PSSL, 6 Cg Vita, 7 Cg PS3 | good [1] |
| 8, 12 | 4 + 4 | GLSL ES vertex text, fragment text (string pointers) | good [1] |
| 16, 20 | 4 + 4 | GLSL vertex, fragment text | good [1] |
| 24, 28 | 4 + 4 | HLSL9 vertex, fragment text | good [1] |
| 32, 36 | 4 + 4 | HLSL11 compiled vertex, pixel: file offsets, no length, 0 = none | good [1] |
| 40 | 4 + 4n | vertex attributes: u32 count, then n string pointers | good [1] |
| then | 4 | version of the entry (2 is usual); not there in bytecode 13 | good [1] |
| then | 8 each | PSSL vertex, pixel, Cg Vita vertex, pixel: file offset and length | good [1] |
| then | 8 each | Cg PS3 vertex, pixel: file offset and length, only for entry version 2 and later | good [1] |

The compiled blobs follow each entry (aligned to 8, PS3 to 16). This runtime reads only offsets 0, 8 and 12.
A shader written in another language than GLSL ES is expected to have empty text at 8 and 12; it is then reported as unusable (UNCONFIRMED: what the file holds in that case).

GameMaker puts its own declarations in front of the text. The names gm_BaseTexture, gm_Matrices, gm_PS_FogEnabled, gm_FogColour, gm_AlphaTestEnabled, gm_AlphaRefValue and the MATRIX_ names are official [2].
Their exact text and the numbers of the MATRIX_ names are UNCONFIRMED: 0 view, 1 projection, 2 world, 3 world-view, 4 world-view-projection, 5 matrices are used when the text does not define them itself. All of these names also work when nothing declares them.

[1] UndertaleModTool, UndertaleModLib/Models/UndertaleShader.cs (facts only). [2] GameMaker manual, page "Shader Constants".

## 2. What happens to the text

The text is compiled when the shader is first drawn with, or first asked about. Compiling writes down single-number operations in order: loops are unrolled, functions are copied in, both sides of an if are computed and chosen from. The same work is never written twice, and unused work is dropped.

| Case | How it is drawn |
|---|---|
| Colour depends on the texel, uniforms and the blend colour; page has a palette | The shader runs once per palette entry. The result (16 are kept, by uniform values) is drawn by the ordinary fast path |
| The same, but the source is a surface or a page without a palette | Runs once per new colour; a table of 1024 colours remembers results while the uniforms stay the same |
| Colour depends on the position (wave, outline, blur, gradient) | Runs for every pixel, 16 pixels at a time |

An if that depends only on uniforms is decided before drawing, so a shader with a mode number costs only the chosen mode.
A surface as extra texture can change at any time, so results that use one are not remembered between draws.

The vertex shader is run for the corners. Varyings can be anything that changes evenly over the picture. gl_Position is only checked: a shader that moves the corners prints one message and the usual positions are used.

## 3. Differences from GameMaker

- Not supported, with a message: struct, do ... while, lists of textures, samplerCube, dFdx/dFdy/fwidth, ## in #define. HLSL and desktop GLSL texts are not read.
- Everything is a 32-bit float, also int (exact up to 16 million) and lowp/mediump.
- sin, cos, tan, exp, log and pow are good to about six digits (own 32-bit versions; the C library uses 64-bit numbers, which are slow on the Pocket).
- A loop whose end differs from pixel to pixel stops after 64 rounds, with a message. A loop with a known end may have 1024 rounds.
- Textures are read without smoothing and stop at the edge of the page (gpu_set_texfilter and gpu_set_texrepeat do nothing in this runtime).
- Pixels with alpha 0 have no colour: the picture reader stores them as black. A shader that makes them visible sees black.
- Shapes and the built-in letters use a white texture at position (0, 0) (GameMaker: UNCONFIRMED).
- gl_FragCoord counts from the top left of the target. shader_set_uniform_matrix gives the identity matrix. In vertex shaders gm_Matrices holds world = view = identity and all of the view in projection.
- The numbers from sprite_get_texture and surface_get_texture are whole numbers, not pointers. Uniforms can also be set while the shader is not in use.

## 4. Limits against damaged files

256 KB of text, 100,000 tokens, 1.5 million tokens of compile work, 12 MB while compiling, 48 levels of nesting, 16 levels of calls, 60,000 operations while compiling and 6000 per pixel, 1024 values at a time, 2048 numbers in uniforms, 8 textures.
