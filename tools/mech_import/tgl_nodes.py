#!/usr/bin/env python3
"""tgl_nodes.py -- list the node tree of a stock mech shape (.tgl) and the nodes its
animation clips (.agl) drive, so a new mesh can be authored to the same skeleton.

    py -3 tools/mech_import/tgl_nodes.py werewolf.tgl [werewolfwalk.agl ...] [--json]

Prints one line per node: kind (shape = has geometry, helper = empty pivot such as
weapon_rightarm), id, parent, pivot (absolute) and relative pivot in MC2 units
(x, y, z; y up), vertex/triangle counts. Pure stdlib. The file layouts are the
ones read by TG_TypeMultiShape::DecodeStockBinary and TG_Animation::LoadBinaryCopy
in mclib (mclib/msl_load.cpp, mclib/tgl_types.cpp, mclib/msl_anim.cpp).
"""
import json
import struct
import sys

TG_NODE_ID = 25
CURRENT_SHAPE_VERSION_HINT = None  # not checked: the engine rejects a wrong version itself
VERTEX = 28        # vec3 position, vec3 normal, u32 light
TRIANGLE = 56      # u32[3], u32 texture, u32 flags, 6 floats uv, vec3 face normal
TG_TEXTURE = 268   # char[256], u32, u32, bool padded to 4
TINY_TEXTURE = 12  # u32, u32, bool padded to 4
SHAPE_NODE, TYPE_NODE = 1, 0


def _cstr(b):
    return b.split(b"\0", 1)[0].decode("ascii", "replace")


def parse_tgl(data):
    """Return {'version', 'textures', 'nodes': [...]} for a stock binary shape."""
    o = 0
    version, n_nodes, n_tex = struct.unpack_from("<iii", data, o)
    o += 12
    textures = []
    for _ in range(n_tex):
        textures.append(_cstr(data[o:o + 256]))
        o += TG_TEXTURE
    nodes = []
    for _ in range(n_nodes):
        (kind,) = struct.unpack_from("<i", data, o)
        o += 4
        nv = nt = 0
        if kind == SHAPE_NODE:
            (nv,) = struct.unpack_from("<i", data, o)
            o += 4 + nv * VERTEX
            (nt,) = struct.unpack_from("<i", data, o)
            o += 4 + nt * TRIANGLE
            (ntx,) = struct.unpack_from("<i", data, o)
            o += 4 + ntx * TINY_TEXTURE
        elif kind != TYPE_NODE:
            raise ValueError(f"unknown node type {kind} at byte {o - 4}")
        center = struct.unpack_from("<3f", data, o)
        o += 12
        rel = struct.unpack_from("<3f", data, o)
        o += 12
        nid = _cstr(data[o:o + TG_NODE_ID])
        o += TG_NODE_ID
        pid = _cstr(data[o:o + TG_NODE_ID])
        o += TG_NODE_ID
        nodes.append({"kind": "shape" if kind == SHAPE_NODE else "helper", "id": nid, "parent": pid,
                      "pivot": [round(v, 4) for v in center], "relative_pivot": [round(v, 4) for v in rel],
                      "vertices": nv, "triangles": nt})
    return {"version": version, "textures": textures, "nodes": nodes}


def parse_agl_nodes(data):
    """Return (frames, [driven node ids]) for a stock binary animation (.agl).

    Layout (TG_AnimateShape::LoadBinaryCopy): int version, int count of tracks,
    then per track: char nodeId[25], int shapeId, int numFrames, float frameRate,
    float tickRate, int quatBytes, int posBytes, quat[] , vec3[].
    """
    o = 4
    (count,) = struct.unpack_from("<i", data, o)
    o += 4
    ids, frames = [], 0
    for _ in range(count):
        nid = _cstr(data[o:o + TG_NODE_ID])
        o += TG_NODE_ID
        _shape, nframes, _fr, _tr, qb, pb = struct.unpack_from("<iiffii", data, o)
        o += 24 + qb + pb
        if nid.upper() != "NONE":
            ids.append(nid)
        frames = max(frames, nframes)
    return frames, ids


def main(argv):
    as_json = "--json" in argv
    paths = [a for a in argv if not a.startswith("--")]
    if not paths:
        print(__doc__)
        return 2
    out = {}
    for p in paths:
        data = open(p, "rb").read()
        if p.lower().endswith(".tgl"):
            out[p] = parse_tgl(data)
        else:
            frames, ids = parse_agl_nodes(data)
            out[p] = {"frames": frames, "driven_nodes": ids}
    if as_json:
        print(json.dumps(out, indent=1))
        return 0
    for p, r in out.items():
        print(f"== {p}")
        if "nodes" in r:
            for n in r["nodes"]:
                print(f"  {n['kind']:6} {n['id']:<22} parent={n['parent']:<22} pivot={tuple(n['pivot'])} "
                      f"rel={tuple(n['relative_pivot'])} v={n['vertices']} t={n['triangles']}")
        else:
            print(f"  frames={r['frames']} drives: {', '.join(r['driven_nodes'])}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
