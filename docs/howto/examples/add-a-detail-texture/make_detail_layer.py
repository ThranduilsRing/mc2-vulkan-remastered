"""Write a 2048x2048 RGBA8 KTX2 terrain detail-normal layer (12 mips).

py -3 make_detail_layer.py OUT.ktx2

Original test art: a grid of round bumps, 128 px apart. RGB is a tangent-space
normal (OpenGL, +Y up, stored 0..255), alpha is 255. Needs numpy.
"""
import struct
import sys
import numpy as np

SIZE, BUMP = 2048, 128
MAGIC = b"\xabKTX 20\xbb\r\n\x1a\n"


def dfd_rgba8_unorm():
    samples = [(i * 8, 7, ch, 0, 255) for i, ch in enumerate((0, 1, 2, 15))]
    block = struct.pack("<IHHBBBB4B8B", 0, 2, 24 + 16 * 4, 1, 1, 1, 0, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0)
    for off, length, ch, lower, upper in samples:
        block += struct.pack("<HBB4BII", off, length, ch, 0, 0, 0, 0, lower, upper)
    return struct.pack("<I", 4 + len(block)) + block


def write_ktx2(width, height, levels):
    n, dfd = len(levels), dfd_rgba8_unorm()
    header = MAGIC + struct.pack("<9I", 37, 1, width, height, 0, 0, 1, n, 0)
    dfd_off = len(header) + 32 + 24 * n
    pos, offsets, body = dfd_off + len(dfd), [0] * n, bytearray()
    for lvl in reversed(range(n)):          # smallest level is stored first
        pad = -pos % 4
        body += b"\0" * pad
        pos += pad
        offsets[lvl] = pos
        body += levels[lvl]
        pos += len(levels[lvl])
    index = struct.pack("<IIIIQQ", dfd_off, len(dfd), 0, 0, 0, 0)
    for lvl in range(n):
        index += struct.pack("<QQQ", offsets[lvl], len(levels[lvl]), len(levels[lvl]))
    return header + index + dfd + bytes(body)


def bump_normals():
    c = (np.arange(SIZE) % BUMP + 0.5) / BUMP * 2 - 1          # -1..1 inside each cell
    x, y = np.meshgrid(c, c)
    r2 = np.minimum(x * x + y * y, 1.0)
    height = np.sqrt(1.0 - r2)                                  # a round dome per cell
    gx, gy = np.gradient(height * 0.18 * BUMP / 2)              # slope, steep enough to see
    n = np.stack([-gx * 4, -gy * 4, np.ones_like(gx)], axis=-1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    rgb = np.clip((n * 0.5 + 0.5) * 255 + 0.5, 0, 255).astype(np.uint8)
    return np.dstack([rgb, np.full((SIZE, SIZE, 1), 255, np.uint8)])


def mips(base):
    out, cur = [base], base.astype(np.float32)
    while cur.shape[0] > 1:
        cur = (cur[0::2, 0::2] + cur[1::2, 0::2] + cur[0::2, 1::2] + cur[1::2, 1::2]) / 4
        out.append(np.clip(cur + 0.5, 0, 255).astype(np.uint8))
    return out


levels = [m.tobytes() for m in mips(bump_normals())]
with open(sys.argv[1], "wb") as f:
    f.write(write_ktx2(SIZE, SIZE, levels))
print("wrote", sys.argv[1], f"{SIZE}x{SIZE} RGBA8, {len(levels)} mips")
