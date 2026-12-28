#!/usr/bin/env python3
"""Draws icon.bin (36x36) and platform.bin (521x165) for the Pocket, plus PNG copies to look at.

    python3 pocket/art/make_art.py      needs Pillow and the DejaVu fonts

Format, checked against a core in the openFPGA Library: 16 bits a pixel, little endian, 255 = dark and
0 = bright, stored turned by 90 degrees. The results are kept in git, so a package build does not need Pillow.
"""
import struct
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans%s.ttf"
# a small running figure, our own drawing
FIGURE = ("..####..", "..#.##..", "..####..", ".######.", "#.####.#", "..####..", ".##..##.", ".#....##")


def figure(draw, x, y, size, ink):
    for r, row in enumerate(FIGURE):
        for c, cell in enumerate(row):
            if cell == "#":
                draw.rectangle([x + c * size, y + r * size, x + (c + 1) * size - 1, y + (r + 1) * size - 1], fill=ink)


def save(image, name):
    w, h = image.size
    pixels = image.load()
    data = [255 - pixels[x, y] for x in range(w - 1, -1, -1) for y in range(h)]
    (HERE / f"{name}.bin").write_bytes(struct.pack(f"<{len(data)}H", *data))
    image.save(HERE / f"{name}.png")


icon = Image.new("L", (36, 36), 0)
draw = ImageDraw.Draw(icon)
draw.rectangle([0, 0, 35, 35], outline=255, width=2)
figure(draw, 6, 6, 3, 255)
save(icon, "icon")

wide = Image.new("L", (521, 165), 0)
draw = ImageDraw.Draw(wide)
figure(draw, 36, 34, 12, 255)
draw.text((160, 38), "Runtime2D", font=ImageFont.truetype(FONT % "-Bold", 54), fill=255)
draw.text((163, 104), "2D games from your own files", font=ImageFont.truetype(FONT % "", 21), fill=170)
save(wide, "platform")
