#!/usr/bin/env python3
"""Offline proof renders of a cockpit_interior.glb attached to its imported mech (Blender background, EEVEE).

  py -3 tools/mw5_mechs/render_interior_proof.py --body final.glb --interior cockpit_interior.glb --native <interior-native> --out dir --name javelin

Writes <name>_cutaway.png (exterior x-ray: hull faint, interior opaque) and <name>_eye.png (the pilot eye looking forward through the canopy glass,
hull hidden). Textures come from the extraction's source PNGs, not the cooked KTX2 (Blender cannot read KTX2). Local proof only.
"""
import json
import subprocess
import sys
from pathlib import Path

BLENDER = r"C:\Program Files\Blender Foundation\Blender 5.1\blender.exe"


def driver():
    import argparse
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
    import console_child
    from tools.mw5_mechs import cockpit_interior as ci

    ap = argparse.ArgumentParser()
    ap.add_argument("--body", required=True)
    ap.add_argument("--interior", required=True)
    ap.add_argument("--native", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--name", required=True)
    a = ap.parse_args()
    native = Path(a.native)
    slots = ci.slot_materials(native)
    spec = {"slots": [{"name": s["name"], "alpha": s["alpha"], "textures": {r: str(native / f) for r, f in s["textures"].items()}} for s in slots]}
    from tools.mw5_mechs.sockets import load_glb
    manifest = load_glb(a.interior)[0]["extras"]
    spec["eye"] = manifest["eye_bind_world_m"]
    cfg = Path(a.out) / f"{a.name}_spec.json"
    Path(a.out).mkdir(parents=True, exist_ok=True)
    cfg.write_text(json.dumps(spec))
    r = subprocess.run([BLENDER, "--background", "--python", __file__, "--", a.body, a.interior, str(cfg), a.out, a.name], capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
    print(r.stdout[-600:], r.stderr[-600:])
    cfg.unlink()


def scene():
    import math
    import bpy
    import mathutils

    body, interior, spec_path, out, name = sys.argv[sys.argv.index("--") + 1:]
    spec = json.load(open(spec_path))
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=body)
    body_objs = set(bpy.context.scene.objects)
    bpy.ops.import_scene.gltf(filepath=interior)
    inter_objs = set(bpy.context.scene.objects) - body_objs

    def tex_node(nt, path, color):
        n = nt.nodes.new("ShaderNodeTexImage")
        n.image = bpy.data.images.load(path)
        n.image.colorspace_settings.name = "sRGB" if color else "Non-Color"
        return n

    slot_by_name = {s["name"]: s for s in spec["slots"]}
    for o in inter_objs:
        for ms in o.material_slots:
            mat = ms.material
            if mat is None:
                continue
            nt = mat.node_tree
            bsdf = next(n for n in nt.nodes if n.type == "BSDF_PRINCIPLED")
            s = slot_by_name.get(mat.name.split(".")[0])
            if mat.name.startswith("canopy_glass"):
                bsdf.inputs["Alpha"].default_value = 0.15
                mat.surface_render_method = "BLENDED"
                continue
            if not s:
                continue
            t = s["textures"]
            bsdf.inputs["Base Color"].default_value = (1, 1, 1, 1)
            if "alb" in t:
                n = tex_node(nt, t["alb"], True)
                nt.links.new(n.outputs["Color"], bsdf.inputs["Base Color"])
                if s["alpha"] == "MASK":
                    gt = nt.nodes.new("ShaderNodeMath")
                    gt.operation = "GREATER_THAN"
                    gt.inputs[1].default_value = 0.3333
                    nt.links.new(n.outputs["Alpha"], gt.inputs[0])
                    nt.links.new(gt.outputs["Value"], bsdf.inputs["Alpha"])
                    mat.surface_render_method = "DITHERED"
            if "orm" in t:
                n = tex_node(nt, t["orm"], False)
                sep = nt.nodes.new("ShaderNodeSeparateColor")
                nt.links.new(n.outputs["Color"], sep.inputs["Color"])
                nt.links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
                nt.links.new(sep.outputs["Blue"], bsdf.inputs["Metallic"])
            if "nrm" in t:
                n = tex_node(nt, t["nrm"], False)
                nm = nt.nodes.new("ShaderNodeNormalMap")
                nt.links.new(n.outputs["Color"], nm.inputs["Color"])
                nt.links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
            if "ems" in t:
                n = tex_node(nt, t["ems"], True)
                nt.links.new(n.outputs["Color"], bsdf.inputs["Emission Color"])
                bsdf.inputs["Emission Strength"].default_value = 1.0

    dg = bpy.context.evaluated_depsgraph_get()
    lo = mathutils.Vector((1e9,) * 3)
    hi = mathutils.Vector((-1e9,) * 3)
    for o in inter_objs:
        if o.type == "MESH":
            ev = o.evaluated_get(dg)
            for v in ev.data.vertices:
                w = ev.matrix_world @ v.co
                lo = mathutils.Vector(map(min, lo, w))
                hi = mathutils.Vector(map(max, hi, w))
    print("INTERIOR_BOUNDS_BLENDER", tuple(round(x, 3) for x in lo), tuple(round(x, 3) for x in hi), "EYE", spec["eye"])

    # Faint hull for the cutaway.
    hull_mats = []
    for o in body_objs:
        if o.type != "MESH":
            continue
        for ms in o.material_slots:
            if ms.material and ms.material not in hull_mats:
                hull_mats.append(ms.material)
    for mat in hull_mats:
        mat.use_nodes = True
        nt = mat.node_tree
        for n in list(nt.nodes):
            if n.type == "TEX_IMAGE":            # the proof has no body atlas: plain grey hull
                nt.nodes.remove(n)
        for n in nt.nodes:
            if n.type == "BSDF_PRINCIPLED":
                n.inputs["Base Color"].default_value = (0.05, 0.06, 0.07, 1)
                n.inputs["Alpha"].default_value = 0.22
        mat.surface_render_method = "BLENDED"

    sc = bpy.context.scene
    sc.render.engine = "BLENDER_EEVEE"
    sc.render.resolution_x, sc.render.resolution_y = 1600, 1000
    world = bpy.data.worlds.new("W")
    world.use_nodes = True
    world.node_tree.nodes["Background"].inputs[0].default_value = (0.8, 0.84, 0.9, 1)
    world.node_tree.nodes["Background"].inputs[1].default_value = 0.7
    sc.world = world
    sun = bpy.data.objects.new("S", bpy.data.lights.new("S", "SUN"))
    sun.data.energy = 4.0
    sun.rotation_euler = (math.radians(50), 0, math.radians(35))
    sc.collection.objects.link(sun)
    cam = bpy.data.objects.new("C", bpy.data.cameras.new("C"))
    sc.collection.objects.link(cam)
    sc.camera = cam

    def look(loc, target, lens):
        cam.location = loc
        cam.data.lens = lens
        cam.data.clip_start = 0.02
        cam.rotation_euler = (mathutils.Vector(target) - mathutils.Vector(loc)).to_track_quat("-Z", "Y").to_euler()

    sx, sy, sz = spec["eye"]                      # stored frame -> forwarded glTF (-z, y, x) -> Blender (x, -z, y)
    eye = (-sz, -sx, sy)
    # Cutaway: three-quarter front, close on the head.
    look((eye[0] + 4.5, eye[1] - 5.5, eye[2] + 1.8), eye, 55)
    sc.render.filepath = str(Path(out) / f"{name}_cutaway.png")
    bpy.ops.render.render(write_still=True)
    # Side view: hull hidden, interior alone with the eye marked (checks the attach direction).
    for o in body_objs:
        o.hide_render = True
    marker = bpy.data.objects.new("eye", bpy.data.meshes.new("eye"))
    import bmesh
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=12, v_segments=8, radius=0.05)
    bm.to_mesh(marker.data)
    marker.location = eye
    mm = bpy.data.materials.new("eyem")
    mm.use_nodes = True
    mm.node_tree.nodes["Principled BSDF"].inputs["Emission Color"].default_value = (1, 0, 0, 1)
    mm.node_tree.nodes["Principled BSDF"].inputs["Emission Strength"].default_value = 20
    marker.data.materials.append(mm)
    sc.collection.objects.link(marker)
    look((eye[0] + 6.0, eye[1], eye[2]), eye, 40)
    cam.data.clip_start = 6.0                      # section plane through the eye: only the far half is drawn
    sc.render.filepath = str(Path(out) / f"{name}_side.png")
    bpy.ops.render.render(write_still=True)
    look((eye[0], eye[1], eye[2] + 6.0), (eye[0], eye[1] - 0.001, eye[2]), 40)
    cam.data.clip_start = 6.0
    sc.render.filepath = str(Path(out) / f"{name}_top.png")
    bpy.ops.render.render(write_still=True)
    marker.hide_render = True
    # Eye view: hull hidden, looking along the mech's forward (Blender -Y).
    for o in body_objs:
        o.hide_render = True
    look(eye, (eye[0], eye[1] - 10.0, eye[2] - 0.2), 24)
    sc.render.filepath = str(Path(out) / f"{name}_eye.png")
    bpy.ops.render.render(write_still=True)


if __name__ == "__main__":
    try:
        import bpy  # noqa: F401
    except ImportError:
        driver()
    else:
        scene()
