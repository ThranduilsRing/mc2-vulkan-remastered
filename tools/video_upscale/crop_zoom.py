#!/usr/bin/env python3
"""Crop a region of an image and enlarge it. usage: crop_zoom.py in.png out.png x0 y0 x1 y1 [zoom=2]"""
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
x0, y0, x1, y1 = map(int, sys.argv[3:7]); z = float(sys.argv[7]) if len(sys.argv) > 7 else 2
c = im.crop((x0, y0, x1, y1)); c = c.resize((int(c.width * z), int(c.height * z)), Image.LANCZOS); c.save(sys.argv[2])
