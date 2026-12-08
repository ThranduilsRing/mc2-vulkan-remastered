"""Export a glTF animation as a stock-format MC2 animation clip (.agl).

MC2 mech animation is per-node: every animated TG node carries one rotation per frame (and the root also a
position per frame), bound by node NAME. A rigid-import chassis (see docs/howto/add-a-mech.md) already names its
glb nodes the way the clip needs, so a clip authored in Blender and exported to glTF converts directly.

    py -3 tools/mech_import/gltf_to_agl.py walk.glb howto_boxwalkerWalk.agl [--animation Walk] [--fps 30] [--frames 31]

Rules the file must follow (checked, with a message, before anything is written):
  * the animation targets nodes by name; rotation channels become the per-frame rotation, a translation channel on
    a node becomes its per-frame position (stock clips only position the root)
  * interpolation LINEAR or STEP (CUBICSPLINE is refused); scale channels are ignored with a warning
  * the rest pose of the rig (node rotations in the glb) is identity, as stock rigs are: a clip rotation REPLACES
    the rest rotation, it is not added to it
  * --frames must equal the frame count of the stock clip the mech's `Gestures` block in the .ini names, because
    the gesture table is frame-indexed; the default is the clip length at --fps (30)

The clip goes in the mod as data/tgl/<stem><Gesture>.agl (Walk, Run, Idle, STtoWK, ...; see
docs/modding-animations.md). Axis map: MC2 (x, y up, z) is stored in glTF as (-x, -y, z), so a rotation
(x, y, z, w) is written back as (-x, -y, z, w) and a translation as (-x, -y, z).
"""
import argparse
import json
import math
import struct
import sys
from pathlib import Path

ANIM_VERSION = 0xBADDECAF       # CURRENT_ANIM_VERSION, mclib/msl_internal.h
NODE_ID = 25
FRAME_RATE = 30.0
TICK_RATE = 160.0               # the value every stock clip carries
CTYPE = {5126: ("f", 4)}
NCOMP = {"SCALAR": 1, "VEC3": 3, "VEC4": 4}


class ClipError(Exception):
    pass


def load_glb(path):
    data = Path(path).read_bytes()
    if data[:4] != b"glTF":
        raise ClipError(f"{path}: not a binary glTF (.glb)")
    off, doc, blob = 12, None, b""
    while off + 8 <= len(data):
        ln, kind = struct.unpack_from("<II", data, off)
        body = data[off + 8:off + 8 + ln]
        if kind == 0x4E4F534A:
            doc = json.loads(body.decode("utf-8"))
        elif kind == 0x004E4942:
            blob = body
        off += 8 + ln
    if doc is None:
        raise ClipError(f"{path}: no JSON chunk")
    return doc, blob


def read_accessor(doc, blob, index):
    acc = doc["accessors"][index]
    if acc["componentType"] not in CTYPE:
        raise ClipError("animation accessors must be float (componentType 5126); export without quantisation")
    fmt, size = CTYPE[acc["componentType"]]
    n = NCOMP[acc["type"]]
    view = doc["bufferViews"][acc["bufferView"]]
    stride = view.get("byteStride") or n * size
    base = view.get("byteOffset", 0) + acc.get("byteOffset", 0)
    return [struct.unpack_from("<%d%s" % (n, fmt), blob, base + i * stride) for i in range(acc["count"])]


def slerp(a, b, t):
    dot = sum(x * y for x, y in zip(a, b))
    if dot < 0:
        b, dot = tuple(-x for x in b), -dot
    if dot > 0.9995:
        r = tuple(x + t * (y - x) for x, y in zip(a, b))
    else:
        th = math.acos(dot)
        s = math.sin(th)
        wa, wb = math.sin((1 - t) * th) / s, math.sin(t * th) / s
        r = tuple(wa * x + wb * y for x, y in zip(a, b))
    n = math.sqrt(sum(x * x for x in r)) or 1.0
    return tuple(x / n for x in r)


def sample(times, values, t, step, is_quat):
    if t <= times[0]:
        return values[0]
    if t >= times[-1]:
        return values[-1]
    hi = next(i for i, x in enumerate(times) if x >= t)
    lo = hi - 1
    if step:
        return values[lo]
    u = (t - times[lo]) / (times[hi] - times[lo])
    if is_quat:
        return slerp(values[lo], values[hi], u)
    return tuple(x + u * (y - x) for x, y in zip(values[lo], values[hi]))


def collect_tracks(doc, blob, animation=None):
    anims = doc.get("animations") or []
    if not anims:
        raise ClipError("the glb has no animations")
    pick = None
    for i, a in enumerate(anims):
        if animation is None or a.get("name") == animation or str(i) == str(animation):
            pick = a
            break
    if pick is None:
        raise ClipError(f"no animation named {animation!r}; the file has {[a.get('name') for a in anims]}")
    nodes = doc["nodes"]
    rot, pos, warnings, end = {}, {}, [], 0.0
    for ch in pick["channels"]:
        name = nodes[ch["target"]["node"]].get("name", "")
        path = ch["target"]["path"]
        sm = pick["samplers"][ch["sampler"]]
        interp = sm.get("interpolation", "LINEAR")
        if interp == "CUBICSPLINE":
            raise ClipError(f"node {name}: CUBICSPLINE is not supported; bake to LINEAR in the exporter")
        if path == "scale" or path == "weights":
            warnings.append(f"node {name}: {path} channel ignored (MC2 clips carry rotation and position)")
            continue
        times = [t[0] for t in read_accessor(doc, blob, sm["input"])]
        values = read_accessor(doc, blob, sm["output"])
        end = max(end, times[-1])
        (rot if path == "rotation" else pos)[name] = (times, values, interp == "STEP")
    if not rot:
        raise ClipError("the animation has no rotation channels")
    return rot, pos, end, warnings


def check_rest_pose(doc, names):
    """A clip rotation replaces the rest rotation; a rig with a non-identity rest rotation would jump."""
    bad = []
    for nd in doc["nodes"]:
        r = nd.get("rotation")
        if nd.get("name") in names and r and max(abs(r[0]), abs(r[1]), abs(r[2]), abs(r[3] - 1.0)) > 1e-4:
            bad.append(nd["name"])
    return bad


def build_agl(doc, blob, animation=None, fps=FRAME_RATE, frames=None):
    rot, pos, end, warnings = collect_tracks(doc, blob, animation)
    bad = check_rest_pose(doc, set(rot))
    if bad:
        raise ClipError(f"nodes with a non-identity rest rotation (MC2 rigs keep it identity): {sorted(bad)}")
    for name in list(rot) + list(pos):
        if len(name.encode("utf-8")) >= NODE_ID:
            raise ClipError(f"node name '{name}' is longer than {NODE_ID - 1} bytes")
    n = frames if frames else max(2, int(round(end * fps)) + 1)
    out = struct.pack("<Ii", ANIM_VERSION, len(set(rot) | set(pos)))
    for name in list(rot) + [k for k in pos if k not in rot]:
        # A node moved only by a translation channel still needs a rotation record: identity.
        times, values, step = rot.get(name, ([0.0], [(0.0, 0.0, 0.0, 1.0)], True))
        quats = []
        for f in range(n):
            x, y, z, w = sample(times, values, f / fps, step, True)
            quats.append((-x, -y, z, w))            # glTF -> MC2 (the map is its own inverse)
        qb = struct.pack("<%df" % (4 * n), *[c for q in quats for c in q])
        pb = b""
        if name in pos:
            t2, v2, s2 = pos[name]
            pts = []
            for f in range(n):
                x, y, z = sample(t2, v2, f / fps, s2, False)
                pts.append((-x, -y, z))
            pb = struct.pack("<%df" % (3 * n), *[c for p in pts for c in p])
        out += name.encode("utf-8").ljust(NODE_ID, b"\0")
        out += struct.pack("<iiffii", -1, n, fps, TICK_RATE, len(qb), len(pb)) + qb + pb
    return out, n, sorted(set(rot) | set(pos)), warnings


def read_agl(data):
    """Full decode of a clip: {node: {'frames', 'quats' [(x,y,z,w)], 'pos' [(x,y,z)] or None}}."""
    ver, count = struct.unpack_from("<Ii", data, 0)
    if ver != ANIM_VERSION:
        raise ClipError(f"clip version {ver:#x} is not {ANIM_VERSION:#x}")
    o, tracks = 8, {}
    for _ in range(count):
        nid = data[o:o + NODE_ID].split(b"\0")[0].decode()
        o += NODE_ID
        _shape, nf, fr, _tr, qb, pb = struct.unpack_from("<iiffii", data, o)
        o += 24
        q = struct.unpack_from("<%df" % (qb // 4), data, o) if qb else ()
        o += qb
        p = struct.unpack_from("<%df" % (pb // 4), data, o) if pb else ()
        o += pb
        tracks[nid] = {"frames": nf, "rate": fr,
                       "quats": [tuple(q[4 * i:4 * i + 4]) for i in range(nf)] if qb else None,
                       "pos": [tuple(p[3 * i:3 * i + 3]) for i in range(nf)] if pb else None}
    if o != len(data):
        raise ClipError(f"{len(data) - o} trailing bytes")
    return tracks


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("glb")
    ap.add_argument("out")
    ap.add_argument("--animation", help="animation name or index (default: the first)")
    ap.add_argument("--fps", type=float, default=FRAME_RATE)
    ap.add_argument("--frames", type=int, help="frame count (default: clip length at --fps)")
    a = ap.parse_args(argv)
    try:
        doc, blob = load_glb(a.glb)
        data, n, names, warnings = build_agl(doc, blob, a.animation, a.fps, a.frames)
    except ClipError as e:
        print(f"[GLTF_TO_AGL] error: {e}")
        return 1
    for w in warnings:
        print("warning:", w)
    Path(a.out).write_bytes(data)
    print(f"[GLTF_TO_AGL] wrote {a.out}: {len(names)} node tracks, {n} frames at {a.fps:g} fps")
    return 0


if __name__ == "__main__":
    sys.exit(main())
