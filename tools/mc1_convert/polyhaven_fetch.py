"""Fetch the Poly Haven CC0 terrain texture sets chosen for the MC1 tile families.

Lane 341.  Writes ``polyhaven_sets.json`` (the committed record: slug, url,
sha256, bytes, licence, authors) and downloads the 2K Diffuse and nor_gl jpgs
into a cache dir outside git.  The converter (342) must call ``verify_cached``
before cooking and refuses a file whose sha256 differs from the record.

    py -3 -m tools.mc1_convert.polyhaven_fetch fetch [--cache DIR]
    py -3 -m tools.mc1_convert.polyhaven_fetch verify [--cache DIR]
"""

from __future__ import annotations

import hashlib
import json
import os
import time
import urllib.request
from pathlib import Path

from .errors import ConvertError

__all__ = ["SETS_JSON", "DEFAULT_CACHE", "SET_PICKS", "FAMILY_ALIAS", "file_sha256",
           "load_sets", "verify_cached", "fetch_all"]

SETS_JSON = Path(__file__).with_name("polyhaven_sets.json")
DEFAULT_CACHE = Path(os.environ.get("MC2_POLYHAVEN_CACHE") or "polyhaven")
API = "https://api.polyhaven.com"
USER_AGENT = "Mozilla/5.0 (compatible; texture-fetch)"
LICENCE = "CC0-1.0"
LICENCE_URL = "https://polyhaven.com/license"
MAPS = (("Diffuse", "diff"), ("nor_gl", "nor_gl"))
RES = "2k"

# family -> (primary slug, alt slug or None).  water and void own no art of their
# own: water uses the sand set (beach, water edge, water bed); void is the
# never-played filler ground (tiles.py class 0) and reuses dirt.
SET_PICKS: dict[str, tuple[str, str | None]] = {
    "grass": ("aerial_grass_rock", "sparse_grass"),
    "forest": ("forrest_ground_01", "forest_leaves_02"),
    "dirt": ("dirt_aerial_03", "brown_mud_02"),
    "mud": ("aerial_mud_1", "brown_mud_leaves_01"),
    "rock": ("rocks_ground_02", "aerial_rocks_02"),
    "sand": ("aerial_beach_01", "coast_sand_rocks_02"),
    "concrete": ("concrete_pavement", "concrete_floor_worn_001"),
    "road": ("gravel_road", "aerial_asphalt_01"),
    "snow": ("snow_field_aerial", "snow_02"),
    "ash": ("burned_ground_01", None),
}
FAMILY_ALIAS = {"water": "sand", "void": "dirt"}


def file_sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load_sets(path: Path = SETS_JSON) -> dict:
    return json.loads(Path(path).read_text(encoding="utf-8"))


def verify_cached(sets: dict, cache: Path = DEFAULT_CACHE, families=None, used_only=False) -> list[str]:
    """Return problems (empty = ok): missing files, size or sha256 mismatches."""
    problems = []
    for fam, entry in sets["families"].items():
        if families is not None and fam not in families:
            continue
        if "alias_of" in entry:
            continue
        for rec in entry["files"]:
            if used_only and not used(entry, rec):
                continue
            p = Path(cache) / rec["file"]
            if not p.is_file():
                problems.append(f"{fam}: missing {rec['file']}")
            elif p.stat().st_size != rec["bytes"]:
                problems.append(f"{fam}: {rec['file']} is {p.stat().st_size} bytes, record says {rec['bytes']}")
            elif file_sha256(p) != rec["sha256"]:
                problems.append(f"{fam}: {rec['file']} sha256 differs from the record")
    return problems


def used(entry: dict, rec: dict) -> bool:
    """The one file of a family that the ground is made of."""
    return rec["slug"] == entry["primary"] and rec["map"] == "Diffuse"


def fetch_used(cache: Path, say=print) -> None:
    """Download what the ground needs (ten CC0 textures of polyhaven.com, about 40 MB); a file that is there and right stays."""
    for fam, entry in load_sets()["families"].items():
        for rec in (r for r in entry.get("files", []) if used(entry, r)):
            p = Path(cache) / rec["file"]
            if p.is_file() and file_sha256(p) == rec["sha256"]:
                continue
            say(f"  {rec['url']}")
            data = _get(rec["url"])
            if hashlib.sha256(data).hexdigest() != rec["sha256"]:
                raise ConvertError(f"{rec['url']} is not the texture we know: polyhaven.com has a new version, or the download is damaged")
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)


def require_cached(sets: dict, cache: Path = DEFAULT_CACHE, families=None) -> None:
    """Gate for the cook step: raise ConvertError unless every file matches its record."""
    problems = verify_cached(sets, cache, families, used_only=True)
    if problems:
        raise ConvertError("poly haven cache does not match polyhaven_sets.json: " + "; ".join(problems))


def _get(url: str) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    for attempt in range(3):
        try:
            with urllib.request.urlopen(req, timeout=120) as r:
                return r.read()
        except Exception:
            if attempt == 2:
                raise
            time.sleep(2 * (attempt + 1))
    raise AssertionError("unreachable")


def _fetch_slug(slug: str, cache: Path, known: dict[str, dict]) -> tuple[list[dict], dict]:
    info = json.loads(_get(f"{API}/info/{slug}"))
    files = json.loads(_get(f"{API}/files/{slug}"))
    out = []
    for api_key, tag in MAPS:
        src = files[api_key][RES]["jpg"]
        name = f"{slug}/{slug}_{tag}_{RES}.jpg"
        dest = Path(cache) / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        want = known.get(name)
        if want and dest.is_file() and dest.stat().st_size == want["bytes"] and file_sha256(dest) == want["sha256"]:
            print(f"keep  {name} {want['bytes']} {want['sha256'][:12]}")
            out.append(dict(want))
            continue
        data = _get(src["url"])
        if len(data) != src["size"]:
            raise ConvertError(f"{name}: got {len(data)} bytes, API says {src['size']}")
        if hashlib.md5(data).hexdigest() != src["md5"]:
            raise ConvertError(f"{name}: md5 differs from the API md5")
        dest.write_bytes(data)
        sha = hashlib.sha256(data).hexdigest()
        print(f"fetch {name} {len(data)} {sha[:12]}")
        out.append({"slug": slug, "map": api_key, "url": src["url"], "file": name,
                    "sha256": sha, "bytes": len(data)})
    return out, info


def fetch_all(cache: Path = DEFAULT_CACHE, sets_path: Path = SETS_JSON, retrieved: str | None = None) -> dict:
    old = load_sets(sets_path) if Path(sets_path).is_file() else None
    known: dict[str, dict] = {}
    if old:
        for entry in old["families"].values():
            for rec in entry.get("files", []):
                known[rec["file"]] = rec
    retrieved = retrieved or time.strftime("%Y-%m-%d")
    # carry per-family decisions (primary/alt swaps and the reason) over a refetch
    picks = {fam: (e["primary"], e.get("alt"), e.get("note", "")) for fam, e in (old or {"families": {}})["families"].items()
             if "alias_of" not in e} or {f: (p, a, "") for f, (p, a) in SET_PICKS.items()}
    infos: dict[str, dict] = {}
    fams = {}
    for fam, (primary, alt, note) in picks.items():
        recs = []
        for slug in (primary, alt):
            if slug is None:
                continue
            r, info = _fetch_slug(slug, cache, known)
            recs += r
            infos[slug] = info
        authors = sorted({a for s in (primary, alt) if s for a in infos[s].get("authors", {})})
        fams[fam] = {"primary": primary, "alt": alt, "note": note, "files": recs,
                     "licence": LICENCE, "licence_url": LICENCE_URL, "authors": authors,
                     "retrieved": retrieved}
    for fam, base in FAMILY_ALIAS.items():
        fams[fam] = {"alias_of": base}
    doc = {"schema": 1, "resolution": RES, "families": fams}
    Path(sets_path).write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
    return doc


def main() -> None:
    import argparse

    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("cmd", choices=("fetch", "verify"))
    ap.add_argument("--cache", type=Path, default=DEFAULT_CACHE)
    args = ap.parse_args()
    if args.cmd == "fetch":
        doc = fetch_all(args.cache)
        n = sum(len(e.get("files", [])) for e in doc["families"].values())
        print(f"{SETS_JSON}: {len(doc['families'])} families, {n} files")
    problems = verify_cached(load_sets(), args.cache)
    for p in problems:
        print("PROBLEM", p)
    if problems:
        raise SystemExit(1)
    print("verify ok")


if __name__ == "__main__":
    main()
