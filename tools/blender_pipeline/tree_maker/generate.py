"""Make one or more seeded trees with background Blender and audit the results."""
import argparse
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

import textures
from budget import inspect_package, validate_preset, verify

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2]/"scripts"))
import console_child  # noqa: E402


def sheet(rows, filename):
    width, height = 235, 236
    output = Image.new("RGB", (132+width*3, 86+len(rows)*3*height), (25, 34, 37))
    draw = ImageDraw.Draw(output)
    title = ImageFont.load_default(size=22)
    text = ImageFont.load_default(size=15)
    draw.text((16, 12), "TREE MAKER  /  SPECIES STUDY", font=title, fill="#e7ecd6")
    for col, label in enumerate(("LOD 0    /    NEAR", "LOD 1    /    MID", "LOD 3    /    IMPOSTOR")):
        draw.text((144+width*col, 53), label, font=text, fill="#c4d0cb")
    for idx, (name, scratch, manifest) in enumerate(rows):
        for r, view in enumerate(("low", "pulled", "wire")):
            y = 81+(idx*3+r)*height
            if r == 0:
                draw.text((12, y+12), name.upper(), font=text, fill="#edcf86")
            draw.text((12, y+42), {"low": "Low camera", "pulled": "Pulled back",
                      "wire": "Wireframe"}[view], font=text, fill="white")
            for col, lod in enumerate((0, 1, 3)):
                with Image.open(scratch/f"lod{lod}_{view}.png") as src:
                    pic = src.convert("RGBA").resize((width-5, height-6), Image.Resampling.LANCZOS)
                cell = Image.new("RGBA", pic.size, (159, 175, 175, 255))
                cell.alpha_composite(pic)
                x = 132+col*width
                output.paste(cell.convert("RGB"), (x, y))
                if view == "wire":
                    count = manifest["lods"][lod]["triangles"]
                    draw.rectangle((x+5, y+5, x+114, y+27), fill="#1c282b")
                    draw.text((x+10, y+6), f"{count:,} tris", font=text, fill="white")
    filename.parent.mkdir(parents=True, exist_ok=True)
    output.save(filename)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--blender", required=True, type=Path)
    ap.add_argument("--output", required=True, type=Path)
    ap.add_argument("--scratch", required=True, type=Path)
    ap.add_argument("--preset", action="append", type=Path)
    ap.add_argument("--sheet", type=Path)
    args = ap.parse_args()
    rows = []
    for preset in args.preset or sorted((HERE/"presets").glob("*.json")):
        cfg = json.loads(preset.read_text(encoding="utf-8-sig"))
        validate_preset(cfg)
        name = cfg["species"]
        out = (args.output/name).resolve()
        scratch = (args.scratch/name).resolve()
        out.mkdir(parents=True, exist_ok=True)
        scratch.mkdir(parents=True, exist_ok=True)
        textures.bake(cfg, out)
        env = os.environ.copy()
        for key in ("TEMP", "TMP", "BLENDER_USER_RESOURCES", "APPDATA", "LOCALAPPDATA", "XDG_CACHE_HOME"):
            folder = scratch/key.lower()
            folder.mkdir(exist_ok=True)
            env[key] = str(folder)
        env.update(PYTHONDONTWRITEBYTECODE="1", OPENBLAS_NUM_THREADS="1", OMP_NUM_THREADS="4")
        cmd = [str(args.blender), "--background", "--factory-startup", "--threads", "4",
               "--python-exit-code", "1", "--python", str(HERE/"blender_worker.py"), "--",
               str(preset.resolve()), str(out), str(scratch)]
        if args.sheet:
            cmd.append("--proof")
        with (scratch/"blender.log").open("w", encoding="utf-8") as log:
            result = subprocess.run(cmd, env=env, stdout=log, stderr=subprocess.STDOUT,
                                    **console_child.child_kwargs(redirected=True))
        if result.returncode:
            raise SystemExit(f"Blender failed ({result.returncode}), see {scratch/'blender.log'}")
        textures.far_mips(out)
        manifest = inspect_package(out, cfg)
        (out/"manifest.json").write_text(json.dumps(manifest, indent=2)+"\n", encoding="utf-8")
        print(f"{name}: {[l['triangles'] for l in manifest['lods']]}, {manifest['asset_bytes']} bytes", flush=True)
        rows.append((name, scratch, manifest))
    if args.sheet:
        sheet(rows, args.sheet)
    # A one-species rebuild must retain the other packages in the root ledger.
    checksums = []
    for receipt in sorted(args.output.glob("*/manifest.json")):
        manifest = verify(receipt.parent)
        files = [receipt] + [receipt.parent / a["path"] for a in manifest["lods"]+manifest["textures"]]
        for file in sorted(files):
            checksums.append(
                f"{hashlib.sha256(file.read_bytes()).hexdigest()}  {file.relative_to(args.output).as_posix()}")
    (args.output/"SHA256SUMS").write_text("\n".join(checksums)+"\n", encoding="utf-8")


if __name__ == "__main__":
    main()
