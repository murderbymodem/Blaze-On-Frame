#!/usr/bin/env python3
"""The installer file's own icon: plain letters. (The game's icon in Steam is cut from the original cover.)

usage: make_icon.py <font.ttf> <output.png>
"""
import sys

from PIL import Image, ImageDraw, ImageFont

picture = Image.new('RGB', (256, 256), (255, 74, 104))
ImageDraw.Draw(picture).text((128, 128), 'BOF', font=ImageFont.truetype(sys.argv[1], 118), fill=(20, 8, 12), anchor='mm')
picture.save(sys.argv[2])
