"""Turn a cooked tree-maker species into a mod that replaces stock trees.

py -3 make_tree_mod.py PACK_DIR SPECIES_SEED MOD_DIR STOCK_NAME [STOCK_NAME ...]

PACK_DIR      output of tools/blender_pipeline/tree_maker/cook.py
SPECIES_SEED  e.g. autumn_oak_7001 (species from the preset, then its seed)
MOD_DIR       the mod folder to create, e.g. <game>/mods/howto-autumn-tree
STOCK_NAME    stock tree appearance names to replace, e.g. palm1 palms

Why the GLBs are rewritten: a mod's model is read with the engine's
override axis convention, which turns a glTF upside down (x and y negated).
The tree maker writes Y-up, so the root "TreeMakerUnits" node gets scale
(-5.01, -5.01, 5.01) instead of (5.01, 5.01, 5.01). 5.01 is world units per metre.
"""
import json
import shutil
import struct
import sys
from pathlib import Path

UNITS = 5.01


def patch_glb(path):
    data = path.read_bytes()
    jlen, jtype = struct.unpack_from("<II", data, 12)
    doc = json.loads(data[20:20 + jlen])
    rest = data[20 + jlen:]
    for node in doc["nodes"]:
        if node.get("name") == "TreeMakerUnits":
            node["scale"] = [-UNITS, -UNITS, UNITS]
    body = json.dumps(doc, separators=(",", ":")).encode()
    body += b" " * (-len(body) % 4)
    total = 12 + 8 + len(body) + len(rest)
    path.write_bytes(struct.pack("<4sII", b"glTF", 2, total) + struct.pack("<II", len(body), jtype) + body + rest)


def main():
    pack, variant, mod = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
    names = sys.argv[4:]
    models = {r["replaces"]: r for r in json.loads((pack / "models.json").read_text())["overrides"]}
    out = mod / "data" / "model_overrides"
    out.mkdir(parents=True, exist_ok=True)
    # A mod's model finds its colour textures by name in the mod's data/tgl/128.
    # Normal maps are named by the record, relative to data/model_overrides.
    tex = mod / "data" / "tgl" / "128"
    tex.mkdir(parents=True, exist_ok=True)
    for f in pack.glob(f"*{variant}_l*"):
        if "_l3" in f.name:
            continue          # the 4-triangle far cards draw as solid panels in a mod: leave them out
        elif f.suffix == ".glb":
            shutil.copy2(f, out / f.name)
            patch_glb(out / f.name)
        elif f.name.endswith(("_1.ktx2", "_3.ktx2")):
            shutil.copy2(f, tex / f.name)
        else:
            shutil.copy2(f, out / f.name)
    base = json.loads(json.dumps(models[f"tree:{variant}_l0"]))
    for slot in base["materials"]["slots"]:
        slot.pop("albedo", None)
    distances = [288.0, 432.0]  # LOD1 and LOD2 switch distances (world units), as the stock tree records use
    records = []
    for name in names:
        rec = {k: v for k, v in base.items() if k != "replaces"}
        rec["replaces"] = f"tree:{name}"
        rec["scale"] = 1.0
        rec["lods"] = [{"lod": i + 1, "source": models[f"tree:{variant}_l{i + 1}"]["source"],
                        "distance": distances[i]} for i in range(2)]
        records.append(rec)
    (out / "models.json").write_text(json.dumps({"overrides": records}, indent=1) + "\n")
    (mod / "mod.json").write_text(json.dumps({
        "id": mod.name, "name": "How-to: " + variant,
        "description": f"Replaces {', '.join(names)} with the {variant} tree."}, indent=1) + "\n")
    print("wrote", mod, "for", ", ".join(names))


main()
