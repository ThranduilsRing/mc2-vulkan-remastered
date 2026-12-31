"""Import a user-supplied campaign ZIP or installed folder; never run installers."""
from __future__ import annotations

import argparse
import contextlib
import functools
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import struct
import sys
import tempfile
import time
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent / "mc2_import"))
import import_tool as legacy
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import console_child
from smoke_lib.child_registry import pid_alive

EXECUTABLE_SUFFIXES = {".exe", ".bat", ".cmd", ".com", ".scr"}


def fst_entries(path):
    try:
        entries = legacy.fst.fst_entries(str(path))
        if any(off < 8 + len(entries) * 266 or off + comp > len(data)
               for off, comp, real, name, lz, data in entries):
            raise ValueError("entry outside archive")
        with Path(path).open("rb") as stream:
            if stream.read(4) not in (b"\xaf\xec\xdd\xfa", b"\xaf\xec\xdd\xca"):
                raise ValueError("invalid FST signature")
        return entries
    except (struct.error, ValueError) as exc:
        raise ValueError(f"Invalid FST {path}: {exc}") from exc


def safe_path(name):
    name = name.replace("\\", "/")
    parts = PurePosixPath(name).parts
    if (not parts or name.startswith("/") or any(
            p in (".", "..") or re.search(r'[<>:"|?*\x00-\x1f]', p)
            or p.endswith((".", " "))
            or p.split(".")[0].upper() in {"CON", "PRN", "AUX", "NUL",
                *[f"COM{i}" for i in range(1, 10)], *[f"LPT{i}" for i in range(1, 10)]}
            for p in parts)):
        raise ValueError(f"Unsafe content path: {name!r}")
    return "/".join(parts)


def source_files(root):
    """Only inputs used by the converters participate in content identity."""
    result = {}
    flat = (root / "campaign").is_dir() and (root / "missions").is_dir()
    for directory, dirs, files in os.walk(root, followlinks=False):
        if Path(directory) == root and not flat:
            dirs[:] = [name for name in dirs if name.lower() == "data"]
        for name in dirs + files:
            p = Path(directory) / name
            if p.is_symlink() or p.is_junction():
                raise ValueError(f"Linked source paths are unsupported: {p}")
        for name in files:
            p = Path(directory) / name
            if p.suffix.lower() in EXECUTABLE_SUFFIXES:
                continue
            rel = safe_path(p.relative_to(root).as_posix())
            if flat:
                rel = "data/" + rel
            if rel.lower().startswith("data/") or ("/" not in rel and
                    (p.suffix.lower() == ".fst" or name.lower() == "mc2xres.dll")):
                key = rel.lower()
                if key in result:
                    raise ValueError(f"Duplicate content path: {rel}")
                result[key] = p
    return result


def digest(files):
    h = hashlib.sha256()
    for name, path in sorted(files.items()):
        h.update(name.encode("utf-8") + b"\0")
        with path.open("rb") as stream:
            file_hash = hashlib.file_digest(stream, "sha256").digest()
        h.update(file_hash)
    return h.hexdigest()


def available_assets(root):
    names = set(source_files(root))
    for path in root.glob("*.fst"):
        for entry in fst_entries(path):
            if entry[3]:
                names.add(safe_path(entry[3]).lower())
    return names


def inspect_source(root, *, archive_index=None):
    files = source_files(root)
    entries = {}
    for name, path in sorted(files.items()):
        if name.endswith(".fst"):
            for off, comp, real, entry, lz, data in fst_entries(path):
                if not entry:
                    continue
                key = safe_path(entry).lower()
                entries.setdefault(key, (off, comp, real, lz, data))
                if archive_index is not None:
                    archive_index.setdefault(key, (path, off, comp, real, lz))
    names = set(files) | set(entries)
    campaigns = []
    for name in sorted(names):
        if not (name.startswith("data/campaign/") and name.endswith(".fit")):
            continue
        raw = files[name].read_bytes() if name in files else legacy.fst.decompress_entry(*entries[name])
        text = raw.decode("latin1")
        first = re.search(r'\[Group0Mission0\](.*?)(?:\[|$)', text, re.S | re.I)
        mission = re.search(r'\bFileName\s*=\s*"([^"/\\]+)"', first[1], re.I) if first else None
        if not mission:
            raise ValueError(f"{name}: missing [Group0Mission0] FileName")
        title = re.search(r'\bCampaignName\s*=\s*"([^"]+)"', text, re.I)
        fallback = Path(name).stem
        if fallback == "campaign":
            fallback = "Carver V (legacy)" if mission[1].lower() == "mc2_01" else mission[1]
        campaigns.append({"fit": Path(name).stem, "name": title[1] if title else fallback,
                          "first_mission": mission[1].lower()})
    if not campaigns:
        raise ValueError("No campaign FIT found in data/campaign or FSTs. Select the campaign root, not data/.")
    return files, names, campaigns


def resolve_maps(files, archives, campaigns, layers, source_name, *, staging):
    """Follow campaign -> mission -> colour/height references across all source FSTs.

    Only stage the referenced members. A loose source file always shadows an
    archive member. Inherited missions may live in compatibility or stock packs.
    """
    def resolve(name, *, optional=False):
        name = safe_path(name).lower()
        dst = layers[0] / name
        if staging and name in archives and name not in files:
            path, off, comp, real, lz = archives[name]
            with path.open("rb") as stream:
                stream.seek(off)
                raw = stream.read(comp)
            data = legacy.fst.decompress_entry(0, comp, real, lz, raw)
            if len(raw) != comp or len(data) != real:
                raise ValueError(f"Invalid map member {name} in {path.name}")
            if not dst.is_file() and asset_bytes(layers[1:], name) == data:
                return data
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(data)
            return data
        if optional and name not in files and name not in archives:
            return None
        data = asset_bytes(layers, name)
        if data is None:
            if optional:
                return None
            raise ValueError(f"Missing campaign asset: {name} after importing {source_name}. "
                             "Re-extract the full campaign and its required base.")
        return data

    missions = set()
    for campaign in campaigns:
        text = resolve(f"data/campaign/{campaign['fit']}.fit").decode("latin1")
        blocks = {m[1].lower(): m[2] for m in re.finditer(
            r"(?im)^\s*\[(Campaign|Group\d+)\]([^\[]*)", text)}

        def outside(block, field, index):
            value = re.search(rf"(?im)^\s*(?:\w+\s+)?{field}\s*=\s*(\d+)\b", blocks.get(block, ""))
            return value is not None and index >= int(value[1])

        for section in re.finditer(r"(?im)^\s*\[(Group\d+Mission\d+)\]([^\[]*)", text):
            group, slot = map(int, re.findall(r"\d+", section[1]))
            if outside("campaign", "GroupCount", group) or outside(f"group{group}", "MissionCount", slot):
                continue
            field = re.search(r'(?im)^\s*(?:\w+\s+)?FileName\s*=\s*"([^"/\\]+)"', section[2])
            if not field:
                raise ValueError(f"{campaign['fit']}: missing [{section[1]}] FileName")
            missions.add(safe_path(field[1]).lower())
        missions.add(campaign["first_mission"])

    for stem in sorted(missions):
        base = f"data/missions/{stem}"
        text = resolve(base + ".fit").decode("latin1")
        resolve(base + ".pak")
        match = re.search(r'(?im)^\s*(?:\w+\s+)?ColorMapName\s*=\s*"([^"]+)"', text)
        colour = safe_path(match[1]).lower() if match else stem
        pictures = ["data/textures/" + colour + ext for ext in
                    (".burnin.jpg", ".burnin.tga", ".burnin.ktx2", ".tga", ".jpg", ".png")]
        found = False
        for name in pictures:
            if resolve(name, optional=True) is not None:
                found = True
        if match and not found and not any(asset_bytes(layers, name) is not None for name in pictures):
            raise ValueError(f"Missing colour map {colour} for {stem} in {source_name}")
        for file in ("visual_height_4x.r32", "visual_height_mips.r32", "visual_damp.r32",
                     "gameplay_height.sig", "shore_field.r16f", "height_delta.r32", "protected.r8",
                     "shoreline_mask.png", "shoreline_mask.bounds.txt", "control_map.png",
                     "overlay_v2.png", "overlay_v2.bounds.txt", "macro_color.tsf"):
            resolve(base + ".beauty/" + file, optional=True)
        resolve(f"data/art/missionmaps/{stem}.png", optional=True)


def primary_campaign(campaigns, source_name):
    eligible = [c for c in campaigns if c["fit"] != "tutorial" and
                c["name"].lower() not in ("test mission collection", "carver v (legacy)")]
    primary = next((c for c in eligible if c["fit"] != "campaign"),
                   eligible[0] if eligible else campaigns[0])
    if not eligible and primary["name"] == "Carver V (legacy)":
        title = re.sub(r"^MC2[-_]?", "", source_name, flags=re.I)
        title = re.sub(r"([a-z])([A-Z])", r"\1 \2", title).replace("_", " ")
        return dict(primary, name=title)
    return primary


def pack_strings(root, deploy, mod_id):
    if (root / "mc2xres.dll").is_file():
        legacy.mc2x_converter().write_mc2x_strings(str(root), str(deploy), mod_id)


def stock_bytes(deploy, rel):
    """A base-game file from the game folder, its stock pak or its FSTs."""
    if (deploy / rel).is_file():
        return (deploy / rel).read_bytes()
    stock = deploy / "paks/stock.mc2pak"
    if stock.is_file():
        with zipfile.ZipFile(stock) as pak:
            if rel in pak.namelist():
                return pak.read(rel)
    for archive in deploy.glob("*.fst"):
        for off, comp, real, name, lz, data in fst_entries(archive):
            if name and safe_path(name).lower() == rel:
                return legacy.fst.decompress_entry(off, comp, real, lz, data)
    return None


def repair_chassis_refs(out, refs, deploy):
    """Silence the engine's missing-variant and orphan-ammo content warnings for one imported campaign."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import campaign_content_check as check
    omni = None
    for ref in refs[:-1]:
        report = Path(ref).parent / "mc2x_import_report.json"
        if report.is_file() and Path(ref).parent.name == "mco-compat":
            origin = Path(json.loads(report.read_text(encoding="utf-8")).get("source_path", "")) / "data/objects"
            omni = origin if origin.is_dir() else None

    def find(name):
        for layer in [out / "data"] + [Path(r) for r in refs]:
            if (layer / "objects" / name).is_file():
                return (layer / "objects" / name).read_bytes()
        return stock_bytes(deploy, "data/objects/" + name)

    result = check.repair_campaign(out, find, omni)
    print(f"[CAMPAIGN_CHASSIS] pulled={len(result['pulled'])} clamped={len(result['clamped'])} ammo={len(result['ammo'])}")
    return result


def split_cargo_squads(out):
    """mw2_2_3 ships both CargoTrucks (Part17, Part18) in squad 23, so its script never sees the second truck: Part18 moves to squad 24.

    Only that exact shape is touched; a mission already corrected, or with other data in those parts, stays byte for byte."""
    mission = next((p for p in (out / "data/missions").glob("*.fit") if p.name.lower() == "mw2_2_3.fit"), None) \
        if (out / "data/missions").is_dir() else None
    if mission is None:
        return False
    text = mission.read_bytes().decode("latin1")
    blocks = {}
    for number in (17, 18):
        found = re.search(rf"^\[Part{number}\][ \t]*\r?\n(?:(?!\[).*\r?\n?)*", text, re.M)
        if not found:
            return False
        blocks[number] = found
    squad = re.compile(r"^(ul[ \t]+SquadNum[ \t]*=[ \t]*)(\d+)", re.M)
    for found in blocks.values():
        body = found.group(0)
        name = re.search(r'^st[ \t]+CSVFile[ \t]*=[ \t]*"([^"]*)"', body, re.M)
        current = squad.search(body)
        if not name or name[1].lower() != "cargotruck" or not current or current[2] != "23":
            return False
    body = blocks[18].group(0)
    fixed = squad.sub(lambda m: m[1] + "24", body, count=1)
    mission.write_bytes((text[:blocks[18].start()] + fixed + text[blocks[18].end():]).encode("latin1"))
    return True


def fill_campaign_object_slots(root, out, refs):
    """Fill compatibility-table holes from the campaign's authored object definitions."""
    buildings = root / "data/art/buildings.csv"
    base = next((Path(ref) / "objects/object2.pak" for ref in refs
                 if (Path(ref) / "objects/object2.pak").is_file()), None)
    if not buildings.is_file() or base is None:
        return
    sys.path.insert(0, str(Path(__file__).resolve().parent / "mco_import"))
    from build_object2 import read_pak, write_pak, parse_buildings, find_loose_fit, mech_stub, RAW, NUL
    _, slots = read_pak(str(base))
    changed = False
    for name, kind, fid in parse_buildings(str(buildings)):
        if fid < 1188 or (fid < len(slots) and slots[fid][0] != NUL):
            continue
        definition = (find_loose_fit(str(root / "data/objects"), name)
                      if (root / "data/objects").is_dir() else None)
        if kind != "MECH" and definition is None:
            continue
        payload = mech_stub(name) if kind == "MECH" else Path(definition).read_bytes()
        if fid >= len(slots):
            slots.extend([(NUL, b"")] * (fid + 1 - len(slots)))
        slots[fid] = (RAW, payload)
        changed = True
    if changed:
        destination = out / "data/objects/object2.pak"
        destination.parent.mkdir(parents=True, exist_ok=True)
        write_pak(str(destination), slots)


def asset_bytes(layers, name):
    """Resolve safely with the same loose/archive precedence as the transfer."""
    import transfer_mc2x_campaign as transfer
    return transfer.asset_bytes(layers, name, archive_entries=fst_entries)


def validate_mc2x_tables(root, files, campaigns, layers):
    """Check ownership and packet occupancy; this does not prove appearance correctness."""
    table_name = "data/objects/object2.pak"
    # A full source must supply its own table; mission-only addons may inherit compat.
    own = asset_bytes([root], table_name)
    full = "mc2xres.dll" in files or all(n in files for n in ("art.fst", "misc.fst", "tgl.fst"))
    packed = asset_bytes(layers[:1], table_name)
    if (full or own is not None) and (own is None or packed != own):
        raise ValueError("Missing or different source object table data/objects/object2.pak in campaign pack; re-import it from the original campaign download (tools/import_campaign.py) after removing this mod folder, keeping your saves.")
    for dep in layers[1:-1]:
        if asset_bytes([dep], table_name) is None:
            raise ValueError(f"Missing mc2x-compat object table: {dep / table_name}; re-import the full base.")
    raw = packed if packed is not None else asset_bytes(layers[1:], table_name)
    if raw is None:
        raise ValueError("Missing effective object table data/objects/object2.pak")
    if len(raw) < 8:
        raise ValueError("Invalid object table data/objects/object2.pak")
    first = struct.unpack_from("<I", raw, 4)[0]
    if first < 8 or first % 4 or first > len(raw):
        raise ValueError("Invalid object table data/objects/object2.pak")
    count = first // 4 - 2
    slots = struct.unpack_from(f"<{count}I", raw, 8)
    for campaign in campaigns:
        name = f"data/missions/{campaign['first_mission']}.fit"
        mission = asset_bytes(layers, name)
        if mission is None:
            raise ValueError(f"Missing first-mission asset: {name}")
        ids = {int(n) for n in re.findall(rb"\bObjectNumber\s*=\s*(-?\d+)", mission, re.I)}
        unresolved = []
        for number in sorted(ids):
            if not 0 <= number < count:
                unresolved.append(number)
                continue
            entry = slots[number]
            start = entry & 0x1fffffff
            end = slots[number + 1] & 0x1fffffff if number + 1 < count else len(raw)
            if entry >> 29 == 7 or not first <= start < end <= len(raw):
                unresolved.append(number)
        if unresolved:
            raise ValueError(f"{name}: unresolved object packets: {unresolved}")


def repair_shared_components(existing, root, scratch, built_from_root=False):
    """Validate shared ammo against its own source, including on unchanged imports."""
    report = existing / "mc2x_import_report.json"
    provenance = json.loads(report.read_text()) if report.is_file() else {}
    origin = Path(provenance.get("source_path", root))
    expected = provenance.get("source_sha256")
    legacy_identity = provenance.get("source_fingerprint")
    supplied_hash = digest(source_files(root))
    # Upgrade a legacy size-based identity using the original source when available.
    if provenance and not expected and origin.is_dir():
        if legacy_identity and legacy.manifest.source_fingerprint(str(origin)) == legacy_identity:
            expected = digest(source_files(origin))
    if provenance:
        def matches(path, fingerprint):
            return (fingerprint == expected if expected else bool(legacy_identity) and
                    legacy.manifest.source_fingerprint(str(path)) == legacy_identity)
        if matches(root, supplied_hash):
            origin = root
        elif not origin.is_dir():
            # A base from a ZIP or EXE was unpacked into a scratch folder that is gone: keep the installed table.
            if not (existing / "data/objects/compbas.csv").is_file():
                raise ValueError(f"Missing shared component table {existing / 'data/objects/compbas.csv'}; "
                                 "re-import the full MC2X-CVE-G base ZIP, EXE or folder first "
                                 f"(recorded source: {origin}).")
            return
        elif not matches(origin, digest(source_files(origin))):
            raise ValueError("Shared component source is missing or changed; supply the original "
                             "full MC2X-CVE-G base ZIP, EXE or folder and re-import it "
                             f"(recorded source: {origin}).")
    elif built_from_root or legacy._is_cveg_shaped(root):
        origin = root
    else:
        return   # no report: only the MC2X base itself may write the table all MC2X campaigns share
    destination = existing / "data/objects/compbas.csv"
    candidates = source_files(origin) if origin.is_dir() else {}
    raw = None
    archive = candidates.get("misc.fst")
    if archive:
        entries = sorted(fst_entries(archive), key=lambda e: e[3].lower().endswith("mc2xcomp.csv"))
        for off, comp, real, name, lz, data in entries:
            if name.replace("\\", "/").lower() in (
                    "data/objects/compbas.csv", "data/objects/mc2xcomp.csv"):
                raw = legacy.fst.decompress_entry(off, comp, real, lz, data)
    for name in ("data/objects/compbas.csv", "data/objects/mc2xcomp.csv"):
        if name in candidates:
            raw = candidates[name].read_bytes()
    if raw is None:
        if not destination.is_file():
            raise ValueError(f"Missing shared component table {destination}; re-import the full MC2X-CVE-G base first (source: {origin}).")
        return
    provenance.update(source_path=str(origin), source_sha256=digest(candidates))
    report.write_text(json.dumps(provenance, indent=2), encoding="utf-8")
    if destination.is_file() and destination.read_bytes() == raw:
        return
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.is_symlink() or destination.parent.is_symlink() or destination.parent.is_junction():
        raise ValueError(f"Linked shared component path: {destination}")
    temporary = scratch / "shared-compbas.csv"
    temporary.write_bytes(raw)
    temporary.replace(destination)
    print(f"Repaired shared component table: {destination} from {origin}", file=sys.stderr)


def replace_with_retry(temporary, destination, attempts=8):
    """os.replace that survives a reader holding the destination open (Windows PermissionError / WinError 5)."""
    for attempt in range(attempts):
        try:
            os.replace(temporary, destination)
            return
        except PermissionError:
            if attempt == attempts - 1:
                raise
            time.sleep(0.05 * (2 ** attempt))


def find_root(folder):
    candidates = [folder] + sorted(p for p in folder.iterdir() if p.is_dir())
    roots = [p for p in candidates if (p / "data").is_dir() or (p / "Data").is_dir()
             or any(p.glob("*.fst"))]
    if not roots:
        roots = [p for p in candidates if (p / "campaign").is_dir() and (p / "missions").is_dir()]
    if len(roots) != 1:
        raise ValueError("Expected one campaign root containing data/ or *.fst; select one campaign folder.")
    return roots[0]


def import_campaign(source, deploy):
    source, deploy = Path(source).resolve(), Path(deploy).resolve()
    if not source.exists():
        raise ValueError(f"Download or folder not found: {source}")
    if not any((deploy / name).is_file() for name in ("mc2.exe", "mc2")):
        raise ValueError(f"Game folder has no mc2 executable: {deploy}; use --deploy with your game folder.")
    installed_source = source.parent == deploy / "mods"
    if source.is_dir() and (source == deploy or source in deploy.parents or
                            (deploy in source.parents and not installed_source)):
        raise ValueError("Source and game folder must be separate, with neither inside the other.")
    mods = deploy / "mods"
    if mods.is_symlink() or mods.is_junction():
        raise ValueError("Linked mods directory is unsupported.")
    mods.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".campaign-import-", dir=mods) as scratch:
        scratch = Path(scratch)
        (scratch / ".import-owner.json").write_text(json.dumps({"pid": os.getpid(), "started": time.time()}), encoding="utf-8")
        if source.is_file():
            unpacked = scratch / "source"
            unpacked.mkdir()
            if not zipfile.is_zipfile(source):
                extractor = shutil.which("innoextract") if source.suffix.lower() == ".exe" else None
                if not extractor and source.suffix.lower() == ".exe" and (deploy / "innoextract.exe").is_file():
                    extractor = str(deploy / "innoextract.exe")
                if not extractor:
                    raise ValueError("Expected a ZIP or campaign folder. For Inno Setup EXEs put innoextract on PATH (see IMPORT-CAMPAIGNS.md), or install into a separate folder and import that folder. Extract 7z/RAR downloads first.")
                # background-launch: allow innoextract console archive reader only; never runs the installer or engine
                run = subprocess.run([extractor, "--extract", "--output-dir", str(unpacked), str(source)],
                                     capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
                if run.returncode:
                    raise ValueError("innoextract could not extract this installer: " + run.stderr[-1200:])
            else:
                seen = set()
                with zipfile.ZipFile(source) as archive:
                    for entry in archive.infolist():
                        name = safe_path(entry.filename)
                        if name.lower() in seen or (entry.external_attr >> 16) & 0o170000 == 0o120000:
                            raise ValueError(f"Duplicate or linked ZIP entry: {name}")
                        seen.add(name.lower())
                        target = unpacked / name
                        if entry.is_dir():
                            target.mkdir(parents=True, exist_ok=True)
                        else:
                            target.parent.mkdir(parents=True, exist_ok=True)
                            with archive.open(entry) as src, target.open("wb") as dst:
                                shutil.copyfileobj(src, dst)
            root = find_root(unpacked)
        else:
            root = find_root(source)
        if (root / "campaign").is_dir() and (root / "missions").is_dir():
            normalized = scratch / "normalized"
            shutil.copytree(root, normalized / "data", symlinks=True)
            root = normalized
        archives = {}
        files, _, campaigns = inspect_source(root, archive_index=archives)
        identity = json.dumps(campaigns, sort_keys=True)
        primary = primary_campaign(campaigns, source.stem)
        slug = re.sub(r"[^a-z0-9]+", "-", primary["name"].lower()).strip("-")[:45] or "campaign"
        mod_id = slug + "-" + hashlib.sha256(identity.encode()).hexdigest()[:8]
        for c in campaigns:  # display only; the id above keeps the original spelling so installed packs stay matched
            c["name"] = spelled(c["name"])
        target = mods / mod_id
        old_slug = re.sub(r"[^a-z0-9]+", "-", campaigns[0]["name"].lower()).strip("-")[:45] or "campaign"
        previous = mods / (old_slug + "-" + hashlib.sha256(identity.encode()).hexdigest()[:8])
        if not target.exists() and previous.exists():
            target = previous
        fingerprint = digest(files)
        if target.exists():
            status = "unchanged"
            receipt = target / ".campaign-import.json"
            if target.is_symlink() or target.is_junction() or not receipt.is_file():
                raise ValueError(f"Refusing to replace unmanaged mod: {target}")
            saved = json.loads(receipt.read_text())
            if not isinstance(saved, dict) or not isinstance(saved.get("files"), dict):
                raise ValueError(f"Invalid import receipt: {receipt}")
            if saved.get("source_sha256") != fingerprint:
                raise ValueError(f"Different version already installed: {target}. Keep your saves and move that mod aside before importing.")
            installed = {p.relative_to(target).as_posix() for p in target.rglob("*")
                         if p.is_file() and not p.name.startswith(".")}
            if installed != set(saved["files"]):
                raise ValueError(f"Installed mod has changed or is incomplete: {target}")
            for rel, expected in saved["files"].items():
                p = target / safe_path(rel)
                if not p.is_file() or p.is_symlink() or hashlib.sha256(p.read_bytes()).hexdigest() != expected:
                    raise ValueError(f"Installed mod has changed or is incomplete: {p}")
            metadata = json.loads((target / "mod.json").read_text())
            dependencies = metadata.get("dependencies", [])
            for dependency in dependencies:
                dep = mods / safe_path(dependency)
                if dep.is_symlink() or dep.is_junction() or not (dep / "data").is_dir():
                    raise ValueError(f"Missing {dependency}; import the full compatibility base first.")
            resolve_maps(files, archives, campaigns,
                         [target] + [mods / safe_path(d) for d in dependencies] + [deploy],
                         source.name, staging=False)
            if "mc2x-compat" in dependencies:
                validate_mc2x_tables(root, files, campaigns,
                                    [target] + [mods / safe_path(d) for d in dependencies] + [deploy])
            for dependency in dependencies:
                if dependency == "mc2x-compat":
                    repair_shared_components(mods / dependency, root, scratch)
            if "mco-compat" in metadata.get("dependencies", []) and saved.get("logistics_art_version") != LOGISTICS_ART_VERSION:
                import_logistics_art(root, target)
                saved["logistics_art_version"] = LOGISTICS_ART_VERSION
                saved["files"] = {p.relative_to(target).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                                  for p in target.rglob("*") if p.is_file() and not p.name.startswith(".")}
                receipt.write_text(json.dumps(saved), encoding="utf-8")
                status = "installed"
            if dependencies and saved.get("tgl_texture_version") != TGL_TEXTURE_VERSION:
                deps, others = _compat_layers(mods, dependencies)
                ship_dependency_textures(target, deps, others)
                saved["tgl_texture_version"] = TGL_TEXTURE_VERSION
                status = "installed"
            pack_strings(root, deploy, target.name)
            metadata.update(id=mod_id, name=spelled(primary["name"]))
            legacy.manifest.credit_mc2x(metadata, mod_id)
            (target / "mod.json").write_text(json.dumps(metadata, indent=2), encoding="utf-8")
            saved["files"] = {p.relative_to(target).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                              for p in target.rglob("*") if p.is_file() and not p.name.startswith(".")}
            receipt.write_text(json.dumps(saved), encoding="utf-8")
            if target.name != mod_id:
                target.rename(mods / mod_id)
                status = "installed"
            return {"status": status, "mod": mod_id, "campaigns": campaigns}
        probe = legacy.classify(str(root))
        if probe["action"] == "reject":
            raise ValueError(probe["reject_reason"])
        compat = probe.get("needs_compat")
        staged = scratch / "install"
        (staged / "mods").mkdir(parents=True)
        refs = [str(deploy / "data")]
        pending = []
        if compat:
            existing = mods / compat
            if existing.is_symlink() or existing.is_junction():
                raise ValueError(f"Linked compatibility directory: {existing}")
            if (existing / "data").is_dir():
                if compat == "mc2x-compat":
                    repair_shared_components(existing, root, scratch)
                refs.insert(0, str(existing / "data"))
            else:
                plan = legacy._plan(str(root), probe, str(deploy))
                build = next((s for s in plan if compat in s["targets"]), None)
                if not build:
                    raise ValueError(f"Missing {compat}. Import the full Omnitech 628 or MC2X CVE-G install first.")
                build_args = legacy._subst(build["args"], str(staged), str(deploy))
                if compat == "mco-compat":
                    buildings = deploy / "data/art/buildings.csv"
                    if not buildings.is_file():
                        buildings = scratch / "stock-buildings.csv"
                        for archive in deploy.glob("*.fst"):
                            for off, comp, real, name, lz, data in fst_entries(archive):
                                if safe_path(name).lower() == "data/art/buildings.csv":
                                    buildings.write_bytes(legacy.fst.decompress_entry(off, comp, real, lz, data))
                                    break
                            if buildings.is_file():
                                break
                        stock = deploy / "paks/stock.mc2pak"
                        if not buildings.is_file() and stock.is_file():
                            with zipfile.ZipFile(stock) as pak:
                                name = "data/art/buildings.csv"
                                if name in pak.namelist():
                                    buildings.write_bytes(pak.read(name))
                    if not buildings.is_file():
                        raise ValueError("Missing stock Buildings.csv in base data, FSTs and stock pak; repair the game install first.")
                    build_args += ["--stock-buildings", str(buildings)]
                rc = legacy._run_step(build, build_args)
                if rc not in (0, None):
                    raise ValueError(f"Compatibility converter failed: {rc}")
                if compat == "mc2x-compat":
                    repair_shared_components(staged / "mods" / compat, root, scratch, built_from_root=True)
                pending.append(compat)
                refs.insert(0, str(staged / "mods" / compat / "data"))
        out = staged / "mods" / mod_id
        args = ["--source", str(root), "--refs", *refs, "--out", str(out), "--deploy", str(deploy)]
        if "mission.fst" not in files:
            args += ["--fsts"]
        rc = legacy._run_step({"kind": "transfer"}, args)
        if rc not in (0, None):
            raise ValueError(f"Campaign transfer failed: {rc}")
        resolve_maps(files, archives, campaigns, [out] + [Path(ref).parent for ref in refs],
                     source.name, staging=True)
        repair_chassis_refs(out, refs, deploy)
        if compat:
            ship_dependency_textures(out, [Path(r) for r in refs[:-1]],
                                     [d for d in _compat_layers(mods, ["mc2x-compat", "mco-compat", "compat-core"])[0]
                                      if d not in [Path(r) for r in refs[:-1]]])
        if compat == "mco-compat":
            fill_campaign_object_slots(root, out, refs)
            import_logistics_art(root, out)
        if compat == "mc2x-compat":
            write_pilot_portraits(out, root)
            validate_mc2x_tables(root, files, campaigns,
                                [out] + [Path(ref).parent for ref in refs])
            pack_strings(root, staged, mod_id)
        if not (out / "data" / "campaign").is_dir():
            raise ValueError("Converter produced no campaign; original download may be incomplete.")
        for fit in (out / "data/campaign").glob("*.fit"):
            raw = fit.read_bytes()
            if b"MechWarriror" in raw:
                fit.write_bytes(spelled(raw.decode("latin1")).encode("latin1"))
        split_cargo_squads(out)
        magic = compat == "mco-compat" and any(c["fit"] == "tutorial" for c in campaigns) and any(c["fit"] == "campaign" for c in campaigns)
        group = {"mco-compat": "MechCommander Omnitech", "mc2x-compat": "MC2X"}.get(compat, "")
        author = "Original campaign authors (see the supplied campaign credits)"
        for path in (root / "readme.txt", root / "credits.txt"):
            if not path.is_file():
                continue
            by = re.search(r"(?:By:|Author:)\s*([^\r\n]+)", path.read_text(encoding="latin1"), re.I)
            if by:
                author = by[1].strip()
                break
        if magic:
            author = "Magic"
        metadata = {"id": mod_id, "name": spelled(primary["name"]),
                    "description": "Imported community campaigns: " + ", ".join(c["name"] for c in campaigns),
                    "author": author, "campaign_group": group,
                    "credits": "Original campaign authors retain all content credits; imported from a user-supplied download.",
                    "type": "campaign", "version": "1.0", "dependencies": [compat] if compat else []}
        legacy.manifest.credit_mc2x(metadata, mod_id)
        (out / "mod.json").write_text(json.dumps(metadata, indent=2), encoding="utf-8")
        hashes = {p.relative_to(out).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                  for p in out.rglob("*") if p.is_file()}
        (out / ".campaign-import.json").write_text(json.dumps({"source_sha256": fingerprint, "files": hashes,
            "logistics_art_version": LOGISTICS_ART_VERSION,
            "tgl_texture_version": TGL_TEXTURE_VERSION}), encoding="utf-8")
        for item in pending + [mod_id]:
            (staged / "mods" / item).rename(mods / item)
        return {"status": "installed", "mod": mod_id, "compat": compat, "campaigns": campaigns}

def spelled(text):
    """Display spelling of a campaign title: the Omnitech FIT's "MechWarriror2Mercs" is MechWarrior 2 Mercenaries."""
    return text.replace("MechWarriror2Mercs", "MechWarrior 2 Mercenaries").replace("MechWarriror", "MechWarrior")

def auto_import(deploy):
    """Discover raw installs; persist progress and source stamps outside their folders."""
    deploy = Path(deploy).resolve()
    mods = deploy / "mods"
    if mods.is_symlink() or mods.is_junction():
        raise ValueError("Linked mods directory is unsupported.")
    mods.mkdir(exist_ok=True)
    status = mods / ".campaign-auto.json"
    def remove_readonly(func, path, exc):
        os.chmod(path, 0o700)
        func(path)
    for staged in mods.glob(".campaign-import-*"):
        if staged.is_dir() and not staged.is_symlink() and not staged.is_junction():
            marker = staged / ".import-owner.json"
            if marker.is_symlink() or not marker.is_file():
                continue
            try:
                owner = json.loads(marker.read_text(encoding="utf-8"))
                pid, started = owner["pid"], owner["started"]
                if type(pid) is not int or pid <= 0 or not isinstance(started, (int, float)):
                    continue
                if time.time() - started <= 24 * 3600 and pid_alive(pid):
                    continue
            except (OSError, ValueError, KeyError, TypeError):
                continue
            shutil.rmtree(staged, onexc=remove_readonly)
    try:
        previous = json.loads(status.read_text(encoding="utf-8")) if status.is_file() else {}
        if not isinstance(previous, dict):
            previous = {}
    except (ValueError, OSError):
        previous = {}
    state = {"running": True, "message": "Looking for community campaigns...", "sources": {}}

    def publish(message):
        state["message"] = message
        temporary = status.with_suffix(".tmp")
        temporary.write_text(json.dumps(state, indent=2), encoding="utf-8")
        replace_with_retry(temporary, status)

    publish(state["message"])
    candidates = []
    for source in sorted(mods.iterdir()):
        if (not source.is_dir() or source.name[:1] in (".", "_") or
                (source / "mod.json").exists() or (source / ".campaign-import.json").exists()):
            continue
        roots = [source] + sorted(p for p in source.iterdir() if p.is_dir())
        archives = any(list(root.glob("*.fst")) for root in roots)
        campaigns = any(list((root / "data/campaign").glob("*.fit")) or
                        list((root / "Data/campaign").glob("*.fit")) or
                        list((root / "campaign").glob("*.fit")) for root in roots)
        known = re.search(r"mcosetup|omnitech|desert.?fox|carver|mw2.?merc|exodus", source.name, re.I)
        # A loose single-mission mod is already playable without conversion.
        if not archives and not campaigns and not (known and not (source / "data/missions").is_dir()):
            continue
        candidates.append((not archives, source))
    for _, source in sorted(candidates):
        publish(f"Checking {source.name}...")
        entry = {}
        output = io.StringIO()
        started = None
        try:
            root = find_root(source)
            inputs = source_files(root)
            stamp = hashlib.sha256(json.dumps([
                (name, p.stat().st_size, p.stat().st_mtime_ns)
                for name, p in sorted(inputs.items())]).encode()).hexdigest()
            entry = {"stamp": stamp}
            saved = previous.get("sources", {}).get(source.name, {})
            target = saved.get("mod", "")
            if saved.get("stamp") == stamp and not saved.get("error") and target and (mods / target / ".campaign-import.json").is_file():
                entry = saved
            else:
                publish(f"Importing {source.name} (source files are preserved)...")
                started = time.perf_counter()
                with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
                    entry.update(import_campaign(source, deploy))
                print(f"[CAMPAIGN_AUTO] {source.name}: {entry['status']}", flush=True)
        except (Exception, SystemExit) as exc:
            entry["error"] = str(exc) + ("\n" + output.getvalue()[-1600:] if output.tell() else "")
            print(f"[CAMPAIGN_AUTO] {source.name}: {exc}", file=sys.stderr, flush=True)
        if output.tell():
            print(output.getvalue(), flush=True)
        if started is not None:
            entry["import_seconds"] = round(time.perf_counter() - started, 3)
        state["sources"][source.name] = entry
        publish(f"Checked {source.name}")
    state["running"] = False
    publish("Community campaign scan complete.")
    return state



# The Exodus/Magic HD-copy rule (owner 12-04) runs inside pack_assets.prune_campaign_copies (prune_base_hd), where the
# layers below each campaign are known: it drops a copy only where they serve the same picture (rel01 GLM B1, Astra 5).


def release_campaigns(source_root, deploy, output, source_paks=None):
    """Import the source inventory and package the selected FITs and their layers."""
    from assets.pack_assets import pack_release_base

    repo = Path(__file__).resolve().parents[1]
    inventory = repo / "docs/release-campaigns.md"
    selected = {}
    for line in inventory.read_text(encoding="utf-8").splitlines():
        if line.startswith("| `") and line.count("|") == 7:
            source, fit, title, author, _, _ = (field.strip() for field in line.split("|")[1:-1])
            choices = selected.setdefault(source.strip("`"), {})
            fit = fit.strip("`")
            if fit in choices:
                raise ValueError(f"Duplicate release selection: {source}/{fit}")
            choices[fit] = (title, author)
    if not selected:
        raise ValueError(f"No release campaigns in {inventory}")
    missing = [source for source in selected if not (source_root / source).exists()]
    if missing:
        raise ValueError("Missing original campaign sources: " + ", ".join(missing))

    mods = deploy / "mods"
    manifests = {}
    fits = {}
    expected = []
    for source, choices in selected.items():
        result = import_campaign(source_root / source, deploy)
        print(f"[campaigns] {source}: {result['status']}", flush=True)
        mod = mods / result["mod"]
        manifest = json.loads((mod / "mod.json").read_text(encoding="utf-8"))
        manifest["bundled"] = True
        manifests[mod] = manifest
        fit_dir = mod / "data/campaign"
        paths = {p.stem.lower(): p for p in fit_dir.iterdir() if p.suffix.lower() == ".fit"}
        for fit, (title, author) in choices.items():
            path = paths.get(fit.lower())
            if path is None:
                raise ValueError(f"{source}: missing {fit}.fit (found {', '.join(paths)})")
            raw = path.read_bytes().decode("latin1")
            raw, replaced = re.subn(r'(?im)^([ \t]*st CampaignName[ \t]*=[ \t]*)"[^"\r\n]*"',
                                    lambda match: match[1] + f'"{title}"', raw, count=1)
            if not replaced:
                raw, replaced = re.subn(r"(?im)^\[Campaign\][ \t]*(\r?\n)",
                                        lambda match: match[0] + f'st CampaignName = "{title}"' + match[1],
                                        raw, count=1)
            if not replaced:
                raise ValueError(f"{path}: no campaign header")
            fits[path] = raw.encode("latin1")
            expected.append({"mod": mod.name, "fit": path.stem, "title": title})
            manifest["author"] = author

    pending = list(manifests.values())
    campaign_mods = set(manifests)
    while pending:
        for dep in pending.pop().get("dependencies", []):
            mod = mods / safe_path(dep)
            if mod not in manifests:
                manifest = json.loads((mod / "mod.json").read_text(encoding="utf-8"))
                manifests[mod] = manifest
                pending.append(manifest)

    mc2x, mco, core = (mods / name for name in ("mc2x-compat", "mco-compat", "compat-core"))
    if mc2x in manifests and mco in manifests:
        if not (core / "mod.json").is_file():
            from mco_import import compat_core

            with tempfile.TemporaryDirectory(prefix=".compat-core-", dir=deploy) as temp:
                compat_core.build(mc2x, mco, *compat_core.stock_tables(deploy, temp), temp)
                shutil.move(str(Path(temp) / core.name), core)
        manifests[core] = json.loads((core / "mod.json").read_text(encoding="utf-8"))
        for mod in (mc2x, mco):
            dependencies = manifests[mod].setdefault("dependencies", [])
            if core.name not in dependencies:
                dependencies.append(core.name)

    if source_paks:
        pack_release_base(deploy, source_paks)
    write_release_campaigns(deploy, output, manifests, fits, expected, campaign_mods)


def release_pack_declarations(mod_name, mounts, sound, packs):
    """The packs a mod's .release-packs names: its shared packs, the sound pack when it holds any of the mod's sound
    names (wherever the pack ships), and its own packs."""
    prefix = f"mods/{mod_name}/"
    declared = list(mounts.get(mod_name, ()))
    sound_pack = "paks/sound.mc2pak"
    if any(name.startswith(prefix.lower()) for name in sound.get(sound_pack, {}).get("members", ())):
        declared.append(sound_pack)
    declared.extend(rel.removeprefix(prefix) for rel in packs if rel.startswith(prefix))
    return declared


def write_release_campaigns(deploy, output, manifests, fits, expected, campaign_mods):
    import release_asset_guard
    import release_packer
    from assets.pack_assets import pack_release_data, pack_release_sound, pack_shared_release_data

    from assets.pack_assets import add_family_layers, prune_backups, prune_campaign_copies, prune_runtime_cache, walk
    add_family_layers(deploy / "mods", manifests)
    for mod in manifests:
        for path, rel in walk(mod):
            if rel.lower().startswith("data/"):
                print(f"[campaign-before] {mod.name} {path.stat().st_size} {rel}")
        prefix = f"mods/{mod.name.casefold()}/"
        keep = {name.removeprefix(prefix) for name, reason in release_asset_guard.BACKUP_ALLOWLIST.items()
                if name.startswith(prefix) and reason}
        prune_backups(mod, {}, f"{mod.name}: ", keep=keep)
        prune_runtime_cache(mod, f"{mod.name}: ")
    burnin_overlay = os.environ.get("RELEASE_BURNINS")
    movie_overlay = os.environ.get("RELEASE_MOVIES")
    pruned = prune_campaign_copies(deploy, manifests,
                          burnin_overlay=Path(burnin_overlay) if burnin_overlay else None,
                          movie_overlay=Path(movie_overlay) if movie_overlay else None,
                          campaign_fits=fits)
    repo = Path(__file__).resolve().parents[1]
    inventory = repo / "docs/release-campaigns.md"
    sound = pack_release_sound(deploy, manifests)
    shared, mounts = pack_shared_release_data(deploy, manifests)
    # paks/sound.mc2pak ships exactly once, in the base paks zips (build_release.sh packs every non-shared pack in
    # paks/); the campaign zips only declare it, so it never joins the files they carry.
    packs = dict(shared)
    for mod in manifests:
        retained = [(path.stat().st_size, rel) for path, rel in walk(mod) if rel.startswith("data/")]
        for size, rel in retained:
            print(f"[campaign-after] {mod.name} {size} {rel}")
        total = sum(size for size, _ in retained)
        print(f"[campaign-retained] {mod.name} {total}", flush=True)
        if total > 150_000_000:
            for size, rel in sorted(retained, reverse=True)[:20]:
                print(f"[campaign-largest] {mod.name} {size} {rel}", flush=True)
        for rel, record in pack_release_data(mod, "mod.mc2pak", mod.name).items():
            packs[f"mods/{mod.name}/{rel}"] = record

    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".campaign-zips-", dir=output) as temp:
        entries = [release_packer.Entry("docs/release-campaigns.md", inventory)]
        entries += [release_packer.Entry(rel, deploy / rel) for rel in shared]
        for mod, manifest in manifests.items():
            entries.append(release_packer.Entry(f"mods/{mod.name}/mod.json", data=json.dumps(manifest).encode("utf-8")))
            prefix = f"mods/{mod.name}/"
            declared = release_pack_declarations(mod.name, mounts, sound, packs)
            entries.append(release_packer.Entry(prefix + ".release-packs",
                                                data="".join(f"{name}\n" for name in declared).encode("ascii")))
            entries += [release_packer.Entry(rel, deploy / rel) for rel in packs if rel.startswith(prefix)]
            for path in sorted((mod / "data").rglob("*")):
                if not path.is_file() or path.suffix.lower() in EXECUTABLE_SUFFIXES:
                    continue
                rel = path.relative_to(mod)
                if mod in campaign_mods and rel.parts[:2] == ("data", "campaign"):
                    if path not in fits and path.suffix.lower() == ".fit":
                        continue
                name = f"mods/{mod.name}/{rel.as_posix()}"
                entries.append(release_packer.Entry(name, path, fits.get(path)))
        # Fill each part to the packer's cap (1.95 GiB of stored bytes); the catalogue below rides in part 1's reserve.
        written, stored = release_packer.write_parts(entries, Path(temp), "mc2-campaigns", release_packer.notice_entries())
        part = len(written)
        compressed = {}
        for name, size in stored.items():
            group = name.split("/")[1] if name.startswith("mods/") else name.split("/")[0]
            compressed[group] = compressed.get(group, 0) + size
        with zipfile.ZipFile(Path(temp) / "mc2-campaigns-pt1.zip", "a") as first:
            first.writestr("mods/.release-campaigns.json",
                           json.dumps({"parts": part, "campaigns": expected, "packs": packs,
                                       "movie_pack": pruned["movie_pack"]}))
        for path in sorted(Path(temp).glob("*.zip")):
            if path.stat().st_size >= release_packer.GITHUB_ASSET_LIMIT:
                raise ValueError(f"Release part exceeds 2 GiB: {path.name}")
            violations = release_asset_guard.scan(path)
            if violations:
                raise ValueError("\n".join(violations[:20]))
            print(f"[campaigns] guard PASS {path.name} ({path.stat().st_size} bytes)", flush=True)
        for path in Path(temp).glob("*.zip"):
            path.replace(output / path.name)
        for path in output.glob("mc2-campaigns-pt*.zip"):
            if path.stem.removeprefix("mc2-campaigns-pt").isdigit() and int(path.stem.split("pt")[-1]) > part:
                path.unlink()
        for group, size in sorted(compressed.items()):
            print(f"[campaign-zip] {group} {size}", flush=True)


def environment_problem():
    """Campaign packs store entries with Zstandard (zip method 93), which zipfile reads only from Python 3.14, and the
    logistics art step needs Pillow; say so up front instead of failing deep inside an import."""
    if sys.version_info < (3, 14):
        return (f"Python 3.14 or newer is required (this is {sys.version_info.major}.{sys.version_info.minor}): "
                "campaign packs use Zstandard zip entries that older Python cannot read. Install Python 3.14 from python.org.")
    if importlib.util.find_spec("PIL") is None:
        return "Pillow is required to build campaign art: run  py -3 -m pip install Pillow  and import again."
    return None


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", nargs="?", help="Downloaded ZIP or separate campaign install folder")
    parser.add_argument("--auto", action="store_true", help="Import raw campaigns found in the game's mods folder")
    parser.add_argument("--release-zip-dir", type=Path, help="Package the release inventory from the prepared source root")
    parser.add_argument("--deploy", default=str(Path(__file__).resolve().parents[1]), help="Folder containing mc2.exe")
    args = parser.parse_args(argv)
    if (problem := environment_problem()):
        print(f"Import failed: {problem}", file=sys.stderr)
        return 1
    try:
        if args.release_zip_dir:
            if not args.source:
                parser.error("the prepared release source root is required")
            release_campaigns(Path(args.source), Path(args.deploy), args.release_zip_dir, os.environ.get("RELEASE_PAKS"))
            return 0
        if args.auto:
            auto_import(args.deploy)
            return 0
        if not args.source:
            parser.error("source is required unless --auto is used")
        result = import_campaign(args.source, args.deploy)
        print(json.dumps(result, indent=2))
        print("Open Campaigns & mods, press Refresh, select the campaign and compatibility base, then Start campaign.")
        return 0
    except (ValueError, OSError, zipfile.BadZipFile, RuntimeError, SystemExit) as exc:
        print(f"Import failed: {exc}", file=sys.stderr)
        return 1


LOGISTICS_ART_VERSION = 3
TGL_TEXTURE_VERSION = 1


def _tgl_texture_names(tgl):
    """Base names (lower case) of the TGA files a .tgl shape names; its authored paths are on foreign drives."""
    names = set()
    for m in re.finditer(rb"[\x20-\x7e]{1,260}?\.tga", tgl.read_bytes(), re.I):
        names.add(m[0].decode("latin1").replace("\\", "/").rsplit("/", 1)[-1].strip().lower())
    return names


def _tgl_texture(data_dir, name, sizes=("128", "256", "512", "1024")):
    """The file a layer serves for `name`: the requested 128 dir, else the nearest larger size dir."""
    for size in sizes:
        hit = _tgl_listing(str(Path(data_dir) / "tgl" / size)).get(name)
        if hit:
            return hit
    return None


@functools.lru_cache(maxsize=None)
def _tgl_listing(folder):
    """lower-case name -> path for the files of one size dir (no listing while the dir does not exist yet)."""
    path = Path(folder)
    return {p.name.lower(): p for p in path.iterdir() if p.is_file()} if path.is_dir() else {}


def ship_dependency_textures(out, dependency_data, sibling_data):
    """Keep a campaign's own meshes on the textures its declared dependency gives them.

    A mech texture is requested as data/tgl/128/<name>, and an exact 128 file in ANY enabled layer beats a larger-size
    file of the campaign's own dependency. Omnitech (mco-compat) ships maddog.tga only under tgl/512 and MC2X ships a
    different maddog.tga under tgl/128, so with MC2X enabled the Exodus Vulture and Mad Cat wore the MC2X texture on
    an Omnitech UV layout. Every texture the campaign's .tgl files name, the campaign does not ship, and another
    compatibility layer would serve from its exact 128 dir with different bytes, is copied from the dependency into
    the campaign's own tgl/128. Returns the sorted names copied."""
    _tgl_listing.cache_clear()
    own = Path(out) / "data"
    copied = set()
    tgls = sorted((own / "tgl").glob("*.tgl")) if (own / "tgl").is_dir() else []
    for tgl in tgls:
        for name in sorted(_tgl_texture_names(tgl) - copied):
            if _tgl_texture(own, name) is not None:
                continue
            wanted = next((p for p in (_tgl_texture(d, name) for d in dependency_data) if p), None)
            if wanted is None:
                continue
            blob = wanted.read_bytes()
            rivals = [p for p in (_tgl_texture(d, name, ("128",)) for d in sibling_data) if p]
            if all(p.read_bytes() == blob for p in rivals):
                continue
            dest = own / "tgl" / "128" / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(blob)
            copied.add(name)
    print(f"[CAMPAIGN_TEXTURES] token={TGL_TEXTURE_VERSION} shipped={len(copied)}")
    return sorted(copied)


def _compat_layers(mods, dependencies):
    """(declared dependencies' data dirs, every other compatibility layer's data dir) under the mods folder."""
    deps = [mods / d / "data" for d in dependencies if (mods / d / "data").is_dir()]
    others = [mods / n / "data" for n in ("mc2x-compat", "mco-compat", "compat-core")
              if (mods / n / "data").is_dir() and (mods / n / "data") not in deps]
    return deps, others


def write_pilot_portraits(out, root=None):
    """Slice the mod's portrait sheet into one image per portrait and write its pilot -> portrait manifest."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import pilot_portrait_manifest
    pilot_portrait_manifest.write_mod(out, Path(__file__).resolve().parents[1] / "data/art/pilots",
                                       [Path(root) / "data/art"] if root else None,
                                       (lambda path: asset_bytes([root], path)) if root else None)


def import_logistics_art(root, out):
    """Keep Omnitech's authored content independent of the stock UI's grid sizes."""
    import csv
    from PIL import Image
    sys.path.insert(0, str(Path(__file__).resolve().parent / "mco_import"))
    from build_mco_compat import build_mech_names_fit, _MECH_ICON_MAP
    objects = out / "data/objects"
    if objects.is_dir():
        build_mech_names_fit(str(objects), str(out / "data/defs/text/en_us"))
    art = root / "data/art"
    icons = {p.stem.lower(): p for p in (art / "mechicons").glob("*.[tT][gG][aA]")}
    for path in objects.glob("*.csv"):
        rows = list(csv.reader(io.StringIO(path.read_text(encoding="latin1"))))
        name = next((r[1].strip().lower() for r in rows if len(r) > 1 and r[0] == "MechName"), "")
        source = icons.get(_MECH_ICON_MAP.get(path.stem.lower(), name))
        if source:
            dest = out / f"data/art/mechicons/{path.stem.lower()}.png"
            dest.parent.mkdir(parents=True, exist_ok=True)
            Image.open(source).convert("RGBA").save(dest)
    write_pilot_portraits(out, root)
    print(f"[CAMPAIGN_ART] token={LOGISTICS_ART_VERSION} cache=miss")


if __name__ == "__main__":
    sys.exit(main())
