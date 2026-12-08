"""Write a hazard-stripe test texture: py -3 make_texture.py OUT.tga [SIZE]

Original art made for this example: orange and dark-grey diagonal stripes,
fully opaque, 8-bit RGBA. Needs Pillow (py -3 -m pip install Pillow).
"""
import sys
from PIL import Image

out = sys.argv[1]
size = int(sys.argv[2]) if len(sys.argv) > 2 else 128
img = Image.new("RGBA", (size, size))
px = img.load()
band = max(size // 8, 2)
for y in range(size):
    for x in range(size):
        orange = ((x + y) // band) % 2 == 0
        px[x, y] = (235, 120, 20, 255) if orange else (40, 40, 44, 255)
img.save(out, format="TGA")
print("wrote", out, size, "x", size)
