"""Build the example prop: a water tower (four legs, a tank, a cone roof).

py -3 make_prop.py MOD_DIR STOCK_NAME

Writes into MOD_DIR (created if needed):
  data/model_overrides/howto_tower/howto_tower.glb   the mesh
  data/tgl/128/howto_tower.tga                       its texture (64x64, 3 colour panels)
  data/model_overrides/models.json                   the record that swaps STOCK_NAME for the mesh
  mod.json

Original art for this example. Pure standard library.
Axis rule for mod models: author glTF Y in [-HEIGHT, 0]; the engine turns that into
MC2 Y in [0, HEIGHT] with the base on the ground (x and y are negated on import).
"""
import json
import math
import struct
import sys
from pathlib import Path

LEG_H, TANK_H, ROOF_H = 30.0, 16.0, 8.0
HEIGHT = LEG_H + TANK_H + ROOF_H
# texture panels (u ranges): 0 steel legs, 1 painted tank, 2 roof
PANEL = [(0.0, 1 / 3), (1 / 3, 2 / 3), (2 / 3, 1.0)]


def box(pos, nrm, uv, idx, x0, x1, y0, y1, z0, z1, panel):
    """Axis-aligned box; y values are 'height above ground', stored as glTF y = -height."""
    u0, u1 = PANEL[panel]
    uc = (u0 + u1) / 2
    gy0, gy1 = -y1, -y0           # glTF y (down is positive height)
    faces = [((0, 0, 1), [(x0, gy0, z1), (x1, gy0, z1), (x1, gy1, z1), (x0, gy1, z1)]),
             ((0, 0, -1), [(x1, gy0, z0), (x0, gy0, z0), (x0, gy1, z0), (x1, gy1, z0)]),
             ((1, 0, 0), [(x1, gy0, z1), (x1, gy0, z0), (x1, gy1, z0), (x1, gy1, z1)]),
             ((-1, 0, 0), [(x0, gy0, z0), (x0, gy0, z1), (x0, gy1, z1), (x0, gy1, z0)]),
             ((0, 1, 0), [(x0, gy1, z1), (x1, gy1, z1), (x1, gy1, z0), (x0, gy1, z0)]),
             ((0, -1, 0), [(x0, gy0, z0), (x1, gy0, z0), (x1, gy0, z1), (x0, gy0, z1)])]
    for n, corners in faces:
        b = len(pos)
        pos.extend(corners)
        nrm.extend([n] * 4)
        uv.extend([(uc, 0.9), (uc, 0.9), (uc, 0.1), (uc, 0.1)])
        idx.extend([b, b + 1, b + 2, b, b + 2, b + 3])


def cone(pos, nrm, uv, idx, r, y0, y1, panel, sides=12):
    uc = sum(PANEL[panel]) / 2
    apex = (0.0, -y1, 0.0)
    for i in range(sides):
        a0, a1 = 2 * math.pi * i / sides, 2 * math.pi * (i + 1) / sides
        p0, p1 = (r * math.cos(a0), -y0, r * math.sin(a0)), (r * math.cos(a1), -y0, r * math.sin(a1))
        am = (a0 + a1) / 2
        n = (math.cos(am) * (y1 - y0), r, math.sin(am) * (y1 - y0))
        ln = math.sqrt(sum(c * c for c in n))
        n = tuple(-c / ln if k == 1 else c / ln for k, c in enumerate(n))
        b = len(pos)
        pos.extend([p1, p0, apex])
        nrm.extend([n] * 3)
        uv.extend([(uc, 0.9), (uc, 0.9), (uc, 0.1)])
        idx.extend([b, b + 1, b + 2])
        pos.extend([p0, p1, apex])
        nrm.extend([tuple(-c for c in n)] * 3)
        uv.extend([(uc, 0.9), (uc, 0.9), (uc, 0.1)])
        idx.extend([b + 3, b + 4, b + 5])


def build_mesh():
    pos, nrm, uv, idx = [], [], [], []
    for sx in (-1, 1):
        for sz in (-1, 1):                                  # four legs
            box(pos, nrm, uv, idx, sx * 9 - 1, sx * 9 + 1, 0, LEG_H, sz * 9 - 1, sz * 9 + 1, 0)
    box(pos, nrm, uv, idx, -12, 12, LEG_H, LEG_H + TANK_H, -12, 12, 1)   # tank
    cone(pos, nrm, uv, idx, 15, LEG_H + TANK_H, HEIGHT, 2)               # roof
    return pos, nrm, uv, idx


def write_glb(path, name):
    pos, nrm, uv, idx = build_mesh()
    fb = lambda rows: b"".join(struct.pack("<" + "f" * len(r), *r) for r in rows)
    ib = b"".join(struct.pack("<H", i) for i in idx)
    ib += b"\0" * (-len(ib) % 4)
    blobs = [fb(pos), fb(nrm), fb(uv), ib]
    views, off = [], 0
    for b, tgt in zip(blobs, (34962, 34962, 34962, 34963)):
        views.append({"buffer": 0, "byteOffset": off, "byteLength": len(b), "target": tgt})
        off += len(b)
    binblob = b"".join(blobs)
    mins = [min(p[i] for p in pos) for i in range(3)]
    maxs = [max(p[i] for p in pos) for i in range(3)]
    gltf = {"asset": {"version": "2.0", "generator": "make_prop.py"}, "scene": 0, "scenes": [{"nodes": [0]}],
            "nodes": [{"mesh": 0, "name": name}],
            "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2},
                                                      "indices": 3, "material": 0, "mode": 4}]}],
            "accessors": [{"bufferView": 0, "componentType": 5126, "count": len(pos), "type": "VEC3", "min": mins, "max": maxs},
                          {"bufferView": 1, "componentType": 5126, "count": len(nrm), "type": "VEC3"},
                          {"bufferView": 2, "componentType": 5126, "count": len(uv), "type": "VEC2"},
                          {"bufferView": 3, "componentType": 5123, "count": len(idx), "type": "SCALAR"}],
            "bufferViews": views, "buffers": [{"byteLength": len(binblob)}],
            # The image NAME picks the game texture: howto_tower.png -> data/tgl/128/howto_tower.tga
            "materials": [{"name": name, "doubleSided": True,
                           "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0.0, "roughnessFactor": 1.0}}],
            "textures": [{"source": 0}], "images": [{"uri": name + ".png"}]}
    js = json.dumps(gltf, separators=(",", ":")).encode()
    js += b" " * (-len(js) % 4)
    total = 12 + 8 + len(js) + 8 + len(binblob)
    path.write_bytes(struct.pack("<4sII", b"glTF", 2, total) + struct.pack("<I4s", len(js), b"JSON") + js
                     + struct.pack("<I4s", len(binblob), b"BIN\0") + binblob)
    return len(pos), len(idx) // 3, mins, maxs


def write_tga(path, size=64):
    colours = [(150, 150, 158), (40, 110, 190), (200, 60, 40)]    # legs, tank, roof
    rows = bytearray()
    for y in range(size):
        for x in range(size):
            c = colours[min(x * 3 // size, 2)]
            shade = 0.82 + 0.18 * math.sin(y / size * 6.0)
            rows += bytes((int(c[2] * shade), int(c[1] * shade), int(c[0] * shade), 255))   # BGRA
    head = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, size, size, 32, 0x28)       # top-left origin
    path.write_bytes(head + bytes(rows))


def main():
    mod, stock = Path(sys.argv[1]), sys.argv[2]
    model_dir = mod / "data" / "model_overrides" / "howto_tower"
    tex_dir = mod / "data" / "tgl" / "128"
    model_dir.mkdir(parents=True, exist_ok=True)
    tex_dir.mkdir(parents=True, exist_ok=True)
    verts, tris, mins, maxs = write_glb(model_dir / "howto_tower.glb", "howto_tower")
    write_tga(tex_dir / "howto_tower.tga")
    record = {"type": "model", "class": "staticProp", "replaces": f"staticProp:{stock}",
              "source": "howto_tower/howto_tower.glb", "renderOnly": True, "scale": 1.0, "fallback": "stock"}
    (mod / "data" / "model_overrides" / "models.json").write_text(json.dumps({"overrides": [record]}, indent=1) + "\n")
    (mod / "mod.json").write_text(json.dumps({"id": mod.name, "name": "How-to: water tower prop",
                                              "description": f"Draws a water tower in place of {stock}."}, indent=1) + "\n")
    print(f"wrote {mod}: {verts} verts, {tris} tris, glTF bounds {mins}..{maxs}")


main()
