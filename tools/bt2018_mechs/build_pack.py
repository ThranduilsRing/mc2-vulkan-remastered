#!/usr/bin/env python3
"""Build the personal-use BT2018 mech pack (a mod) from the owner's own files.

Tools, recipes and conversion tables live in the repo (tools/bt2018_mechs); the
extracted/converted assets stay in the owner's folders and are only COPIED into the
generated mod. Nothing in the target install's base data is modified.

  py -3 tools/bt2018_mechs/build_pack.py \
      --install D:/mc2-installs/mc2-win64-bt2018 \
      --conversions A:/Games/mc2-opengl/MC2Conversions \
      --texture-source A:/Games/mc2-opengl/mc2-win64-v0.4/data/tgl \
      [--mod-id bt2018_mechs] [--only marauder] [--check]

Writes <install>/mods/<mod-id>/ (or --out) and prints the files with sha256. --check
builds into a temp dir and compares hashes with the existing mod (reproducibility).
"""
from __future__ import annotations

import argparse
import contextlib
import csv
import hashlib
import io
import json
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    from tools.bt2018_mechs import compile as C  # noqa: E402
else:
    from . import compile as C
if str(Path(__file__).resolve().parents[2]) not in sys.path:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

REPO = Path(__file__).resolve().parents[2]
MOD_SCHEMA = "mc2-mod/1"
CAPABILITIES = ["imported_mechs", "package_chassis", "equipment_add"]
STAGE_MARKER = ".mc2-import-stage.json"   # in every staging folder of ours: the pack's name and the process that builds it


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_text(path: Path, text: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode("utf-8"))


def install_compbas_used(install: Path):
    sys.path.insert(0, str(REPO / "tools"))
    import list_free_ordinals as lfo  # noqa: E402
    raw = lfo.load_csv_bytes(str(install))
    used = set()
    for row in csv.reader(io.StringIO(raw.decode("latin-1"))):
        try:
            o = int(row[0].strip())
        except (ValueError, IndexError):
            continue
        if len(row) > 1 and row[1].strip().lower() != "undefined":
            used.add(o)
    return used


def install_variant_names(install: Path):
    """Every variant name the install's chassis CSVs declare (row 23+97n, column 2). Salvage and
    recovery resolve a mech by variant name, so a pack variant must never reuse one."""
    sys.path.insert(0, str(REPO / "tools" / "mc2x_import"))
    import fst  # noqa: E402
    texts = {}
    for key, raw in fst.install_files(str(install), lambda n: n.startswith("data/objects/") and n.endswith(".csv")):
        texts[key] = raw.decode("latin-1")
    for p in (install / "data" / "objects").glob("*.csv"):
        texts[f"data/objects/{p.name.lower()}"] = p.read_text(encoding="latin-1")
    names = {}
    for key, text in texts.items():
        rows = list(csv.reader(io.StringIO(text.replace("\r\n", "\n").replace("\r", "\n"))))
        r = 22
        while r < len(rows) and len(rows[r]) > 1 and rows[r][0].strip().lower() == "variantname":
            names[rows[r][1].strip().lower()] = key
            r += 97
    return names


def install_legacy_string_ids(install: Path):
    ids = set()
    for p in (install / "data" / "defs" / "text").rglob("*.fit"):
        for line in p.read_text(encoding="utf-8", errors="replace").splitlines():
            s = line.strip()
            if s.startswith("legacyId"):
                try:
                    ids.add(int(s.split("=", 1)[1]))
                except ValueError:
                    pass
    return ids


def package_ktx2(pkg):
    """The cooked textures a package.json names; the pack carries them next to the package."""
    return [k for slot in ("albedo", "ao", "normal") if (k := pkg.get("materials", {}).get(slot, {}).get("ktx2"))]


def stage_owner(folder: Path, pack: str) -> int:
    """The process number in our marker for this pack; 0 when there is no marker or it is not surely ours."""
    try:
        mark = json.loads((folder / STAGE_MARKER).read_text(encoding="utf-8"))
        return mark["pid"] if mark["pack"] == pack and type(mark["pid"]) is int and 0 < mark["pid"] < 2**31 else 0
    except (OSError, ValueError, KeyError, TypeError):
        return 0


def recover_dir(out: Path):
    """A process killed between `out -> .bak` and `new -> out` leaves only the .bak: it is the last good pack, put it back.
    One killed right after the swap leaves the stage's marker in the pack: take it out."""
    bak = out.parent / f".{out.name}.bak"
    if bak.is_dir() and not out.exists():
        bak.rename(out)
    if stage_owner(out, out.name):
        (out / STAGE_MARKER).unlink(missing_ok=True)


def process_alive(pid: int):
    """False only when there is surely no such process (os.kill would end it on Windows)."""
    if os.name != "nt":
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        except OSError:
            pass
        return True
    import ctypes
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.restype = ctypes.c_void_p
    kernel.WaitForSingleObject.argtypes = (ctypes.c_void_p, ctypes.c_uint32)
    kernel.CloseHandle.argtypes = (ctypes.c_void_p,)
    handle = kernel.OpenProcess(0x00100000, False, pid)   # SYNCHRONIZE
    if not handle:
        return ctypes.get_last_error() != 87   # ERROR_INVALID_PARAMETER: no process has this number
    try:
        return kernel.WaitForSingleObject(handle, 0) != 0   # 0: it has ended
    finally:
        kernel.CloseHandle(handle)


def new_stage(out: Path):
    """A fresh staging folder beside `out` with our marker in it; a folder that is already there is left alone."""
    n = 1
    while True:
        stage = out.parent / (f".{out.name}.new-{os.getpid()}" + (f"-{n}" if n > 1 else ""))
        try:
            stage.mkdir(parents=True)
            break
        except FileExistsError:
            n += 1
    (stage / STAGE_MARKER).write_text(json.dumps({"pack": out.name, "pid": os.getpid()}), encoding="utf-8")
    return stage


def remove_dead_stages(out: Path):
    """Remove the staging folders of killed runs: only those with our marker for this pack and a process that is gone."""
    for stage in out.parent.glob(f".{out.name}.new*"):
        if (pid := stage_owner(stage, out.name)) and not process_alive(pid):
            shutil.rmtree(stage, ignore_errors=True)


def swap_dir(new: Path, out: Path):
    """Replace `out` with the finished `new` dir: old -> .bak, new -> out, delete .bak.
    A failed rename puts the old dir back; `out` is never left deleted or half-written.
    A .bak left by a killed run is restored first (recover_dir), never deleted while `out` is missing.
    Only a .bak with our marker is deleted; any other is moved to _set_aside."""
    bak = out.parent / f".{out.name}.bak"
    recover_dir(out)
    if bak.exists():
        if stage_owner(bak, out.name):
            shutil.rmtree(bak)
        else:
            aside, n = out.parent / "_set_aside" / f"{out.name}-bak", 1
            while os.path.lexists(aside):
                n += 1
                aside = aside.with_name(f"{out.name}-bak-{n}")
            aside.parent.mkdir(exist_ok=True)
            bak.rename(aside)
    had_old = out.exists()
    if had_old:
        if not (out / STAGE_MARKER).exists():   # a file of that name that is not ours stays as it is
            (out / STAGE_MARKER).write_text(json.dumps({"pack": out.name, "pid": os.getpid()}), encoding="utf-8")
        out.rename(bak)
    try:
        new.rename(out)
    except BaseException:
        if had_old:
            bak.rename(out)
            recover_dir(out)
        raise
    (out / STAGE_MARKER).unlink(missing_ok=True)
    if had_old and stage_owner(bak, out.name):
        shutil.rmtree(bak, ignore_errors=True)


@contextlib.contextmanager
def target_lock(out: Path, wait=0, pause=None):
    """One importer at a time may recover, stage and swap `out`: the lock dies with its process, so a killed run leaves none behind.
    A second importer waits up to `wait` seconds (one line says so; `pause(seconds)` waits a little and is true when the run is being
    stopped), then it is refused with a message; stages of killed runs are removed once the lock is held."""
    out.parent.mkdir(parents=True, exist_ok=True)
    handle = open(out.parent / f".{out.name}.lock", "a+b")
    try:
        if os.path.getsize(handle.name) == 0:   # a locked byte must exist; reading it while another importer holds it is refused
            handle.write(b"x")
            handle.flush()
        end, said = time.monotonic() + wait, False
        while True:
            handle.seek(0)
            try:
                if os.name == "nt":
                    import msvcrt
                    msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
                else:
                    import fcntl
                    fcntl.flock(handle.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except OSError:
                if wait and not said:
                    print(f"Waiting: another import is using {out.name}", flush=True)
                    said = True
                if time.monotonic() >= end or pause(.5):
                    raise RuntimeError(f"another import is replacing {out.name}; wait for it to finish, then import again") from None
        remove_dead_stages(out)
        yield
    finally:
        handle.close()


def build(args, out: Path):
    """Build into a sibling temp dir, validate, then swap it in; on any failure `out` is untouched.
    The whole run holds the target lock: a second builder is refused, it never deletes or promotes this one's stage."""
    with target_lock(out):
        recover_dir(out)
        if out.exists() and (not out.is_dir() or (any(out.iterdir()) and not (out / "content" / "report.json").is_file())):
            sys.exit(f"refusing to replace {out}: not a bt2018 pack (no content/report.json)")
        stage = new_stage(out)
        try:
            report = _build_into(args, stage)
        except BaseException:           # includes the sys.exit() validation failures
            shutil.rmtree(stage, ignore_errors=True)
            raise
        swap_dir(stage, out)
        return report


def _build_into(args, out: Path):
    wm, bp = C.load_tables()
    from tools.bt2018_mechs import roster
    recipes = roster.recipes(Path(args.conversions))
    if args.only:
        keep = {s.strip() for s in args.only.split(",")}
        recipes = [r for r in recipes if r["family"] in keep]
    if not recipes:
        sys.exit("no recipes selected")

    install = Path(args.install)
    conv = Path(args.conversions)
    tex_src = Path(args.texture_source) if args.texture_source else install / "data" / "tgl"
    missing_ktx2 = []

    profiles, recipes_loaded = [], []
    for recipe in recipes:
        profiles.append(C.build_profile(recipe, wm, bp))
        recipes_loaded.append(recipe)

    # Explicit ordinals must be free in the target provider; string ids must be unused.
    used_ord = install_compbas_used(install)
    pack_defs = C.used_pack_equipment(profiles, wm)
    clash = [d["id"] for d in pack_defs if d["ordinal"] in used_ord]
    if clash:
        sys.exit(f"pack equipment ordinals already used in {install}: {clash}")
    stock_variants = install_variant_names(install)
    for p in profiles:
        for v in p["variants"]:
            owner = stock_variants.get(v["name"].strip().lower())
            if owner:
                sys.exit(f"{p['chassis_id']}: variant name '{v['name']}' already used by {owner} (salvage/recovery resolve by name)")
    used_sid = install_legacy_string_ids(install)
    for i, p in enumerate(profiles):
        sid = C.string_ids(p, i)
        if set(sid.values()) & used_sid:
            sys.exit(f"{p['chassis_id']}: string ids {sid} collide with installed text")

    files = {}
    stock_refs = {}
    for i, (p, recipe) in enumerate(zip(profiles, recipes_loaded)):
        stem, fam = p["stem"], p["family"]
        files[f"data/objects/{stem}.csv"] = C.emit_csv(p, recipe, i)
        files[f"data/defs/chassis/bt2018/{fam}/chassisdef.fit"] = C.emit_chassis_fit(p, recipe)
        host = recipe["mc2"]["model"]["host_ini"]
        host_path = install / "data" / "tgl" / f"{host}.ini"
        if not host_path.is_file():
            sys.exit(f"host appearance INI not found as a loose file: {host_path}")
        stock_refs[f"data/tgl/{host}.ini"] = sha256(host_path)
        files[f"data/tgl/{stem}.ini"] = C.emit_ini(p, recipe, host_path.read_text(encoding="latin-1"))

        model = recipe["mc2"]["model"]
        pack_path = model["pack_path"]
        base_pkg = C.load_json(conv / model["package_json"])
        from tools.bt2018_mechs import sockets as SK
        socket_joints = {}
        for loc_sockets in recipe["mc2"]["sockets"].values():
            for sname in loc_sockets:
                joint = base_pkg["nodes"].get(sname) or base_pkg["nodes"].get(sname.rstrip("0123456789"))
                if joint:
                    socket_joints[sname] = joint
        offsets = SK.socket_offsets(conv / model["source_glb"], socket_joints)
        points = conv / fam / "muzzles.json"
        if points.is_file():   # the game's own fire points beat the guess from the geometry
            offsets.update({f"weapon_{loc.lower()}{n if n > 1 else ''}": r["at"] for loc, rows in C.load_json(points).items()
                            for n, r in enumerate(rows, 1) if f"weapon_{loc.lower()}{n if n > 1 else ''}" in socket_joints})
        files[f"data/tgl/{pack_path}.package.json"] = json.dumps(C.emit_package_json(base_pkg, recipe, offsets), indent=2) + "\n"
        write_text(out / "content" / f"{fam}.profile.json", json.dumps(p, indent=2, sort_keys=True) + "\n")

    files["data/defs/text/en_us/bt2018_mechs.fit"] = C.emit_strings(profiles)
    for d in pack_defs:
        name = d["id"].split(":", 1)[1]
        files[f"data/defs/equipment/bt2018/{name}/equipmentdef.fit"] = C.emit_equipment_def(d)

    for rel, text in files.items():
        write_text(out / rel, text)

    # Own override states win; missing states keep the existing Atlas retarget.
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
    from bt2018_retarget_clips import pose_table, retarget_file
    from tools.bt2018_import import bake_clips as BK
    pose_rows = []
    sources = {}
    clip_manifest = {}
    assets = {}
    for p, recipe in zip(profiles, recipes_loaded):
        model = recipe["mc2"]["model"]
        dst = out / "data" / "tgl" / f"{model['pack_path']}.glb"
        dst.parent.mkdir(parents=True, exist_ok=True)
        fam = recipe["family"].lower()
        native = BK.chassis_clips(args.bundles, fam)
        sources[fam] = len(native)
        retarget_file(str(conv / model["source_glb"]), str(conv / "atlas.glb"), str(dst), own_clips=native)
        from pygltflib import GLTF2
        fallback = sorted(a.name for a in GLTF2().load(str(dst)).animations if a.name not in native)
        from tools.mw5_mechs.parity import Asset, own_speeds
        speeds, strides = own_speeds(Asset(dst))   # the clip's own ground speed and stride, for the clock
        pkg_key = f"data/tgl/{model['pack_path']}.package.json"
        files[pkg_key] = json.dumps({**json.loads(files[pkg_key]), "ownSpeeds": speeds, "ownStrides": strides}, indent=2) + "\n"
        write_text(out / pkg_key, files[pkg_key])
        clip_manifest[fam] = {"own": sorted(native), "fallback": fallback}
        print(f"[bt2018] {fam}: own={len(native)} fallback={fallback}")
        r = retarget_file.last_report
        if r:
            pose_rows.append((model['pack_path'], r['error_before'], r['error_after'], r['iterations'], r['converged'], r['blend']))
        from tools.bt2018_mechs import glb_guard
        for name, n in glb_guard.dedupe_node_names(dst).items():
            print(f"[bt2018] {dst.name}: renamed {n} duplicate node(s) '{name}' (Assimp rejects repeats)")
        for name in glb_guard.opaque_mech_materials(dst):
            print(f"[bt2018] {dst.name}: material '{name}' set OPAQUE (BLEND/MASK makes the importer look for an a_ texture)")
        assets[str(dst.relative_to(out)).replace("\\", "/")] = sha256(dst)
        for t in model["textures"]:
            dst = out / "data" / "tgl" / Path(t).name
            shutil.copyfile(conv / t, dst)
            assets[str(dst.relative_to(out)).replace("\\", "/")] = sha256(dst)
        for k in package_ktx2(C.load_json(conv / model["package_json"])):
            if not (tex_src / k).is_file():
                missing_ktx2.append(k)
                continue
            dst = out / "data" / "tgl" / k
            shutil.copyfile(tex_src / k, dst)
            assets[str(dst.relative_to(out)).replace("\\", "/")] = sha256(dst)
        # P6: icons rendered offline from the same model (generated, so hashed with the generated files).
        if not args.no_icons:
            from tools.bt2018_mechs import render_icons
            for name in render_icons.build_icons(conv / model["source_glb"], p["stem"], out / "data" / "art"):
                dst = out / "data" / "art" / name
                assets[f"data/art/{name}"] = sha256(dst)

    if missing_ktx2:      # a pack without its cooked textures draws untextured mechs: stop instead of shipping it
        sys.exit(f"{len(missing_ktx2)} cooked texture(s) not found in {tex_src} (pass --texture-source <install>/data/tgl): "
                 + ", ".join(sorted(set(missing_ktx2))[:5]) + " ...")

    mod = {
        "schema": MOD_SCHEMA,
        "id": args.mod_id,
        "name": "BattleTech 2018 Mechs (personal use)",
        "version": "0.1.0",
        "author": "generated by tools/bt2018_mechs/build_pack.py",
        "type": "assets",
        "dependencies": [],
        "capabilities": CAPABILITIES,
        "description": "First-class BT2018 chassis (" + ", ".join(p["chassis_id"] for p in profiles) + ") generated from the owner's own BattleTech files. Add-on layer: mount with MC2_MOD_DEPS=" + args.mod_id + ". Personal use, do not share.",
    }
    write_text(out / "mod.json", json.dumps(mod, indent=2) + "\n")

    report = {
        "schema": "bt2018-pack-report/1",
        "generated": {rel: hashlib.sha256(t.encode("utf-8")).hexdigest() for rel, t in sorted(files.items())},
        "assets": dict(sorted(assets.items())),
        "stock_references_unmodified": stock_refs,
        "native_clip_counts": sources,
        "clip_manifest": clip_manifest,
        "balance_profile": bp["id"],
        "weapon_map_version": wm["version"],
        "profiles": {p["chassis_id"]: {"variants": [v["name"] for v in p["variants"]], "report": p["report"]} for p in profiles},
    }
    write_text(out / "content" / "report.json", json.dumps(report, indent=2) + "\n")
    if pose_rows:                      # ready-pose self-check against each chassis' BT2018 bind
        write_text(out / "content" / "pose_table.txt", pose_table(pose_rows) + "\n")
        print(pose_table(pose_rows))
    from tools.bt2018_mechs import glb_guard
    broken = glb_guard.validate_pack_glbs(out)
    if broken:
        sys.exit("pack GLBs the engine importer would reject:\n" + "\n".join(f"  {f}: {'; '.join(b)}" for f, b in broken.items()))
    return report


def tree_hashes(root):
    return {p.relative_to(root).as_posix(): sha256(p) for p in sorted(root.rglob("*")) if p.is_file()}


def diff_trees(installed, fresh):
    """Compare the real installed bytes (mod.json included) with a fresh build: missing, extra, differing."""
    if not installed.is_dir():
        return [f"missing: installed mod {installed}"]
    a, b = tree_hashes(installed), tree_hashes(fresh)
    return ([f"missing: {r}" for r in sorted(b.keys() - a.keys())]
            + [f"extra: {r}" for r in sorted(a.keys() - b.keys())]
            + [f"differs: {r}" for r in sorted(r for r in a.keys() & b.keys() if a[r] != b[r])])


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--install", required=True)
    ap.add_argument("--conversions", default="A:/Games/mc2-opengl/MC2Conversions")
    ap.add_argument("--texture-source", default="", help="cooked .ktx2 directory (default <install>/data/tgl)")
    ap.add_argument("--mod-id", default="bt2018_mechs")
    ap.add_argument("--out", default="")
    ap.add_argument("--only", default="")
    ap.add_argument("--no-icons", action="store_true", help="skip the offline icon render (P6)")
    ap.add_argument("--bundles", required=True,
                    help="owner's BT assetbundles directory (UnityPy pinned in tools/bt2018_import/requirements.txt)")
    ap.add_argument("--check", action="store_true", help="rebuild into a temp dir and compare with the existing mod")
    args = ap.parse_args()
    out = Path(args.out) if args.out else Path(args.install) / "mods" / args.mod_id
    if args.check:
        with tempfile.TemporaryDirectory() as td:
            fresh = build(args, Path(td) / args.mod_id)
            with target_lock(out):   # a killed run may have left the installed pack as .bak
                recover_dir(out)
                diffs = diff_trees(out, Path(td) / args.mod_id)
            print("reproducible" if not diffs else "DIFFERS from the existing build")
            for d in diffs[:20]:
                print(f"  {d}")
            return 0 if not diffs else 1
    report = build(args, out)
    for rel, h in {**report["generated"], **report["assets"]}.items():
        print(f"{h[:12]}  {rel}")
    for cid, p in report["profiles"].items():
        for line in p["report"]:
            print(f"[{cid}] {line}")
    print(f"[bt2018] wrote {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
