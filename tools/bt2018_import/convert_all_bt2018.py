#!/usr/bin/env python3
"""End-to-end BT2018 mech import: convert EVERY mech FBX into a deployable,
clip-retargeted, textured GLB under MC2Conversions/ using ORIGINAL BattleTech names.

Per mech:
  1. FBX2glTF -b                          -> MC2Conversions/<btname>.glb (embeds textures)
  2. retarget clips (atlas reference)     -> in place (legs animate correctly)
  3. extract base-albedo PNG -> TGA       -> MC2Conversions/<btname>/<derived>.tga
  4. deploy GLB + TGA                      -> <deploy data/tgl>/

The engine derives the runtime tga name from the GLB material image via deriveName
(lowercase stem + .tga); file.cpp strips the size subdir so a single data/tgl copy
serves the 128/ request too (no LOD copy needed).

Source FBX never modified. Atlas reference GLB (raw bind) never modified.

Usage:
  py -3 convert_all_bt2018.py \
    --fbx2gltf C:/path/to/FBX2glTF-windows-x64.exe \
    --dump     "C:/path/to/BattleTech export" \
    --out      C:/path/to/conversions \
    --deploy   C:/path/to/mc2/data/tgl \
    [--force] [--only marauder,warhammer]
"""
import argparse
import glob
import io
import json
import os
import re
import shutil
import subprocess
import sys

from PIL import Image
from pygltflib import GLTF2

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))
from bt2018_retarget_clips import pose_table, retarget_file  # noqa: E402
import os as _os, sys as _sys  # noqa: E401
_sys.path.append(_os.path.join(_os.path.dirname(_os.path.abspath(__file__)), "..", "..", "scripts"))
import console_child  # noqa: E402  (windowless console children without a conhost each; scripts/console_child.py)

FBX_GLOB = "Animator/chrPrfMech_*Base-001/chrPrfMech_*Base-001.fbx"
BTNAME_RE = re.compile(r"chrPrfMech_(.+)Base-001", re.IGNORECASE)


def btname_of(fbx_path):
    stem = os.path.splitext(os.path.basename(fbx_path))[0]
    m = BTNAME_RE.match(stem)
    return m.group(1) if m else stem


def image_bytes(gltf, img):
    """Return raw bytes of a glTF image (bufferView-backed; GLB embed)."""
    bv = gltf.bufferViews[img.bufferView]
    blob = gltf.binary_blob()
    off = bv.byteOffset or 0
    return blob[off:off + bv.byteLength]


def pick_albedo(gltf):
    """Pick the base-albedo image: prefer name containing '-base-alb', else any
    '-alb' that isn't a blip, else the largest non-blip/non-nrm image."""
    imgs = gltf.images or []
    def ok(n): return "blip" not in n.lower()
    for want in ("-base-alb", "base-alb", "-alb"):
        for im in imgs:
            if im.name and want in im.name.lower() and ok(im.name):
                return im
    cands = [im for im in imgs if im.name and ok(im.name) and "nrm" not in im.name.lower()]
    return cands[0] if cands else None


def derive_tga_name(png_name):
    """Mirror the engine's deriveName for base albedo: lowercase stem + .tga."""
    stem = os.path.splitext(png_name)[0]
    return stem.lower() + ".tga"


def raw_glb_path(out_dir, btname):
    """FBX2glTF output cache. Retargeting reads this and writes <out>/<btname>.glb, so a
    repeat cook starts from the same bytes and produces the same hash."""
    return os.path.join(out_dir, "_raw", f"{btname}.glb")


POSE_ROWS = []   # ready-pose self-check rows, one per chassis (printed and written at the end)


def convert_one(fbx, btname, args):
    out_dir = args.out
    glb = os.path.join(out_dir, f"{btname}.glb")
    asset_dir = os.path.join(out_dir, btname)
    os.makedirs(asset_dir, exist_ok=True)
    raw = raw_glb_path(out_dir, btname)

    # 1. FBX2glTF into the raw cache (skip if present unless --force). Nothing writes the
    #    raw GLB after FBX2glTF.
    if args.force or not os.path.isfile(raw):
        os.makedirs(os.path.dirname(raw), exist_ok=True)
        r = subprocess.run([args.fbx2gltf, "-i", fbx, "-o", os.path.splitext(raw)[0], "-b"],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **console_child.child_kwargs(redirected=True))
        if not os.path.isfile(raw):
            print(f"[FAIL] {btname}: FBX2glTF produced no glb\n{r.stdout[-400:]}")
            return None

    # 2. retarget clips raw -> final (atlas reference). Always from the raw bind, never from a
    #    previous output: retargeting an already-retargeted GLB in place stacked the bind
    #    correction on every repeat run. Atlas itself = identity no-op.
    try:
        retarget_file(raw, args.atlas_ref, glb)
        r = retarget_file.last_report
        if r:
            POSE_ROWS.append((btname, r['error_before'], r['error_after'], r['iterations'], r['converged'], r['blend']))
    except Exception as e:
        print(f"[FAIL] {btname}: retarget error: {e}")
        return None

    # 3. extract base-albedo -> TGA
    g = GLTF2().load(glb)
    alb = pick_albedo(g)
    tga_name = None
    if alb is None:
        print(f"[WARN] {btname}: no albedo image found in GLB (skipping texture)")
    else:
        png = image_bytes(g, alb)
        tga_name = derive_tga_name(alb.name)
        tga_path = os.path.join(asset_dir, tga_name)
        Image.open(io.BytesIO(png)).convert("RGBA").save(tga_path)
        shutil.copy2(tga_path, os.path.join(args.deploy, tga_name))

    # 4. deploy GLB
    shutil.copy2(glb, os.path.join(args.deploy, f"{btname}.glb"))
    print(f"[OK] {btname}: glb + tga={tga_name} (anims={len(g.animations or [])})")
    return {"btname": btname, "glb": f"{btname}.glb", "tga": tga_name}


MOUNTS = {"Energy": "eh", "Ballistic": "bh", "Missile": "mh", "AntiPersonnel": "ah"}   # weapon Category -> prefab name suffix
SMALL = {"laser": "_laser_eh", "flamer": "_flamer_eh", "machinegun": "_mg_bh"}
STAND_INS = {"Energy": "_laser", "Ballistic": "_ac", "Missile": "_lrm10"}


def weapon_prefabs(hardpoints, loadout):
    """BattleTech keeps every weapon as its own prefab; its hardpoint table names, per location, the groups of prefabs that share
    one mount, the covers for empty mounts and the brackets. loadout = [(location, weapon definition)] in mounting order.
    Returns ([(location of the part, prefab, weapon index or None)], [weapon index without a part]); a mount is used once."""
    rows = {r["location"].lower(): r for r in hardpoints["HardpointData"]}
    used, out, missing = set(), [], []

    def mount(i, loc):
        kind, ident = loadout[i][1]["Category"], loadout[i][1]["PrefabIdentifier"].lower()
        fits = [f"_{MOUNTS[kind]}"] + (list(SMALL.values()) if kind == "AntiPersonnel" else [])
        free = [n for group in rows.get(loc, {}).get("weapons", []) if not used & set(group)
                for n in group if "ams" not in n and any(k in n for k in fits)]
        want = SMALL.get(ident, "?") if kind == "AntiPersonnel" else f"_{ident}_{MOUNTS[kind]}"
        picks = [n for n in free if want in n] or [n for n in free if STAND_INS.get(kind, "?") in n] or free
        if picks:
            name = min(picks, key=lambda n: int(n[-1]))
            used.add(name)
            out.append((loc, name, i))
        return bool(picks)

    # The pack's own loadouts name places some models have no mount for (the Hunchback's cannon sits in the shoulder, not in
    # the arm): after every weapon that fits has its place, the others take the nearest free mount of their kind.
    left = [i for i, (location, _) in enumerate(loadout) if not mount(i, location.lower())]
    for i in left:
        loc = loadout[i][0].lower()
        side = loc.removesuffix("arm").removesuffix("torso")
        if not any(mount(i, at) for at in sorted(rows, key=lambda r: (not r.startswith(side), r != "centertorso", "torso" not in r, r))):
            missing.append(i)
    out.sort(key=lambda row: row[2])
    for loc, row in rows.items():
        taken = {n.rsplit("_", 1)[-1] for group in row.get("weapons", []) if used & set(group) for n in group}
        mine = {n.rsplit("_", 1)[-1] for at, n, _ in out if at == loc}
        out += [(loc, n, None) for n in row.get("blanks", []) if n.rsplit("_", 1)[-1] not in taken]
        out += [(loc, n, None) for n in row.get("mountingPoints", []) if n.rsplit("_", 1)[-1] in mine]
    return out, missing


def atlas_tiles(sizes):
    """Side and per-sheet (offset, size) of one square picture for the base sheet and the weapon sheet. The engine gives a mech
    one skin and takes square cooked pictures only; on the diagonal the sheets touch in one point, so neighbours do not bleed."""
    at, tiles = 0, []
    for size in sizes:
        tiles.append((at, size))
        at += size
    return at, tiles


def one_bone_parts(triangles, joints):
    """The engine hangs a mesh on its first bone: split a mesh with several bones into {bone: its triangles}."""
    owner = joints[triangles[:, 0]]
    return {int(j): triangles[owner == j] for j in sorted(set(owner.tolist()))}


def tile_vertices(triangles, uv, tile, side):
    """(source vertex per new vertex, its uv inside the tile, triangles). A triangle that samples a repeat of the sheet is moved
    back into it first, so a vertex can be needed twice."""
    import numpy as np
    shift = np.floor(uv[triangles].min(axis=1) + 1e-3)
    keys = np.concatenate([triangles.reshape(-1, 1), np.repeat(shift, 3, axis=0)], axis=1)
    rows, index = np.unique(keys, axis=0, return_inverse=True)
    source = rows[:, 0].astype(int)
    local = np.clip(uv[source] - rows[:, 1:], 0, 1)
    return source, (local * tile[1] + tile[0]) / side, index.reshape(-1, 3)


def convert_bundle(bundle, btname, out, dump):
    """Read the intact base prefab and the weapon parts of the pack's loadout directly; game bundles are never modified."""
    import numpy as np
    import UnityPy
    import pygltflib as G
    from pathlib import Path
    from UnityPy.helpers.MeshHelper import MeshHandler
    from tools.bt2018_import import bake_clips
    from tools.bt2018_mechs import btjson, roster

    assert UnityPy.__version__ == bake_clips.UNITYPY_VERSION
    bundle = Path(bundle)
    data = bundle.parents[1]
    if not bundle.is_file():
        for dlc in ('flashpoint', 'heavymetal', 'urbanwarfare'):
            candidate = bundle.parent / dlc
            if candidate.is_file():
                probe = UnityPy.load(str(candidate))
                if any(o.type.name == 'GameObject' and (o.peek_name() or '').lower() ==
                       f'chrprfmech_{btname}base-001' for o in probe.objects):
                    bundle = candidate
                    break
        else:
            raise FileNotFoundError(f'{btname}: no base prefab bundle or DLC prefab in {bundle.parent}')
    env = UnityPy.load(str(bundle))
    transforms = {o.path_id: o.read() for o in env.objects if o.type.name == 'Transform'}
    objects = {i: t.m_GameObject.read() for i, t in transforms.items()}
    roots = {objects[i].m_Name.lower(): i for i, t in transforms.items() if t.m_Father.path_id not in transforms}
    root = roots[f'chrprfmech_{btname}base-001']
    ids = []
    def visit(i):
        ids.append(i)
        for child in transforms[i].m_Children:
            visit(child.path_id)
    visit(root)
    indices = {i: n for n, i in enumerate(ids)}
    g, blob = G.GLTF2(asset=G.Asset(version='2.0')), bytearray()
    def put(values, dtype, kind, bounds=False):
        a = np.asarray(values, dtype=dtype)
        blob.extend(b'\0' * (-len(blob) % 4))
        offset = len(blob)
        blob.extend(a.tobytes())
        view = len(g.bufferViews)
        g.bufferViews.append(G.BufferView(buffer=0, byteOffset=offset, byteLength=a.nbytes))
        acc = G.Accessor(bufferView=view, componentType={'<f4': 5126, '<u4': 5125, '<u2': 5123}[dtype],
                         count=len(a), type=kind)
        if bounds:
            acc.min, acc.max = a.min(axis=0).tolist(), a.max(axis=0).tolist()
        g.accessors.append(acc)
        return len(g.accessors) - 1
    for i in ids:
        t = transforms[i]
        p, q, s = t.m_LocalPosition, t.m_LocalRotation, t.m_LocalScale
        g.nodes.append(G.Node(name=objects[i].m_Name,
                              translation=[-p.x, p.y, p.z], rotation=[q.x, -q.y, -q.z, q.w],
                              scale=[s.x, s.y, s.z], children=[indices[c.path_id] for c in t.m_Children]))
    mirror = np.diag([-1, 1, 1, 1])
    parts = []   # (node or None, name, mesh, materials, [(joint node, inverse bind in glTF axes)], bone of every vertex)
    def component(i, kind):
        found = [c.component.deref() for c in objects[i].m_Component]
        return next((o.read() for o in found if o.type.name == kind), None)
    def shown(i, top):
        while i in transforms:
            if not objects[i].m_IsActive:
                return False   # the game hides it too: launcher doors, covers and antennas of other loadouts
            if i == top:
                return True
            i = transforms[i].m_Father.path_id
        return True
    for i in ids:
        r = component(i, 'SkinnedMeshRenderer')
        if r is None or not r.m_Mesh.path_id or not shown(i, root):
            continue
        chain, cur = [], i
        while cur in indices:
            chain.append(objects[cur].m_Name.lower())
            cur = transforms[cur].m_Father.path_id
        if any('_dmg' in n or 'blip' in n for n in chain):
            continue
        mesh = r.m_Mesh.read()
        binds = [mirror @ np.array([[getattr(b, f'e{row}{col}') for col in range(4)]
                                   for row in range(4)]) @ mirror for b in mesh.m_BindPose]
        parts.append((indices[i], mesh.m_Name, mesh, r.m_Materials, [(indices[b.path_id], m) for b, m in zip(r.m_Bones, binds)]))

    # The weapons of this pack's loadout, hung where the game hangs them: with no offset on the attach bone of their location.
    family = btname.split('_')[0]
    rig = next(c.component.deref().read_typetree() for c in objects[root].m_Component
               if c.component.deref().type.name == 'MonoBehaviour' and c.component.deref().read().m_Script.read().m_ClassName == 'MechRepresentation')
    table = next((o.read().m_Script for o in env.objects if o.type.name == 'TextAsset' and o.peek_name() == f'hardpointdatadef_{family}'), None)
    if table is None:
        table = (data / 'hardpoints' / f'hardpointdatadef_{family}.json').read_text(encoding='utf-8-sig')
    loadout = [(loc, btjson.load_tolerant(data / 'weapon' / f'{item}.json').data) for loc, item in roster.weapons(family)]
    prefabs, missing = weapon_prefabs(btjson.loads_tolerant(table, family).data, loadout)
    for k in missing:
        print(f"[parts] {btname}: BattleTech has no {loadout[k][1]['PrefabIdentifier']} part for the {loadout[k][0]}")
    muzzles, seen, names = {}, set(), {n.name for n in g.nodes}
    for loc, prefab, weapon in prefabs:
        top = roots.get(prefab.lower())
        if top is None:
            print(f'[parts] {btname}: {prefab} is in the hardpoint table but not in the game files')
            continue
        side = {'leftarm': 'LeftArmAttach', 'rightarm': 'RightArmAttach', 'leftleg': 'LeftLegAttach', 'rightleg': 'RightLegAttach'}
        joint = indices[rig[side.get(loc, 'TorsoAttach')]['m_PathID']]
        fires = []
        def place(i, matrix):
            if i != top:   # the game sets the prefab's own root to the bone
                t = transforms[i]
                matrix = matrix @ unity_matrix(t.m_LocalPosition, t.m_LocalRotation, t.m_LocalScale)
            name, filt = objects[i].m_Name, component(i, 'MeshFilter')
            if '_fire' in name.lower():
                fires.append((mirror @ matrix)[:3, 3])
            if filt is not None and filt.m_Mesh.path_id and shown(i, top):
                key = (filt.m_Mesh.path_id, joint, matrix.round(3).tobytes())
                if key not in seen:   # two racks of one launcher box share the box
                    seen.add(key)
                    unique = next(n for n in [name] + [f'{name}_{k}' for k in range(2, 99)] if n not in names)
                    names.add(unique)
                    g.nodes.append(G.Node(name=unique))
                    g.nodes[0].children.append(len(g.nodes) - 1)
                    parts.append((len(g.nodes) - 1, unique, filt.m_Mesh.read(), component(i, 'MeshRenderer').m_Materials,
                                  [(joint, mirror @ matrix @ mirror)]))
            for child in transforms[i].m_Children:
                place(child.path_id, matrix)
        place(top, np.eye(4))
        if weapon is not None and fires:
            muzzles.setdefault(loadout[weapon][0], []).append(
                {'joint': g.nodes[joint].name, 'at': [round(float(c), 4) for c in np.mean(fires, axis=0)]})

    # One picture for all sheets these parts use: colour, occlusion and normals in the same layout.
    sheets = {}
    for _, _, _, mats, _ in parts:
        for ptr in mats:
            if ptr.path_id and ptr.path_id not in sheets:
                mat = ptr.read()
                maps = {k: v.m_Texture for k, v in mat.m_SavedProperties.m_TexEnvs}
                if maps.get('_MainTex') and maps['_MainTex'].path_id:
                    sheets[ptr.path_id] = (mat.m_Name, maps)
    order = sorted(sheets, key=lambda k: ('base' not in sheets[k][0].lower(), sheets[k][0]))
    pictures = {k: sheets[k][1]['_MainTex'].read() for k in order}
    side, tiles = atlas_tiles([pictures[k].m_Width for k in order])
    tile_of = dict(zip(order, tiles))
    albedo = pictures[order[0]].m_Name
    texdir, asset = Path(dump) / 'Texture2D', Path(out) / btname
    texdir.mkdir(parents=True, exist_ok=True)
    asset.mkdir(parents=True, exist_ok=True)
    for key, name, fill in (('_MainTex', None, (96, 96, 96, 255)), ('_OcclusionMap', 'amb', (255, 255, 255, 255)),
                            ('_BumpMap', 'nrm', (255, 128, 128, 128))):
        refs = {k: sheets[k][1].get(key) for k in order}
        if not (refs[order[0]] and refs[order[0]].path_id):
            continue
        picture = Image.new('RGBA', (side, side), fill)
        for k in order:
            if refs[k] and refs[k].path_id:
                at, size = tile_of[k]
                picture.paste(refs[k].read().image.convert('RGBA').resize((size, size), Image.LANCZOS), (at, at))
        if name:
            picture.save(texdir / f'chrTxrMech_{family}-base-{name}.png')
            continue
        png = io.BytesIO()
        picture.save(png, format='PNG')
        blob.extend(b'\0' * (-len(blob) % 4))
        g.bufferViews.append(G.BufferView(buffer=0, byteOffset=len(blob), byteLength=len(png.getvalue())))
        blob.extend(png.getvalue())
        g.images.append(G.Image(name=albedo, bufferView=len(g.bufferViews)-1, mimeType='image/png'))
        g.textures.append(G.Texture(source=0))
        g.materials.append(G.Material(name=sheets[order[0]][0], pbrMetallicRoughness=G.PbrMetallicRoughness(
            baseColorTexture=G.TextureInfo(index=0), metallicFactor=0, roughnessFactor=1)))
        picture.resize((pictures[order[0]].m_Width,) * 2, Image.LANCZOS).save(asset / derive_tga_name(albedo))

    for index, name, mesh, mats, bones in parts:
        h = MeshHandler(mesh)
        h.process()
        vertices = np.asarray(h.m_Vertices) * [-1, 1, 1]
        normals = np.asarray(h.m_Normals) * [-1, 1, 1]
        uv = np.asarray(h.m_UV0)[:, :2].copy()
        uv[:, 1] = 1 - uv[:, 1]
        owner = np.zeros(len(vertices), int)
        if len(bones) > 1:
            owner = np.asarray(h.m_BoneIndices)[np.arange(len(vertices)), np.argmax(h.m_BoneWeights, axis=1)].astype(int)
        flip = np.linalg.det(bones[0][1][:3, :3]) < 0
        pieces = {}
        for slot, triangles in enumerate(h.get_triangles()):
            if not len(triangles) or mats[min(slot, len(mats) - 1)].path_id not in tile_of:
                continue
            tri = np.asarray(triangles).reshape(-1, 3)[:, [0, 1, 2] if flip else [0, 2, 1]]
            for bone, own in one_bone_parts(tri, owner).items():
                source, inside, corners = tile_vertices(own, uv, tile_of[mats[min(slot, len(mats) - 1)].path_id], side)
                one = np.zeros((len(source), 4))
                attrs = G.Attributes(POSITION=put(vertices[source], '<f4', 'VEC3', True), NORMAL=put(normals[source], '<f4', 'VEC3'),
                                     TEXCOORD_0=put(inside, '<f4', 'VEC2'), JOINTS_0=put(one, '<u2', 'VEC4'),
                                     WEIGHTS_0=put(one + [1, 0, 0, 0], '<f4', 'VEC4'))
                pieces.setdefault(bone, []).append(G.Primitive(attributes=attrs, indices=put(corners.reshape(-1), '<u4', 'SCALAR'), material=0))
        for n, (bone, primitives) in enumerate(pieces.items()):
            joint, bind = bones[bone]
            g.skins.append(G.Skin(joints=[joint], inverseBindMatrices=put([bind.T.reshape(-1)], '<f4', 'MAT4')))
            g.meshes.append(G.Mesh(name=name if not n else f'{name}_{g.nodes[joint].name}', primitives=primitives))
            if n:
                g.nodes.append(G.Node(name=g.meshes[-1].name))
                g.nodes[0].children.append(len(g.nodes) - 1)
            node = g.nodes[index if not n else -1]
            node.mesh, node.skin = len(g.meshes)-1, len(g.skins)-1
    if not g.meshes:
        raise ValueError(f'{btname}: no intact skinned meshes in base prefab')
    (asset / 'muzzles.json').write_text(json.dumps(muzzles, indent=1))
    g.scenes, g.scene = [G.Scene(nodes=[indices[root]])], 0
    g.buffers = [G.Buffer(byteLength=len(blob))]
    g.set_binary_blob(bytes(blob))
    dest = Path(out) / (btname + '.glb')
    g.save(str(dest))
    bake_clips.add_to_glb(str(dest), str(dest), bake_clips.native_clips(str(bundle), btname))
    return {'btname': btname, 'glb': dest.name, 'tga': derive_tga_name(albedo)}


def unity_matrix(p, q, s):
    """Local matrix of a Unity transform."""
    import numpy as np
    x, y, z, w = q.x, q.y, q.z, q.w
    m = np.eye(4)
    m[:3, :3] = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                          [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                          [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]) * [s.x, s.y, s.z]
    m[:3, 3] = [p.x, p.y, p.z]
    return m


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fbx2gltf", required=True)
    ap.add_argument("--dump", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--deploy", required=True)
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    args.atlas_ref = os.path.join(args.dump, "Atlas", "atlas_fbx2gltf.glb")
    if not os.path.isfile(args.atlas_ref):
        sys.exit(f"FATAL: atlas reference missing: {args.atlas_ref}")
    os.makedirs(args.out, exist_ok=True)

    only = {s.strip().lower() for s in args.only.split(",") if s.strip()}
    fbxs = sorted(glob.glob(os.path.join(args.dump, FBX_GLOB)))
    manifest = []
    for fbx in fbxs:
        bt = btname_of(fbx)
        if only and bt.lower() not in only:
            continue
        rec = convert_one(fbx, bt, args)
        if rec:
            manifest.append(rec)

    mpath = os.path.join(args.out, "conversions_manifest.json")
    with open(mpath, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
    print(f"\n[done] converted {len(manifest)} mechs -> {args.out}")
    print(f"[done] manifest: {mpath}")


if __name__ == "__main__":
    main()
