"""A delivered model that names a texture neither the mod nor the game has draws white. Optional shadow/'x' versions (names ending in x.tga) are skipped."""

from __future__ import annotations

import re
import zipfile
from pathlib import Path

NAME = re.compile(rb"[\w&' .()+-]+\.tga", re.I)
FOLDERS = ("data/tgl/", "data/tgl/128/", "data/tgl/512/")


def provided(roots: list[Path]) -> set[str]:
    """Lower-case names of every tga under data/tgl[/128|/512] of the folders and of the .mc2pak/.zip files in `roots`."""
    names: set[str] = set()
    for r in roots:
        if r.is_file():
            with zipfile.ZipFile(r) as z:
                for n in z.namelist():
                    n = n.replace("\\", "/").lower().removesuffix(".ktx2")   # the game's own packs keep textures as .tga.ktx2 or <stem>.ktx2
                    n = n if n.endswith(".tga") else n + ".tga"
                    if n.rpartition("/")[0] + "/" in FOLDERS:
                        names.add(n.rpartition("/")[2])
        else:
            for f in FOLDERS:
                if (r / f).is_dir():
                    names |= {p.name.lower() for p in (r / f).iterdir() if p.suffix.lower() == ".tga"}
    return names


def missing(models: Path, roots: list[Path]) -> dict[str, list[str]]:
    """{model file: textures it names that no folder or pack in `roots` (and `models` itself) has}."""
    have = provided([models.parents[1], *roots] if models.name == "tgl" else roots)
    out: dict[str, list[str]] = {}
    for tgl in sorted(models.glob("*.tgl")):
        if tgl.stem.lower().endswith("x"):   # the shadow model: the game treats it as optional
            continue
        names = {m.decode("latin-1") for m in NAME.findall(tgl.read_bytes())}
        gone = sorted(n for n in names if n.lower() not in have and not n.lower().endswith("x.tga"))
        if gone:
            out[tgl.name] = gone
    return out


def ship(gone: dict[str, list[str]], packs: list[Path], tgl: Path) -> list[str]:
    """Copy each missing texture from the first of the compatibility packs that holds it into the mod's data/tgl/512 (as the pack has it) and
    a half-size copy into data/tgl/128, where the loader takes the small ones. Returns the names written."""
    from PIL import Image
    wanted, done = {n.lower() for names in gone.values() for n in names}, []
    for pack in packs:
        if not pack.is_file():
            continue
        with zipfile.ZipFile(pack) as z:
            for member in z.namelist():
                low = member.replace("\\", "/").lower()
                name = low.rpartition("/")[2]
                if name in wanted and low == f"data/tgl/512/{name}":
                    (tgl / "512").mkdir(parents=True, exist_ok=True)
                    (tgl / "512" / name).write_bytes(z.read(member))
                    (tgl / "128").mkdir(parents=True, exist_ok=True)
                    with Image.open(tgl / "512" / name) as im:
                        im.convert("RGB").resize((128, 128), Image.BOX).save(tgl / "128" / name)
                    wanted.discard(name)
                    done.append(name)
    return done
