#!/usr/bin/env python3
"""generate_rigged_box_mech.py -- write a box-art mech .glb that reuses a stock mech's skeleton.

    py -3 generate_rigged_box_mech.py --skeleton werewolf.tgl --out howto_box.glb [--lod 0|1]

The glb has the SAME node tree as the host mech's .tgl: every joint, weapon, smoke,
foot and hit node keeps its stock name, parent and pivot, so the host's animation
clips (werewolfwalk.agl ...) drive the new mesh by node name. Only the geometry is
new (boxes). Empty nodes carry the glTF extras {"mc2_helper": true}; that flag makes
the mech importer keep them as helper nodes (mclib/assimp_importer.cpp,
HasRigHelperNodes). --lod 1 writes a cheaper mesh (one box per part) on the same rig.

Needs tools/mech_import/tgl_nodes.py (found relative to this file) and a host .tgl,
for example extracted with docs/howto/examples/add-a-mission/extract_stock.py.
Pure stdlib. Coordinates: MC2 (x, y up, z; front = -z) is written to glTF as
(-x, -y, z), the importer's default axis map (see ../mesh/generate_box_mech_glb.py).
"""
import argparse
import json
import math
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[5] / "tools" / "mech_import"))
import tgl_nodes  # noqa: E402

SKIP = {"Spot_WW", "SLCircle_anubis", "Spotlight_WW"}   # stock headlight rig, not needed by a box mech


def sub(a, b): return [a[i] - b[i] for i in range(3)]
def add(a, b): return [a[i] + b[i] for i in range(3)]
def mul(a, s): return [v * s for v in a]
def dot(a, b): return sum(a[i] * b[i] for i in range(3))
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def norm(a):
    n = math.sqrt(dot(a, a))
    return [v / n for v in a]


def oriented_box(c, axes, half):
    """12 triangles (24 verts) of a box: centre c, unit axes (3), half extents. CCW seen from outside."""
    verts, norms, idx = [], [], []
    for k in range(3):
        i1, i2 = (k + 1) % 3, (k + 2) % 3
        for sign in (1, -1):
            nn = mul(axes[k], sign)
            ia, ib = (i1, i2) if sign == 1 else (i2, i1)   # in-plane axes with a x b = nn (right-handed frame)
            base = len(verts)
            for sa, sb in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                p = add(c, mul(nn, half[k]))
                p = add(p, mul(axes[ia], sa * half[ia]))
                p = add(p, mul(axes[ib], sb * half[ib]))
                verts.append(p)
                norms.append(nn)
            idx += [base, base + 1, base + 2, base, base + 2, base + 3]
    return verts, norms, idx


def segment_box(p0, p1, thick, extend=0.4, depth=None):
    w = sub(p1, p0)
    length = math.sqrt(dot(w, w))
    w = norm(w)
    ref = [0, 1, 0] if abs(w[1]) < 0.9 else [0, 0, 1]
    u = norm(cross(ref, w))
    v = cross(w, u)
    return oriented_box(mul(add(p0, p1), 0.5), [u, v, w], [thick / 2, (depth or thick) / 2, length / 2 + extend])


def aabb(c, size):
    return oriented_box(c, [[1, 0, 0], [0, 1, 0], [0, 0, 1]], [s / 2 for s in size])


def part_boxes(shape, piv, lod):
    """Boxes (verts, norms, idx) in MC2 absolute rest coordinates for one stock shape node."""
    side = "r" if shape.startswith("ww_r") else "l"
    j = lambda n: piv[n]
    if shape == "ww_hips":
        return [aabb(add(j("joint_hip"), [0, 0.3, 0]), [7.5, 3.4, 5.0])]
    if shape == "ww_torso":
        t = j("joint_torso")
        body = aabb(add(t, [0, 4.6, 0.2]), [11.0, 8.6, 8.0])
        if lod:
            return [body]
        head = aabb(add(t, [0, 7.2, -4.6]), [4.0, 3.2, 3.4])        # cockpit bump
        pack = aabb(add(t, [0, 5.2, 5.2]), [7.0, 5.0, 3.0])         # rear pack
        return [body, head, pack]
    if shape in ("ww_larm", "ww_rarm"):
        return [segment_box(j(f"joint_{side}uarm"), add(j(f"joint_{side}gun"), [0, 0, -1.5]), 2.8)]
    if shape in ("luleg", "ww_ruleg"):
        return [segment_box(j(f"joint_{side}uleg"), j(f"joint_{side}mleg"), 3.4)]
    if shape in ("ww_lmleg", "ww_rmleg"):
        return [segment_box(j(f"joint_{side}mleg"), j(f"joint_{side}lleg"), 3.0)]
    if shape in ("ww_llleg", "ww_rlleg"):
        return [segment_box(j(f"joint_{side}lleg"), j(f"joint_{side}ankle"), 2.8)]
    if shape in ("ww_lfoot", "ww_rfoot"):
        a, f = j(f"joint_{side}ankle"), j(f"joint_{side}foot")
        return [aabb([a[0], (a[1] + f[1]) / 2 + 0.3, (a[2] + f[2]) / 2 - 0.5], [4.2, a[1] - f[1] + 1.0, 8.0])]
    # any other shape node of a different host: a small cube at its pivot keeps the rig valid
    return [aabb(j(shape), [2, 2, 2])]


def to_gltf(p):
    return [-p[0], -p[1], p[2]]


def build(skel_path, lod):
    nodes = tgl_nodes.parse_tgl(pathlib.Path(skel_path).read_bytes())["nodes"]
    by_id = {n["id"]: n for n in nodes}
    skipped = set(SKIP)
    keep = [n for n in nodes if n["id"] not in skipped and n["parent"] not in skipped]
    # A shape's pivot is its own node centre; a helper's too. Absolute pivots drive the vertex offsets.
    piv = {n["id"]: n["pivot"] for n in nodes}
    index = {n["id"]: i for i, n in enumerate(keep)}
    gnodes, meshes, blobs, accessors, views = [], [], [], [], []
    offset = 0

    def blob(data, target):
        nonlocal offset
        views.append({"buffer": 0, "byteOffset": offset, "byteLength": len(data), "target": target})
        blobs.append(data)
        offset += len(data)
        return len(views) - 1

    for n in keep:
        g = {"name": n["id"]}
        if n["parent"] == "None":
            g["translation"] = to_gltf(n["pivot"])     # the root's centre is absolute
        else:
            g["translation"] = to_gltf(n["relative_pivot"])
        if n["kind"] == "helper":
            g["extras"] = {"mc2_helper": True}
        else:
            verts, norms, idx = [], [], []
            for v, nn, ii in part_boxes(n["id"], piv, lod):
                base = len(verts)
                verts += [sub(p, n["pivot"]) for p in v]
                norms += nn
                idx += [base + k for k in ii]
            gv = [to_gltf(p) for p in verts]
            gn = [to_gltf(p) for p in norms]
            uv = [[(k % 4) in (1, 2), (k % 4) in (2, 3)] for k in range(len(gv))]
            pos_b = b"".join(struct.pack("<3f", *p) for p in gv)
            nrm_b = b"".join(struct.pack("<3f", *p) for p in gn)
            uv_b = b"".join(struct.pack("<2f", float(a), float(b)) for a, b in uv)
            idx_b = b"".join(struct.pack("<H", i) for i in idx)
            idx_b += b"\x00\x00" * (len(idx) % 2)
            base_acc = len(accessors)
            mins = [min(p[i] for p in gv) for i in range(3)]
            maxs = [max(p[i] for p in gv) for i in range(3)]
            accessors += [
                {"bufferView": blob(pos_b, 34962), "componentType": 5126, "count": len(gv), "type": "VEC3", "min": mins, "max": maxs},
                {"bufferView": blob(nrm_b, 34962), "componentType": 5126, "count": len(gn), "type": "VEC3"},
                {"bufferView": blob(uv_b, 34962), "componentType": 5126, "count": len(uv), "type": "VEC2"},
                {"bufferView": blob(idx_b, 34963), "componentType": 5123, "count": len(idx), "type": "SCALAR"},
            ]
            meshes.append({"name": n["id"], "primitives": [{"attributes": {"POSITION": base_acc, "NORMAL": base_acc + 1,
                           "TEXCOORD_0": base_acc + 2}, "indices": base_acc + 3, "material": 0, "mode": 4}]})
            g["mesh"] = len(meshes) - 1
        gnodes.append(g)
    for n in keep:
        if n["parent"] in index:
            gnodes[index[n["parent"]]].setdefault("children", []).append(index[n["id"]])
    roots = [index[n["id"]] for n in keep if n["parent"] not in index]
    binblob = b"".join(blobs)
    doc = {
        "asset": {"version": "2.0", "generator": "generate_rigged_box_mech.py (add-a-mech example)"},
        "scene": 0, "scenes": [{"nodes": roots}], "nodes": gnodes, "meshes": meshes,
        "accessors": accessors, "bufferViews": views, "buffers": [{"byteLength": len(binblob)}],
        "images": [{"uri": TEXTURE_NAME + ".png"}], "textures": [{"source": 0}],
        "materials": [{"name": "howto_box_mat", "pbrMetallicRoughness": {"baseColorFactor": [1.0, 1.0, 1.0, 1.0],
                                                                       "baseColorTexture": {"index": 0},
                                                                       "metallicFactor": 0.0, "roughnessFactor": 1.0}}],
    }
    return doc, binblob, len(keep), len(meshes)


# The mech draw path takes its colour from a texture, never from baseColorFactor: the game loads
# data/tgl/128/<TEXTURE_NAME>.tga for this name. An untextured mesh draws plain white.
TEXTURE_NAME = "howto_box"


def write_glb(path, doc, binblob):
    js = json.dumps(doc, separators=(",", ":")).encode("utf-8")
    js += b" " * (-len(js) % 4)
    binpad = binblob + b"\x00" * (-len(binblob) % 4)
    total = 12 + 8 + len(js) + 8 + len(binpad)
    with open(path, "wb") as f:
        f.write(struct.pack("<4sII", b"glTF", 2, total))
        f.write(struct.pack("<I4s", len(js), b"JSON"))
        f.write(js)
        f.write(struct.pack("<I4s", len(binpad), b"BIN\x00"))
        f.write(binpad)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--skeleton", required=True, help="host mech .tgl (stock binary shape)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--lod", type=int, default=0, choices=(0, 1))
    a = ap.parse_args()
    doc, binblob, nnodes, nmeshes = build(a.skeleton, a.lod)
    write_glb(a.out, doc, binblob)
    print(f"wrote {a.out}: {nnodes} nodes ({nmeshes} meshes), lod {a.lod}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
