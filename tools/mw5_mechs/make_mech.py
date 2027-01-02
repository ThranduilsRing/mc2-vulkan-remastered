#!/usr/bin/env python3
"""Build one MW5 mech pack from its recipe: extract, hull GLB, cockpit, bake, cook, pack.

Every per-mech fact lives in recipes/<family>.json (object paths, clip names, hardpoint table, cockpit bone).
Game bytes stay in --work (outside git); the pack is written to <install>/mods/<mod id>/.

  py -3 tools/mw5_mechs/make_mech.py --recipe recipes/hunchback.json --work D:/mc2-tmp/x/hunchback \
      --install D:/mc2-installs/mw5-poc [--steps extract,glb,bake,pack] [--mod-id mw5_mechs]

  --cockpit-interior writes the first-person interior (one self-contained static .glb: eye-relative, embedded PNG pictures, glass
  last) to <install>/mods/<mod id>/data/cockpits/cockpit_interior_<stem>.glb, the file the game's cockpit reader loads. It needs no
  body step. LOCAL ONLY: the release asset guard rejects every cockpit_interior name.

Environment: MW5_INSTALL (game root), MW5_EXTRACT_DLL (Mw5Extract.exe of the release, or Mw5Extract.dll for dotnet), UMODEL (umodel_64.exe), KTX (ktx.exe),
MW5_MATERIAL_DEFAULTS (json of the shared painted-metal material's default parameters).
"""
import argparse
import importlib.util
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from scipy import ndimage

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1]))
sys.path.insert(0, str(HERE.parents[1] / "scripts"))
import console_child  # noqa: E402  (windowless console children without a conhost each)
import add_cockpit  # noqa: E402
import bake_extras  # noqa: E402
import bake_material  # noqa: E402
import build_glb  # noqa: E402
import build_pack  # noqa: E402
import cook_textures  # noqa: E402
import from_native  # noqa: E402
import cockpit_interior  # noqa: E402
import prone_pose  # noqa: E402
from sockets import load_glb  # noqa: E402

IDLE = "A:/Games/mc2-ops/idle_run.py"
PAINT_KEYS = ("PaintColorPrimary", "PaintColorSecondary", "PaintColorTertiary", "PaintColorMultiplier", "MetalColorMultiplier")
SCALAR_KEYS = ("PaintWear", "PaintWearTightness", "DirtStrength", "GrimeMultiplier", "DirtRoughness", "PaintRoughness",
               "PaintRoughnessMultiplier", "ScratchRoughnessMultiplier", "GrimeRoughnessMultiplier", "MetalDetailContrast",
               "PaintDetailContrast", "MetalTilingScale", "PaintTilingScale")
METALS = ("Base Metal", "Gun Metal", "Black Metal", "Steel", "Aluminum", "Matte", "Anodized", "Sensor")
METAL_ID = {"000": "Base Metal", "010": "Gun Metal", "011": "Steel", "001": "Black Metal",
            "101": "Sensor", "100": "Anodized", "111": "Aluminum", "110": "Matte"}


def env(name):
    value = os.environ.get(name)
    if not value:
        raise SystemExit(f"set {name}")
    return value


def extractor():
    """Mw5Extract as a command: the release's self-contained program (an .exe), or dotnet with a built dll."""
    path = env("MW5_EXTRACT_DLL")
    return [path] if path.lower().endswith(".exe") else ["dotnet", path]


def run(*cmd, ok=(0,)):   # ok=None: any exit code
    print("+", " ".join(str(c) for c in cmd))
    argv = [sys.executable, IDLE, *map(str, cmd)] if Path(IDLE).is_file() and importlib.util.find_spec("psutil") else list(map(str, cmd))   # idle_run.py needs psutil, which the release's Python does not carry
    code = subprocess.run(argv, **console_child.child_kwargs()).returncode
    if ok is not None and code not in ok:
        raise SystemExit(f"failed: {cmd[0]}")


def native_request(recipe):
    ex = recipe["extraction"]
    return {"mesh": ex["mesh"], "clips": [v for k, v in ex["clips"].items() if k != "Crouch"], "materials": ex["materials"],
            "loadouts": [], "textures": list(ex["textures"].values())}


def material_params(materials, defaults):
    """Merge the shared material defaults with the instance chain (later entries win) into bake_material's parameter file."""
    scalars = dict(defaults["S"])
    vectors = {k: v[:3] for k, v in defaults["V"].items()}
    for entry in materials:
        scalars.update({s["ParameterInfo"]["Name"]: s["ParameterValue"] for s in entry.get("scalars", [])})
        vectors.update({v["ParameterInfo"]["Name"]: [v["ParameterValue"][c] for c in "RGB"] for v in entry.get("vectors", [])})
    return {"scalars": {k: scalars[k] for k in SCALAR_KEYS},
            "vectors": {"DirtColor": vectors["DirtColor"], "GrimeColor": vectors["GrimeColor"]},
            "paint": {k: vectors[k] for k in PAINT_KEYS},
            "metals": {m: {"roughness": scalars[m + " Roughness"], "metallic": scalars[m + " Metallic"]} for m in METALS},
            "metalId": METAL_ID}


def texture_files(native):
    """asset name -> PNG path, from the native extractor's textures.json."""
    rows = json.loads((Path(native) / "textures.json").read_text())
    return {r["asset"].rsplit(".", 1)[-1].lower(): Path(native) / r["file"] for r in rows}


def free_tile(glb, extra_uvs=(), size=24, atlas=2048, cell=4):
    """[x, y, size] of an atlas tile no triangle samples (12 px margin); the cockpit glass paints there.
    extra_uvs: (uv, triangles) of parts added later that share the atlas."""
    doc, buf = load_glb(glb)
    n = atlas // cell
    img = Image.new("L", (n, n), 0)
    draw = ImageDraw.Draw(img)
    sources = [(build_glb.read_accessor(doc, buf, pr["attributes"]["TEXCOORD_0"]),
                build_glb.read_accessor(doc, buf, pr["indices"]).astype(int).reshape(-1, 3))
               for mesh in doc["meshes"] for pr in mesh["primitives"]] + list(extra_uvs)
    for uv, tris in sources:
        for tri in uv[tris] * n:
            draw.polygon([tuple(c) for c in tri], fill=255)
    covered = np.asarray(img) > 0
    for tile, margin in ((size, 3), (16, 2), (8, 1)):   # a fully packed atlas gets a smaller tile and margin
        used = ndimage.binary_dilation(covered, iterations=margin)
        window = tile // cell
        free = np.argwhere(~ndimage.maximum_filter(used, size=window, mode="constant", cval=1))
        if len(free):
            cy, cx = free[len(free) // 2]
            return [int((cx - window // 2) * cell), int((cy - window // 2) * cell), tile]
    raise ValueError("no free atlas tile for the cockpit glass")


def extract(recipe, work):
    ex, native = recipe["extraction"], work / "native"
    request = work / "request.json"
    request.write_text(json.dumps(native_request(recipe), indent=1))
    game = Path(env("MW5_INSTALL"))
    if not (native / "bridge.json").is_file():   # the extractor refuses a non-empty output: delete --work/native to redo
        run(*extractor(), "--install", game, "--paks", game / "MW5Mercs/Content/Paks",
            "--ue", "4.26", "--request", request, "--out", native, ok=(0, 2))  # 2 = assets left on the bridge
    work.joinpath("hull.gltf").write_text(json.dumps(from_native.convert(native), allow_nan=False))
    objects = [ex["cockpit"]["hull"]] + ([ex["cockpit"]["glass"]] if ex["cockpit"].get("glass") else []) + list(ex["weapons"].values())
    objects += [row["source"] for row in recipe["mc2"]["model"]["attachments"]]
    blanks = {Path(spec.rsplit("=", 1)[0]) for spec in blank_attachments(recipe, work)}
    for path in objects:
        out = work / "ex" / (path.lstrip("/") + ".gltf")
        if not out.is_file():
            # umodel takes one exact object per call; a wildcard silently exports nothing
            run(env("UMODEL"), "-export", f"-path={game / 'MW5Mercs/Content/Paks'}", "-game=ue4.26", f"-out={work / 'ex'}",
                "-gltf", "-png", "-nooverwrite", path, ok=None if out in blanks else (0,))


def weapon_attachments(recipe, work):
    ex = recipe["extraction"]
    out, seen = [], set()
    for row in recipe["loadout"]:
        if row.get("copy_of") or (row["mesh"], row["bone"]) in seen:
            continue
        seen.add((row["mesh"], row["bone"]))
        out.append(f"{work / 'ex' / (ex['weapons'][row['mesh']].lstrip('/') + '.gltf')}={row['bone']}")
    for row in recipe["mc2"]["model"]["attachments"]:
        out.append(f"{work / 'ex' / (row['source'].lstrip('/') + '.gltf')}={row['bone']}")
    return out


def blank_attachments(recipe, work):
    """The attachments of the rows without a node: they fill an empty slot and never cost the player the mech."""
    weapons = dict(recipe, loadout=[row for row in recipe["loadout"] if row["node"]])
    return set(weapon_attachments(recipe, work)) - set(weapon_attachments(weapons, work))


def select_base_clips(recipe, available):
    sources = [s for s in recipe["extraction"]["clips"] if recipe["clip_pattern"].format(source=s) in available]
    if "Stand" not in sources:
        raise ValueError("no base Stand animation")
    for source, gesture in build_glb.CLIPS.items():
        if gesture not in recipe["clips"].values():
            recipe["hold_clips"].setdefault(gesture, [source, 0])
    for gesture, (source, frame) in list(recipe["hold_clips"].items()):
        if source not in sources:
            fallback = next(s for s in ("Stand", "WalkForward_Straight", "RunForward_Straight") if s in sources)
            recipe["hold_clips"][gesture] = [fallback, 0]
            print(f"fallback_hold {gesture} source={source} -> {fallback} frame=0")


def hull_glb(recipe, work):
    ex, stem = recipe["extraction"], recipe["mc2"]["stem"]
    select_base_clips(recipe, {a["name"] for a in json.loads((work / "hull.gltf").read_text())["animations"]})
    base = work / "base.glb"
    cockpit, report = ex["cockpit"], []
    shell = [(pos, tri) for pos, _, _, tri in add_cockpit.static_primitives(work / "ex" / (cockpit["hull"].lstrip("/") + ".gltf"))]
    build_glb.build(work / "hull.gltf", None, base, f"{stem}_alb.png", attachments=weapon_attachments(recipe, work), recipe=recipe,
                    optional=blank_attachments(recipe, work), report=report, cockpit=shell)
    (work / "parts.json").write_text(json.dumps(report))   # import_mechs.py names the parts left out in its table
    keep_glass = cockpit.get("glass") and not recipe["cockpit"].get("drop_glass")   # a glass cage can read as black wire
    glass = work / "ex" / (cockpit["glass"].lstrip("/") + ".gltf") if keep_glass else None
    hull = [(uv, tri) for _, _, uv, tri in add_cockpit.static_primitives(work / "ex" / (cockpit["hull"].lstrip("/") + ".gltf"))]
    recipe["cockpit"]["glass"]["tile"] = free_tile(base, hull)
    out = work / "cockpit.glb"
    add_cockpit.add_cockpit(base, out, work / "ex" / (cockpit["hull"].lstrip("/") + ".gltf"), glass, recipe)
    trimmed = work / "trim.glb"
    print("glass pieces dropped:", add_cockpit.trim_proud_glass(out, trimmed))
    prone_pose.rewrite(trimmed, work / "final.glb", recipe.get("prone_pitch", 85.0))


CAMO_PAINT = {"PaintColorPrimary": [0.130352, 0.119264, 0.052842], "PaintColorSecondary": [0.096266, 0.067725, 0.044553],
              "PaintColorTertiary": [0.227137, 0.151058, 0.096266], "PaintColorMultiplier": [1, 1, 1],
              "MetalColorMultiplier": [0.630208, 0.618193, 0.57475]}   # the approved Mad Cat camo
PAINT = "camo"                # "camo" = every mech wears the Mad Cat palette; "mw5" = the chassis' own default colours
PAINTED_ISLAND_GAIN = 0.85    # weapon islands the body paint mask leaves bare take the chassis paint colour (gunmetal read near-black)
DIRT_STRENGTH = 1.5           # the approved Mad Cat look: MW5's 0.75 doubled
MADCAT_BOX = np.array([[-4.11, -0.09, -5.92], [4.66, 15.58, 5.92]])   # body bounds the DECALS were placed on


def scale_decals(placements, points):
    """Re-seat the Mad Cat decal placements on another chassis by its body bounds (x along the body, y height, z half-width)."""
    lo, hi = points.min(0), points.max(0)
    (rl, rh), height = MADCAT_BOX, (points[:, 1].max() - points[:, 1].min()) / (MADCAT_BOX[1, 1] - MADCAT_BOX[0, 1])
    out = []
    for d in placements:
        at = np.asarray(d["at"], float)
        t = (at - rl) / (rh - rl)
        out.append({**d, "at": tuple(lo + t * (hi - lo)), "size": tuple(s * height for s in d["size"]), "depth": d["depth"] * max(height, .6)})
    return out


def bake(recipe, work):
    native = work / "native"
    files = texture_files(native)
    ex = recipe["extraction"]
    leaf = lambda role: files[ex["textures"][role].rsplit(".", 1)[-1].lower()]  # noqa: E731
    defaults = json.loads(Path(env("MW5_MATERIAL_DEFAULTS")).read_text())
    params = material_params(json.loads((native / "materials.json").read_text()), defaults)
    size = bake_material.SIZE
    metal_id = np.zeros((size, size, 4), np.float32)
    wear = np.zeros((size, size, 4), np.float32)
    if "metal_id" in ex["textures"]:
        metal_id, wear = bake_material.load(leaf("metal_id")), bake_material.load(leaf("wear"))
    else:   # no authored wear map on this chassis: shared macro variation drives a light dirt layer
        wear[..., 1] = bake_material.load(leaf("macro"), channels="L")[..., 0] * 0.5
    glb = work / "final.glb"
    if PAINT == "camo":
        params["paint"] = dict(CAMO_PAINT)
    params["scalars"]["DirtStrength"] = recipe.get("dirt_strength", DIRT_STRENGTH)
    body = bake_extras.body_triangles(glb)
    *fields, edges = bake_extras.rasterize(body, values=bake_extras.curvature(body))
    wear[..., 0] = np.maximum(wear[..., 0], bake_extras.edge_wear(edges, fields[2]))   # paint chips on convex edges
    detail = None
    if "castmetal_nrm" in files and "microvariaton_nrm" in files:
        detail = tuple(bake_material.load(files[k], channels="RGB") for k in ("castmetal_nrm", "microvariaton_nrm"))
    mask = bake_material.load(leaf("mask"))
    bare = bake_extras.coverage(bake_extras.body_triangles(glb, weapons=True)) & (mask[..., :3].sum(-1) < .15)
    alb, orm, nrm = bake_material.bake(mask, metal_id, wear, bake_material.load(leaf("normal"), channels="RGB"), params, detail)
    del mask, metal_id, wear, detail, edges   # about 250 MB the weathering does not need
    out = work / "bake"
    out.mkdir(exist_ok=True)
    a, o = bake_extras.weather(fields, np.asarray(alb), np.asarray(orm), leaf("rust"), leaf("macro"))
    macro = bake_material.load(leaf("macro"), channels="L")[..., 0]
    paint = np.clip((np.asarray(params["paint"]["PaintColorPrimary"], float) + np.asarray(params["paint"]["PaintColorSecondary"], float)) / 2 * np.asarray(params["paint"].get("PaintColorMultiplier", [1, 1, 1]), float), 0, 1)
    shade = (PAINTED_ISLAND_GAIN * (0.7 + 0.6 * macro))[..., None]
    a[bare, :3] = np.clip(paint ** (1 / 2.2) * 255 * shade, 0, 255).astype(np.uint8)[bare]   # weapon islands wear the chassis paint, weathered
    o[bare, 1], o[bare, 2] = int(.6 * 255), int(.25 * 255)
    if "decals" in ex["textures"]:
        a, o = bake_extras.decals(fields, a, o, leaf("decals"),
                                  scale_decals(bake_extras.DECALS, np.concatenate([p for p, _, _, _ in body])))
    for tag, image in (("alb", a), ("orm", o), ("nrm", np.array(nrm))):
        add_cockpit.stamp_image(image, tag, recipe)
        Image.fromarray(image).save(out / f"{tag}.png")


def pack(recipe, work, install, mod_id):
    stem = recipe["mc2"]["stem"]
    cooked = work / "cooked"
    cook_textures.cook(env("KTX"), work / "bake/alb.png", work / "bake/nrm.png", cooked, work / "scratch", recipe,
                       work / "bake/orm.png", True)
    (work / "loadout.json").write_text(json.dumps(recipe["loadout"]))
    recipe_path = work / "recipe.json"
    recipe_path.write_text(json.dumps(recipe))
    tgl = Path(install) / "mods" / (mod_id or recipe["mod"]["id"]) / "data" / "tgl"
    tgl.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(work / "bake/alb.png", tgl / f"{stem}_alb.png")
    sys.argv = ["build_pack", "--install", str(install), "--recipe", str(recipe_path), "--glb", str(work / "final.glb"),
                "--textures", str(cooked), "--loadout", str(work / "loadout.json"), "--mod-id", mod_id or recipe["mod"]["id"]]
    build_pack.main()   # leaves the corrected GLB (forward axis, shutdown clips) in the pack: it is the published one
    doc, _ = load_glb(tgl / f"{stem}.glb")
    clips = {clip["name"] for clip in doc.get("animations", [])}
    missing = [n for n in ("atlas_shutdownPwroff", "atlas_shutdownIdle", "atlas_shutdownPwron") if n not in clips]
    if not any(n.get("name") == "mw5_forward" for n in doc["nodes"]) or (missing and "atlas_moveCoreIdle" in clips):
        raise RuntimeError(f"published GLB lacks its forward-axis node or shutdown clips {missing}")


def interior(recipe, work, install, mod_id):
    """Extract the chassis' cockpit interior + canopy glass and write the one file the game's reader loads (local mod only).

    Any failure is a RuntimeError: the caller keeps the mech and notes the cockpit."""
    cfg = cockpit_interior.config(recipe)
    if cfg is None:
        raise RuntimeError(f"{recipe['family']}: the recipe has no cockpit_interior keys")
    native = work / "interior-native"
    if not (native / "bridge.json").is_file():
        request = work / "interior-request.json"
        request.write_text(json.dumps({"mesh": cfg["mesh"], "clips": [], "materials": [], "loadouts": [], "textures": [], "statics": [cfg["glass"]]}))
        game = Path(env("MW5_INSTALL"))
        try:
            run(*extractor(), "--install", game, "--paks", game / "MW5Mercs/Content/Paks",
                "--ue", "4.26", "--request", request, "--out", native, ok=(0, 2))   # 2 = base materials left on the bridge
        except SystemExit as exc:
            raise RuntimeError(f"interior extraction {exc}") from None
    for row in json.loads((native / "bridge.json").read_text(encoding="utf-8-sig")):
        if row["kind"] == "skeletal_mesh":   # no interior mesh, no cockpit; a file that is not there and one that cannot be read differ
            raise RuntimeError("its cockpit is not in your MechWarrior 5 files" if "no game file" in row["reason"]
                               else f"its cockpit could not be read from your MechWarrior 5 files ({row['reason']})")
    out = Path(install) / "mods" / (mod_id or recipe["mod"]["id"]) / "data" / "cockpits" / f"cockpit_interior_{recipe['mc2']['stem']}.glb"
    out.parent.mkdir(parents=True, exist_ok=True)
    part = out.with_name(out.name + ".part")   # a failed rebuild never removes the cockpit already there
    try:
        manifest = cockpit_interior.write_reader_glb(native, cfg, part)
        os.replace(part, out)
    finally:
        part.unlink(missing_ok=True)
    print(f"cockpit interior: {len(manifest['slots'])} slots, {out.stat().st_size} bytes -> {out}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--recipe", type=Path, required=True)
    ap.add_argument("--work", type=Path, required=True)
    ap.add_argument("--install", type=Path, required=True)
    ap.add_argument("--steps")
    ap.add_argument("--cockpit-interior", action="store_true", help="build the first-person interior (alone, or added to --steps)")
    ap.add_argument("--mod-id")
    ap.add_argument("--paint", choices=("camo", "mw5"), default="camo")
    a = ap.parse_args()
    global PAINT
    PAINT = a.paint
    recipe = build_glb.load_recipe(a.recipe)
    a.work.mkdir(parents=True, exist_ok=True)
    steps = (a.steps or ("" if a.cockpit_interior else "extract,glb,bake,pack")).split(",")
    steps = [s for s in steps if s] + (["interior"] if a.cockpit_interior else [])
    if "extract" in steps:
        extract(recipe, a.work)
    if "glb" in steps:
        hull_glb(recipe, a.work)
        (a.work / "tile.json").write_text(json.dumps(recipe["cockpit"]["glass"]["tile"]))
    elif "bake" in steps or "pack" in steps:
        recipe["cockpit"]["glass"]["tile"] = json.loads((a.work / "tile.json").read_text())
    if "bake" in steps:
        bake(recipe, a.work)
    if "pack" in steps:
        pack(recipe, a.work, a.install, a.mod_id)
    if "interior" in steps:
        try:
            interior(recipe, a.work, a.install, a.mod_id)
        except (OSError, ValueError, KeyError, RuntimeError) as exc:
            raise SystemExit(f"cockpit not made: {exc}")


if __name__ == "__main__":
    main()
