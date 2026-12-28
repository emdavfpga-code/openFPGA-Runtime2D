# Credits

- **ThinkElastic**: [openfpgaOS](https://github.com/openfpgaOS), the operating system and FPGA design this core runs on. Apache-2.0. The release ZIP holds its ready-made files `os20.rbf_r`, `os.bin` and `loader.bin`; the [source and full notices](https://github.com/openfpgaOS/openfpgaOS) are in its own repository.
- **Inside openfpgaOS**: VexiiRiscv and SpinalHDL (MIT), the Analogue Pocket Framework (Analogue's own licence), Analogizer by RndMnkIII with video parts from MiSTer (GPL and others), the PSRAM controller by Adam Gastineau (MIT), and Doug Lea's malloc (public domain).
- **The musl contributors**: the C library. MIT.
- **Sean Barrett**: stb_vorbis, the Ogg decoder in `src/third_party`. Public domain or MIT.
- **Matt Pannella**: the openFPGA Library check in `tools/library`. MIT.
- **EmDav**: the runtime, the Pocket app, the tools and hardware testing, with help from Claude.

- **UndertaleModTool** and **Butterscotch**, with the people behind them: references for how GameMaker files work. Used for facts only, no code was taken.

The runtime was written from notes on the file format, in `docs/format-notes.md`.

Everything is GPL-3.0 unless it is listed above with another licence or its header says otherwise.
