#!/usr/bin/env python3
"""Turns a font into the letters that the installer's window draws (gui.cpp).

usage: make_font.py <font.ttf> <output.bin>

For each size: size, height, width of the picture, height of the picture, then for
each letter x, y, width, height, left, top, advance (all 16 bit), then the picture.
"""
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

LETTERS = [chr(c) for c in range(32, 127)] + list('…·×–©“”‘’é')
SIZES = (24, 32, 44, 68, 112)  # twice as large as they are shown


def main():
    out = struct.pack('<HH', len(SIZES), len(LETTERS))
    out += b''.join(struct.pack('<H', ord(c)) for c in LETTERS)
    for size in SIZES:
        font = ImageFont.truetype(sys.argv[1], size)
        ascent, descent = font.getmetrics()
        width, x, y, row, places = 1024, 1, 1, 0, []
        for c in LETTERS:
            left, top, right, bottom = font.getbbox(c)
            w, h = right - left, bottom - top
            if x + w + 2 > width:
                x, y, row = 1, y + row + 2, 0
            places.append((x, y, w, h, left, top, round(font.getlength(c))))
            x, row = x + w + 2, max(row, h)
        picture = Image.new('L', (width, y + row + 2))
        draw = ImageDraw.Draw(picture)
        for c, (x, y, w, h, left, top, _) in zip(LETTERS, places):
            draw.text((x - left, y - top), c, font=font, fill=255)
        out += struct.pack('<HHHH', size, ascent + descent, *picture.size)
        out += b''.join(struct.pack('<7h', *p) for p in places) + picture.tobytes()
    with open(sys.argv[2], 'wb') as f:
        f.write(out)


main()
