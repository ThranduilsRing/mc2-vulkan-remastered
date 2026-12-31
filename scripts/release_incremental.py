#!/usr/bin/env python3
"""Incremental release cut: start from the previous release's zips instead of rebuilding the content.

Owner 12-05: "just pull the recooked textures in. why are we rebuilding the whole damn thing". Nothing the previous
release already carries is imported, cooked or re-encoded again; build_release.sh (MC2_RELEASE_PRIOR_ZIPS) calls

  release_incremental.py lane    --prior DIR --engine DIR --lane DIR --camp DIR
        the "release lane" the cut packages: the previous base content with this build's mc2.exe, crashpad_handler.exe,
        mc2res_64.dll and shaders, the repo's res/system.cfg and loose shaders/ files laid over it, plus the previous campaigns
        unpacked into --camp. --tree-pack DIR|none (else MC2_RELEASE_TREE_PACK); neither stops the cut
  release_incremental.py require-baked [--stage DIR | --data-parent DIR]
        checks MC2_BAKED_DETAIL_SRC against tools/mc2texcook/baked_detail_set.sha256 (any missing or wrong file stops) and,
        with --stage (--data-parent) copies the set to <stage>/gamedata (<dir>)/data/terrain_layers/baked
  release_incremental.py content --lane DIR --camp DIR --paks DIR --stage DIR --out DIR [--omni DIR]
        puts the recooked paks into the stage, repairs the campaign content warnings in --camp and packs the campaign parts

Everything is still packed, guarded and documented by release_packer.py, release_asset_guard.py and check_release_docs.py.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys
import tempfile
import zipfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
sys.path.insert(0, str(REPO / "tools"))
import console_child  # noqa: E402
import release_packer  # noqa: E402

# Generated for every cut from the real parts, or supplied by the new paks.
SKIP_BASE = {"install.txt", "release_readme.md", "paks/loose.mc2pak", "paks/stock.mc2pak", "paks/pack-manifest.json"}
CATALOGUE = "mods/.release-campaigns.json"
REPO_DATA_ROOTS = ("data/",)   # repo-tracked trees the full cut ships verbatim; the previous zips carry their old copy
PAK_FILES = ("loose.mc2pak", "stock.mc2pak")


def is_campaign_zip(path: Path) -> bool:
    return path.name.startswith("mc2-campaigns-")


def tree_payload(name: str) -> bool:
    """Same rule as release_asset_guard.tree_payload: the previous release's tree models are dropped, never repacked."""
    import release_asset_guard
    return release_asset_guard.tree_payload(name)


def extract(archive: Path, dest: Path, skip) -> int:
    count = 0
    with zipfile.ZipFile(archive) as package:
        for member in package.infolist():
            if member.is_dir() or skip(member.filename):
                continue
            target = dest / member.filename
            target.parent.mkdir(parents=True, exist_ok=True)
            with package.open(member) as source, open(target, "wb") as sink:
                shutil.copyfileobj(source, sink, 1 << 20)
            count += 1
    return count


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as source:
        for chunk in iter(lambda: source.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def repo_data_changes(repo: Path, prior_commit: str) -> tuple[list[str], list[str]]:
    """(changed-or-added, deleted) repo paths under REPO_DATA_ROOTS between prior_commit and HEAD (renames count as delete + add)."""
    import subprocess
    out = console_child.run_console(subprocess.check_output,
        ["git", "-C", str(repo), "diff", "--name-status", "--no-renames", "-z", f"{prior_commit}..HEAD", "--",
         *[root.rstrip("/") for root in REPO_DATA_ROOTS]]).decode("utf-8").split("\0")
    changed, deleted = [], []
    for status, name in zip(out[0::2], out[1::2]):
        (deleted if status.startswith("D") else changed).append(name)
    return sorted(changed), sorted(deleted)


def overlay_repo_data(lane: Path, repo: Path, changed: list[str], deleted: list[str]) -> None:
    for name in changed:
        source = repo / name
        if not source.is_file():
            raise SystemExit(f"[incremental] FAIL: {name} changed since the previous release but is missing from the worktree")
        target = lane / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
    for name in deleted:
        (lane / name).unlink(missing_ok=True)
    print(f"[incremental] repo data overlaid on the previous release: {len(changed)} changed, {len(deleted)} deleted", flush=True)
    for name in changed:
        print(f"[incremental]   overlay {name}", flush=True)
    for name in deleted:
        print(f"[incremental]   removed {name}", flush=True)


def unpack_update_overlay(lane: Path) -> int:
    """The previous update's paks/extras.mc2pak (0.1.4: the menu backdrop, missile models, cliff layers, sky tiers and tree pack) is
    unpacked into the lane's data tree byte for byte, aliases included, so the cut ships what it carried; the stage copies data/ only,
    so the container itself would be dropped (lane 711: data/art/mcl_menu_backdrop_d.ktx2 missing). The container is not repacked or
    shipped: its tree pack and sky tiers would duplicate the loose copies the cut stages. A loose file already in the lane is kept
    (loose wins over the pak at runtime, mclib/vfs_index.cpp), then the container leaves the lane."""
    import release_asset_guard
    pak = lane / "paks/extras.mc2pak"
    if not pak.is_file():
        return 0
    written = kept = 0
    with zipfile.ZipFile(pak) as archive:
        for name, entry in release_asset_guard.pack_members(archive):
            name = name.replace("\\", "/")
            if entry.is_dir() or name.casefold() in ("mc2pak.json", "mc2pak.aliases"):
                continue
            if ".." in Path(name).parts or name.startswith("/") or ":" in name:
                raise SystemExit(f"[incremental] FAIL: unsafe member in {pak}: {name}")
            target = lane / name
            if target.is_file():
                kept += 1
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(entry) as source, open(target, "wb") as sink:
                shutil.copyfileobj(source, sink, 1 << 20)
            written += 1
    pak.unlink()
    print(f"[incremental] paks/extras.mc2pak unpacked into the lane: {written} files, {kept} already loose", flush=True)
    return written


def stage_tree_pack(dest: Path, pack: Path, repo: Path = REPO) -> int:
    """Put the cooked Remastered Trees pack (manifest.json, models.json and the cooked GLB/KTX2 files) plus the repo's
    mapping.json under <dest>/data/tree_maker. The release_asset_guard then verifies the pack against its manifest."""
    if not (pack / "manifest.json").is_file():
        raise SystemExit(f"[incremental] FAIL: tree pack {pack} has no manifest.json")
    mapping = repo / "data/tree_maker/mapping.json"
    if not mapping.is_file():
        raise SystemExit(f"[incremental] FAIL: {mapping} is missing; the pack needs the repo's species mapping")
    target = dest / "data/tree_maker"
    shutil.rmtree(target, ignore_errors=True)
    target.mkdir(parents=True)
    count = 0
    for source in sorted(pack.iterdir()):
        if source.is_file():
            shutil.copyfile(source, target / source.name)
            count += 1
    shutil.copyfile(mapping, target / "mapping.json")
    print(f"[incremental] tree pack {pack}: {count} files + mapping.json staged under data/tree_maker", flush=True)
    return count + 1


def stage_canopy_pack(dest: Path, pack: Path, pins: Path = REPO / "scripts/release-canopy-pack.sha256") -> int:
    """The new trees (mods/remastered-trees): exactly the accepted files, each checked against the pin file. Anything missing, extra or
    different stops the cut: without the pack the game silently draws the old trees."""
    want = {name: digest for digest, name in (line.split(maxsplit=1) for line in pins.read_text(encoding="utf-8").splitlines() if line.strip())}
    have = {p.relative_to(pack).as_posix() for p in pack.rglob("*") if p.is_file()} if pack.is_dir() else set()
    wrong = sorted(have ^ set(want)) or [name for name in sorted(want) if sha256(pack / name) != want[name]]
    if wrong or not want:
        raise SystemExit(f"[incremental] FAIL: {pack} is not the accepted tree pack ({len(wrong)} file(s): {', '.join(wrong[:3])})")
    target = dest / "mods/remastered-trees"
    # The target is erased before the copy: a source that is the target, lies under it or holds it would be erased with it.
    source_dir, target_dir = pack.resolve(), target.resolve()
    if source_dir == target_dir:
        print(f"[incremental] new trees already in place and verified: {len(want)} files under mods/remastered-trees", flush=True)
        return len(want)
    if source_dir.is_relative_to(target_dir) or target_dir.is_relative_to(source_dir):
        raise SystemExit(f"[incremental] FAIL: tree pack {pack} and {target} overlap; nothing was changed")
    shutil.rmtree(target, ignore_errors=True)
    for name in sorted(want):
        (target / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(pack / name, target / name)
    print(f"[incremental] new trees staged and verified: {len(want)} files under mods/remastered-trees", flush=True)
    return len(want)


def cmd_canopy_pack(args) -> int:
    stage_canopy_pack(args.dest, args.pack)
    return 0


def cmd_tree_pack(args) -> int:
    stage_tree_pack(args.dest, args.pack)
    return 0


BUILD_FILES = ("mc2.exe", "crashpad_handler.exe", "mc2res_64.dll")
SHADER_LOOSE_FILES = ("shore_foam.rgba", "PROVENANCE")   # read by vulkan_water_island_images.cpp; PROVENANCE names its author


def cmd_lane(args) -> int:
    # No pack given would ship the 0.1.4 update's old trees without a word; "none" cuts without a pack on purpose.
    tree_pack = getattr(args, "tree_pack", None) or os.environ.get("MC2_RELEASE_TREE_PACK")
    if not tree_pack:
        raise SystemExit("[incremental] MC2_RELEASE_TREE_PACK must name the cooked tree pack directory, or none to cut without one")
    for name in BUILD_FILES:
        if not (args.engine / name).is_file():
            raise SystemExit(f"[incremental] missing build file: {args.engine / name}")
    zips = sorted(args.prior.glob("*.zip"))
    if not zips:
        raise SystemExit(f"[incremental] no zips in {args.prior}")
    for path in (args.lane, args.camp):
        shutil.rmtree(path, ignore_errors=True)
        path.mkdir(parents=True)
    for archive in zips:
        if is_campaign_zip(archive):
            n = extract(archive, args.camp, lambda name: False)
        else:
            def skip(name: str) -> bool:
                key = name.casefold()
                return key in SKIP_BASE or tree_payload(name)
            n = extract(archive, args.lane, skip)
        print(f"[incremental] {archive.name}: {n} files", flush=True)
    unpack_update_overlay(args.lane)
    # This build's binaries and the repo's factory system.cfg over the previous release's; the other DLLs, configs and assets
    # carry over unchanged.
    for name in BUILD_FILES:
        shutil.copyfile(args.engine / name, args.lane / name)
    shutil.copyfile(REPO / "res/system.cfg", args.lane / "system.cfg")
    shaders = args.lane / "shaders"
    shutil.rmtree(shaders, ignore_errors=True)
    shutil.copytree(args.engine / "shaders", shaders)
    # The build's shaders/ holds only vulkan/; the loose files the game reads from shaders/ are tracked in the repo.
    for name in SHADER_LOOSE_FILES:
        shutil.copyfile(REPO / "shaders" / name, shaders / name)
    if (args.engine / "Mission Editor.exe").is_file():
        shutil.copyfile(args.engine / "Mission Editor.exe", args.lane / "Mission Editor.exe")
    # Every repo data file changed since the previous release commit goes over the previous zips' copy (a changed file left out
    # would silently ship stale); a file deleted since then is removed from the lane.
    changed, deleted = repo_data_changes(REPO, args.prior_commit)
    overlay_repo_data(args.lane, REPO, changed, deleted)
    shutil.rmtree(args.lane / "data/tree_maker", ignore_errors=True)
    if str(tree_pack) != "none":
        stage_tree_pack(args.lane, Path(tree_pack))
    models = args.lane / "data/model_overrides"
    models.mkdir(parents=True, exist_ok=True)
    print(f"[incremental] lane {args.lane} campaigns {args.camp}")
    return 0


def stage_paks(lane: Path, paks: Path, stage: Path) -> None:
    out = stage / "gamedata/paks"
    out.mkdir(parents=True, exist_ok=True)
    manifest = json.loads((paks / "pack-manifest.json").read_text(encoding="utf-8"))
    for name in PAK_FILES:
        source = paks / name
        unit = manifest["units"][f"paks/{name}"]
        if source.stat().st_size != unit["bytes"] or sha256(source) != unit["sha256"]:
            raise SystemExit(f"[incremental] FAIL: {source} does not match pack-manifest.json")
        shutil.copyfile(source, out / name)
    shutil.copyfile(paks / "pack-manifest.json", out / "pack-manifest.json")
    sound = lane / "paks/sound.mc2pak"
    if not sound.is_file():
        raise SystemExit(f"[incremental] FAIL: no sound.mc2pak in the previous release ({sound})")
    shutil.copyfile(sound, out / "sound.mc2pak")
    print("[incremental] paks staged and verified against pack-manifest.json", flush=True)


def stage_late_data(stage: Path, late_dir: Path) -> None:
    """Add the data files that land after the inputs froze (the sand layer) to the staged base data, sha-verified.
    Missing is fatal when this engine uses the layer: the shore would fall back to dirt."""
    for rel, expected in release_packer.LATE_DATA.items():
        ground = rel in release_packer.ground_look_files()   # these lie in their folder as in the game: dirt_L.ktx2 is a name of two sets
        source = Path(os.environ.get("MC2_RELEASE_GROUND_DIR", release_packer.GROUND_LOOK_DIR)) / rel if ground else late_dir / Path(rel).name
        if not source.is_file():
            if ground or release_packer.engine_uses_sand_layer():
                raise SystemExit(f"[incremental] FAIL: this engine uses {rel} but {source} does not exist")
            print(f"[incremental] late data {rel}: not staged (the engine does not use it and {source} is absent)")
            continue
        if sha256(source) != expected:
            raise SystemExit(f"[incremental] FAIL: {source} is not the accepted {rel} (sha256 {expected})")
        target = stage / "gamedata" / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        print(f"[incremental] late data staged and verified: {rel}", flush=True)


def baked_pins() -> dict[str, str]:
    """data/terrain_layers/baked/<name> -> sha256, read the way deploy_payload.baked_detail_pins reads the pin file."""
    pins = {}
    for line in (REPO / "tools/mc2texcook/baked_detail_set.sha256").read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if len(parts) == 2:
            pins["data/terrain_layers/baked/" + parts[1].lstrip("*")] = parts[0].lower()
    if not pins:
        raise SystemExit("[incremental] tools/mc2texcook/baked_detail_set.sha256 lists no baked file")
    return pins


def stage_baked_detail(stage: Path | None, data_parent: Path | None = None) -> None:
    """The ten baked ground files are not in git; without them the engine logs "baked ground detail: off (old taps)".
    Every file of MC2_BAKED_DETAIL_SRC is checked against its pin before any is copied into <data_parent> (default <stage>/gamedata);
    neither given only checks (the precheck)."""
    value = os.environ.get("MC2_BAKED_DETAIL_SRC")
    if not value:
        raise SystemExit("[incremental] MC2_BAKED_DETAIL_SRC must name the pinned baked detail directory "
                         "(scripts/restore_release_inputs.py --loose-pak <v0.4 paks/loose.mc2pak> restores it)")
    pins = baked_pins()
    sources = {rel: Path(value) / Path(rel).name for rel in pins}
    bad = [str(source) for rel, source in sources.items() if not source.is_file() or sha256(source) != pins[rel]]
    if bad:
        raise SystemExit("[incremental] MC2_BAKED_DETAIL_SRC missing or wrong: " + ", ".join(bad))
    if data_parent is None and stage is not None:
        data_parent = stage / "gamedata"
    if data_parent is None:
        print(f"[incremental] baked detail set verified: {len(pins)} files in {value}", flush=True)
        return
    for rel, source in sources.items():
        target = data_parent / rel
        if target.is_file() and sha256(target) == pins[rel]:
            continue   # already the pinned bytes (also when the source is this very file or a hardlink of it)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.unlink(missing_ok=True)   # never write through a hardlink into another install
        shutil.copyfile(source, target)
    print(f"[incremental] baked detail staged and verified: {len(pins)} files under {data_parent}", flush=True)


def repair_campaigns(camp: Path, stage: Path, omni: Path | None) -> dict[str, dict]:
    """Run the importer's own repair (tools/campaign_content_check.py) over the unpacked campaigns, then re-check them all."""
    import campaign_content_check as check

    mods = camp / "mods"
    base = stage / "gamedata/data/objects"
    pak = check.stock_pak_reader(base)
    report = {}
    for mod_dir in sorted(mods.iterdir()):
        manifest_path = mod_dir / "mod.json"
        if not (mod_dir / "data/missions").is_dir() or not manifest_path.is_file():
            continue
        layers = [d / "data/objects" for d in check.layer_dirs(mods, mod_dir.name)] + [base]

        def find(name, layers=layers):
            hit = next((p for p in (d / name for d in layers) if p.is_file()), None)
            return hit.read_bytes() if hit else (pak(name) if pak else None)

        missing, orphans = check.check_mod(mods, mod_dir.name, base)
        if not (missing or orphans):
            continue
        result = check.repair_campaign(mod_dir, find, omni)
        report[mod_dir.name] = result
        print(f"[incremental] repaired {mod_dir.name}: pulled={result['pulled']} clamped={len(result['clamped'])} "
              f"ammo={len(result['ammo'])}", flush=True)
    problems = 0
    for mod_dir in sorted(mods.iterdir()):
        if (mod_dir / "data/missions").is_dir():
            missing, orphans = check.check_mod(mods, mod_dir.name, base)
            problems += len(missing) + len(orphans)
            if missing or orphans:
                print(f"[incremental] FAIL: {mod_dir.name} still has missing={missing} orphans={orphans}")
    if problems:
        raise SystemExit(f"[incremental] FAIL: {problems} content warnings remain after the repair")
    print("[incremental] campaign_content_check: 0 warnings over every bundled campaign", flush=True)
    return report


def pack_campaigns(camp: Path, out: Path) -> list[Path]:
    """The campaign parts, from the unpacked previous release plus the repairs; the catalogue is rewritten for the new part count."""
    catalogue = json.loads((camp / CATALOGUE).read_text(encoding="utf-8"))
    entries = [release_packer.Entry(p.relative_to(camp).as_posix(), p)
               for p in sorted(camp.rglob("*")) if p.is_file() and p.relative_to(camp).as_posix() != CATALOGUE]
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".campaign-zips-", dir=out) as temp:
        written, _ = release_packer.write_parts(entries, Path(temp), "mc2-campaigns", release_packer.notice_entries())
        catalogue["parts"] = len(written)
        with zipfile.ZipFile(Path(temp) / "mc2-campaigns-pt1.zip", "a") as first:
            first.writestr(release_packer.fixed_info(CATALOGUE), json.dumps(catalogue))
        for path in sorted(Path(temp).glob("*.zip")):
            if path.stat().st_size >= release_packer.GITHUB_ASSET_LIMIT:
                raise SystemExit(f"[incremental] FAIL: {path.name} exceeds 2 GiB")
            path.replace(out / path.name)
    for path in out.glob("mc2-campaigns-pt*.zip"):
        number = path.stem.removeprefix("mc2-campaigns-pt")
        if number.isdigit() and int(number) > len(written):
            path.unlink()
    return sorted(out.glob("mc2-campaigns-pt*.zip"))


def reuse_prior_campaigns(prior: Path, out: Path) -> list[Path]:
    """The campaigns are shipped as published (PRODUCT-SPEC section 6: an update release re-ships no unchanged campaign): copy the
    previous release's campaign zips byte for byte instead of repacking them, and prove the copies by sha256."""
    zips = sorted(p for p in prior.glob("*.zip") if is_campaign_zip(p))
    if not zips:
        raise SystemExit(f"[incremental] FAIL: no campaign zips in {prior} to reuse")
    out.mkdir(parents=True, exist_ok=True)
    for path in out.glob("mc2-campaigns-pt*.zip"):
        path.unlink()
    copied = []
    for source in zips:
        target = out / source.name
        shutil.copyfile(source, target)
        if sha256(source) != sha256(target):
            raise SystemExit(f"[incremental] FAIL: the reused {source.name} is not byte for byte the published one")
        copied.append(target)
    return copied


# Chassis tables the Omnitech campaigns pull from the Omnitech base (the release repair needs every one of them).
OMNI_REQUIRED = ("atlas", "bushwacker", "catapult", "cyclops", "enfield", "jaegermech", "laohu", "madcat", "ryoken",
                 "shadowcat", "vulture")


def require_omni(omni: Path | None) -> None:
    """Fail closed: without the Omnitech object tables the repair silently builds a different campaigns zip."""
    if not omni or not Path(omni).is_dir():
        raise SystemExit(
            "[incremental] FAIL: MC2_OMNI_OBJECTS must name the Omnitech data/objects directory "  # drive-path: ok operator example in error text
            f"(e.g. E:/mc2-assets-src/campaign-sources/MechCommanderOmnitech/data/objects); got {str(omni) or 'nothing'}. "
            "Without it the campaign zips differ from the install-tested set.")
    missing = [n for n in OMNI_REQUIRED if not (Path(omni) / f"{n}.csv").is_file()]
    if missing:
        raise SystemExit(f"[incremental] FAIL: {omni} lacks the Omnitech chassis tables {', '.join(m + '.csv' for m in missing)}")


def read_sums(path: Path) -> dict[str, str]:
    rows = (line.split(None, 1) for line in path.read_text(encoding="utf-8").splitlines() if line.strip())
    return {name.strip().lstrip("*"): sha.lower() for sha, name in rows}


def check_expected_sums(out: Path, expected: Path) -> list[str]:
    """Names in the pin file (sha256sum format) that this cut's SHA256SUMS.txt lists with a different hash or not at all."""
    want, have = read_sums(expected), read_sums(out / "SHA256SUMS.txt")
    return [f"{n}: pinned {want[n][:12]}, " + (f"cut {have[n][:12]}" if n in have else "missing from the cut's SHA256SUMS.txt")
            for n in sorted(want) if want[n] != have.get(n)]


def cmd_check(args) -> int:
    pinned = len(read_sums(args.expect_stable_sums))
    if not pinned:
        raise SystemExit(f"[incremental] FAIL: the pin file {args.expect_stable_sums} names no zip")
    drift = check_expected_sums(args.out, args.expect_stable_sums)
    if drift:
        raise SystemExit("[incremental] FAIL: engine-independent zips drifted from the pinned sums:\n  " + "\n  ".join(drift))
    print(f"[incremental] {pinned} pinned sum(s) match", flush=True)
    return 0


def cmd_content(args) -> int:
    require_omni(args.omni)
    stage_paks(args.lane, args.paks, args.stage)
    stage_late_data(args.stage, Path(os.environ.get("MC2_RELEASE_LATE_DIR", release_packer.LATE_DATA_DIR)))
    release_packer.stage_ui_remaster_sets(args.stage)
    report = repair_campaigns(args.camp, args.stage, args.omni)
    if getattr(args, "prior", None) and not report:
        # Nothing was repaired: the previous campaign zips ARE the campaigns. Repacking would only produce different bytes.
        paths = reuse_prior_campaigns(args.prior, args.out)
        print("[incremental] campaigns reused byte for byte from the previous release (no repair needed)", flush=True)
    else:
        paths = pack_campaigns(args.camp, args.out)
    for path in paths:
        print(f"[incremental] {path.name} {path.stat().st_size}", flush=True)
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="cmd", required=True)
    lane = sub.add_parser("lane")
    lane.add_argument("--prior", type=Path, required=True)
    lane.add_argument("--engine", type=Path, required=True)
    lane.add_argument("--lane", type=Path, required=True)
    lane.add_argument("--camp", type=Path, required=True)
    lane.add_argument("--prior-commit", required=True, help="repo commit the previous release was cut from (data changed since it is overlaid)")
    lane.add_argument("--tree-pack", type=Path, help="cooked Remastered Trees pack dir (manifest.json + GLB/KTX2) to ship under data/tree_maker")
    tree = sub.add_parser("tree-pack")
    tree.add_argument("--pack", type=Path, required=True)
    tree.add_argument("--dest", type=Path, required=True, help="a data root's parent: files land in <dest>/data/tree_maker")
    canopy = sub.add_parser("canopy-pack")
    canopy.add_argument("--pack", type=Path, required=True)
    canopy.add_argument("--dest", type=Path, required=True, help="the engine stage: files land in <dest>/mods/remastered-trees")
    content = sub.add_parser("content")
    content.add_argument("--lane", type=Path, required=True)
    content.add_argument("--camp", type=Path, required=True)
    content.add_argument("--paks", type=Path, required=True)
    content.add_argument("--stage", type=Path, required=True)
    content.add_argument("--out", type=Path, required=True)
    content.add_argument("--omni", type=Path)
    content.add_argument("--prior", type=Path, help="the previous release's zips: unrepaired campaigns are reused from here byte for byte")
    omni = sub.add_parser("require-omni")
    omni.add_argument("--omni", type=Path)
    baked = sub.add_parser("require-baked")
    where = baked.add_mutually_exclusive_group()
    where.add_argument("--stage", type=Path, help="also copy the verified set to <stage>/gamedata/data/terrain_layers/baked")
    where.add_argument("--data-parent", type=Path, help="also copy the verified set to <dir>/data/terrain_layers/baked (the release lane)")
    check = sub.add_parser("check")
    check.add_argument("--out", type=Path, required=True)
    check.add_argument("--expect-stable-sums", type=Path, required=True, help="sha256sum-format file; each name in it must be in the cut")
    args = parser.parse_args(argv)
    if args.cmd == "require-baked":
        stage_baked_detail(args.stage, args.data_parent)
        return 0
    if args.cmd == "require-omni":
        require_omni(args.omni)
        return 0
    return {"lane": cmd_lane, "content": cmd_content, "check": cmd_check, "tree-pack": cmd_tree_pack, "canopy-pack": cmd_canopy_pack}[args.cmd](args)


if __name__ == "__main__":
    sys.exit(main())
