"""Add a procedural Walk (and Idle) animation to a rigged glb, standing in for a clip authored in Blender.

    py -3 make_walk_clip.py rig.glb rig_anim.glb

The result is an ordinary glTF with node-targeted rotation/translation channels, which is what a Blender
export produces; tools/mech_import/gltf_to_agl.py turns it into data/tgl/<stem>Walk.agl.

Original animation: legs swing in opposition, knees follow, arms counter-swing, torso twists and the root
bobs twice per cycle. 31 frames at 30 fps, matching the stock Walk clip length the Gestures block expects.
"""
import json
import math
import struct
import sys
from pathlib import Path

FRAMES, FPS = 31, 30.0


def qx(a):
    return (math.sin(a / 2), 0.0, 0.0, math.cos(a / 2))


def qy(a):
    return (0.0, math.sin(a / 2), 0.0, math.cos(a / 2))


def clips():
    """name -> {node: ('rotation'|'translation', fn(phase 0..1) -> value)}; Walk only."""
    s = lambda p, off=0.0: math.sin(2 * math.pi * (p + off))
    return {
        "Walk": {
            "joint_luleg": lambda p: qx(0.55 * s(p)),
            "joint_ruleg": lambda p: qx(-0.55 * s(p)),
            "joint_lmleg": lambda p: qx(0.45 * max(0.0, s(p, 0.25))),
            "joint_rmleg": lambda p: qx(0.45 * max(0.0, -s(p, 0.25))),
            "joint_luarm": lambda p: qx(-0.35 * s(p)),
            "joint_ruarm": lambda p: qx(0.35 * s(p)),
            "joint_torso": lambda p: qy(0.10 * s(p)),
        }
    }


def read_glb(path):
    data = Path(path).read_bytes()
    off, doc, blob = 12, None, b""
    while off + 8 <= len(data):
        ln, kind = struct.unpack_from("<II", data, off)
        body = data[off + 8:off + 8 + ln]
        if kind == 0x4E4F534A:
            doc = json.loads(body.decode("utf-8"))
        elif kind == 0x004E4942:
            blob = body
        off += 8 + ln
    return doc, blob


def write_glb(path, doc, blob):
    blob += b"\0" * ((4 - len(blob) % 4) % 4)
    doc["buffers"] = [{"byteLength": len(blob)}]
    js = json.dumps(doc).encode()
    js += b" " * ((4 - len(js) % 4) % 4)
    out = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(blob))
    out += struct.pack("<II", len(js), 0x4E4F534A) + js + struct.pack("<II", len(blob), 0x004E4942) + blob
    Path(path).write_bytes(out)


def add_animation(doc, blob, name="Walk"):
    by = {n.get("name"): i for i, n in enumerate(doc["nodes"])}
    fns = clips()[name]
    times = [f / FPS for f in range(FRAMES)]
    samplers, channels = [], []

    def add(data, ctype_count, kind, minmax=False):
        nonlocal blob
        pad = b"\0" * ((4 - len(blob) % 4) % 4)
        blob += pad
        doc["bufferViews"].append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data)})
        blob += data
        acc = {"bufferView": len(doc["bufferViews"]) - 1, "componentType": 5126, "count": ctype_count, "type": kind}
        if minmax:
            acc["min"], acc["max"] = [times[0]], [times[-1]]
        doc["accessors"].append(acc)
        return len(doc["accessors"]) - 1

    tin = add(struct.pack("<%df" % FRAMES, *times), FRAMES, "SCALAR", True)
    for node, fn in fns.items():
        if node not in by:
            continue
        vals = [fn(f / (FRAMES - 1)) for f in range(FRAMES)]       # last frame == first: the cycle loops
        out = add(struct.pack("<%df" % (4 * FRAMES), *[c for v in vals for c in v]), FRAMES, "VEC4")
        samplers.append({"input": tin, "output": out, "interpolation": "LINEAR"})
        channels.append({"sampler": len(samplers) - 1, "target": {"node": by[node], "path": "rotation"}})
    root = doc["nodes"][doc["scenes"][0]["nodes"][0]]
    rest = root.get("translation", [0.0, 0.0, 0.0])
    bob = [(rest[0], rest[1] + 0.35 * abs(math.sin(2 * math.pi * f / (FRAMES - 1))) * -1.0, rest[2]) for f in range(FRAMES)]
    out = add(struct.pack("<%df" % (3 * FRAMES), *[c for v in bob for c in v]), FRAMES, "VEC3")
    samplers.append({"input": tin, "output": out, "interpolation": "LINEAR"})
    channels.append({"sampler": len(samplers) - 1, "target": {"node": doc["scenes"][0]["nodes"][0], "path": "translation"}})
    doc.setdefault("animations", []).append({"name": name, "samplers": samplers, "channels": channels})
    return doc, blob


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    doc, blob = read_glb(argv[0])
    doc, blob = add_animation(doc, blob)
    write_glb(argv[1], doc, blob)
    print(f"[make_walk_clip] wrote {argv[1]}: {len(doc['animations'][0]['channels'])} channels, {FRAMES} frames")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
