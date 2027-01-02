#!/usr/bin/env python3
"""Convert a umodel-exported MechWarrior 5 mech (skeletal mesh glTF + PSA clips) into the rigid-part skinned GLB
the engine's mech importer takes (one mesh per bone, one single-joint skin per mesh, atlas_* clip names).

Code only: inputs and outputs are the owner's own extracted files and stay outside git.

  py -3 tools/mw5_mechs/build_glb.py --skm Timberwolf_SKM.gltf --anim-dir <dir with *.psa> --out madcat.glb \
      --image mw5_madcat_alb.png [--scale 1.0]
"""
from __future__ import annotations

import argparse
import base64
import json
import struct
import sys
from pathlib import Path

import numpy as np

if __package__:
    from .ue_basis import psa_quat_to_gltf, psa_pos_to_gltf
else:
    from ue_basis import psa_quat_to_gltf, psa_pos_to_gltf

DEFAULT_RECIPE = Path(__file__).with_name("recipes") / "timberwolf.json"


def load_recipe(path=DEFAULT_RECIPE):
    recipe = json.loads(Path(path).read_text())
    if recipe["schema"] != "mw5-mech-recipe/1":
        raise ValueError("unsupported MW5 recipe schema")
    return recipe


# The base clip map (the Timber Wolf recipe's): the offline basis verifier and make_mech's hold clips use it. Inline, because
# the modkit leaves the Clans recipe out and every MW5 script imports this module.
CLIPS = {"Stand": "atlas_moveCoreIdle",
         "WalkForward_Straight": "atlas_moveCoreWalkFwd",
         "RunForward_Straight": "atlas_moveCoreRunFwd",
         "WalkBackward_Straight": "atlas_moveCoreWalkBwd",
         "WalkForward_LeftLimp": "atlas_moveCoreWalkLimpFwdLeft",
         "WalkForward_RightLimp": "atlas_moveCoreWalkLimpFwdRight",
         "Stand_Turn_Left": "atlas_moveCoreTurnLeftIdle",
         "Stand_Turn_Right": "atlas_moveCoreTurnRightIdle",
         "Jumpjetting_Neutral": "atlas_moveJumpUpIdle"}


def quat_to_mat(q):
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), 0],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), 0],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), 0],
                     [0, 0, 0, 1]])


def trs_mat(n):
    m = quat_to_mat(n.get("rotation", [0, 0, 0, 1]))
    m[:3, 3] = n.get("translation", [0, 0, 0])
    return m


def read_accessor(g, buf, i):
    a = g["accessors"][i]
    bv = g["bufferViews"][a["bufferView"]]
    n = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a["type"]]
    dt = {5126: "<f4", 5123: "<u2", 5121: "u1", 5125: "<u4"}[a["componentType"]]
    off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
    arr = np.frombuffer(buf, dtype=dt, count=a["count"] * n, offset=off)
    return arr.reshape(a["count"], n) if n > 1 else arr


def actorx_chunks(path):
    d = Path(path).read_bytes()
    off, ch = 0, {}
    while off < len(d):
        if len(d) - off < 32:
            raise ValueError("truncated ActorX chunk header")
        name, _flags, size, cnt = struct.unpack_from("<20sIII", d, off)
        off += 32
        ch[name.split(b"\0")[0].decode()] = (off, size, cnt)
        off += size * cnt
        if off > len(d):
            raise ValueError("truncated ActorX chunk data")
    return d, ch


def read_psk(path):
    """Read REFSKELT (FNamedBoneBinary): name, parent, xyzw, centimetres."""
    d, ch = actorx_chunks(path)
    o, size, cnt = ch["REFSKELT"]
    if size != 120:
        raise ValueError(f"unsupported REFSKELT record size {size}")
    bones = []
    for i in range(cnt):
        name, _flags, _children, parent, *pose = struct.unpack_from("<64sIii4f3ff3f", d, o + i * size)
        bones.append({"name": name.split(b"\0")[0].decode(), "parent": parent,
                      "quat": pose[:4], "pos": pose[4:7]})
    return bones


def read_psa(path):
    d, ch = actorx_chunks(path)
    o, size, cnt = ch["BONENAMES"]
    names = [struct.unpack_from("<64s", d, o + i * size)[0].split(b"\0")[0].decode() for i in range(cnt)]
    o, _, _ = ch["ANIMINFO"]
    _n, _g, nb, _ri, _ks, _kq, _kr, _tt, rate, _sb, _fr, nframes = struct.unpack_from("<64s64siiiifffiii", d, o)
    o, size, cnt = ch["ANIMKEYS"]
    if size != 32 or cnt != nframes * nb or nb != len(names) or rate <= 0:
        raise ValueError("inconsistent PSA animation dimensions/rate")
    keys = np.frombuffer(d, dtype="<f4", count=cnt * 8, offset=o).reshape(nframes, nb, 8)
    return names, keys, float(rate), nframes


def read_buffer(g, path):
    uri = g["buffers"][0]["uri"]
    return base64.b64decode(uri.split(",", 1)[1]) if uri.startswith("data:") else (Path(path).parent / uri).read_bytes()


def selected_meshes(g):
    if "bridge" not in g.get("extras", {}):
        return g["meshes"]
    # Native exports retain extra LODs outside the default scene.
    stack, meshes = list(g["scenes"][g.get("scene", 0)]["nodes"]), []
    while stack:
        node = g["nodes"][stack.pop()]
        stack += node.get("children", [])
        if "mesh" in node:
            meshes.append(g["meshes"][node["mesh"]])
    return meshes


def split_parts(g, buf):
    """The same dominant-first-corner split for hulls and attached weapons."""
    parts, pairs = {}, {}
    total, mixed = 0, 0
    for mesh in selected_meshes(g):
        for pr in mesh['primitives']:
            at = pr['attributes']
            pos, nrm, uv = [read_accessor(g, buf, at[k]).astype(np.float32)
                            for k in ('POSITION', 'NORMAL', 'TEXCOORD_0')]
            if 'JOINTS_0' not in at and 'WEIGHTS_0' not in at:
                dom = np.zeros(len(pos), dtype=int)  # static weapon: one rigid part
            else:
                j = read_accessor(g, buf, at['JOINTS_0']).astype(int)
                w = read_accessor(g, buf, at['WEIGHTS_0'])
                dom = j[np.arange(len(j)), np.argmax(w, axis=1)]
            idx = read_accessor(g, buf, pr['indices']).astype(np.int64).reshape(-1, 3)
            total += len(idx)
            for corners in dom[idx]:
                bones = sorted(set(map(int, corners)))
                if len(bones) > 1:
                    mixed += 1
                    for a in range(len(bones)):
                        for b in range(a + 1, len(bones)):
                            pair = (bones[a], bones[b])
                            pairs[pair] = pairs.get(pair, 0) + 1
            for b in np.unique(dom[idx[:, 0]]):
                tri = idx[dom[idx[:, 0]] == b]
                used, inv = np.unique(tri.ravel(), return_inverse=True)
                parts.setdefault(int(b), []).append((pos[used], nrm[used], uv[used], inv.reshape(-1, 3), pr.get("material", 0)))
    return parts, total, mixed, pairs


TOUCH_M = .05   # a part this close to the body or to a mounted part sits on it


def surface_points(pos, tri, step=.02):
    """Points on the triangles, at most step metres apart along their edges (100 per edge at most)."""
    p = pos[tri]
    n = np.clip(np.ceil(np.linalg.norm(p - np.roll(p, 1, axis=1), axis=2).max(1) / step), 1, 100).astype(int)
    out = []
    for k in np.unique(n):
        u, v = np.meshgrid(np.arange(k + 1), np.arange(k + 1))
        u, v = u[u + v <= k] / k, v[u + v <= k] / k
        out.append((np.stack([1 - u - v, u, v], 1) @ p[n == k]).reshape(-1, 3))
    return np.concatenate(out)


def least_distance(a, b, limit):
    """The smallest distance between two point clouds when it is at most limit, else inf. numpy only: the Python that ships in
    the modkit holds no scipy.spatial. Points go into cells of edge limit, so only neighbour cells can hold a pair."""
    a, b = np.asarray(a, float), np.asarray(b, float)
    low = b.min(0) - limit
    high, near = b.max(0) + limit, [a[:0]]
    for start in range(0, len(a), 1 << 16):   # in blocks, one axis after the other: a body has tens of millions of points
        c = a[start:start + (1 << 16)]
        for axis in range(3):
            c = c[np.flatnonzero((c[:, axis] >= low[axis]) & (c[:, axis] <= high[axis]))]
        near.append(c)
    a = np.concatenate(near)
    if not len(a):
        return np.inf
    span = np.floor((b.max(0) + limit - low) / limit).astype(np.int64) + 3
    weight = np.array([1, span[0], span[0] * span[1]])
    def keys(points):
        return (np.floor((points - low) / limit).astype(np.int64) + 1) @ weight
    order = np.argsort(key := keys(a))
    a, key, home = a[order], key[order], keys(b)
    order = np.argsort(home)   # searched in order: many times faster than at random places
    b, home = b[order], home[order]
    best = np.inf
    for step in np.stack(np.meshgrid([0], [-1, 0, 1], [-1, 0, 1]), -1).reshape(-1, 3) @ weight:   # x neighbours have keys in a row
        first, last = np.searchsorted(key, home + step - 1, "left"), np.searchsorted(key, home + step + 1, "right")
        rows = np.flatnonzero(last > first)
        count = (last - first)[rows]
        ends = np.cumsum(count)
        start = 0
        while start < len(rows):   # blocks of about two million pairs
            stop = max(start + 1, int(np.searchsorted(ends, (ends[start - 1] if start else 0) + 2_000_000, "right")))
            n, r = count[start:stop], rows[start:stop]
            inside = np.arange(n.sum()) - np.repeat(np.cumsum(n) - n, n)
            d = b[np.repeat(r, n)] - a[np.repeat(first[r], n) + inside]
            best = min(best, float(np.einsum("ij,ij->i", d, d).min()))
            start = stop
    return best ** .5 if best <= limit * limit else np.inf


def nearest(a, b, limit, first):
    """least_distance, tried with small cells first: a part that touches is found without the pairs of the wide search."""
    while first < limit:
        if (d := least_distance(a, b, first)) <= first:
            return d
        first *= 2
    return least_distance(a, b, limit)


def part_gaps(body, parts, limit=TOUCH_M, reach=1.0):
    """Metres from each part to the body or to a part that is itself mounted (within limit of them); all are point clouds.
    Measured up to reach: a part farther away gets reach."""
    gaps, todo, near = [reach] * len(parts), set(range(len(parts))), [body]
    while near:
        for i in todo:   # the wide search costs minutes on all points, so only a part that touches nothing gets it, on some of them
            for points in near:
                d = nearest(points, parts[i], limit, limit / 8)
                d = d if d <= limit else nearest(points, parts[i][::50], reach, limit)
                gaps[i] = min(gaps[i], d)
        mounted = [i for i in sorted(todo) if gaps[i] <= limit]
        todo -= set(mounted)
        near = [parts[i] for i in mounted]
    return gaps


def build(skm_path, anim_dir, out_path, image_name, clips=None, attachments=(), recipe=None, optional=(), report=None, cockpit=()):
    """optional: the attachments that only fill an empty slot. One that has no bone or file, or that floats, is left out with a
    line; any other attachment without its bone stops the build. report: a list that gets (source, bone, gap in cm, why left out).
    cockpit: (positions, triangles) on the cockpit bone that add_cockpit.py adds later; a head part may sit on them."""
    report = [] if report is None else report
    recipe = load_recipe() if recipe is None else recipe
    rename = recipe["bone_rename"]
    node_map = recipe["mc2"]["nodes"]
    skm = Path(skm_path)
    g = json.loads(skm.read_text())
    buf = read_buffer(g, skm)
    # tools/mw5_mechs/from_native.py output (native extractor) instead of the umodel glTF + PSA bridge
    native = "bridge" in g.get("extras", {})
    if not native and anim_dir is None and clips != []:
        raise ValueError("--anim-dir is required for bridge input with animation clips")
    nodes = g["nodes"]
    skin = g["skins"][0]
    joint_nodes = skin["joints"]
    parent = {}
    for i, n in enumerate(nodes):
        for c in n.get("children", []):
            parent[c] = i
    # The pack's skeleton is rigid (no scale): fold a bone's scale (Zeus left hip is 1.069) into the pivot positions below it.
    full = {}

    def full_world(i):
        if i not in full:
            m = trs_mat(nodes[i])
            m[:3, :3] = m[:3, :3] @ np.diag(nodes[i].get("scale", [1, 1, 1]))
            full[i] = (full_world(parent[i]) @ m) if i in parent else m
        return full[i]

    def rigid(m):
        r = m.copy()
        r[:3, :3] = m[:3, :3] / np.maximum(np.linalg.norm(m[:3, :3], axis=0), 1e-12)
        return r

    rigid_world = {}
    for i in range(len(nodes)):
        rigid_world[i] = rigid(full_world(i))
    scaled = any(abs(s - 1) > 1e-4 for n in nodes for s in n.get("scale", [1, 1, 1]))
    for i, n in enumerate(nodes if scaled else []):   # unit-scale skeletons stay byte-identical
        local = (np.linalg.inv(rigid_world[parent[i]]) if i in parent else np.eye(4)) @ rigid_world[i]
        n["translation"] = [float(v) for v in local[:3, 3]]
    glob = {}

    def gmat(i):
        if i not in glob:
            m = trs_mat(nodes[i])
            glob[i] = (gmat(parent[i]) @ m) if i in parent else m
        return glob[i]

    # rigid parts: every triangle goes to the dominant bone of its first vertex
    parts = {}
    total_triangles, mixed_triangles, pairs = 0, 0, {}
    for mesh in selected_meshes(g):
        for pr in mesh["primitives"]:
            at = pr["attributes"]
            pos = read_accessor(g, buf, at["POSITION"]).astype(np.float32)
            nrm = read_accessor(g, buf, at["NORMAL"]).astype(np.float32)
            uv = read_accessor(g, buf, at["TEXCOORD_0"]).astype(np.float32)
            J = read_accessor(g, buf, at["JOINTS_0"]).astype(int)
            W = read_accessor(g, buf, at["WEIGHTS_0"])
            dom = J[np.arange(len(J)), np.argmax(W, axis=1)]
            idx = read_accessor(g, buf, pr["indices"]).astype(np.int64).reshape(-1, 3)
            tb = dom[idx[:, 0]]
            total_triangles += len(idx)
            for corners in dom[idx]:
                bones = sorted(set(map(int, corners)))
                if len(bones) > 1:
                    mixed_triangles += 1
                    for a in range(len(bones)):
                        for c in range(a + 1, len(bones)):
                            pair = (bones[a], bones[c])
                            pairs[pair] = pairs.get(pair, 0) + 1
            for b in np.unique(tb):
                tri = idx[tb == b]
                used, inv = np.unique(tri.ravel(), return_inverse=True)
                parts.setdefault(int(b), []).append((pos[used], nrm[used], uv[used], inv.reshape(-1, 3), pr.get("material", 0)))

    for (a, b), count in sorted(pairs.items()):
        print(f"mixed_pair {nodes[joint_nodes[a]]['name']} {nodes[joint_nodes[b]]['name']} {count}")
    fraction = mixed_triangles / max(total_triangles, 1)
    print(f"mixed_triangles {mixed_triangles} {total_triangles} {fraction:.8f}")
    if fraction > 0.01:  # rigid split assigns seam triangles to the dominant bone; 0.65% on the Mad Cat is cosmetic (orchestrator 11-16)
        raise ValueError("mixed dominant-bone triangles exceed 1%")

    hull = np.concatenate([q[0] for plist in parts.values() for q in plist])
    true_height = float(np.ptp(hull[:, 1]))
    part_joints, part_names, attached, specs = {}, {}, [], []
    materials_in = list(g.get("materials") or [{}])
    by_name = {nodes[j]['name']: b for b, j in enumerate(joint_nodes)}
    for ai, spec in enumerate(attachments):
        source, bone = spec.rsplit('=', 1)
        path = Path(source)
        if spec in optional and (bone not in by_name or not path.is_file()):
            report.append((path.stem, bone, None, f"no bone {bone}" if bone not in by_name else "no such part in the game"))
            continue
        if bone not in by_name:
            raise ValueError(f"attachment bone not found: {bone}")
        ag = json.loads(path.read_text())
        abuf = read_buffer(ag, path)
        anodes = ag['nodes']
        apar = {c: i for i, n in enumerate(anodes) for c in n.get('children', [])}
        def aworld(i):
            return (aworld(apar[i]) if i in apar else np.eye(4)) @ trs_mat(anodes[i])
        target = by_name[bone]
        frame = gmat(joint_nodes[target])
        entry = {'source': path.stem, 'joint': rename.get(bone, bone), 'meshes': [],
                 'sockets': {n['name']: aworld(i)[:3, 3].tolist() for i, n in enumerate(anodes)
                             if n.get('name', '').lower().startswith(('fire', 'muzzle'))}}
        material_base = len(materials_in)
        materials_in.extend(ag.get("materials") or [{}])
        weapon_parts, _, mixed, _ = split_parts(ag, abuf)
        if mixed:   # a weapon with moving parts of its own: all of them ride the one target joint, so nothing can tear
            print(f"mixed attachment triangles {mixed}: {path.stem}")
        for _, plist in sorted(weapon_parts.items()):
            key = len(joint_nodes) + len(part_joints)
            part_joints[key] = target
            part_names[key] = f'wp{ai:02d}_{len(entry["meshes"]):02d}'
            entry['meshes'].append(key)
            parts[key] = [((np.c_[p, np.ones(len(p))] @ frame.T)[:, :3].astype(np.float32),
                           (n @ frame[:3, :3].T).astype(np.float32), uv, tri, material_base + mat) for p, n, uv, tri, mat in plist]
        attached.append(entry)
        specs.append((spec, bone))

    if attached:
        def cloud(keys):
            return np.concatenate([surface_points(q[0], q[3]) for key in keys for q in parts[key]])
        body = [cloud([b for b in parts if b not in part_joints])]
        for pos, tri in cockpit:
            frame = gmat(next(j for j in joint_nodes if rename.get(nodes[j]["name"], nodes[j]["name"]) == recipe["cockpit"]["bone"]))
            body.append(surface_points(pos @ frame[:3, :3].T + frame[:3, 3], tri))
        gaps = part_gaps(np.concatenate(body), [cloud(entry['meshes']) for entry in attached])
        for entry, (spec, bone), gap in zip(list(attached), specs, gaps):
            floats = spec in optional and gap > TOUCH_M
            report.append((entry['source'], bone, round(gap * 100, 1), f"floats {gap * 100:.0f} cm from the mech" if floats else None))
            if floats:
                attached.remove(entry)
                for key in entry['meshes']:
                    del parts[key], part_joints[key], part_names[key]
    for source, bone, gap, why in report:
        print(f"part {source} on {bone}: " + (f"left out, {why}" if why else f"{gap} cm"))

    keep = set()
    for b in parts:
        i = joint_nodes[part_joints.get(b, b)]
        while i is not None:
            keep.add(i)
            i = parent.get(i)
    for i, n in enumerate(nodes):
        if n.get("extras", {}).get("socket"):
            continue  # native sockets (weapon/damage points) are not rigid parts
        if n["name"] in recipe["keep_bones"] or n["name"] in node_map.values() or n["name"].startswith(tuple(recipe["keep_prefixes"])):
            j = i
            while j is not None:
                keep.add(j)
                j = parent.get(j)
    if not native:
        keep.discard(0)  # the umodel mesh wrapper node
    order = sorted(keep)
    remap = {old: k for k, old in enumerate(order)}

    def nm(i):
        return rename.get(nodes[i]["name"], nodes[i]["name"])

    out_nodes = []
    for old in order:
        n = nodes[old]
        e = {"name": nm(old), "translation": list(map(float, n.get("translation", [0, 0, 0]))),
             "rotation": list(map(float, n.get("rotation", [0, 0, 0, 1])))}
        ch = [remap[c] for c in n.get("children", []) if c in remap]
        if ch:
            e["children"] = ch
        out_nodes.append(e)
        if len(e["name"]) > 24:
            sys.exit("node name over 24 chars: " + e["name"])
    root_nodes = [remap[i] for i in order if i not in parent or parent[i] not in remap]

    blob = bytearray()
    views, accs = [], []

    def add(arr, ctype, typ, target=None, minmax=False):
        while len(blob) % 4:
            blob.append(0)
        arr = np.ascontiguousarray(arr)
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": arr.nbytes, **({"target": target} if target else {})})
        blob.extend(arr.tobytes())
        a = {"bufferView": len(views) - 1, "componentType": ctype, "count": int(arr.shape[0]), "type": typ}
        if minmax:
            a["min"], a["max"] = np.atleast_1d(arr.min(axis=0)).tolist(), np.atleast_1d(arr.max(axis=0)).tolist()
        accs.append(a)
        return len(accs) - 1

    meshes, skins, mesh_nodes = [], [], []
    drift = 0.0
    for b, plist in sorted(parts.items()):
        jb = part_joints.get(b, b)
        jn = joint_nodes[jb]
        ibm = np.linalg.inv(gmat(jn))
        orig = np.linalg.inv(rigid(np.linalg.inv(read_accessor(g, buf, skin["inverseBindMatrices"])[jb].reshape(4, 4).T)))
        drift = max(drift, float(np.abs(ibm - orig).max()))
        limit = recipe.get("bind_tolerance_mm", 1) * 1e-3   # one chassis may name a looser limit with its reason; the others keep 1 mm
        if not np.isfinite(drift) or drift >= limit:   # metres: a joint under a slightly scaled bind is off by half a millimetre
            raise ValueError(f"ibm_drift {drift:.9g} >= {limit:g} at joint {jb} ({g['nodes'][jn].get('name')})")
        p = [np.concatenate([q[k] for q in plist]) for k in range(3)]
        base, material_indices = 0, {}
        for q in plist:
            material_indices.setdefault(q[4], []).append(q[3] + base)
            base += len(q[0])
        nv = len(p[0])
        attrs = {"POSITION": add(p[0], 5126, "VEC3", 34962, True), "NORMAL": add(p[1], 5126, "VEC3", 34962),
                 "TEXCOORD_0": add(p[2], 5126, "VEC2", 34962),
                 "JOINTS_0": add(np.zeros((nv, 4), np.uint16), 5123, "VEC4", 34962),
                 "WEIGHTS_0": add(np.tile(np.array([1, 0, 0, 0], np.float32), (nv, 1)), 5126, "VEC4", 34962)}
        mname = part_names.get(b, nm(jn).replace("_DM0", "").replace("_DM1", "D1"))
        while mname in {m["name"] for m in meshes}:   # a _DM0 part and a same-named bone part strip to one name; node names must be unique
            mname += "B"
        primitives = [{"attributes": attrs, "indices": add(np.concatenate(indices).astype(np.uint32).ravel(), 5125, "SCALAR", 34963), "material": mat}
                      for mat, indices in sorted(material_indices.items())]
        meshes.append({"name": mname, "primitives": primitives})
        skins.append({"joints": [remap[jn]], "inverseBindMatrices": add(ibm.T.astype(np.float32)[None].reshape(1, 16), 5126, "MAT4")})
        mesh_nodes.append({"name": mname + "_n", "mesh": len(meshes) - 1, "skin": len(skins) - 1})
        if len(mesh_nodes[-1]["name"]) > 24:
            raise ValueError("node name over 24 chars: " + mesh_nodes[-1]["name"])
    first = len(out_nodes)
    out_nodes += mesh_nodes
    root_nodes += list(range(first, len(out_nodes)))
    part_indices = {key: i for i, key in enumerate(sorted(parts))}
    for entry in attached:
        entry['meshes'] = [part_indices[key] for key in entry['meshes']]

    # Rotation clips plus the pelvis position (the clip's hip movement; no other bone's: those lift the torso off the waist).
    # Shared ActorX basis accounts for the root/child convention.
    name_to_node = {nm(o): remap[o] for o in order}
    anims = []
    clip_specs = [(src, clip, None) for src, clip in recipe["clips"].items()]
    clip_specs += [(src, clip, frame) for clip, (src, frame) in recipe["hold_clips"].items()]
    for src, clip, hold_frame in clip_specs:
        if clips is not None and src not in clips:
            continue
        if native:
            na = next((a for a in g["animations"] if a["name"] == recipe["clip_pattern"].format(source=src)), None)
            if na is None:
                continue
            samplers, channels = [], []
            for c in na["channels"]:
                node = remap.get(c["target"]["node"])
                path = c["target"]["path"]
                if node is None or path not in ("rotation", "translation") or (path == "translation" and nm(c["target"]["node"]) != "Pelvis"):
                    continue
                smp = na["samplers"][c["sampler"]]
                q = read_accessor(g, buf, smp["output"]).astype(np.float64)
                times = read_accessor(g, buf, smp["input"]).astype(np.float32)
                if not len(q) or not len(times):
                    raise ValueError(f"{na['name']} channel {nodes[c['target']['node']]['name']} {path}: empty keys")
                if hold_frame is not None:
                    q, times = q[[hold_frame]], np.zeros(1, np.float32)
                tin = add(times, 5126, "SCALAR", None, True)
                samplers.append({"input": tin, "output": add(q.astype(np.float32), 5126, "VEC4" if path == "rotation" else "VEC3"), "interpolation": "LINEAR"})
                channels.append({"sampler": len(samplers) - 1, "target": {"node": node, "path": path}})
            anims.append({"name": clip, "samplers": samplers, "channels": channels})
            continue
        f = Path(anim_dir) / (recipe["clip_pattern"].format(source=src) + ".psa")
        if not f.is_file():
            if hold_frame is not None:
                print(f"fallback_missing {clip} source={f.name}")
            continue
        bones, keys, rate, nf = read_psa(f)
        if hold_frame is not None:
            print(f"fallback_hold {clip} source={f.name} frame={hold_frame % nf}")
            keys = keys[[hold_frame]]
            nf = 1
        t = (np.arange(nf) / rate).astype(np.float32)
        samplers, channels = [], []
        tin = add(t, 5126, "SCALAR", None, True)
        for bi, bname in enumerate(bones):
            node = name_to_node.get(rename.get(bname, bname))
            if node is None:
                continue
            old = order[node]
            q = psa_quat_to_gltf(keys[:, bi, 3:7], parent.get(old) not in joint_nodes)
            for k in range(1, nf):
                if np.dot(q[k], q[k - 1]) < 0:
                    q[k] = -q[k]
            samplers.append({"input": tin, "output": add(q.astype(np.float32), 5126, "VEC4"), "interpolation": "LINEAR"})
            channels.append({"sampler": len(samplers) - 1, "target": {"node": node, "path": "rotation"}})
            if nm(old) == "Pelvis":
                samplers.append({"input": tin, "output": add(psa_pos_to_gltf(keys[:, bi, 0:3]).astype(np.float32), 5126, "VEC3"), "interpolation": "LINEAR"})
                channels.append({"sampler": len(samplers) - 1, "target": {"node": node, "path": "translation"}})
        anims.append({"name": clip, "samplers": samplers, "channels": channels})

    doc = {"asset": {"version": "2.0", "generator": "tools/mw5_mechs/build_glb.py"},
           "scene": 0, "scenes": [{"nodes": root_nodes}], "nodes": out_nodes, "meshes": meshes, "skins": skins,
           "materials": [{"name": ("mw5_body", "mw5_variant")[i] if i < 2 else m.get("name", f"mw5_material_{i}"),
                          "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0.3, "roughnessFactor": 0.55}}
                         for i, m in enumerate(materials_in)],
           "textures": [{"source": 0}], "images": [{"uri": image_name}],
           "accessors": accs, "bufferViews": views, "buffers": [{"byteLength": len(blob)}], "animations": anims,
           "extras": {"trueHeightM": true_height, "mw5Attachments": attached}}
    js = json.dumps(doc, separators=(",", ":")).encode()
    js += b" " * (-len(js) % 4)
    blob.extend(b"\0" * (-len(blob) % 4))
    Path(out_path).write_bytes(struct.pack("<4sII", b"glTF", 2, 28 + len(js) + len(blob)) + struct.pack("<I4s", len(js), b"JSON") + js
                               + struct.pack("<I4s", len(blob), b"BIN\0") + bytes(blob))
    print(f"parts={len(meshes)} nodes={len(out_nodes)} clips={[a['name'] for a in anims]} ibm_drift={drift:.5f}")
    return doc


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--skm", required=True)
    ap.add_argument("--anim-dir", default=None, help="PSA directory (umodel bridge); not used with from_native input")
    ap.add_argument("--out", required=True)
    ap.add_argument("--image", required=True)
    ap.add_argument("--clips", default=None, help="comma list of MW5 clip names to include (default all, empty = none)")
    ap.add_argument("--attach", action="append", default=[], metavar="GLTF=BONE",
                    help="rigid weapon export in the named hull bone's local frame (repeatable)")
    a = ap.parse_args()
    build(a.skm, a.anim_dir, a.out, a.image, None if a.clips is None else [c for c in a.clips.split(",") if c], a.attach)


if __name__ == "__main__":
    main()
