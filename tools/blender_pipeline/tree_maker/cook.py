"""Cook measured Blender tree packages into engine geometry and KTX2 textures."""

import argparse
import hashlib
import json
import sys
from pathlib import Path

import budget

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from content_pipeline import texcook
from tree_glb import read_glb, write_glb


TRIANGLES = (20_000, 5_000, 1_000, 4)
EDGES = (1024, 512, 256, 256)
SPECIES_BYTES = 10 * 1024**2
PACK_BYTES = 150_000_000
WORLD_UNITS_PER_METER = 5.01  # mclib/terrain.cpp


def geometry(source, target, prefix, edge_limit, cache_dir):
    doc, binary = read_glb(source)
    old_views = doc["bufferViews"]
    image_views = {image["bufferView"] for image in doc["images"]}
    albedo = {}
    for material in doc["materials"]:
        tex = material["pbrMetallicRoughness"]["baseColorTexture"]["index"]
        image = doc["textures"][tex]["source"]
        albedo[image] = material.get("alphaCutoff", .5) if material.get("alphaMode") == "MASK" else None

    files = []
    for i, image in enumerate(doc["images"]):
        view = old_views[image["bufferView"]]
        start = view.get("byteOffset", 0)
        pixels = texcook.load_rgba(binary[start:start + view["byteLength"]])
        height, width = pixels.shape[:2]
        if width != height or width > edge_limit or width & (width - 1):
            raise ValueError(f"{source}: texture {i} exceeds the {edge_limit}px tier")
        name = f"{prefix}_{i}"
        if i in albedo:
            cutoff = albedo[i]
            if cutoff is not None:
                name = f"a_{name}"
            levels = texcook.mip_chain(pixels, "base_color", cutoff)
            data = texcook.cook_ktx2_levels(levels, texcook.VK_BC7_SRGB, "BC7_UNORM", cache_dir=cache_dir)
        else:
            data = texcook.cook_ktx2(pixels, "normal", cache_dir=cache_dir)
        path = target.parent / f"{name}.ktx2"
        path.write_bytes(data)
        files.append((path, {"edge": width, "mips": width.bit_length(), "format": "BC7_SRGB" if i in albedo else "BC5_UNORM"}))
        doc["images"][i] = {"uri": f"{name}.ktx2"}

    packed = bytearray()
    views = {}
    doc["bufferViews"] = []
    for i, view in enumerate(old_views):
        if i in image_views:
            continue
        packed.extend(b"\0" * (-len(packed) % 4))
        views[i] = len(doc["bufferViews"])
        start = view.get("byteOffset", 0)
        doc["bufferViews"].append(dict(view, byteOffset=len(packed)))
        packed.extend(binary[start:start + view["byteLength"]])
    for accessor in doc["accessors"]:
        accessor["bufferView"] = views[accessor["bufferView"]]
    for scene in doc["scenes"]:
        scene["nodes"], children = [len(doc["nodes"])], scene["nodes"]
        doc["nodes"].append({"name": "TreeMakerUnits", "scale": [WORLD_UNITS_PER_METER] * 3, "children": children})
    write_glb(target, doc, packed)
    def image_path(texture):
        return doc["images"][doc["textures"][texture["index"]]["source"]]["uri"]

    slots = []
    for i, material in enumerate(doc["materials"]):
        mask = material.get("alphaMode") == "MASK"
        slot = dict(slot=i, reviewed=True, doubleSided=material.get("doubleSided", False),
                    alphaMode="MASK" if mask else "OPAQUE", alphaCutoff=material.get("alphaCutoff", .5),
                    roughness=.84, albedo=image_path(material["pbrMetallicRoughness"]["baseColorTexture"]))
        slot["class"] = "dielectric" if mask else "wood"
        if "normalTexture" in material:
            normal = material["normalTexture"]
            slot.update(normal=image_path(normal), normalStrength=normal.get("scale", 1))
        slots.append(slot)
    return files, slots


def cook(sources, output, cache_dir=None):
    output = Path(output)
    if output.exists() and any(output.iterdir()):
        raise ValueError(f"{output}: use an empty output directory")
    output.mkdir(parents=True, exist_ok=True)
    variants = {}
    totals = {}
    models = []
    for source in sorted(map(Path, sources)):
        measured = budget.verify(source)
        species, seed = (measured["preset"][key] for key in ("species", "seed"))
        variant = f"{species}_{seed}"
        if variant in variants:
            raise ValueError(f"Duplicate tree variant: {variant}")
        files = {}
        for tier, lod in enumerate(measured["lods"]):
            triangles = lod["triangles"]
            if triangles > TRIANGLES[tier] or (tier == 3 and triangles != 4):
                raise ValueError(f"{variant} LOD{tier}: {triangles} triangles exceed the tier budget")
            stem = f"tm_{variant}_l{tier}"
            mesh = output / f"{stem}.glb"
            entries, slots = geometry(source / f"lod{tier}.glb", mesh, stem, EDGES[tier], cache_dir)
            models.append(dict(type="model", replaces=f"tree:{variant}_l{tier}", renderOnly=True,
                               fallback="stock", source=mesh.name, materials=dict(version=2, slots=slots)))
            for path, meta in [*entries, (mesh, {"triangles": triangles})]:
                data = path.read_bytes()
                files[path.name] = dict(meta, bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
        variants[variant] = {"species": species, "seed": seed, "files": files}
        totals[species] = totals.get(species, 0) + sum(row["bytes"] for row in files.values())
        if totals[species] > SPECIES_BYTES:
            raise ValueError(f"{species}: {totals[species]} bytes exceed {SPECIES_BYTES}")
    models_bytes = (json.dumps({"overrides": models}, sort_keys=True, indent=2) + "\n").encode()
    record = {"schema_version": 1, "variants": variants, "asset_bytes": sum(totals.values()),
              "models_sha256": hashlib.sha256(models_bytes).hexdigest()}
    document = (json.dumps(record, indent=2, sort_keys=True) + "\n").encode("utf-8")
    if record["asset_bytes"] + len(document) + len(models_bytes) >= PACK_BYTES:
        raise ValueError(f"Tree pack exceeds {PACK_BYTES} bytes")
    (output / "manifest.json").write_bytes(document)
    (output / "models.json").write_bytes(models_bytes)
    hashes = {name: row["sha256"] for variant in variants.values() for name, row in variant["files"].items()}
    hashes["manifest.json"] = hashlib.sha256(document).hexdigest()
    hashes["models.json"] = record["models_sha256"]
    (output / "SHA256SUMS").write_bytes("".join(f"{sha}  {name}\n" for name, sha in sorted(hashes.items())).encode())
    return record


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("output", type=Path)
    cli.add_argument("sources", nargs="+", type=Path)
    cli.add_argument("--cache", type=Path)
    args = cli.parse_args()
    print(f"Cooked {cook(args.sources, args.output, args.cache)['asset_bytes']} asset bytes")
