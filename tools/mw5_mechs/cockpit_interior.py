#!/usr/bin/env python3
"""MW5 first-person cockpit interior: attach maths, per-mech cockpit_interior.glb and its texture cook.

LOCAL ONLY. The interior is built from the owner's own MW5 install into the local mw5_mechs mod and never ships
(scripts/release_asset_guard.py rejects every cockpit_interior* name).

Where it attaches (read from each chassis' cockpit blueprint, stored as the recipe's `cockpit_interior` keys):
the interior skeletal mesh is a component at `offset_cm` with uniform `scale` in the cockpit actor, and the actor sits on the
body's Cockpit bone (our `j_COCKPIT`) with no extra transform. So a bone-local point is
    p_bone = basis(offset_cm) + scale * basis(p_mesh_cm)
(basis = UE LH Z-up cm -> glTF RH Y-up m: (x, y, z) -> (x, z, y) * 0.01). The mesh looks along its -Y (glTF -Z), which the bone frame maps to the
mech's forward. The pilot eye is the blueprint camera: offset + scale * camera_cm. The scale differs per chassis (0.25 to 0.75, Javelin 0.35,
Atlas 0.4, Hunchback 0.6): it is read from the blueprint, never assumed.

The interior is rigid, so every vertex is skinned to j_COCKPIT alone (weight 1, inverse bind = inverse of the bone's bind world): it follows torso
twist and pitch because the bone sits under Torso_Twist > Torso_Animation > Torso_Pitch. It keeps its own materials (one per mesh slot) and
cooks its own textures: BC7 base colour / ORM / emissive, BC5 normals, full mip chains, KTX2.
"""
import io
import json
import math
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))
sys.path.insert(0, str(HERE.parents[1] / "scripts"))
import console_child  # noqa: E402
from build_glb import trs_mat  # noqa: E402
from from_native import basis, read_mesh, read_statics  # noqa: E402
from sockets import load_glb  # noqa: E402

BONE = "j_COCKPIT"
FORWARD_NODE = "mw5_forward"
ROLES = {"BaseColor": "alb", "Emissive": "ems", "Emissive_Colour": "ems", "Normal": "nrm", "None": "nrm", "ORM": "orm",
         # Rubber_Trim_a_Light parent (dash rubber / painted metal slots): the tiling set is the main surface; its trim maps are not used
         "Tiling_Colour": "alb", "Tiling_NRM": "nrm", "Tiling_Roughness": "orm"}
MASKED_PARENTS = ("alpha", "transparent")   # Basemech_Cockpit_Alpha_MTL / _transparent_MTL are BLEND_Masked in the pak
ALPHA_CUTOFF = 0.3333                       # UE's default opacity-mask clip
MAX_PX = {"alb": 1024, "ems": 512}           # embedded picture size caps (the pass samples base colour and emissive only)
GLASS_RGBA = [0.02, 0.03, 0.04, 0.25]       # canopy glass: dark, faint, alpha blended


def config(recipe):
    """The recipe's cockpit_interior block, or None when its chassis has no pak interior."""
    cfg = recipe.get("cockpit_interior")
    if cfg is None:
        return None
    for key in ("mesh", "glass", "scale", "offset_cm", "camera_cm"):
        if key not in cfg:
            raise ValueError(f"cockpit_interior needs {key}")
    if not 0.05 <= cfg["scale"] <= 2.0:
        raise ValueError("cockpit_interior scale out of range")
    if not -180.0 <= cfg.get("yaw_deg", 0.0) <= 180.0:
        raise ValueError("cockpit_interior yaw_deg out of range")
    return cfg


def yaw_matrix(yaw_deg):
    """Rotation about the vertical in the glTF basis (x, y up, z = UE y): UE yaw turns +X toward +Y, so it turns glTF +X toward +Z."""
    c, s = math.cos(math.radians(yaw_deg)), math.sin(math.radians(yaw_deg))
    return np.array([[c, 0, -s], [0, 1, 0], [s, 0, c]])


def attach_matrix(cfg):
    """4x4 from the interior mesh frame (glTF basis, m) to the j_COCKPIT bone frame."""
    m = np.eye(4)
    m[:3, :3] = cfg["scale"] * yaw_matrix(cfg.get("yaw_deg", 0.0))
    m[:3, 3] = basis(cfg["offset_cm"], 0.01)
    return m


def eye_in_bone(cfg):
    """Pilot eye (the blueprint's CockpitCamera) in the bone frame, metres."""
    return np.asarray(basis(cfg["offset_cm"], 0.01)) + cfg["scale"] * (yaw_matrix(cfg.get("yaw_deg", 0.0)) @ np.asarray(basis(cfg["camera_cm"], 0.01)))


def _parents(nodes):
    return {c: i for i, n in enumerate(nodes) for c in n.get("children", [])}


def node_world(nodes, index, parent=None):
    """Bind world of a node in the body's stored frame: the root `mw5_forward` orientation node is left out, because the pack's
    skin matrices and mesh positions are stored before it (the engine applies it to the whole group afterwards)."""
    parent = _parents(nodes) if parent is None else parent
    chain = [index]
    while chain[-1] in parent:
        chain.append(parent[chain[-1]])
    m = np.eye(4)
    for i in reversed(chain):
        if nodes[i]["name"] != FORWARD_NODE:
            m = m @ trs_mat(nodes[i])
    return m


def bone_index(nodes, name=BONE):
    return next(i for i, n in enumerate(nodes) if n["name"] == name)


def bone_world(nodes, name=BONE):
    return node_world(nodes, bone_index(nodes, name))


def to_world(points, cfg, world):
    """Interior mesh points (glTF basis, m) -> world, through the attach and the bone's world matrix."""
    pts = np.c_[np.asarray(points, float), np.ones(len(points))]
    return (pts @ (world @ attach_matrix(cfg)).T)[:, :3]


def eye_world(nodes, cfg):
    return (bone_world(nodes) @ np.append(eye_in_bone(cfg), 1.0))[:3]


def bone_chain(doc, name=BONE):
    """The glTF skeleton ancestors of the bone (root first); the interior GLB carries only these nodes."""
    parent = _parents(doc["nodes"])
    chain = [bone_index(doc["nodes"], name)]
    while chain[-1] in parent:
        chain.append(parent[chain[-1]])
    return chain[::-1]


def slot_materials(native):
    """Per mesh slot: the material name, its texture files by role (alb/ems/nrm/orm), scalars and alpha mode.

    mesh_materials.json is the SKM's own slot table (the kit writes it); materials.json is deduplicated."""
    native = Path(native)
    slots = json.loads((native / "mesh_materials.json").read_text())
    mats = {m["asset"]: m for m in json.loads((native / "materials.json").read_text())}
    files = {r["asset"].rsplit(".", 1)[-1].lower(): r["file"] for r in json.loads((native / "textures.json").read_text())}
    out = []
    for slot in slots:
        if slot is None:   # an empty slot in the pak (Crab): plain dark paint instead of no cockpit
            out.append({"name": "empty_slot", "textures": {}, "scalars": {}, "alpha": "OPAQUE", "base_material": False})
            continue
        asset = slot.split("'")[1] if slot and "'" in slot else slot
        m = mats.get(asset)
        if m is None:
            raise ValueError(f"slot material not decoded: {asset}")
        textures = {}
        for t in m["textures"]:
            role = ROLES.get(t["name"])
            leaf = (t["asset"] or "").rsplit(".", 1)[-1].lower()
            if role and leaf in files:
                textures[role] = files[leaf]
        scalars = {s["ParameterInfo"]["Name"]: s["ParameterValue"] for s in m.get("scalars", [])}
        parent = (m.get("parent") or "").lower()
        plastic = next((v["ParameterValue"] for v in m.get("vectors") or [] if v["ParameterInfo"]["Name"] == "Plastic_Color"), None)
        out.append({"name": asset.rsplit(".", 1)[-1], "textures": textures, "scalars": scalars,
                    "plastic": [plastic[c] for c in "RGB"] if plastic else [0.1, 0.1, 0.1],
                    "alpha": "MASK" if any(k in parent for k in MASKED_PARENTS) else "OPAQUE",
                    "base_material": bool(m.get("baseMaterial"))})
    return out


class Glb:
    def __init__(self):
        self.blob = bytearray()
        self.doc = {"asset": {"version": "2.0", "generator": "mw5 cockpit_interior (local only)"},
                    "buffers": [], "bufferViews": [], "accessors": []}

    def accessor(self, arr, ctype, kind, target=None, minmax=False):
        while len(self.blob) % 4:
            self.blob.append(0)
        arr = np.ascontiguousarray(arr)
        self.doc["bufferViews"].append({"buffer": 0, "byteOffset": len(self.blob), "byteLength": arr.nbytes,
                                        **({"target": target} if target else {})})
        self.blob.extend(arr.tobytes())
        a = {"bufferView": len(self.doc["bufferViews"]) - 1, "componentType": ctype, "count": int(arr.shape[0]), "type": kind}
        if minmax:
            a["min"], a["max"] = arr.min(axis=0).tolist(), arr.max(axis=0).tolist()
        self.doc["accessors"].append(a)
        return len(self.doc["accessors"]) - 1

    def write(self, path):
        self.doc["buffers"] = [{"byteLength": len(self.blob)}]
        js = json.dumps(self.doc, separators=(",", ":")).encode()
        js += b" " * (-len(js) % 4)
        blob = bytes(self.blob) + b"\0" * (-len(self.blob) % 4)
        Path(path).write_bytes(struct.pack("<4sII", b"glTF", 2, 28 + len(js) + len(blob)) + struct.pack("<I4s", len(js), b"JSON")
                               + js + struct.pack("<I4s", len(blob), b"BIN\0") + blob)


def build_interior_glb(native, cfg, body_glb, out_glb, slots=None):
    """cockpit_interior.glb: the interior (one primitive per material slot) and the canopy glass, rigid-skinned to j_COCKPIT.

    Geometry is stored in the body's bind world space, like the exterior nose, and the skeleton ancestors of j_COCKPIT are copied from the body GLB
    so the two share one bind pose. Returns the manifest dict (also the GLB's extras)."""
    native = Path(native)
    body, _ = load_glb(body_glb)
    chain = bone_chain(body)
    world = bone_world(body["nodes"])
    skeleton = json.loads((native / "skeleton.json").read_text())
    vertices, indices = read_mesh(native / "mesh.bin", len(skeleton["bones"]))
    sections = json.loads((native / "lods.json").read_text())[0]["sections"]
    slots = slot_materials(native) if slots is None else slots
    glass = next(iter(read_statics(native).values()), None)

    g = Glb()
    remap = {old: new for new, old in enumerate(chain)}
    g.doc["nodes"] = [{"name": body["nodes"][i]["name"], **{k: body["nodes"][i][k] for k in ("translation", "rotation", "scale") if k in body["nodes"][i]},
                       **({"children": [remap[chain[n + 1]]]} if n + 1 < len(chain) else {})} for n, i in enumerate(chain)]
    joint = remap[bone_index(body["nodes"])]

    def prim_geometry(pos, nrm, uv):
        p = to_world(pos, cfg, world).astype(np.float32)
        n = (np.asarray(nrm, float) @ world[:3, :3].T)
        n = (n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)).astype(np.float32)
        return {"POSITION": g.accessor(p, 5126, "VEC3", 34962, True), "NORMAL": g.accessor(n, 5126, "VEC3", 34962),
                "TEXCOORD_0": g.accessor(np.asarray(uv, np.float32), 5126, "VEC2", 34962),
                "JOINTS_0": g.accessor(np.zeros((len(p), 4), np.uint16), 5123, "VEC4", 34962),
                "WEIGHTS_0": g.accessor(np.tile(np.array([1, 0, 0, 0], np.float32), (len(p), 1)), 5126, "VEC4", 34962)}

    g.doc["materials"] = []
    manifest_slots = []
    for i, s in enumerate(slots):
        tex = {role: f"cockpit_interior_{i}_{role}.ktx2" for role in s["textures"]}
        mat = {"name": s["name"], "pbrMetallicRoughness": {"baseColorFactor": [1, 1, 1, 1], "metallicFactor": 1.0, "roughnessFactor": 1.0},
               "alphaMode": s["alpha"], "extras": {"textures": tex, "scalars": s["scalars"]}}
        if s["alpha"] == "MASK":
            mat["alphaCutoff"] = ALPHA_CUTOFF
        g.doc["materials"].append(mat)
        manifest_slots.append({"slot": i, "name": s["name"], "alpha": s["alpha"], "textures": tex, "scalars": s["scalars"]})
    prims = []
    attrs = prim_geometry([v[0] for v in vertices], [v[1] for v in vertices], [v[2] for v in vertices])
    for sec in sections:
        a, c = sec["firstIndex"], sec["indexCount"]
        prims.append({"attributes": attrs, "indices": g.accessor(np.asarray(indices[a:a + c], np.uint32), 5125, "SCALAR", 34963),
                      "material": sec["material"]})
    if glass:
        g.doc["materials"].append({"name": "canopy_glass", "pbrMetallicRoughness": {"baseColorFactor": GLASS_RGBA, "metallicFactor": 0.0,
                                                                                    "roughnessFactor": 0.05}, "alphaMode": "BLEND"})
        gattrs = prim_geometry(glass["positions"], glass["normals"], glass["uvs"])
        prims.append({"attributes": gattrs, "indices": g.accessor(np.asarray(glass["indices"], np.uint32), 5125, "SCALAR", 34963),
                      "material": len(g.doc["materials"]) - 1})
    g.doc["meshes"] = [{"name": "cockpit_interior", "primitives": prims}]
    ibm = g.accessor(np.linalg.inv(world).T.astype(np.float32).reshape(1, 16), 5126, "MAT4")
    g.doc["skins"] = [{"joints": [joint], "inverseBindMatrices": ibm}]
    g.doc["nodes"].append({"name": "cockpit_interior_n", "mesh": 0, "skin": 0})
    g.doc["scenes"] = [{"nodes": [0, len(g.doc["nodes"]) - 1]}]
    g.doc["scene"] = 0
    eye_w = eye_world(body["nodes"], cfg)
    manifest = {"bone": BONE, "scale": cfg["scale"], "offset_cm": cfg["offset_cm"], "camera_cm": cfg["camera_cm"],
                "eye_in_bone_m": eye_in_bone(cfg).tolist(), "eye_bind_world_m": eye_w.tolist(), "forward_in_bone": [0, 0, -1], "yaw_deg": cfg.get("yaw_deg", 0.0),
                "slots": manifest_slots, "glass": bool(glass), "local_only": True}
    g.doc["extras"] = manifest
    g.write(out_glb)
    return manifest


def eye_frame(points, cfg):
    """Interior mesh points (glTF basis, m) -> the game reader's frame: origin at the pilot's eye, +Z forward, +Y up, +X to the pilot's left.
    The attach puts the mesh in the bone frame, where the interior looks along -Z; a half turn about the vertical makes that +Z."""
    pts = np.asarray(points, float) @ attach_matrix(cfg)[:3, :3].T + attach_matrix(cfg)[:3, 3] - eye_in_bone(cfg)
    return pts * np.array([-1.0, 1.0, -1.0])


def reader_png(path, max_px, cutout=False):
    """A slot picture as PNG bytes for the reader (it decodes embedded PNG only): at most max_px on a side, alpha cut hard for masked slots."""
    img = Image.open(path).convert("RGBA")
    if max(img.size) > max_px:
        img.thumbnail((max_px, max_px), Image.LANCZOS)
    if cutout:
        alpha = img.getchannel("A").point(lambda a: 255 if a >= round(ALPHA_CUTOFF * 255) else 0)
        img.putalpha(alpha)
    buf = io.BytesIO()
    img.save(buf, "PNG", optimize=False)
    return buf.getvalue()


def outward(indices):
    """read_mesh returns triangles that face into the surface (against the normals); the game's pass culls back faces, so turn each one."""
    return np.asarray(indices, np.uint32).reshape(-1, 3)[:, [0, 2, 1]].reshape(-1)


def write_reader_glb(native, cfg, out_glb, slots=None):
    """The one file the game's cockpit reader loads (GameOS/gameos/cockpit_glb.h): static, eye-relative, pictures embedded as PNG.

    Only base colour and emissive pictures are embedded: the interior pass samples nothing else. Masked slots become blended draws with
    a hard-cut alpha (the pass has no alpha test). The bone, the attach and the eye stay in the node and file extras for the torso twist.
    The canopy glass is left out: the mesh is only a rim round each pane and came out as a hard-edged dark band in the view.
    Returns the manifest (the file's own extras)."""
    native = Path(native)
    skeleton = json.loads((native / "skeleton.json").read_text())
    vertices, indices = read_mesh(native / "mesh.bin", len(skeleton["bones"]))
    sections = json.loads((native / "lods.json").read_text())[0]["sections"]
    slots = slot_materials(native) if slots is None else slots
    g = Glb()
    images, image_of = [], {}

    def geometry(pos, nrm, uv):
        p = eye_frame(pos, cfg).astype(np.float32)
        n = np.asarray(nrm, float) @ yaw_matrix(cfg.get("yaw_deg", 0.0)).T * np.array([-1.0, 1.0, -1.0])
        n = (n / np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)).astype(np.float32)
        return {"POSITION": g.accessor(p, 5126, "VEC3", 34962, True), "NORMAL": g.accessor(n, 5126, "VEC3", 34962),
                "TEXCOORD_0": g.accessor(np.asarray(uv, np.float32), 5126, "VEC2", 34962)}

    materials, textures, manifest_slots = [], [], []

    def texture(rel, cutout, cap):
        key = (rel, cutout, cap)
        if key not in image_of:
            png = reader_png(native / rel, cap, cutout)
            while len(g.blob) % 4:
                g.blob.append(0)
            g.doc["bufferViews"].append({"buffer": 0, "byteOffset": len(g.blob), "byteLength": len(png)})
            g.blob.extend(png)
            while len(g.blob) % 4:
                g.blob.append(0)
            images.append({"bufferView": len(g.doc["bufferViews"]) - 1, "mimeType": "image/png"})
            textures.append({"source": len(images) - 1})
            image_of[key] = len(textures) - 1
        return {"index": image_of[key]}

    for i, s in enumerate(slots):
        cut = s["alpha"] == "MASK"
        # Rubber_Dash_CLR (the Atlas hoods) is an all-black picture: the material's own colour parameter carries the paint
        painted = "alb" in s["textures"] and any(hi for _, hi in Image.open(native / s["textures"]["alb"]).convert("RGB").getextrema())
        pbr = {"baseColorFactor": [1, 1, 1, 1] if painted else [*s.get("plastic", [0.1, 0.1, 0.1]), 1], "metallicFactor": 0.0, "roughnessFactor": 0.8}
        if painted:
            pbr["baseColorTexture"] = texture(s["textures"]["alb"], cut, MAX_PX["alb"])
        mat = {"name": s["name"], "pbrMetallicRoughness": pbr, "alphaMode": "BLEND" if cut else "OPAQUE"}
        if "ems" in s["textures"]:
            mat["emissiveFactor"] = [1, 1, 1]
            mat["emissiveTexture"] = texture(s["textures"]["ems"], False, MAX_PX["ems"])
        materials.append(mat)
        manifest_slots.append({"slot": i, "name": s["name"], "alpha": s["alpha"], "textures": sorted(s["textures"])})
    prims = []
    attrs = geometry([v[0] for v in vertices], [v[1] for v in vertices], [v[2] for v in vertices])
    for sec in sections:
        a, c = sec["firstIndex"], sec["indexCount"]
        prims.append({"attributes": attrs, "indices": g.accessor(outward(indices[a:a + c]), 5125, "SCALAR", 34963),
                      "material": sec["material"]})
    for quad in cfg.get("seal_eye_m", []):   # a dark strip behind a crack between two parts of the game's own mesh, seen from both sides
        p = np.asarray(quad, np.float32)
        seal = {"POSITION": g.accessor(p, 5126, "VEC3", 34962, True), "TEXCOORD_0": g.accessor(np.zeros((4, 2), np.float32), 5126, "VEC2", 34962),
                "NORMAL": g.accessor(np.tile(np.array([0, 0, -1], np.float32), (4, 1)), 5126, "VEC3", 34962)}
        prims.append({"attributes": seal, "indices": g.accessor(np.array([0, 1, 2, 2, 1, 3, 2, 1, 0, 3, 1, 2], np.uint32), 5125, "SCALAR", 34963),
                      "material": len(materials)})
    if cfg.get("seal_eye_m"):
        materials.append({"name": "seal", "pbrMetallicRoughness": {"baseColorFactor": [0.04, 0.04, 0.035, 1], "metallicFactor": 0.0}, "alphaMode": "OPAQUE"})
    manifest = {"attach_bone": BONE, "scale": cfg["scale"], "offset_cm": cfg["offset_cm"], "camera_cm": cfg["camera_cm"],
                "yaw_deg": cfg.get("yaw_deg", 0.0), "eye_in_bone_m": eye_in_bone(cfg).tolist(), "frame": "eye, +Z forward, +Y up, +X left",
                "slots": manifest_slots, "glass": False, "local_only": True}
    g.doc.update(materials=materials, textures=textures, images=images, meshes=[{"name": "cockpit_interior", "primitives": prims}],
                 nodes=[{"name": "cockpit_interior_n", "mesh": 0, "extras": {"attach_bone": BONE}}], scenes=[{"nodes": [0]}], scene=0,
                 extras=manifest)
    if not textures:
        del g.doc["textures"], g.doc["images"]
    g.write(out_glb)
    return manifest


def _ktx(ktx, *args):
    r = subprocess.run([str(ktx), *map(str, args)], capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
    if r.returncode:
        raise RuntimeError(f"ktx {args[0]} failed: {(r.stdout + r.stderr).strip()[:200]}")


def cook_texture(ktx, png, out, role, scratch):
    """PNG -> KTX2 with a full mip chain: BC5 for normals (RG only), BC7 for colour (sRGB), ORM and emissive."""
    png, out, scratch = Path(png), Path(out), Path(scratch)
    scratch.mkdir(parents=True, exist_ok=True)
    img = Image.open(png)
    uastc = scratch / (out.stem + ".uastc.ktx2")
    if role == "nrm":
        src = scratch / (out.stem + ".rg.png")
        Image.merge("RGB", img.convert("RGB").split()[:2] + (Image.new("L", img.size, 0),)).save(src)
        _ktx(ktx, "create", "--encode", "uastc", "--uastc-quality", 4, "--format", "R8G8_UNORM", "--assign-tf", "linear",
             "--generate-mipmap", src, uastc)
        _ktx(ktx, "transcode", "--target", "bc5", uastc, out)
        src.unlink()
    else:
        srgb = role in ("alb", "ems")
        src = scratch / (out.stem + ".rgba.png")
        img.convert("RGBA").save(src)
        _ktx(ktx, "create", "--encode", "uastc", "--uastc-quality", 4, "--format", "R8G8B8A8_SRGB" if srgb else "R8G8B8A8_UNORM",
             "--assign-tf", "srgb" if srgb else "linear", "--generate-mipmap", src, uastc)
        _ktx(ktx, "transcode", "--target", "bc7", uastc, out)
        src.unlink()
    uastc.unlink()


def cook_interior(ktx, native, manifest, out_dir, scratch):
    """Cook every slot texture named by the manifest into out_dir; returns the list of files written."""
    native, out_dir = Path(native), Path(out_dir)
    slots = slot_materials(native)
    written = []
    for i, s in enumerate(slots):
        for role, rel in s["textures"].items():
            dest = out_dir / manifest["slots"][i]["textures"][role]
            cook_texture(ktx, native / rel, dest, role, scratch)
            written.append(dest)
    return written
