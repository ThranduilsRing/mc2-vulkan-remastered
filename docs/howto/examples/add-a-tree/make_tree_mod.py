"""Turn a cooked tree-maker species into a mod that replaces stock trees.

py -3 make_tree_mod.py PACK_DIR SPECIES_SEED MOD_DIR STOCK_NAME [STOCK_NAME ...]

PACK_DIR      output of tools/blender_pipeline/tree_maker/cook.py
SPECIES_SEED  e.g. autumn_oak_7001 (species from the preset, then its seed)
MOD_DIR       the mod folder to create, e.g. <game>/mods/howto-autumn-tree
STOCK_NAME    stock tree appearance names to replace, e.g. palm1 palms

The maker's files are copied as they are. The game reads them Y-up as written, finds
the textures beside the meshes, and gives each level (the far card included) its own materials.
"""
import json
import shutil
import sys
from pathlib import Path

DISTANCES = [288.0, 432.0, 576.0]  # switch distances (world units) of LOD1, LOD2 and the far card LOD3


def main():
    pack, variant, mod = Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3])
    names = sys.argv[4:]
    models = {r["replaces"]: r for r in json.loads((pack / "models.json").read_text())["overrides"]}
    out = mod / "data" / "model_overrides"
    out.mkdir(parents=True, exist_ok=True)
    for f in pack.glob(f"*{variant}_l*"):
        shutil.copy2(f, out / f.name)
    base = models[f"tree:{variant}_l0"]
    lods = []
    for i, distance in enumerate(DISTANCES, start=1):
        level = models[f"tree:{variant}_l{i}"]
        lods.append({"lod": i, "source": level["source"], "distance": distance, "materials": level["materials"]})
    records = []
    for name in names:
        rec = {k: v for k, v in base.items() if k != "replaces"}
        rec["replaces"] = f"tree:{name}"
        rec["scale"] = 1.0
        rec["lods"] = lods
        records.append(rec)
    (out / "models.json").write_text(json.dumps({"overrides": records}, indent=1) + "\n")
    (mod / "mod.json").write_text(json.dumps({
        "id": mod.name, "name": "How-to: " + variant,
        "description": f"Replaces {', '.join(names)} with the {variant} tree."}, indent=1) + "\n")
    print("wrote", mod, "for", ", ".join(names))


main()
