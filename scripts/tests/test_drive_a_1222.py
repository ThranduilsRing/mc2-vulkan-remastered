"""DRIVE-A 12-22: a publish into v0.4 read about 40 GB of files after every merge: v0.4's paks, then v0.4 and the lane seed whole for the seed's refresh.
A hash is now believed while the file's full stamp (volume, inode, size, mtime, NTFS ChangeTime) is the one taken with it. Every case here either counts
what is read, or changes a file the way a size + mtime check would miss and must still find it."""
import hashlib
import importlib.util
import json
import os
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import asset_parity  # noqa: E402
import deploy_payload as dp  # noqa: E402
import pak_pin  # noqa: E402
import console_child  # noqa: E402
import seed_parity as sp  # noqa: E402
from smoke_lib import lane_pin  # noqa: E402

PAYLOAD = {"mc2.exe": b"game", "shaders/vulkan/a.spv": b"shader", "SDL3.dll": b"library", "paks/loose.mc2pak": b"seven gigabytes"}
PARITY = {"data/textures/1.txm": b"transition", "data/tgl/_aoktxtmp/ao.ktx2": b"stock ao", "system.cfg": b"options"}
ALWAYS = {"mc2.exe", "a.spv"}   # read on every run, on both sides
nt_only = pytest.mark.skipif(os.name != "nt", reason="only NTFS has a ChangeTime that a restored mtime cannot hide")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def tree(root, files):
    for rel, data in files.items():
        (root / rel).parent.mkdir(parents=True, exist_ok=True)
        (root / rel).write_bytes(data)
    return root


def hidden_change(path, data):
    """Other bytes, same size, same mtime."""
    st = path.stat()
    assert len(data) == st.st_size
    path.write_bytes(data)
    os.utime(path, ns=(st.st_atime_ns, st.st_mtime_ns))


@pytest.fixture
def trees(tmp_path, monkeypatch):
    monkeypatch.setattr(sp, "declared_assets", lambda: {})
    monkeypatch.setattr(sp, "SAMPLE", 0, raising=False)
    ref, seed = tree(tmp_path / "v04", {**PAYLOAD, **PARITY}), tree(tmp_path / "seed", {"mc2.exe": b"old!"})
    dp.write_manifest(ref, {rel: (sha(data), len(data)) for rel, data in PAYLOAD.items()}, "head")
    return ref, seed


@pytest.fixture
def reads(monkeypatch):
    seen, real = [], sp._sha
    monkeypatch.setattr(sp, "_sha", lambda p: seen.append(Path(p)) or real(p))
    return seen


def names(reads, root):
    return sorted(p.name for p in reads if root in p.parents)


@nt_only
def test_a_second_seed_refresh_reads_the_code_and_nothing_else(trees, reads):
    ref, seed = trees
    assert sp.after_v04_deploy(ref, seed, ref)
    reads.clear()
    assert sp.after_v04_deploy(ref, seed, ref)
    assert set(names(reads, ref)) == ALWAYS and set(names(reads, seed)) == ALWAYS
    assert sp.read_snapshot(seed) == {rel: sha(data) for rel, data in PARITY.items()}


@nt_only
def test_the_hashes_of_the_deploy_answer_for_v04(trees, reads):
    ref, seed = trees
    with dp.installed_digest(ref) as digest:
        for rel in PAYLOAD:
            digest(str(ref / rel))
    assert sp.after_v04_deploy(ref, seed, ref)
    assert "loose.mc2pak" not in names(reads, ref)
    assert not (ref / sp.REF_TABLE).exists()   # v0.4 is only read


@nt_only
@pytest.mark.parametrize("rel, data", [("paks/loose.mc2pak", b"seven gigabytez"), ("data/textures/1.txm", b"transitioN"), ("SDL3.dll", b"librarY"),
                                       ("mc2.exe", b"gamE")])
def test_a_changed_seed_file_is_repaired(trees, rel, data):
    ref, seed = trees
    assert sp.after_v04_deploy(ref, seed, ref)
    hidden_change(seed / rel, data)
    assert sp.after_v04_deploy(ref, seed, ref)
    assert (seed / rel).read_bytes() == {**PAYLOAD, **PARITY}[rel]


@nt_only
@pytest.mark.parametrize("rel, data", [("paks/loose.mc2pak", b"seven gigabytez"), ("SDL3.dll", b"librarY"), ("shaders/vulkan/a.spv", b"shadeR")])
def test_a_v04_file_that_is_not_its_manifests_never_reaches_the_seed(trees, capsys, rel, data):
    ref, seed = trees
    assert sp.after_v04_deploy(ref, seed, ref)
    hidden_change(ref / rel, data)
    assert not sp.after_v04_deploy(ref, seed, ref)
    assert "payload manifest mismatch" in capsys.readouterr().out and (seed / rel).read_bytes() == PAYLOAD[rel]


def test_a_torn_copy_into_the_seed_is_not_published(trees, monkeypatch, capsys):
    ref, seed = trees
    copy = sp._atomic_copy
    monkeypatch.setattr(sp, "_atomic_copy", lambda src, dst: (copy(src, dst), dst.write_bytes(b"torn") if src.name == "loose.mc2pak" else None))
    assert not sp.after_v04_deploy(ref, seed, ref)
    assert "is not v0.4's file" in capsys.readouterr().out and not (seed / ".deployed_manifest.csv").exists()


def test_a_changed_v04_option_file_is_copied(trees):
    ref, seed = trees
    assert sp.after_v04_deploy(ref, seed, ref)
    hidden_change(ref / "system.cfg", b"0ptions")
    assert sp.after_v04_deploy(ref, seed, ref)
    assert (seed / "system.cfg").read_bytes() == b"0ptions" and sp.read_snapshot(seed)["system.cfg"] == sha(b"0ptions")


def test_the_refresh_by_hand_reads_every_byte(trees, reads):
    ref, seed = trees
    assert sp.after_v04_deploy(ref, seed, ref)
    reads.clear()
    sp.refresh_seed(seed, ref)
    assert set(names(reads, ref)) >= {Path(rel).name for rel in {**PAYLOAD, **PARITY}}
    assert set(names(reads, seed)) >= {Path(rel).name for rel in {**PAYLOAD, **PARITY}}


@nt_only
def test_the_sample_finds_what_no_stamp_shows(trees, monkeypatch):
    """Bytes that rot on the disk: the row here is made to look current for changed bytes."""
    ref, seed = trees
    assert sp.after_v04_deploy(ref, seed, ref)
    hidden_change(seed / "SDL3.dll", b"librarY")
    hidden_change(seed / "data/textures/1.txm", b"transitioN")
    table = json.loads((seed / sp.SEED_TABLE).read_text())
    for rel in ("SDL3.dll", "data/textures/1.txm"):
        table[rel.casefold()]["stamp"] = sp._stamp(seed / rel)
    (seed / sp.SEED_TABLE).write_text(json.dumps(table))
    sp.require_seed(seed)   # sample of 0: the row alone is fooled
    monkeypatch.setattr(sp, "SAMPLE", 64)
    with pytest.raises(SystemExit):
        sp.require_seed(seed)


@pytest.fixture
def iso(monkeypatch):
    spec = importlib.util.spec_from_file_location("iso_drive_a", ROOT / "scripts/make-isolated-deploy.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    monkeypatch.setattr(mod, "check_space", lambda *a: None)
    monkeypatch.setattr(mod, "check_not_system_drive", lambda *a: None)
    return mod


@nt_only
def test_lane_installs_do_not_make_the_seed_be_read_again(trees, reads, iso, tmp_path):
    """Each install links the seed's stock files, which moves their ChangeTime; removing one does it again."""
    ref, seed = trees
    assert sp.after_v04_deploy(ref, seed, ref)
    assert sp._stamp(seed / "SDL3.dll") == iso.content_stamp(seed / "SDL3.dll")   # both tools must write one form
    for lane in ("one", "two"):
        reads.clear()
        assert iso.main(["--from", str(seed), "--to", str(tmp_path / lane)]) == 0
        assert names(reads, seed) == []
    linked = seed / "data/tgl/_aoktxtmp/ao.ktx2"
    assert linked.stat().st_nlink == 3
    (tmp_path / "one/data/tgl/_aoktxtmp/ao.ktx2").unlink()
    iso.restamp_seed(seed)
    sp.require_seed(seed)
    assert names(reads, seed) == []
    hidden_change(linked, b"stock aO")
    with pytest.raises(SystemExit):
        sp.require_seed(seed)


@pytest.fixture
def publish(tmp_path, monkeypatch):
    """publish(**args) runs run_deploy() into a tiny v0.4 whose pak is on its pin; returns the names of the files it read."""
    build, target = tmp_path / "build", tmp_path / "v04"
    source = tree(build, {"mc2.exe": b"game", "a.spv": b"shader", "SDL3.dll": b"library", "stock.bin": b"stock", "a.tga": b"texture a"})
    manifest = json.dumps({"units": {"paks/loose.mc2pak": {"sha256": sha(b"PAK")}}, "remove": {"data/a.tga": sha(b"texture a")}}).encode()
    paks = {"paks/loose.mc2pak": b"PAK", "paks/pack-manifest.json": manifest}
    tree(target, paks)
    pin = tmp_path / "pin.json"
    pin.write_text(json.dumps({"store": str(tmp_path / "store"), "files": {rel: {"sha256": sha(d), "size": len(d)} for rel, d in paks.items()}}))
    monkeypatch.setattr(pak_pin, "PIN_FILE", pin)
    monkeypatch.setattr(pak_pin, "ALARM_LOG", tmp_path / "alarm.jsonl")
    monkeypatch.delenv("MC2_PAK_PIN_FILE", raising=False)
    monkeypatch.delenv(pak_pin.TOKEN_ENV, raising=False)
    for name in ("seed_build_dlls", "check_exe_fresh", "check_free_space_for_payload", "check_hardlink_isolation", "ensure_engine_normal_cooks", "prepare_trees",
                 "cook_mod_visual_heights", "verdict_exe_refusal", "refresh_mc2x_compat", "backfill_pilot_portraits", "archive_symbols"):
        monkeypatch.setattr(dp, name, lambda *a, **kw: None)
    monkeypatch.setattr(dp, "IDENTITY_SAMPLE", 0)
    monkeypatch.setattr(dp, "is_v04_game_publish", lambda *a: True)
    monkeypatch.setattr(dp, "git_head", lambda *a: "head")
    monkeypatch.setattr(dp, "deploy_inputs", lambda *a: {})
    monkeypatch.setattr(dp, "require_head_exe", lambda *a: {"dirty": False, "sha": "head"})
    for name in ("check_install_complete", "magic_brain_payload", "compat_core_payload", "viewer_payload", "intentional_payload"):
        monkeypatch.setattr(dp, name, lambda *a, **kw: [])
    monkeypatch.setattr(dp, "engine_normals_current", lambda *a: True)
    monkeypatch.setattr(dp, "ensure_terrain_materials", lambda *a, **kw: {})
    items = [(str(source / src), rel, kind) for src, rel, kind in (("mc2.exe", "mc2.exe", "exe"), ("a.spv", "shaders/a.spv", "shader"),
             ("SDL3.dll", "SDL3.dll", "dll"), ("stock.bin", "data/stock.bin", "data"), ("a.tga", "data/a.tga", "data"))]
    monkeypatch.setattr(dp, "enumerate_payload", lambda *a, **kw: list(items))
    monkeypatch.setattr(asset_parity, "enforce", lambda *a, **kw: None)
    seen, real = [], dp.sha256_file
    monkeypatch.setattr(dp, "sha256_file", lambda p: seen.append(Path(p).name) or real(p))

    def run(**kw):
        args = SimpleNamespace(**{**dict(target="game", allow_new_target=False, allow_stale_exe=False, build64_root=None, classic_assets=False, skip_kit=False,
                               require_clean=False, full_verify=False, allow_stale_pdb=True, preserve=[], no_asset_sync=False, no_pack=False,
                               no_example_mods=True, verdict=None), **kw})
        seen.clear()
        (target / dp.REUSE_NAME).unlink(missing_ok=True)   # a merge that changed a script: no reuse
        dp.run_deploy(args, str(tmp_path), str(build), str(target), "mc2.exe", "mc2.pdb")
        return set(seen)
    run.target, run.build = target, build
    return run


@nt_only
def test_a_publish_into_v04_reads_the_code_but_not_the_paks_again(publish):
    assert "loose.mc2pak" in publish()   # no receipt yet
    second = publish()
    assert {"mc2.exe", "a.spv", "SDL3.dll"} <= second
    assert not {"loose.mc2pak", "stock.bin", "a.tga"} & second


@nt_only
def test_a_publish_leaves_v04_the_same_with_and_without_receipts(publish):
    def state():
        return ({p.relative_to(publish.target).as_posix(): p.read_bytes() for p in publish.target.rglob("*") if p.is_file() and not p.name.startswith(".")},
                {rel: row[0] for rel, row in dp.read_manifest(publish.target).items()})
    publish(full_verify=True)
    whole = state()
    publish()
    assert state() == whole and "data/a.tga" not in whole[0]


@nt_only
@pytest.mark.parametrize("rel, data", [("SDL3.dll", b"librarY"), ("data/stock.bin", b"stocK"), ("shaders/a.spv", b"shadeR"), ("mc2.exe", b"gamE")])
def test_a_publish_repairs_a_changed_file_of_v04(publish, rel, data):
    publish()
    before = (publish.target / rel).read_bytes()
    hidden_change(publish.target / rel, data)
    publish()
    assert (publish.target / rel).read_bytes() == before


@nt_only
def test_a_changed_pak_of_v04_is_read_and_reported_and_never_written(publish, capsys):
    publish()
    hidden_change(publish.target / "paks/loose.mc2pak", b"PAX")
    assert "loose.mc2pak" in publish()
    assert "differs from its pin" in capsys.readouterr().out and (publish.target / "paks/loose.mc2pak").read_bytes() == b"PAX"


@nt_only
def test_a_full_check_leaves_out_what_the_pinned_pak_holds(publish):
    """It reads the pak whole first, and only then takes its word for the loose file."""
    assert "loose.mc2pak" in publish(full_verify=True)
    assert not (publish.target / "data/a.tga").exists() and "data/a.tga" not in dp.read_manifest(publish.target)


def test_an_interrupted_or_full_publish_reads_everything(publish):
    publish()
    assert {"loose.mc2pak", "stock.bin", "mc2.exe"} <= publish(full_verify=True)


def test_every_phase_names_what_it_read(publish, capsys):
    publish()
    assert " GB read" in capsys.readouterr().out


@pytest.mark.parametrize("env, argv, low", [({}, ["deploy_payload.py"], True), ({"MC2_BOX_MERGE": "1"}, ["deploy_payload.py"], False),
                                            ({"MC2_IN_GATE": "1"}, ["deploy_payload.py"], False), ({"MC2_MERGE_PRIORITY": "1"}, ["deploy_payload.py"], False),
                                            ({}, ["merge_run.py"], False)])
def test_only_a_lanes_deploy_gives_way_on_the_disk(monkeypatch, env, argv, low):
    monkeypatch.setattr(sys, "argv", argv)
    seen = []
    assert lane_pin.lowest_disk(env, seen.append) is low and seen == ([0] if low else [])


def test_the_deploy_into_v04_keeps_its_disk_priority(tmp_path, monkeypatch):
    asked = []
    monkeypatch.setattr(lane_pin, "lowest_disk", lambda: asked.append(1))
    monkeypatch.setattr(dp, "verify_only", lambda *a: 0)
    for v04 in (True, False):
        monkeypatch.setattr(dp, "is_v04_game_publish", lambda *a: v04)
        monkeypatch.setattr(sys, "argv", ["deploy_payload.py", str(tmp_path), "--verify-only"])
        with pytest.raises(SystemExit):
            dp.main()
        assert asked == ([] if v04 else [1])


@nt_only
def test_a_lock_that_merges_want_lifts_the_disk_priority(monkeypatch):
    disk = [console_child.DISK_VERY_LOW]
    monkeypatch.setattr(console_child, "own_disk", lambda: disk[-1])
    monkeypatch.setattr(console_child, "set_own_disk", disk.append)
    with console_child.hold_priority():
        with console_child.hold_priority():
            assert disk[-1] == console_child.DISK_NORMAL
    assert disk == [0, 2, 0]
    disk[:] = [console_child.DISK_NORMAL]
    with console_child.hold_priority():
        pass
    assert disk == [2]


@nt_only
def test_the_disk_priority_is_really_set_and_children_inherit_it():
    code = ("import subprocess, sys, psutil; sys.path.insert(0, 'scripts'); import console_child as c; c.set_own_disk(c.DISK_VERY_LOW); "
            "print(c.own_disk(), int(psutil.Process().ionice()), flush=True); "
            "subprocess.run([sys.executable, '-c', 'import psutil; print(int(psutil.Process().ionice()))'], **c.child_kwargs(redirected=True)); "
            "c.set_own_disk(c.DISK_NORMAL); print(c.own_disk())")
    r = console_child.run_console(subprocess.run, [sys.executable, "-c", code], cwd=ROOT, capture_output=True, text=True, timeout=120)
    assert r.stdout.split() == ["0", "0", "0", "2"], r.stdout + r.stderr


def test_a_declared_asset_that_the_pak_step_retired_ends_no_deploy(tmp_path):
    """862-mc1-r11 (ba01bc89): the first deploy after a pak change wrote everything and then died. The declared asset's source was the install's own loose
    file, and the pak step had just removed it."""
    target = tree(tmp_path / "install", {"mc2.exe": b"game"})
    source = tree(tmp_path / "src", {"data/a.tga": b"asset"}) / "data/a.tga"
    dp.write_manifest(target, {}, "head")
    gone = target / "data/tgl/128/a_cp_broadleaf-maple_0.tga"
    dp.record_deploy_inputs(target, {}, {}, [(str(source), "data/a.tga", "data"), (gone, "data/tgl/128/a_cp_broadleaf-maple_0.tga", "intentional")])
    assert list(json.loads((target / dp.REUSE_NAME).read_text())["sources"]) == [str(source)]
    with pytest.raises(FileNotFoundError):      # any other source that is gone is still an error
        dp.record_deploy_inputs(target, {}, {}, [(tmp_path / "src/data/b.tga", "data/b.tga", "data")])
    with pytest.raises(FileNotFoundError):      # and so is a file that the manifest names
        dp.record_deploy_inputs(target, {}, {"data/b.tga": ("0" * 64, 1)}, [(target / "data/b.tga", "data/b.tga", "intentional")])
