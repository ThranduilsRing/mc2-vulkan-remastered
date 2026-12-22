"""12-22 (owner 09:21): new lane installs live on D: beside their own lean seed, so they are still hardlinks and drive A: loses their traffic. Exactly
D:/mc2-seed is allowed; every other refusal stays, the clean-up covers the folder from its first day, and the merge's installs stay on A:."""
import importlib.util
import json
import os
import subprocess
import sys
import time
from pathlib import Path
from types import SimpleNamespace

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools"), str(Path(__file__).parent)]
import console_child  # noqa: E402
import deploy_payload as dp  # noqa: E402
import kit_payload as kit  # noqa: E402
import lane_slot  # noqa: E402
import pc_run  # noqa: E402
import seed_parity as sp  # noqa: E402
import seed_restamp  # noqa: E402
from smoke_lib import host_os, paths  # noqa: E402
from test_drive_a_1222 import PARITY, PAYLOAD as V04_PAYLOAD, hidden_change, sha, tree  # noqa: E402

PAYLOAD = {**V04_PAYLOAD, "mods/core_unlocks/mod.json": b"mod"}     # the real manifest names 993 files under mods/
nt_only = pytest.mark.skipif(os.name != "nt", reason="hardlinks and ChangeTime as on the lanes' drives")
GB = 2**30


def ready(seed):
    return tree(seed, {".deployed_manifest.csv": b"m", ".parity-snapshot.json": b"{}"})


def slashes(path):
    return str(path).replace("\\", "/")


@pytest.fixture
def homes(tmp_path, monkeypatch):
    """The two seeds: `a` (the merge's) and `d` (the lanes')."""
    a, d = tmp_path / "a/mc2-seed/_lean-seed", tmp_path / "d/mc2-seed/_lean-seed"
    monkeypatch.setattr(paths, "LEAN_SEED_ROOT", slashes(a))
    monkeypatch.setattr(paths, "LANE_SEED_ROOT", slashes(d))
    return a, d


def test_new_installs_go_beside_the_lane_seed_once_it_is_complete_and_has_room(homes):
    a, d = homes
    assert paths.lane_home(500 * GB) == slashes(a.parent)          # no second seed yet
    tree(d, {".deployed_manifest.csv": b"m"})
    assert paths.lane_home(500 * GB) == slashes(a.parent)          # half made
    ready(d)
    assert paths.lane_home(500 * GB) == slashes(d.parent)
    assert paths.lane_home(40 * GB) == slashes(a.parent)           # the drive keeps its 30 GB


def test_only_the_lane_seeds_own_folder_links_from_it(homes):
    a, d = homes
    assert paths.seed_near(d.parent / "x") == slashes(a)
    ready(d)
    assert paths.seed_near(d.parent / "x") == slashes(d)
    for other in (d.parent, d.parent.parent / "mc2-other/x", d.parent.parent / "mc2-seed-2/x", d.parent / "../x", a.parent / "x"):
        assert paths.seed_near(other) == slashes(a)


def test_a_fresh_interpreter_knows_both_folders(tmp_path):
    seed = ready(tmp_path / "mc2-seed/_lean-seed")
    env = {k: v for k, v in os.environ.items() if k not in ("MC2_LEAN_SEED", "MC2_LANE_INSTALL_ROOT")} | {"MC2_LANE_SEED": str(seed)}
    code = ("import sys; sys.path[:0] = sys.argv[1:]; from smoke_lib import paths as p; import lane_slot, pc_run, deploy_payload as d; import json;"
            "print(json.dumps([p.LANE_INSTALL_ROOTS, lane_slot.install_roots(), d.install_roots(), pc_run.lane_install_root().as_posix()]))")
    done = subprocess.run([sys.executable, "-c", code, str(ROOT / "scripts"), str(ROOT / "tools")], env=env, capture_output=True, text=True, check=True,
                          **console_child.child_kwargs(redirected=True))
    known, cleaned, deployed, new = json.loads(done.stdout.splitlines()[-1])
    assert set(known) == {slashes(seed.parent), "A:/mc2-seed"} and set(known) <= set(cleaned) and set(known) <= set(deployed) and new == known[0]


def test_the_deploy_allows_exactly_the_lane_folder_on_d():
    for lane_root in ("D:/mc2-seed", "A:/mc2-seed"):
        why = dp.misplaced_new_install("D:/mc2-installs/lane-x", "D:/mc2-installs", lane_root)
        assert why and why.startswith("SKIP:") and f"{lane_root}/lane-x" in why
        assert dp.misplaced_new_install(f"{lane_root}/lane-x", "D:/mc2-installs", lane_root) is None
        assert dp.misplaced_new_install("D:/mc2-installs/merge-gate", "D:/mc2-installs", lane_root) is None


def test_games_from_the_lane_folder_are_lane_games_and_never_the_owners():
    assert host_os.is_lane_image("D:\\mc2-seed\\pc-lane-03\\mc2.exe")
    assert not host_os.is_lane_image("D:/mc2-seed/owner-test-look/mc2.exe")


def test_a_lane_keeps_the_install_it_has(tmp_path, monkeypatch):
    old, new = tmp_path / "a", tmp_path / "d"
    monkeypatch.setattr(pc_run, "LANE_INSTALL_ROOTS", (str(new), str(old)))
    monkeypatch.setattr(pc_run, "lane_install_root", lambda: new)
    assert pc_run.lane_install("lane-x") == new / "lane-x"
    ready(old / "lane-x"), ready(old / "wt-pool-11")
    assert pc_run.lane_install("lane-x") == old / "lane-x"
    assert pc_run.lane_install("wt-pool-11") == new / "wt-pool-11"    # a pool's install is only a warm start: it moves
    ready(new / "lane-x")
    assert pc_run.lane_install("lane-x") == new / "lane-x"


@pytest.fixture
def cleaned(tmp_path, monkeypatch):
    old, new = tmp_path / "a", tmp_path / "d"
    monkeypatch.setattr(lane_slot, "INSTALLS", slashes(tmp_path / "legacy"))
    monkeypatch.setattr(lane_slot, "LANE_INSTALLS", slashes(new))
    monkeypatch.setattr(lane_slot, "LANE_INSTALL_ROOT", slashes(new))
    monkeypatch.setattr(lane_slot, "LANE_INSTALL_ROOTS", (slashes(new), slashes(old)))
    monkeypatch.setattr(lane_slot, "SCRATCH", slashes(tmp_path / "scratch"))
    monkeypatch.setattr(lane_slot, "scratches", lambda: ())
    monkeypatch.setattr(lane_slot, "CRASH_ARCHIVE", str(tmp_path / "crash"))
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", [])
    monkeypatch.setattr(lane_slot, "running_lane_branches", lambda *a: set())
    monkeypatch.setattr(lane_slot, "git", lambda *a, **k: (0, "", ""))
    monkeypatch.setattr(lane_slot, "integration", lambda: "origin/main")
    monkeypatch.setattr(lane_slot, "gc_floor", lambda root: 30)
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=200 * GB))
    monkeypatch.setattr(seed_restamp, "restamp", lambda *a, **k: 0)

    def install(root, name, hours):
        path = tree(root / name, {"mc2.exe": b"x", "data/a.bin": b"y"})
        then = time.time() - hours * 3600
        for p in [*path.rglob("*"), path]:
            os.utime(p, (then, then))
        return path
    return old, new, install


def test_the_clean_up_covers_the_new_folder_and_the_old_one(cleaned):
    old, new, install = cleaned
    gone = [install(new, "lane-done", 7), install(old, "lane-old", 7), install(old, "pc-lane-08", 7)]   # nobody reuses a slot install on the old drive
    stay = [install(new, "lane-young", 1), install(new, "_lean-seed", 99), install(new, "_cook-blobs", 99), install(new, "pc-lane-03", 7),
            install(new, "owner-test-look", 99), install(old, "merge-standing", 99)]
    lane_slot._gc([], 6, inventory=[])
    assert [p.name for p in gone if p.exists()] == [] and [p.name for p in stay if not p.exists()] == []


def test_a_held_slots_install_is_kept_on_both_drives(cleaned, monkeypatch):
    old, new, install = cleaned
    monkeypatch.setattr(lane_slot, "SLOT_PATHS", ["A:/Games/mc2-slot03"])
    monkeypatch.setattr(lane_slot, "slot_install", lambda p: slashes(new / "pc-lane-03"))
    keep = install(old, "pc-lane-03", 99)
    lane_slot._gc([{"worktree": "A:/Games/mc2-slot03", "name": "x"}], 6, inventory=[])
    assert keep.exists()


def test_the_end_of_a_lane_removes_its_install_from_the_new_folder(cleaned, monkeypatch):
    _, new, install = cleaned
    stamped = []
    monkeypatch.setattr(seed_restamp, "restamp", lambda *a, **k: stamped.append(1))
    path = install(new, "lane-x", 0)
    assert lane_slot.reap_branch_installs("claude/lane-x", inventory=[]) == [slashes(path)] and not path.exists()
    assert stamped   # the seed's files lost a link: without this the next install reads the whole seed


def test_only_the_seeds_an_install_linked_from_are_stamped_again(homes, monkeypatch):
    a, d = homes
    ready(a), ready(d)
    monkeypatch.delenv("PYTEST_CURRENT_TEST")
    monkeypatch.delenv("MC2_LEAN_SEED", raising=False)
    seen = []
    monkeypatch.setattr(seed_restamp.importlib.util, "module_from_spec", lambda spec: SimpleNamespace(restamp_seed=lambda s: seen.append(s) or 1))
    monkeypatch.setattr(seed_restamp.importlib.util, "spec_from_file_location", lambda *args: SimpleNamespace(loader=SimpleNamespace(exec_module=lambda m: None)))
    seed_restamp.restamp(gone=a.parent / "merge-standing-sim")
    assert seen == [a]
    seed_restamp.restamp(gone=d.parent / "lane-x")
    seed_restamp.restamp()
    assert seen == [a, d, a, d]
    monkeypatch.setenv("PYTEST_CURRENT_TEST", "x")
    assert seed_restamp.restamp() == -1 and len(seen) == 4      # a test never reaches the live seeds


@pytest.fixture
def iso(monkeypatch, homes):
    spec = importlib.util.spec_from_file_location("iso_lane_seed", ROOT / "scripts/make-isolated-deploy.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    a, d = homes
    monkeypatch.setattr(mod, "LEAN_SEED_ROOT", str(a))
    monkeypatch.setattr(mod, "LANE_SEED_ROOT", str(d))
    monkeypatch.setattr(mod, "check_space", lambda *args: None)
    monkeypatch.setattr(mod, "check_not_system_drive", lambda *args: None)
    monkeypatch.setattr(sp, "declared_assets", lambda: {})
    ref = tree(a.parent.parent / "v04", {**PAYLOAD, **PARITY})
    dp.write_manifest(ref, {rel: (sha(data), len(data)) for rel, data in PAYLOAD.items()}, "head")
    tree(a, {"mc2.exe": b"old!", "data/missions/m.fit": b"stock", "stock.fst": b"archive", "options.cfg": b"player", "cache/x.bin": b"warm", "a.log": b"log"})
    assert sp.after_v04_deploy(ref, a, ref)
    mod.ref = ref
    return mod


@nt_only
def test_the_second_seed_is_a_verified_copy_and_installs_link_from_it(iso, homes, tmp_path):
    a, d = homes
    assert iso.main(["--copy-seed", "--from", str(a), "--to", str(d)]) == 0
    held = {p.relative_to(d).as_posix(): p.read_bytes() for p in d.rglob("*") if p.is_file() and not p.name.startswith(".")}
    assert held == {**PAYLOAD, **PARITY, "data/missions/m.fit": b"stock", "stock.fst": b"archive"}      # no player state, no caches, no logs
    assert (d / "SDL3.dll").stat().st_nlink == 1 and not list(d.rglob("*.seed-copy"))
    lane = d.parent / "lane-x"
    assert iso.main(["--from", str(a), "--to", str(lane)]) == 0                                     # the name every brief uses
    assert (lane / "stock.fst").stat().st_ino == (d / "stock.fst").stat().st_ino
    other = tmp_path / "a/mc2-seed/lane-y"
    assert iso.main(["--from", str(d), "--to", str(other)]) == 0
    assert (other / "stock.fst").stat().st_ino == (a / "stock.fst").stat().st_ino


@nt_only
def test_the_first_install_reads_only_the_code_of_the_new_seed(iso, homes, monkeypatch):
    a, d = homes
    monkeypatch.setattr(sp, "SAMPLE", 0)
    iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    seen, real, real_sp = [], iso.file_sha, sp._sha
    monkeypatch.setattr(iso, "file_sha", lambda p: seen.append(Path(p)) or real(p))
    monkeypatch.setattr(sp, "_sha", lambda p: seen.append(Path(p)) or real_sp(p))
    iso.main(["--from", str(d), "--to", str(d.parent / "lane-x")])
    assert {p.name for p in seen if d in p.parents} <= {"mc2.exe", "a.spv", ".deployed_manifest.csv"}


@nt_only
@pytest.mark.parametrize("rel, data", [("paks/loose.mc2pak", b"seven gigabytez"), ("data/textures/1.txm", b"transitioN")])
def test_a_damaged_file_is_never_copied_into_a_usable_seed(iso, homes, rel, data):
    a, d = homes
    for table in (sp.SEED_TABLE, ".lane-seed-verification.json"):
        (a / table).unlink(missing_ok=True)
    hidden_change(a / rel, data)
    with pytest.raises(SystemExit):
        iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    assert not paths.seed_complete(d)


@nt_only
def test_a_stopped_copy_goes_on_and_is_not_used_meanwhile(iso, homes, monkeypatch):
    a, d = homes
    real = iso.shutil.copystat

    def stop(src, dst):
        if Path(src).name == "stock.fst":
            raise OSError("stopped")
        real(src, dst)
    monkeypatch.setattr(iso.shutil, "copystat", stop)
    with pytest.raises(OSError):
        iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    assert not paths.seed_complete(d) and paths.lane_home(500 * GB) == slashes(a.parent)
    monkeypatch.setattr(iso.shutil, "copystat", real)
    assert iso.main(["--copy-seed", "--from", str(a), "--to", str(d)]) == 0
    assert paths.seed_complete(d) and (d / "stock.fst").read_bytes() == b"archive"


def test_the_seed_copy_writes_nowhere_else(iso, homes, tmp_path):
    a, _ = homes
    for target in (tmp_path / "elsewhere", a):
        with pytest.raises(SystemExit):
            iso.main(["--copy-seed", "--from", str(a), "--to", str(target)])
    assert not (tmp_path / "elsewhere").exists()


@nt_only
def test_a_deploy_into_v04_refreshes_both_seeds(iso, homes, monkeypatch):
    a, d = homes
    iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    monkeypatch.setattr(sp, "LEAN_SEED_ROOT", str(a))
    monkeypatch.setattr(sp, "LANE_SEED_ROOT", str(d))
    files = {**PAYLOAD, "SDL3.dll": b"library 2"}
    tree(iso.ref, files)
    dp.write_manifest(iso.ref, {rel: (sha(data), len(data)) for rel, data in files.items()}, "head 2")
    assert sp.after_v04_deploy(iso.ref, ref=iso.ref)
    assert [(s / "SDL3.dll").read_bytes() for s in (a, d)] == [b"library 2"] * 2
    sp.require_seed(d)


@pytest.fixture
def other_drive(tmp_path, monkeypatch):
    """A cook cache whose files cannot be linked into the lanes' folder, as from A: to D:."""
    cache, lanes = tmp_path / "a/cook", tmp_path / "d/mc2-seed"
    real = os.link

    def link(src, dst):
        if (tmp_path / "a") in Path(src).parents and (tmp_path / "d") in Path(dst).parents:
            raise OSError(17, "different drive")
        real(src, dst)
    monkeypatch.setattr(os, "link", link)
    monkeypatch.setattr(paths, "LANE_INSTALL_ROOTS", (slashes(lanes),))
    recipe = tree(cache, {"r.mci": b"recipe"}) / "r.mci"
    return recipe, lanes, kit.InodeSums(tmp_path / "sums.json")


def test_installs_on_the_other_drive_share_one_copy_of_each_cook_recipe(other_drive):
    recipe, lanes, sums = other_drive
    out = [lanes / lane / "cache/r.mci" for lane in ("one", "two")]
    for dst in out:
        dst.parent.mkdir(parents=True)
        store = kit.near_blobs(dst.parent)
        kit._link_or_copy(recipe, dst, lambda: kit._near_copy(recipe, sha(b"recipe"), store, sums))
    assert [p.read_bytes() for p in out] == [b"recipe"] * 2
    assert out[0].stat().st_ino == out[1].stat().st_ino and out[0].stat().st_nlink == 3
    assert kit.near_blobs(recipe.parent) is None      # an install beside the cache links from the cache
    blob = store / f"{sha(b'recipe')}.mci"
    late = time.time() + 2 * kit.NEAR_BLOB_KEEP_S
    kit.prune_near_blobs(store, late)
    assert blob.exists()                              # still linked
    for p in out:
        p.unlink()
    kit.prune_near_blobs(store)
    assert blob.exists()                              # young
    kit.prune_near_blobs(store, late)
    assert not blob.exists()


def test_a_damaged_recipe_copy_is_made_again(other_drive):
    recipe, lanes, sums = other_drive
    store = lanes / kit.NEAR_BLOBS
    tree(store, {f"{sha(b'recipe')}.mci": b"rotten"})
    assert kit._near_copy(recipe, sha(b"recipe"), store, sums).read_bytes() == b"recipe"
    recipe.write_bytes(b"wrong!")
    with pytest.raises(OSError):
        kit._near_copy(recipe, sha(b"other"), store, sums)
    assert sorted(p.name for p in store.iterdir()) == [f"{sha(b'recipe')}.mci"]
