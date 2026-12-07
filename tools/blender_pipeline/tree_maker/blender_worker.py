"""CPU Blender worker. Called by generate.py with background/factory startup."""
import argparse
import json
import math
import random
import struct
import sys
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))
import geometry  # noqa: E402
from tree_glb import read_glb, write_glb  # noqa: E402


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 5
    scene.cycles.use_denoising = False
    scene.cycles.transparent_max_bounces = 12
    scene.render.threads_mode = "FIXED"
    scene.render.threads = 4
    scene.render.film_transparent = True
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGBA"
    scene.render.resolution_percentage = 100
    scene.view_settings.view_transform = "Standard"
    scene.world = bpy.data.worlds.new("Sky")
    scene.world.use_nodes = True
    scene.world.node_tree.nodes["Background"].inputs[0].default_value = (.56, .64, .74, 1)
    scene.world.node_tree.nodes["Background"].inputs[1].default_value = .69
    data = bpy.data.lights.new("Late morning sun", "SUN")
    data.energy, data.angle = 2.05, math.radians(15)
    light = bpy.data.objects.new("Sun", data)
    scene.collection.objects.link(light)
    light.rotation_euler = (math.radians(30), math.radians(-33), math.radians(-20))


def material(name, color_path, normal_path=None, alpha=False):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    tree = mat.node_tree
    shader = tree.nodes.get("Principled BSDF")
    shader.inputs["Roughness"].default_value = .84
    image = tree.nodes.new("ShaderNodeTexImage")
    image.image = bpy.data.images.load(str(color_path), check_existing=True)
    tree.links.new(image.outputs["Color"], shader.inputs["Base Color"])
    if alpha:
        tree.links.new(image.outputs["Alpha"], shader.inputs["Alpha"])
    if normal_path:
        image = tree.nodes.new("ShaderNodeTexImage")
        image.image = bpy.data.images.load(str(normal_path), check_existing=True)
        image.image.colorspace_settings.name = "Non-Color"
        normal = tree.nodes.new("ShaderNodeNormalMap")
        normal.inputs["Strength"].default_value = .72
        tree.links.new(image.outputs[0], normal.inputs["Color"])
        tree.links.new(normal.outputs[0], shader.inputs["Normal"])
    return mat


def export(path, objects, far=False):
    bpy.ops.object.select_all(action="DESELECT")
    for ob in objects:
        ob.select_set(True)
    bpy.context.view_layer.objects.active = objects[0]
    bpy.ops.export_scene.gltf(filepath=str(path), export_format="GLB", use_selection=True,
                              export_image_format="AUTO", export_animations=False, export_yup=True)
    doc, binary = read_glb(path)
    for mat in doc["materials"]:
        if far or mat["name"].startswith("Leaf"):
            mat.update(alphaMode="MASK", alphaCutoff=.38, doubleSided=True)
        if far:
            mat.setdefault("extensions", {})["KHR_materials_unlit"] = {}
    if far:
        doc["extensionsUsed"] = sorted(set(doc.get("extensionsUsed", [])) | {"KHR_materials_unlit"})
    write_glb(path, doc, binary)


def load(path):
    bpy.ops.import_scene.gltf(filepath=str(path))
    return [ob for ob in bpy.context.selected_objects if ob.type == "MESH"]


def bounds(objects):
    points = [ob.matrix_world @ Vector(p) for ob in objects for p in ob.bound_box]
    low = Vector([min(p[d] for p in points) for d in range(3)])
    high = Vector([max(p[d] for p in points) for d in range(3)])
    return low, high


VIEW = Vector((.46, -.888, 0)).normalized()


def shot(path, center, extent, view, size):
    scene = bpy.context.scene
    cam = scene.camera
    if not cam:
        cam = bpy.data.objects.new("Camera", bpy.data.cameras.new("Camera"))
        scene.collection.objects.link(cam)
        scene.camera = cam
    if view.startswith("bake"):
        az = VIEW if view == "bake0" else Vector((-VIEW.y, VIEW.x, 0))
        cam.location = center + az*extent*3
        cam.data.type = "ORTHO"
        cam.data.ortho_scale = extent
    else:
        distance = extent*(1.45 if view != "pulled" else 2.65)
        az = VIEW if view == "low" else Vector((.84, -.54, 0)).normalized()
        cam.location = Vector((center.x, center.y, max(.8, center.z*.25)
                              if view != "pulled" else extent*.86)) + az*distance
        cam.data.type = "PERSP"
        cam.data.lens = 45
    cam.rotation_euler = (center-cam.location).to_track_quat("-Z", "Y").to_euler()
    scene.render.resolution_x = scene.render.resolution_y = size
    scene.render.filepath = str(path)
    bpy.ops.render.render(write_still=True)


def trim_render_metadata(path):
    # Cycles writes wall-clock date and render timings as PNG text chunks.
    data = path.read_bytes()
    chunks = [data[:8]]
    i = 8
    while i < len(data):
        length, kind = struct.unpack_from(">I4s", data, i)
        end = i + length + 12
        if kind not in (b"tEXt", b"zTXt", b"iTXt"):
            chunks.append(data[i:end])
        i = end
    path.write_bytes(b"".join(chunks))


def build(cfg, out, scratch):
    for lod in range(3):
        reset()
        mats = []
        for group in ["bark", "leaf"]:
            size = max(1, cfg["texture_sizes"][group] >> lod)
            tex = out/"textures"
            mats.append(material("Leaf atlas" if group == "leaf" else "Bark",
                                 tex/f"{group}_albedo_{size}.png", tex/f"{group}_normal_{size}.png", group == "leaf"))
        export(out/f"lod{lod}.glb", geometry.make(cfg, lod, mats))
    reset()
    objects = load(out/"lod0.glb")
    low, high = bounds(objects)
    # The game lights the far cards. Bake only the visible albedo and coverage.
    for mat in {mat for ob in objects for mat in ob.data.materials}:
        tree = mat.node_tree
        shader = next(node for node in tree.nodes if node.type == "BSDF_PRINCIPLED")
        output = next(node for node in tree.nodes if node.type == "OUTPUT_MATERIAL")
        emission = tree.nodes.new("ShaderNodeEmission")
        tree.links.new(shader.inputs["Base Color"].links[0].from_socket, emission.inputs["Color"])
        alpha = shader.inputs["Alpha"]
        surface = emission.outputs[0]
        if alpha.is_linked:
            mix = tree.nodes.new("ShaderNodeMixShader")
            transparent = tree.nodes.new("ShaderNodeBsdfTransparent")
            tree.links.new(alpha.links[0].from_socket, mix.inputs[0])
            tree.links.new(transparent.outputs[0], mix.inputs[1])
            tree.links.new(surface, mix.inputs[2])
            surface = mix.outputs[0]
        tree.links.new(surface, output.inputs["Surface"])
    center = (high+low)*.5
    # Both horizontal card views must fit the same square projection.
    e = high-low
    extent = 1.10*max(e.z, abs(VIEW.x)*e.x+abs(VIEW.y)*e.y, abs(VIEW.y)*e.x+abs(VIEW.x)*e.y)
    (scratch/"framing.json").write_text(json.dumps([list(center), extent]))
    for i in range(2):
        path = out/"textures"/f"far_view{i}.png"
        shot(path, center, extent, f"bake{i}", cfg["texture_sizes"]["far"])
        trim_render_metadata(path)
    reset()
    obs = []
    for i in range(2):
        direction = VIEW if i == 0 else Vector((-VIEW.y, VIEW.x, 0))
        side = Vector((-direction.y, direction.x, 0))
        path = out/"textures"/f"far_view{i}.png"
        img = bpy.data.images.load(str(path), check_existing=True)
        width, height = img.size
        rgba = np.empty(width*height*4, dtype=np.float32)
        img.pixels.foreach_get(rgba)
        ys, xs = np.where(rgba.reshape(height, width, 4)[:, :, 3] > .02)
        us = [max(0, xs.min()-1)/width, min(width, xs.max()+2)/width]
        vs = [max(0, ys.min()-1)/height, min(height, ys.max()+2)/height]
        # Cross the two planes along the leaning stem. Moving a vertex in
        # the capture direction preserves its orthographic UV projection.
        angle = random.Random(cfg["seed"]).uniform(0, math.tau)
        lean = geometry.radial(angle)*cfg["trunk"]["lean"]*.80

        def vertex(u, v):
            p = center+side*((u-.5)*extent)+geometry.UP*((v-.5)*extent)
            return p+direction*((lean*p.z-center).dot(direction))
        surf = geometry.Surface()
        surf.grid([[vertex(u, v) for u in us] for v in vs], [[(u, v) for u in us] for v in vs])
        mat = material(f"Far view {i}", path, alpha=True)
        obs.append(surf.object(f"Impostor {i}", mat, False))
    export(out/"lod3.glb", obs, True)


def wire_material():
    mat = bpy.data.materials.new("Exported triangle edges")
    mat.use_nodes = True
    tree = mat.node_tree
    wire = tree.nodes.new("ShaderNodeWireframe")
    wire.use_pixel_size = True
    wire.inputs["Size"].default_value = .63
    mix = tree.nodes.new("ShaderNodeMixRGB")
    mix.inputs[1].default_value = (.28, .38, .46, 1)
    mix.inputs[2].default_value = (.012, .023, .029, 1)
    tree.links.new(wire.outputs[0], mix.inputs[0])
    emission = tree.nodes.new("ShaderNodeEmission")
    tree.links.new(mix.outputs[0], emission.inputs[0])
    tree.links.new(emission.outputs[0], tree.nodes.get("Material Output").inputs[0])
    return mat


def proof(out, scratch):
    center, extent = json.loads((scratch/"framing.json").read_text())
    for lod in (0, 1, 3):
        reset()
        obs = load(out/f"lod{lod}.glb")
        for view in ("low", "pulled", "wire"):
            if view == "wire":
                mat = wire_material()
                for ob in obs:
                    for slot in ob.material_slots:
                        slot.material = mat
            shot(scratch/f"lod{lod}_{view}.png", Vector(center), extent, view, 300)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("preset", type=Path)
    ap.add_argument("output", type=Path)
    ap.add_argument("scratch", type=Path)
    ap.add_argument("--proof", action="store_true")
    args = ap.parse_args(sys.argv[sys.argv.index("--")+1:])
    build(json.loads(args.preset.read_text(encoding="utf-8-sig")), args.output, args.scratch)
    if args.proof:
        proof(args.output, args.scratch)
