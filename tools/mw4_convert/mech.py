"""One MW4 mech as an MC2 chassis mod on a borrowed stock skeleton (S2).

Reads the player's own MW4 install (mesh parts, joint tree, skin) and the player's own MC2
install (host skeleton, clips' timing, chassis table). The output is for that player's PC only.

How it fits together:
- MC2 clips turn joints and place only the root, and a clip rotation replaces the rest rotation.
  So every MW4 rest rotation is baked into the vertices and only pivots go into the node tree.
- MW4 is X left, Y up, Z forward for a mech; a stock MC2 shape is X right, Y up, Z back. That is
  a half turn about Y (`turn`), no mirroring, so triangle winding is unchanged.
- One uniform scale puts the MW4 hip joints on the height of the host's. The leg joints keep the
  MW4 mech's own proportions; `foot_slide` measures what that costs.
"""
import csv
import io
import json
import re
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image

from .armature import ANIM_JOINTS, ArmatureError, parse_anim, sample_keys
from .erf import parse_mech_part
from .vbd import Encrypted

BS = chr(92)
ROOT = Path(__file__).resolve().parents[2]
REPLACED = ("joint_luleg", "joint_ruleg")
# MW4 mesh part (after the detail prefix) -> (MW4 joint, host shape node), {s} = side
PARTS = {"hip": ("joint_hip", "ca_hip"), "torso": ("joint_torso", "ca_torso")}
for _s in "lr":
    PARTS.update({
        _s + "uarm": ("joint_%suarm" % _s, "ca_%sarm" % _s), _s + "uleg": ("joint_%suleg" % _s, "ca_%suleg" % _s),
        _s + "mleg": ("joint_%smleg" % _s, "ca_%slleg" % _s), _s + "dleg": ("joint_%sdleg" % _s, "ca_%sankle" % _s),
        _s + "foot": ("joint_%sbelowankle" % _s, "ca_%sfoot" % _s)})
    PARTS.update({_s + t: ("joint_%s%s" % (_s, t), "joint_%s%s" % (_s, t)) for t in ("btoe", "itoe", "otoe")})
FOOT_JOINTS = ("joint_%sfoot", "joint_%sbelowankle")  # the joints a foot shell may hang on: the contact one is the one that puts its sole on the ground
HOST = "catapult"
OPTIONAL = ("mleg", "toe", "uarm")  # many MW4 mechs have a two-piece leg, no toes, or no arm shell (gun pods): the host node stays empty (its pivot follows its parent)
ALIAS = {"hips": "hip"}  # a few mechs name the hip part with an s
# `mechs\<m>\<m>.data{GameModel}`: 1652 bytes, little-endian floats at fixed offsets (S7, read over 114 mechs).
# offset: meaning -> evidence. Only the first two feed the chassis table; the rest stay as they are (host values).
#  112 and 128: weight in tons -> equal in all 114 records and the published weight of every mech checked
#      (flea 20, commando 25, urbanmech 30, raven 35, hunchback 50, catapult 65, warhammer 70, marauder 75,
#      awesome 80, highlander 90, atlas 100; argus 60); the lighter 20 t entries are infantry stand-ins
#  132: 0.06 * tons and 124: 3 * sqrt(tons) -> derived from the weight, same in every record
#  852: weight class 1 to 4 (to 35 t 1, to 55 t 2, to 75 t 3, more 4) -> follows the weight in every record
#  712: top forward speed, m/s -> falls with the weight (flea 30, raven 25, hunchback 22, atlas 12.5), the catapult's
#      17.2 sits near the host's own run speed of 19; absolute unit ESTIMATE. 708 is the reverse speed
#      (negative, 0.4 to 0.7 of 712); 700 is a second, higher speed (a boosted or engine-limited figure): unknown
#  688 and 692: body turn rate rad/s standing (692 about 1.6 to 3 times 688), over 99 readable mechs: both fall with the
#      weight (rank correlation -0.91 and -0.89; flea 1.22, atlas 0.35). UNPROVEN, host's value kept: nothing in the
#      install or the MC2 table states a turn rate for even one mech, so no field fits a known value of 8 mechs
#  `...torso{GameModel}` (1612 bytes, 99 mechs) 1588 to 1600: twist and pitch limits in rad (1588 0.52 to 1.92, falls
#      with weight, -0.67): UNPROVEN, host's TorsoYawRate and MaxTorsoYaw kept: the unit and the one-side or both-sides
#      convention of the table's 120 degrees are shown by no file. Jump jets: no float found (a variant item in the
#      table, not in this record): host's `Jump Jets` cell kept
#  108: unknown (14.5 argus, 23 atlas, 5 urbanmech: no weight order); 720, 724, 728, 1576, 1608, 1644, 1648: unknown
GAME_MODEL = "data{GameModel}"
GAME_MODEL_SIZE = 1652
GM_TONS, GM_TONS_AGAIN, GM_RUN = 112, 128, 712
# How fast the game moves a mech (S7, measured in the 1148 row on rollingdesertterrain): the body speed is the clip's gesture
# velocity, `StartVel` ramping to `EndVel` over the clip (mclib/mech3d.h getVelocityOfGesture), in m/s; the table cell does not set it.
# With only StartVel scaled, all ten mechs ran at one point (0.48 +- 0.04) of the way from StartVel to the host's EndVel 19.
NO_ICON = 9999  # a figure cell no sheet has: the HUD draws its stock silhouette of the weight class, not the host's figure
OWN_SLIDE_PCT = 10.0  # a mech's own clip stays while its feet slide at most this share of the body speed, or less than the host's clip does
PAINT = (150, 148, 134)  # our own neutral grey; the team colours are a later step
# host node -> MW4 joint whose pivot it takes; a host node that is not listed keeps its offset to its parent
PIVOTS = {"joint_torso": "joint_torso", "ca_torso": "joint_torso", "ca_hip": "joint_hip"}
for _s in "lr":
    PIVOTS.update({"joint_%suarm" % _s: "joint_%suarm" % _s, "ca_%sarm" % _s: "joint_%suarm" % _s,
                   "joint_%sgun" % _s: "joint_%sgun" % _s, "joint_%suleg" % _s: "joint_%suleg" % _s,
                   "ca_%suleg" % _s: "joint_%suleg" % _s, "joint_%smleg" % _s: "joint_%smleg" % _s,
                   "ca_%slleg" % _s: "joint_%smleg" % _s, "joint_%slleg" % _s: "joint_%sdleg" % _s,
                   "ca_%sankle" % _s: "joint_%sdleg" % _s, "joint_%sankle" % _s: "joint_%sankle" % _s,
                   "ca_%sfoot" % _s: "joint_%sankle" % _s})
    PIVOTS.update({"joint_%s%s" % (_s, t): "joint_%s%s" % (_s, t) for t in ("btoe", "itoe", "otoe", "foot")})
# host node -> MW4 sites, first one present wins
SITES = {"weapon_rightarm": ("site_rugunport", "site_rdgunport", "site_rgunport", "site_rmissileport"),
         "weapon_leftarm": ("site_lmissileport", "site_lgunport", "site_ldgunport"),
         "weapon_righttorso": ("site_rtorsoport",), "weapon_lefttorso": ("site_ltorsoport", "site_lutorsoport"),
         "weapon_centertorso": ("site_ltorsoport", "site_rtorsoport"), "cockpit": ("site_eject",),
         "smoke_lshoulder": ("site_lexhaust",), "dust_lfoot": ("site_lfoot",), "dust_rfoot": ("site_rfoot",)}


class MechError(ValueError):
    pass


def turn(p):
    return np.asarray(p, float) * (-1.0, 1.0, -1.0)


def joint_world(arm):
    """{joint: 4x4 rest matrix in the mech's own frame, metres}."""
    out = {}

    def get(name):
        if name not in out:
            j = arm.joints[name]
            m = np.eye(4)
            m[:3] = np.array(j.matrix, float).reshape(3, 4)
            out[name] = (get(j.parent) @ m) if j.parent else m
        return out[name]
    for n in arm.joints:
        get(n)
    return out


def site_world(arm, world):
    return {s.name: (world[j] @ np.r_[s.position, 1.0])[:3] for j, sites in arm.sites.items() for s in sites}


class Fit:
    """Rest-pose map from the MW4 frame (metres) to the host shape's frame (world units)."""

    def __init__(self, world, host):
        self.a = np.mean([world[j][:3, 3] for j in REPLACED], axis=0)
        self.b = np.mean([host[j] for j in REPLACED], axis=0)
        if self.a[1] <= 0.1 or self.b[1] <= 0.1:
            raise MechError("hip joints are not above the ground")
        self.k = float(self.b[1] / self.a[1])

    def __call__(self, p):
        return self.b + self.k * turn(np.asarray(p, float) - self.a)


def new_pivots(nodes, arm):
    """({host node: absolute pivot}, Fit). `nodes` come from tgl_nodes.parse_tgl, parents in any order."""
    world, by_id = joint_world(arm), {n["id"]: n for n in nodes}
    fit = Fit(world, {n["id"]: np.array(n["pivot"], float) for n in nodes})
    sites = site_world(arm, world)
    out = {}

    def get(name, depth=0):
        if depth > 64:
            raise MechError("host skeleton loops")
        if name in out:
            return out[name]
        n = by_id[name]
        site = next((s for s in SITES.get(name, ()) if s in sites), None)
        if name in PIVOTS and PIVOTS[name] in world:
            out[name] = fit(world[PIVOTS[name]][:3, 3])
        elif site:
            out[name] = fit(sites[site])
        elif n["parent"] in by_id:
            out[name] = get(n["parent"], depth + 1) + np.array(n["relative_pivot"], float)
        else:
            out[name] = np.array(n["pivot"], float)
        return out[name]
    for n in nodes:
        get(n["id"])
    return out, fit


def part_mesh(shape, level, skin):
    """(verts, normals, uvs, tris) of one part at a detail level; only faces with the mech skin."""
    prims = shape.levels[min(level, len(shape.levels) - 1)][2]
    vs, ns, ts, fs, base = [], [], [], [], 0
    for p in prims:
        if p.texture.lower() != skin or not p.indices or not p.uvs:
            continue
        v = np.array(p.verts, float).reshape(-1, 3)
        vs.append(v)
        ns.append(np.array(p.normals, float).reshape(-1, 3))
        ts.append(np.array(p.uvs, float).reshape(-1, 2))
        fs.append(np.frombuffer(p.indices, np.uint8).reshape(-1, 3).astype(int) + base)
        base += len(v)
    if not vs:
        return None
    v, n, t, f = (np.concatenate(x) for x in (vs, ns, ts, fs))
    if len(v) > 65535 or not all(np.isfinite(x).all() for x in (v, n, t)):
        raise MechError("part has too many vertices or a number that is not finite")
    return v, n, t, f


def read_parts(vbd, mech):
    """{part name after its detail prefix: Shape}; damaged parts are left out. Encrypted parts refuse the mech."""
    prefix = "mechs" + BS + mech + BS
    out = {}
    for e in vbd.entries:
        low = e.name.lower()
        if not (low.startswith(prefix) and low.endswith(".erf")) or low.endswith("_dam.erf"):
            continue
        name = low[len(prefix):-4].split("_", 1)[-1]
        name = ALIAS.get(name, name)
        if name not in PARTS:
            continue
        d = vbd.read(e)
        if isinstance(d, Encrypted):
            raise MechError("mech part is encrypted: skipped")
        out[name] = parse_mech_part(d)
    missing = sorted(set(PARTS) - set(out) - {k for k in PARTS if k.endswith(OPTIONAL)})
    if missing:
        raise MechError("mech lacks parts for this skeleton: %s" % ", ".join(missing))
    return out


def skin_of(parts):
    """The texture that covers most triangles."""
    n = {}
    for s in parts.values():
        for p in s.levels[0][2]:
            n[p.texture.lower()] = n.get(p.texture.lower(), 0) + len(p.indices) // 3
    return max(n, key=n.get)


def _gltf(p):
    """MC2 shape frame -> glTF, the importer's default axis map: (-x, -y, z)."""
    return np.asarray(p, float) * (-1.0, -1.0, 1.0)


def alias_toes(arm, anims, parts):
    """A mech with a back toe piece and one toe joint (hunchback: joint_ltoe) gives that joint to the host's back toe node."""
    for s in "lr":
        one, back = "joint_%stoe" % s, "joint_%sbtoe" % s
        if one in arm.joints and back not in arm.joints and s + "btoe" in parts:
            arm.joints[back] = arm.joints[one]
            for a in anims.values():
                if not isinstance(a, str) and one in a.channels:
                    a.channels[back] = a.channels[one]


def routes(parts, arm, skin):
    """{part: (MW4 joint, host node)} for the foot shells that do not hang on the joint_?belowankle of PARTS: a shell whose sole
    meets the ground on the joint_?foot below it (hellspawn: the clip turns that joint) goes there, the host node of the same name."""
    world, out = joint_world(arm), {}
    for s in "lr":
        mesh = part_mesh(parts[s + "foot"], 0, skin) if s + "foot" in parts else None
        found = [j % s for j in FOOT_JOINTS if j % s in world]
        if mesh is not None and len(found) == 2:
            best = min(found, key=lambda j: abs(world[j][1, 3] + mesh[0][:, 1].min()))
            if best != found[1]:
                out[s + "foot"] = (best, best)
    return out


def sole_points(parts, arm, route, skin):
    """{host dust node: MW4 point} at the middle of the sole of each foot shell: where the planted foot rests."""
    world, out = joint_world(arm), {}
    for q in "lr":
        if q + "foot" not in parts:
            continue
        joint = route.get(q + "foot", PARTS[q + "foot"])[0]
        mesh = part_mesh(parts[q + "foot"], 0, skin)
        if mesh is None or joint not in world:
            continue
        v = mesh[0] @ world[joint][:3, :3].T + world[joint][:3, 3]
        low = v[v[:, 1] <= v[:, 1].min() + 0.15]
        out["dust_%sfoot" % q] = low.mean(0)
    return out


def place(parts, arm, fit, pivots, level, skin, route=None):
    """{host shape node: (verts relative to its pivot, normals, uvs, tris)} in the MC2 shape frame."""
    world = joint_world(arm)
    out = {}
    for name, shape in parts.items():
        joint, node = (route or {}).get(name, PARTS[name])
        mesh = part_mesh(shape, level, skin)
        if mesh is None:
            continue
        if joint not in world and name.endswith(OPTIONAL):
            continue  # a toe the skeleton has no joint for (hunchback: one toe joint, front and back pieces)
        v, n, uv, f = mesh
        rot = world[joint][:3, :3]
        nn = turn(n @ rot.T)
        nn /= np.maximum(np.linalg.norm(nn, axis=1, keepdims=True), 1e-9)
        p = fit(v @ rot.T + world[joint][:3, 3])
        # glTF wants counter-clockwise faces seen from the normal's side
        c = np.cross(p[f[:, 1]] - p[f[:, 0]], p[f[:, 2]] - p[f[:, 0]])
        if (np.einsum("ij,ij->i", c, nn[f].sum(1)) < 0).mean() > 0.5:
            f = f[:, ::-1]
        out[node] = (p - pivots[node], nn, uv, f)
    return out


def seat(nodes, pivots, meshes, driven):
    """(nodes, pivots, meshes) with every drawn node at the lowest point of its own mesh.
    The game's importer lifts all parts by the lowest vertex it finds, measured from each part's own pivot
    (BuildContentIR, ground 2). With no vertex below its pivot that lift is zero. A node that a clip turns must
    keep its pivot, so its mesh goes to a new child node."""
    nodes, pivots, out = list(nodes), dict(pivots), {}
    for name, (v, n, uv, f) in meshes.items():
        low = np.array([0.0, v[:, 1].min(), 0.0])
        if name in driven:
            child = "mw4_" + name.removeprefix("joint_")
            nodes.append({"id": child, "parent": name})
            pivots[child] = pivots[name] + low
            name = child
        else:
            pivots[name] = pivots[name] + low
        out[name] = (v - low, n, uv, f)
    return nodes, pivots, out


def glb(nodes, pivots, meshes, image_name, png):
    """(glTF document, binary block) with the host's node names and parents."""
    index = {n["id"]: i for i, n in enumerate(nodes)}
    doc = {"asset": {"version": "2.0", "generator": "mw4_convert"}, "scene": 0, "nodes": [], "meshes": [],
           "accessors": [], "bufferViews": [], "images": [{"name": image_name, "mimeType": "image/png"}],
           "textures": [{"source": 0}], "materials": [{"name": image_name, "pbrMetallicRoughness": {
               "baseColorTexture": {"index": 0}, "metallicFactor": 0.0, "roughnessFactor": 1.0}}]}
    blob = bytearray()

    def view(data, target=None):
        blob.extend(b"\0" * (-len(blob) % 4))
        doc["bufferViews"].append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data)})
        if target:
            doc["bufferViews"][-1]["target"] = target
        blob.extend(data)
        return len(doc["bufferViews"]) - 1

    def accessor(a, kind, ctype, target, **kw):
        doc["accessors"].append({"bufferView": view(a.tobytes(), target), "componentType": ctype,
                                 "count": len(a), "type": kind, **kw})
        return len(doc["accessors"]) - 1
    for n in nodes:
        rel = pivots[n["id"]] - (pivots[n["parent"]] if n["parent"] in index else 0)
        g = {"name": n["id"], "translation": [float(x) for x in _gltf(rel)]}
        kids = [index[m["id"]] for m in nodes if m["parent"] == n["id"]]
        if kids:
            g["children"] = kids
        if n["id"] in meshes:
            v, nn, uv, f = meshes[n["id"]]
            pos = _gltf(v).astype("<f4")
            at = {"POSITION": accessor(pos, "VEC3", 5126, 34962, min=[float(x) for x in pos.min(0)],
                                       max=[float(x) for x in pos.max(0)]),
                  "NORMAL": accessor(_gltf(nn).astype("<f4"), "VEC3", 5126, 34962),
                  "TEXCOORD_0": accessor(uv.astype("<f4"), "VEC2", 5126, 34962)}
            doc["meshes"].append({"name": n["id"], "primitives": [{
                "attributes": at, "indices": accessor(f.astype("<u2").ravel(), "SCALAR", 5123, 34963), "material": 0}]})
            g["mesh"] = len(doc["meshes"]) - 1
        else:
            g["extras"] = {"mc2_helper": True}
        doc["nodes"].append(g)
    doc["images"][0]["bufferView"] = view(png)
    # The game never imports the scene's top node (CollectRigNodes): without this plain group it would drop
    # joint_root, and with it the hip height and the clips' body motion.
    doc["nodes"].append({"name": "scene_top", "children": [index[n["id"]] for n in nodes if n["parent"] not in index]})
    doc["scenes"] = [{"nodes": [len(nodes)]}]
    doc["buffers"] = [{"byteLength": len(blob)}]
    return doc, bytes(blob)


def _turn_by(q, v):
    u, w = np.asarray(q[:3], float), q[3]
    return v + 2 * np.cross(u, np.cross(u, v) + w * v)


def posed(clip, nodes, pivots, verts, frame):
    """World rows of `verts` ({node: [n, 3] relative to its pivot}) for one clip frame."""
    by_id = {n["id"]: n for n in nodes}
    out = []
    for node, v in verts.items():
        chain, cur = [], node
        while cur in by_id:
            chain.append(cur)
            cur = by_id[cur]["parent"]
        p = np.asarray(v, float)
        for name in chain:
            t = clip.get(name)
            if t and t["quats"]:
                p = np.array([_turn_by(t["quats"][frame], x) for x in p])
            parent = by_id[name]["parent"]
            p = p + (np.array(t["pos"][frame]) if t and t["pos"] else
                     pivots[name] - (pivots[parent] if parent in by_id else 0))
        out.append(p)
    return np.concatenate(out)


def _planted(clip, nodes, pivots, feet, units_per_m):
    """([planted foot speeds in m/s], planted share of the frames, mean foot height span in world units)."""
    frames = next(iter(clip.values()))["frames"]
    if frames < 3 or any(not v for v in feet.values()):
        raise MechError("empty foot audit")
    speeds, planted, spans = [], np.zeros(frames - 1, bool), []
    for v in feet.values():
        p = np.array([posed(clip, nodes, pivots, v, f).mean(0) for f in range(frames)])
        down = p[:-1, 1] <= p[:, 1].min() + 0.2 * units_per_m
        planted |= down
        spans.append(float(np.ptp(p[:-1, 1][down])))
        speeds += list((np.diff(p[:, 2]) * 30.0 / units_per_m)[down])
    return speeds, float(planted.mean()), max(spans)


def foot_slide(clip, nodes, pivots, feet, speed_mps, units_per_m=5.01):
    """(rms slide in m/s, planted share of the frames, mean foot height span in world units).
    A foot is planted while its mean height is within 0.2 m of its lowest; its slide is its mean backward
    speed minus the body speed. `feet` is {"l": {node: verts}, "r": {...}}."""
    speeds, share, span = _planted(clip, nodes, pivots, feet, units_per_m)
    return float(np.sqrt(np.mean(np.square(np.array(speeds) - speed_mps)))), share, span


def fitted_rate(clip, nodes, pivots, feet, body_mps, units_per_m=5.01):
    """The play rate (times the clip's 30 frames a second) at which the planted feet slide least from `body_mps`:
    the least squares fit of rate * foot speed to the body speed."""
    v = np.array(_planted(clip, nodes, pivots, feet, units_per_m)[0])
    return float(body_mps * v.sum() / np.square(v).sum())


def retimed(agl, factor, name_size):
    """The clip `agl` with every track's frame rate times `factor`: the same steps, played faster."""
    out, o = bytearray(agl), 8
    for _ in range(struct.unpack_from("<i", agl, 4)[0]):
        o += name_size
        _shape, _frames, fr, _tick, qb, pb = struct.unpack_from("<iiffii", agl, o)
        struct.pack_into("<f", out, o + 8, fr * factor)
        o += 24 + qb + pb
    return bytes(out)


def clip_entries(script, mech):
    """{"walk": entry name, "run": entry name} in props.mw4 from the mech's `.animscript` text: its `!Walk=` and `!Run=` lines, with
    `$(NAME)` taken from the `!NAME=value` lines. Some mechs borrow another mech's clips (hunchback: hellspawn's)."""
    defs = {}
    for line in script.splitlines():
        m = re.match(r"!(\w+)\s*=\s*(.*?)\s*$", line)
        if m:
            defs[m[1].lower()] = m[2]
    out = {}
    for clip in ("walk", "run"):
        text = defs.get(clip, "")
        for _ in range(8):
            text = re.sub(r"\$\((\w+)\)", lambda k: defs.get(k[1].lower(), k[0]), text)
        low = text.lower().replace("/", BS)
        if "$(" in low or not low.startswith("content" + BS + "mechs" + BS):
            raise MechError("the animscript of %s names no %s clip" % (mech, clip))
        out[clip] = low[len("content" + BS):] + ".mw4anim"
    return out


def own_anims(props, mech):
    """{"walk": Anim or reason, "run": Anim or reason} of the mech's own clips from an opened props.mw4. A clip that does not decode
    or is encrypted comes back as the reason text; the host's clip stays then."""
    try:
        script = props.read("mechs" + BS + mech + BS + mech + ".animscript")
        if isinstance(script, Encrypted):
            raise MechError("animscript is encrypted")
        names = clip_entries(script.decode("latin-1"), mech)
    except (KeyError, MechError) as x:
        return {c: "no animscript clip: %s" % x for c in ("walk", "run")}
    out = {}
    for clip, entry in names.items():
        try:
            raw = props.read(entry)
            if isinstance(raw, Encrypted):
                raise MechError("encrypted")
            out[clip] = parse_anim(raw)
            out[clip].entry = entry
        except (KeyError, MechError, ArmatureError) as x:
            out[clip] = "%s: %s" % (entry, x)
    return out


def _quat_mul(a, b):
    (ax, ay, az, aw), (bx, by, bz, bw) = a, b
    return np.array([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz])


def foot_path(arm, anim, site, times):
    """[n, 3] MW4-frame position in metres of `site` at the clip seconds `times`: each joint's rest matrix with the clip's position
    and rotation in place of its own."""
    chain, j = [], next(j for j, ss in arm.sites.items() if any(s.name == site for s in ss))
    pos = np.array(next(s for s in arm.sites[j] if s.name == site).position, float)
    while j:
        chain.append(j)
        j = arm.joints[j].parent
    out = []
    for t in times:
        m = np.eye(4)
        for name in chain[::-1]:
            local = np.eye(4)
            local[:3] = np.array(arm.joints[name].matrix, float).reshape(3, 4)
            ch = anim.channels.get(name, {})
            if "pos" in ch:
                local[:3, 3] = sample_keys(*ch["pos"], t, False)
            if "rot" in ch:
                x, y, z, w = sample_keys(*ch["rot"], t, True)
                local[:3, :3] = local[:3, :3] @ np.array([
                    [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                    [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                    [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
            m = m @ local
        out.append((m @ np.r_[pos, 1.0])[:3])
    return np.array(out)


def touchdown(arm, anim, site):
    """Second of the clip at which the foot `site` comes down and stays within 0.15 m of its lowest."""
    ts = np.arange(120) * anim.duration / 120
    low = foot_path(arm, anim, site, ts)[:, 1]
    down = low <= low.min() + 0.15
    starts = [i for i in range(len(ts)) if down[i] and not down[i - 1]]
    if len(starts) != 1:
        raise MechError("%s comes down %d times in a cycle" % (site, len(starts)))
    return float(ts[starts[0]])


def own_tracks(arm, anim, nodes, fit, at_root, frames, foot_down, rate_hint=None):
    """{host node: {"frames", "quats", "pos"}} of the host's clip nodes, turned by the MW4 clip `anim`.
    The cycle is cut into `frames` - 1 steps and starts so that the right foot comes down at frame `foot_down` (the host's gesture
    block says there: footprints and dust follow it). A clip rotation replaces the rest rotation, so every joint it turns must rest
    unrotated; the hip joint (a node of the host that no clip turns) is folded into the torso, which sits under it in MW4."""
    for name in {"joint_root", "joint_hip", "joint_torso"} | {PIVOTS[n] for n in nodes if n in PIVOTS}:
        if name in arm.joints:
            rot = np.array(arm.joints[name].matrix, float).reshape(3, 4)[:, :3]
            if not np.allclose(rot, np.eye(3), atol=1e-3):
                raise MechError("%s rests rotated: its clip rotation is not read against that" % name)
    if "joint_root" not in anim.channels or "rot" not in anim.channels["joint_root"] or "pos" not in anim.channels["joint_root"]:
        raise MechError("the clip has no root motion")
    step = anim.duration / (frames - 1)
    t0 = touchdown(arm, anim, "site_rfoot") - foot_down * step
    rest = np.array(arm.joints["joint_root"].matrix, float).reshape(3, 4)[:, 3]
    ident = np.array([0.0, 0.0, 0.0, 1.0])

    def rot(joint, t):
        ch = anim.channels.get(joint, {})
        return sample_keys(*ch["rot"], t, True) if "rot" in ch else ident

    out = {}
    for node in nodes:
        quats, pos = [], None
        for f in range(frames):
            t = (t0 + f * step) % anim.duration
            if node == "joint_root":
                pos = pos or []
                pos.append(tuple(at_root + fit.k * turn(sample_keys(*anim.channels[node]["pos"], t, False) - rest)))
            q = (_quat_mul(rot("joint_hip", t), rot("joint_torso", t)) if node == "joint_torso" else
                 rot(PIVOTS[node], t) if node in PIVOTS else rot(node, t))
            quats.append((-q[0], q[1], -q[2], q[3]))  # the half turn about Y of `turn`, applied to the rotation axis
        out[node] = {"frames": frames, "quats": quats, "pos": pos}
    return out


def pack_agl(tracks, gltf_to_agl):
    """The bytes of a clip file for `tracks` (the layout gltf_to_agl.read_agl reads): 30 frames a second."""
    out = struct.pack("<Ii", gltf_to_agl.ANIM_VERSION, len(tracks))
    for name, t in tracks.items():
        qb = struct.pack("<%df" % (4 * t["frames"]), *[c for q in t["quats"] for c in q])
        pb = struct.pack("<%df" % (3 * t["frames"]), *[c for p in t["pos"] for c in p]) if t["pos"] else b""
        out += name.encode("ascii").ljust(gltf_to_agl.NODE_ID, b"\0")
        out += struct.pack("<iiffii", -1, t["frames"], gltf_to_agl.FRAME_RATE, gltf_to_agl.TICK_RATE, len(qb), len(pb)) + qb + pb
    return out


def painted(rgba, paint=PAINT):
    """[h, w, 3] skin. An MW4 skin is markings and wear in RGB over a paint whose shaded coverage is alpha.
    MC2 repaints every pixel where one channel is 3x both others (mech3d setPaintScheme), so the lower
    channels are lifted out of that rule: rust must not turn into the team colour."""
    a = rgba.astype(float)
    out = np.clip(np.rint(a[..., :3] + a[..., 3:] / 255.0 * np.array(paint, float)), 0, 255)
    floor = np.floor(out.max(-1, keepdims=True) / 3) + 1
    mask = (np.sort(out, -1)[..., 1:2] < floor) & (out.max(-1, keepdims=True) >= 16)
    return np.where(mask, np.maximum(out, floor), out).astype(np.uint8)


def _tga(im):
    s = io.BytesIO()
    im.save(s, format="TGA")
    return s.getvalue()


def game_model(core, name):
    """{"tons", "run"} of a mech from its `{GameModel}` record in core.mw4 (fields: see GAME_MODEL above)."""
    try:
        raw = core.read("mechs" + BS + name + BS + name + "." + GAME_MODEL)
    except KeyError:
        raise MechError("mech has no %s record" % GAME_MODEL)
    if isinstance(raw, Encrypted) or len(raw) != GAME_MODEL_SIZE:
        raise MechError("mech record is encrypted or not %d bytes" % GAME_MODEL_SIZE)
    tons, again, run = (struct.unpack_from("<f", raw, o)[0] for o in (GM_TONS, GM_TONS_AGAIN, GM_RUN))
    if tons != again or not 20 <= tons <= 100 or not 1 <= run <= 60:
        raise MechError("mech record weighs %g/%g t and runs %g m/s: not a mech" % (tons, again, run))
    return {"tons": float(tons), "run": float(run)}


def build(arm, parts, skin_tga, stock, name, display, model, anims=None):
    """({relative path: bytes}, report). `stock`: bytes of the host's .tgl, .ini, .csv and clips by extension.
    `model`: game_model() of the mech. `anims`: own_anims() of the mech; a clip it holds as an Anim replaces the host's, one it holds
    as a reason stays the host's (the report says which). The foot sites go where the feet slide less: at the MW4 site or at the
    middle of the sole (the MW4 site on a tie)."""
    tries = [_build(arm, parts, skin_tga, stock, name, display, model, anims, False)]
    alias_toes(arm, anims or {}, parts)
    if sole_points(parts, arm, routes(parts, arm, skin_of(parts)), skin_of(parts)):
        tries.append(_build(arm, parts, skin_tga, stock, name, display, model, anims, True))
    return min(tries, key=lambda t: max(t[1]["slide_%s_pct_of_body" % c][1] for c in ("walk", "run")))


def _build(arm, parts, skin_tga, stock, name, display, model, anims, sole_site):
    for p in ("tools/mech_import", "docs/howto/examples/add-a-mech/chassis"):
        sys.path.insert(0, str(ROOT / p))
    import gltf_to_agl
    import make_chassis_mod as recipe
    import tgl_nodes
    nodes = tgl_nodes.parse_tgl(stock["tgl"])["nodes"]
    alias_toes(arm, anims or {}, parts)
    pivots, fit = new_pivots(nodes, arm)
    skin = skin_of(parts)
    route = routes(parts, arm, skin)
    for k, v in (sole_points(parts, arm, route, skin) if sole_site else {}).items():
        pivots[k] = fit(v)
    stem = "mw4_" + name
    im = Image.open(io.BytesIO(skin_tga), formats=["TGA"])
    if max(im.size) > 2048:
        raise MechError("skin too large")
    im = Image.fromarray(painted(np.asarray(im.convert("RGBA"))))
    s = io.BytesIO()
    im.save(s, format="PNG")
    files, report = {}, {"stem": stem, "host": HOST, "units_per_m": round(fit.k, 4), "foot_site": "sole" if sole_site else "mw4"}
    clips = {c: gltf_to_agl.read_agl(stock[c]) for c in ("walk", "run")}
    driven = {k for c in clips.values() for k, t in c.items() if t["quats"] or t["pos"]}
    extra = {n for _, n in route.values()}  # a foot shell on joint_?foot makes that node one the clips turn
    # the dust and footprints follow the node that carries the foot's sole: the shell's own node, else the toe the mech turns
    sole = {}
    for q in "lr":
        node = next((n for k, (_, n) in route.items() if k[0] == q), "joint_%sbtoe" % q if "joint_%sbtoe" % q in arm.joints and
                    arm.joints["joint_%sbtoe" % q] is arm.joints.get("joint_%stoe" % q) else None)
        if node:
            sole["dust_%sfoot" % q] = node
    rignodes = [dict(n, parent=sole.get(n["id"], n["parent"])) for n in nodes]
    for lod, level in ((0, 0), (1, 2)):
        rig, at, meshes = seat(rignodes, pivots, place(parts, arm, fit, pivots, level, skin, route), driven | extra)
        doc, blob = glb(rig, at, meshes, stem, s.getvalue())
        out = io.BytesIO()
        _write_glb(out, doc, blob)
        files["data/tgl/%s%s.glb" % (stem, "_lod1" if lod else "")] = out.getvalue()
        report["triangles_lod%d" % lod] = int(sum(len(m[3]) for m in meshes.values()))
        if not lod:
            ys = np.concatenate([m[0][:, 1] + at[k][1] for k, m in meshes.items()])
            report["height_wu"], report["sole_wu"] = round(float(ys.max()), 2), round(float(ys.min()), 2)
            feet = {q: {k: m[0] for k, m in meshes.items() if k == "ca_%sfoot" % q or
                        (k.startswith("mw4_" + q) and k.endswith(("toe", "foot")))} for q in "lr"}
            stock_pivots = {n["id"]: np.array(n["pivot"], float) for n in nodes}
            sites = {q: {"dust_%sfoot" % q: np.zeros((1, 3))} for q in "lr"}
            for clip, speed in (("walk", stock["walk_mps"]), ("run", stock["run_mps"])):
                c, agl = clips[clip], stock[clip]
                own = (anims or {}).get(clip, "no own clips asked for")
                if isinstance(own, str):
                    report["clip_" + clip] = "host: " + own
                else:
                    try:
                        agl = pack_agl(own_tracks(arm, own, sorted(set(c) | extra), fit, at["joint_root"], next(iter(c.values()))["frames"],
                                                  stock.get(clip + "_down", 0)), gltf_to_agl)
                        report["clip_" + clip] = "own: " + own.entry
                    except MechError as x:
                        report["clip_" + clip] = "host: %s" % x
                host_clip = c
                if agl is not stock[clip]:
                    c = gltf_to_agl.read_agl(agl)
                # the body goes `speed` times the speed scale: the clip plays at the rate where the foot sites keep up best
                body = speed * speed_scale(model["run"], stock["run_mps"])
                pct = [100 * foot_slide(h, rig, at, sites, body / r)[0] * r / body
                       for h, r in ((h, fitted_rate(h, rig, at, sites, body)) for h in (host_clip, c))]
                if c is not host_clip and pct[1] > max(pct[0], OWN_SLIDE_PCT):
                    report["clip_" + clip] = "host: the mech's own clip slides %.1f%% of the body speed, the host's %.1f%%" % (pct[1], pct[0])
                    c, agl = host_clip, stock[clip]
                a = foot_slide(c, rig, at, feet, speed)
                b = foot_slide(host_clip, nodes, stock_pivots, stock["feet"], speed)
                rate = fitted_rate(c, rig, at, sites, body)
                if not 0.2 <= rate <= 5:
                    raise MechError("the %s clip needs a play rate of %.2f times: not a walk" % (clip, rate))
                files["data/tgl/%s_%s.agl" % (stem, clip)] = retimed(agl, rate, gltf_to_agl.NODE_ID)
                report["play_rate_" + clip] = round(rate, 3)
                report["slide_%s_before_after_mps" % clip] = [round(foot_slide(c, rig, at, sites, body)[0], 2),
                                                              round(foot_slide(c, rig, at, sites, body / rate)[0] * rate, 2)]
                report["body_%s_mps" % clip] = round(body, 2)
                # percent of the body speed, the host's clip and then this one, each at its own best rate: at the foot sites
                # (the nodes where the game puts footprints and dust), and at the mean of the foot meshes
                for key, spots in (("pct_of_body", sites), ("mesh_pct_of_body", feet)):
                    report["slide_%s_%s" % (clip, key)] = [
                        round(100 * foot_slide(h, rig, at, spots, body / r)[0] * r / body, 1)
                        for h, r in ((host_clip, fitted_rate(host_clip, rig, at, sites, body)), (c, rate))]
                report["slide_%s_pct_of_body_own_first" % clip] = round(pct[1], 1)
                report["foot_slide_" + clip] = dict(zip(
                    ("body_mps", "mw4_mps", "mw4_planted", "mw4_span_wu", "stock_mps", "stock_planted", "stock_span_wu"),
                    (round(x, 2) for x in (speed, *a, *b))))
    # the host's tonnage and payload: its loadouts come along and must fit
    found = [re.search(key + rb",(\d+)", stock["csv"]) for key in (rb"Tonnage", rb"Load Index")]
    if not all(found):
        raise MechError("host table lacks Tonnage or Load Index")
    tonnage, payload = (float(m[1]) for m in found)
    tonnage = model["tons"]  # the table and the chassisdef weigh the same
    payload = payload_for(tonnage, payload)
    report["tons"], report["run_mps"] = tonnage, model["run"]
    report["speed_scale"] = round(speed_scale(model["run"], stock["run_mps"]), 4)
    report["not_fed"] = "host values kept: turn rate, torso twist, jump, walk gait, fields 108/700/720-728"
    ini = scale_gestures(recipe.make_ini(stock["ini"].decode("latin-1"), HOST, stem + "_walk").replace(recipe.MESH, stem),
                         speed_scale(model["run"], stock["run_mps"]))
    fit_text = (recipe.CHASSISDEF.replace("howto:boxwalker", "mw4:" + name).replace(recipe.STEM, stem)
                .replace(" (docs/howto/add-a-mech.md)", "").replace("f Tonnage = 30.0", "f Tonnage = %.1f" % tonnage)
                .replace("f EmptyMass = 12.0", "f EmptyMass = %.1f" % (tonnage - payload))
                .replace("f Payload = 18.0", "f Payload = %.1f" % payload)
                .replace("the add-a-mech example chassis", "converted from the player's own files"))
    tga = _tga(im.convert("RGBA"))
    files.update({"data/tgl/%s.ini" % stem: ini.encode("latin-1"), "data/tgl/%s.tga" % stem: tga,
                  "data/tgl/128/%s.tga" % stem: tga,
                  "data/anim_overrides/%s_run.agl" % stem: files["data/tgl/%s_run.agl" % stem],
                  "data/anim_overrides/anims.json": json.dumps({"overrides": [{
                      "type": "anim", "replaces": "mech:" + stem, "gesture": "Run", "source": stem + "_run.agl",
                      "fallback": "stock"}]}, indent=2).encode("ascii"),
                  "data/objects/%s.csv" % stem: chassis_table(
                      recipe.make_csv(stock["csv"], display), display, tonnage, model["run"]),
                  "data/defs/chassis/mw4/%s/chassisdef.fit" % name: fit_text.replace("\n", "\r\n").encode("ascii"),
                  "mod.json": (json.dumps({
                      "schema": "mc2-mod/1", "id": stem, "name": display, "version": "1.0.0", "type": "assets",
                      "dependencies": [], "capabilities": ["imported_mechs", "package_chassis"],
                      "description": "Converted on this PC from the player's own files. Do not share."},
                      indent=2) + "\n").encode("ascii")})
    return files, report


def payload_for(tons, host_payload):
    """The host's loadout comes along: its weight, at most half the tonnage, so EmptyMass stays above 0."""
    return min(host_payload, float(int(tons / 2)))


def speed_scale(run, host_run):
    """Factor for every gesture velocity of the host's ini that makes the game run the mech at `run` m/s: the host's run gesture is `host_run`."""
    return run / host_run


def scale_gestures(ini, factor):
    """The ini with every gesture velocity (`f StartVel=`, `f EndVel=`) times `factor`: the clips play as they are, the body goes faster."""
    return re.sub(r"(?m)^(f (?:Start|End)Vel=)([-\d.]+)", lambda m: "%s%.6f" % (m[1], float(m[2]) * factor), ini)


def chassis_table(raw, display, tons, run):
    """The host's chassis table as the converted mech's: it names itself (cell DescIndex 0 makes the game print the
    MechName, not the host's string-table name), weighs `tons`, runs `run` m/s (a whole number) and has no figure
    cell of the host's."""
    out = io.StringIO()
    rows = list(csv.reader(io.StringIO(raw.decode("latin-1"))))
    for r, col, value in ((5, 2, "0"), (3, 5, "%g" % tons), (7, 5, str(int(round(run)))),
                          (12, 2, str(NO_ICON))):  # the game's row and column numbers
        if len(rows) < r or len(rows[r - 1]) < col:  # its columns start one right of the list index
            raise MechError("host table has no cell row %d column %d" % (r, col))
        rows[r - 1][col - 1] = value
    csv.writer(out, lineterminator="\r\n").writerows(rows)
    return out.getvalue().encode("latin-1")


def _write_glb(out, doc, blob):
    js = json.dumps(doc, separators=(",", ":")).encode()
    js += b" " * (-len(js) % 4)
    blob += b"\0" * (-len(blob) % 4)
    out.write(struct.pack("<4sII", b"glTF", 2, 28 + len(js) + len(blob)))
    out.write(struct.pack("<I4s", len(js), b"JSON") + js + struct.pack("<I4s", len(blob), b"BIN\0") + blob)


def static_glb(name, prims):
    """GLB bytes of one building or prop; prims = [(texture, verts, normals, uvs, tris)] in MW4 metres.
    The object's MC2 shape frame is (-X, Y, -Z) of MW4 (x west, z north, so a placed copy turns about Y alone) and the
    game reads a mod mesh with x and y negated: glTF = (X, -Y, -Z) * 5.01, which keeps the winding (a half turn)."""
    from .heights import UNITS_PER_M
    flip = np.array((1.0, -1.0, -1.0))
    textures = sorted({p[0] for p in prims})
    doc = {"asset": {"version": "2.0", "generator": "mw4_convert"}, "scene": 0, "scenes": [{"nodes": [0]}],
           "nodes": [{"mesh": 0, "name": name}], "meshes": [{"name": name, "primitives": []}], "accessors": [],
           "bufferViews": [], "images": [{"uri": t + ".png"} for t in textures],
           "textures": [{"source": i} for i in range(len(textures))],
           "materials": [{"name": t, "doubleSided": True, "pbrMetallicRoughness": {
               "baseColorTexture": {"index": i}, "metallicFactor": 0.0, "roughnessFactor": 1.0}}
               for i, t in enumerate(textures)]}
    blob = bytearray()

    def accessor(a, kind, ctype, target, **kw):
        blob.extend(b"\0" * (-len(blob) % 4))
        doc["bufferViews"].append({"buffer": 0, "byteOffset": len(blob), "byteLength": a.nbytes, "target": target})
        blob.extend(a.tobytes())
        doc["accessors"].append({"bufferView": len(doc["bufferViews"]) - 1, "componentType": ctype,
                                 "count": len(a), "type": kind, **kw})
        return len(doc["accessors"]) - 1
    for tex, v, n, uv, f in prims:
        pos = (v * flip * UNITS_PER_M).astype("<f4")
        at = {"POSITION": accessor(pos, "VEC3", 5126, 34962, min=[float(x) for x in pos.min(0)],
                                   max=[float(x) for x in pos.max(0)]),
              "NORMAL": accessor((n * flip).astype("<f4"), "VEC3", 5126, 34962),
              "TEXCOORD_0": accessor(uv.astype("<f4"), "VEC2", 5126, 34962)}
        doc["meshes"][0]["primitives"].append({"attributes": at, "mode": 4, "material": textures.index(tex),
                                               "indices": accessor(f.astype("<u2").ravel(), "SCALAR", 5123, 34963)})
    doc["buffers"] = [{"byteLength": len(blob)}]
    out = io.BytesIO()
    _write_glb(out, doc, bytes(blob))
    return out.getvalue()


def shape_vertices(tgl):
    """{shape node: [n, 3] vertices relative to its pivot} of a stock binary shape (layout: tgl_nodes.py)."""
    sys.path.insert(0, str(ROOT / "tools/mech_import"))
    import tgl_nodes as t
    _, count, textures = struct.unpack_from("<iii", tgl, 0)
    o, out = 12 + textures * t.TG_TEXTURE, {}
    for _ in range(count):
        (kind,), o = struct.unpack_from("<i", tgl, o), o + 4
        v = None
        if kind == t.SHAPE_NODE:
            (nv,) = struct.unpack_from("<i", tgl, o)
            v = np.frombuffer(tgl, "<f4", nv * 7, o + 4).reshape(nv, 7)[:, :3].astype(float)
            o += 4 + nv * t.VERTEX
            o += 4 + struct.unpack_from("<i", tgl, o)[0] * t.TRIANGLE
            o += 4 + struct.unpack_from("<i", tgl, o)[0] * t.TINY_TEXTURE
        name = tgl[o + 24:o + 24 + t.TG_NODE_ID].split(b"\0")[0].decode("ascii", "replace")
        o += 24 + 2 * t.TG_NODE_ID
        if v is not None:
            out[name] = v
    return out


def host_files(pak):
    """The host's stock files from an opened stock pack (zipfile)."""
    get = pak.read
    tgl = get("data/tgl/%s.tgl" % HOST)
    ini = get("data/tgl/%s.ini" % HOST)
    v = shape_vertices(tgl)
    feet = {s: {k: m for k, m in v.items() if k == "ca_%sfoot" % s or (k.startswith("joint_" + s) and k.endswith("toe"))}
            for s in "lr"}
    return {"tgl": tgl, "ini": ini, "csv": get("data/objects/%s.csv" % HOST), "feet": feet,
            "walk": get("data/tgl/%swalk.agl" % HOST), "run": get("data/tgl/%srun.agl" % HOST),
            "walk_mps": _gesture_speed(ini, 4), "run_mps": _gesture_speed(ini, 7),
            "walk_down": _gesture_frame(ini, 4, "RightFootDown0"), "run_down": _gesture_frame(ini, 7, "RightFootDown0")}


def _gesture_frame(ini, n, key):
    m = re.search(r"(?is)\[Gestures%d\].*?%s\s*=\s*(\d+)" % (n, key), ini.decode("latin-1"))
    if not m:
        raise MechError("host has no %s in gesture %d" % (key, n))
    return int(m[1])


def _gesture_speed(ini, n):
    m =re.search(r"(?is)\[Gestures%d\].*?StartVel\s*=\s*([-\d.]+)" % n, ini.decode("latin-1"))
    if not m:
        raise MechError("host has no gesture %d" % n)
    return float(m[1])
