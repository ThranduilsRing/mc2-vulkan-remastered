"""DISK-CHURN 12-22: a new lane install links what it shares with the seed, a full check copies nothing that is equal, the compat packs are built once per
drive. And the other half: a write into any of these files must stay in the install that wrote it."""
import hashlib
import json
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).parent)]
import deploy_payload as dp  # noqa: E402
from test_isolated_deploy import lean_fixture, lean_tool  # noqa: E402

TGA, SAME, STAMP = "data/textures/mat1_normal.tga", "data/textures/256Overlays/b.jpg", "data/tgl/128/a.tga.cookstamp"
OLD = "data/textures/51844867.00000299.txm"
WRITTEN = ("data/textures/5.6.r64.m1.ab.txm", "data/textures/mc2_01.lst", "data/textures/mat1_normal.ktx2", "data/textures/engine_normals.cookver")
ART = (TGA, SAME, STAMP, OLD, *WRITTEN)


RUN = subprocess.run


def sha(data):
    return hashlib.sha256(data).hexdigest()


@pytest.fixture
def homes(tmp_path, monkeypatch):
    """(iso, seed, make(name) -> a new install): the seed's textures are in its own check, not in its manifest, as in the real one."""
    monkeypatch.setenv("MC2_SEED_PARITY_REF", str(tmp_path / "no-v04"))
    monkeypatch.setenv("MC2_ISO_ALLOW_SYSTEM_DRIVE", "1")
    iso, seed = lean_tool(), tmp_path / "seed"
    lean_fixture(seed)
    for rel in ART:
        (seed / rel).parent.mkdir(parents=True, exist_ok=True)
        (seed / rel).write_bytes(rel.encode())
    monkeypatch.setattr(iso, "check_space", lambda *a: None)
    monkeypatch.setattr(iso.seed_parity, "require_seed", lambda s: (seed / iso.seed_parity.SEED_TABLE).write_text(json.dumps(
        {r: {"stamp": iso.content_stamp(seed / r), "sha256": sha(r.encode())} for r in ART})))

    def make(name):
        assert iso.main(["--from", str(seed), "--to", str(tmp_path / name)]) == 0
        return tmp_path / name
    return iso, seed, make


def deploy(items, lane, monkeypatch, full=False):
    monkeypatch.setattr(dp, "ensure_terrain_materials", lambda *a, **k: {})
    monkeypatch.setattr(dp, "ensure_engine_normal_cooks", lambda *a: None)
    monkeypatch.setattr(dp, "retire_unowned", lambda *a, **k: None)
    verified = dp.prepare_seed_delta(items, str(lane), full)
    dp.check_hardlink_isolation([i for i in items if i[1] not in verified], str(lane))
    return dp.deploy(items, str(lane), False, verified=verified, full_verify=full)


def test_a_full_check_reads_everything_and_writes_only_what_differs(homes, tmp_path, monkeypatch):
    _, seed, make = homes
    lane = make("lane")
    same, bad = "bin/runtime.dll", "shaders_vk/a.spv"
    source = tmp_path / "source"
    source.write_bytes(b"fixture")
    os.unlink(lane / bad)
    (lane / bad).write_bytes(b"torn")          # what a stopped deploy left
    copied, real = [], dp.shutil.copyfile
    monkeypatch.setattr(dp.shutil, "copyfile", lambda a, b, **k: copied.append(b) or real(a, b, **k))
    monkeypatch.setattr(dp.shutil, "copy2", lambda *a, **k: pytest.fail("an equal shared file was copied"))
    rows = deploy([(str(source), same, "support"), (str(source), bad, "support")], lane, monkeypatch, full=True)
    assert len(copied) == 1 and rows[bad][0] == sha(b"fixture")
    assert (lane / same).samefile(seed / same) and (lane / bad).read_bytes() == b"fixture"


def test_a_full_check_does_not_believe_a_stamp(homes, tmp_path, monkeypatch):
    """Bytes that changed with every stamp in order (a drive that rots) are found by the full check."""
    iso, seed, make = homes
    lane = make("lane")
    rel, source = "bin/runtime.dll", tmp_path / "source"
    source.write_bytes(b"fixture")
    (lane / rel).write_bytes(b"rotten!")
    receipt = json.loads((lane / ".lane-seed.json").read_text())
    receipt["shared"][rel]["stamp"] = iso.content_stamp(lane / rel)
    (lane / ".lane-seed.json").write_text(json.dumps(receipt))
    deploy([(str(source), rel, "support")], lane, monkeypatch, full=True)
    assert (lane / rel).read_bytes() == b"fixture" and not (lane / rel).samefile(seed / rel)


def test_cook_stamps_are_links(homes):
    _, seed, make = homes
    lane = make("lane")
    assert (lane / STAMP).samefile(seed / STAMP)


def test_tiles_of_old_builds_stay_out_of_a_new_install(homes):
    import asset_parity
    import seed_parity
    _, seed, make = homes
    lane = make("lane")
    assert not (lane / OLD).exists() and (seed / OLD).is_file() and (lane / WRITTEN[0]).is_file()
    for rel, out in ((OLD, True), (WRITTEN[0], False)):
        assert asset_parity.is_excluded(rel) is out and seed_parity.is_parity(rel) is not out   # else the parity check puts them back


@pytest.fixture
def new_folder(tmp_path, monkeypatch):
    """(roots, ran): a finished lean seed beside the new install; `ran` are the programs started."""
    seed = tmp_path / "installs/_lean-seed"
    seed.mkdir(parents=True)
    (seed / ".deployed_manifest.csv").write_text("m")
    (seed / ".parity-snapshot.json").write_text("{}")
    ran = []
    monkeypatch.setattr(dp, "lean_seed_for", lambda t: str(seed))
    monkeypatch.setattr(dp, "install_roots", lambda: (str(tmp_path / "installs"),))
    monkeypatch.setattr(dp.subprocess, "run", lambda cmd, **k: ran.append(cmd) or type("R", (), {"returncode": k.pop("rc", 0)}))
    return seed, seed.parent, ran


def test_a_deploy_to_a_new_folder_links_the_seed(new_folder):
    seed, installs, ran = new_folder
    assert dp.link_install(str(seed), str(installs / "lane")) is True
    assert [c[2:] for c in ran] == [["--from", str(seed), "--to", str(installs / "lane")]]


@pytest.mark.parametrize("why", ["half made", "asked"])
def test_when_the_seed_is_copied(new_folder, monkeypatch, why):
    seed, installs, ran = new_folder
    if why == "half made":
        (seed / ".parity-snapshot.json").unlink()
    else:
        monkeypatch.setenv("MC2_BOOTSTRAP_COPY", "1")
    assert dp.link_install(str(seed), str(installs / "lane")) is False and ran == []


def test_an_install_that_somebody_names_arrives_with_its_own_options_and_mods(new_folder, monkeypatch):
    """Tip review 1098: the new install got the lean seed instead. Run through main(), judged by the files."""
    seed, installs, ran = new_folder
    named = installs / "server"
    files = {"assets/a.txt": "a", "prefs.cfg": "its own", "mods/custom/data/x.fit": "x", "data/m.fit": "m", "art.fst": "f"}
    for root, rows in ((seed, {**files, "prefs.cfg": "of the seed"}), (named, files)):
        for rel, text in rows.items():
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            (root / rel).write_text(text)
    for rel in ("data/m.fit", "art.fst"):   # what a lane install shares with the seed; assets/a.txt only has the same bytes
        (named / rel).unlink()
        os.link(seed / rel, named / rel)
    (named / dp.MANIFEST_NAME).write_text("manifest_version,v1,,,,\nrelpath,sha256,bytes,src_commit,timestamp,mtime_ns,dest_mtime_ns\n"
                                          + "".join(f"{r},{sha(t.encode())},{len(t)},c,t,0,0\n" for r, t in files.items()))

    class Made(Exception):
        pass

    def stop(*a, **k):
        raise Made
    real = dp.bootstrap_install
    monkeypatch.setattr(dp, "bootstrap_install", lambda *a: (real(*a), stop()))
    monkeypatch.setattr(dp, "require_lane_base", lambda base: None)
    monkeypatch.setattr(sys, "argv", ["deploy_payload.py", str(installs / "client"), "--allow-new-target", "--bootstrap-from", str(named)])
    with pytest.raises(Made):
        dp.main()
    copied = installs / "copied"
    monkeypatch.setenv("MC2_BOOTSTRAP_COPY", "1")
    real(str(named), str(copied), "mc2", "mc2.pdb")
    listing = lambda root: {p.relative_to(root).as_posix(): sha(p.read_bytes()) for p in root.rglob("*") if p.is_file()}
    got = listing(installs / "client")
    assert got == listing(copied) and ran == []
    assert got["prefs.cfg"] == sha(b"its own") and got["mods/custom/data/x.fit"] == sha(b"x")
    assert {r for r in got if (installs / "client" / r).stat().st_nlink > 1} == {"data/m.fit", "art.fst"}
    assert all(p.stat().st_nlink == 1 for p in copied.rglob("*") if p.is_file())


def test_a_failed_link_install_never_falls_back_to_the_copy(new_folder, monkeypatch):
    seed, installs, _ = new_folder
    monkeypatch.setattr(dp.subprocess, "run", lambda cmd, **k: type("R", (), {"returncode": 5}))
    with pytest.raises(SystemExit):
        dp.link_install(str(seed), str(installs / "lane"))


# ------------------------------------------------------------------------------------------------ the compat packs
PACK = ("data/tgl/a.agl", "data/tgl/b.agl", "data/tgl/b.ase", "data/m.fit")


def pack(out):
    for mod in ("compat-core", "mc2x-compat", "mco-compat"):
        (out / mod / "data").mkdir(parents=True)
        (out / mod / "data/tgl").mkdir()
        for rel in PACK:
            (out / mod / rel).write_bytes(mod.encode())


def builder():
    built = []
    return built, lambda out: built.append(out) or pack(out)


def ship(store, lane, monkeypatch):
    lane.mkdir(exist_ok=True)
    return deploy(dp.compat_core_items(store, lane), lane, monkeypatch)


def test_the_compat_packs_are_built_once_and_linked(tmp_path, monkeypatch):
    (built, build), root = builder(), tmp_path / dp.COMPAT_STORE
    store = dp.compat_store(root, "k1", build)
    assert dp.compat_store(root, "k1", build) == store and len(built) == 1
    one, two, rel = tmp_path / "one", tmp_path / "two", "mods/compat-core/data/tgl/a.agl"
    rows = ship(store, one, monkeypatch)
    ship(store, two, monkeypatch)
    assert rows[rel][0] == sha(b"compat-core")
    assert (one / rel).samefile(store / "compat-core/data/tgl/a.agl") and (two / rel).samefile(one / rel)
    assert sorted(p.name for p in root.iterdir()) == ["k1", "locks"]
    for private in PACK[1:]:          # the game or the editor may write these in place
        assert (one / "mods/compat-core" / private).stat().st_nlink == 1, private


def test_a_write_through_a_compat_link_never_reaches_the_next_install(tmp_path, monkeypatch):
    (built, build), root = builder(), tmp_path / dp.COMPAT_STORE
    lane, rel = tmp_path / "one", "mods/compat-core/data/tgl/a.agl"
    ship(dp.compat_store(root, "k1", build), lane, monkeypatch)
    (lane / rel).write_bytes(b"changed in place")
    store = dp.compat_store(root, "k1", build)
    assert len(built) == 2 and (store / "compat-core/data/tgl/a.agl").read_bytes() == b"compat-core"
    assert dp.compat_store(root, "k1", build) == store and len(built) == 2
    assert sorted(p.name for p in root.iterdir()) == ["k1", "k1-1", "locks"]   # another deploy may be reading the changed one: it goes by age


def test_a_store_in_use_is_not_cleaned_up_by_another_deploy(tmp_path, monkeypatch):
    """Two deploys at once, one of them with a build that nobody used for days: its look, its mark "used" and the other's clean-up never mix."""
    (built, build), root = builder(), tmp_path / dp.COMPAT_STORE
    old = dp.compat_store(root, "old", build)
    gone = dp.compat_store(root, "gone", build)
    past = time.time() - dp.COMPAT_KEEP_S - 60
    os.utime(old, (past, past))
    os.utime(gone, (past, past))
    looking, go, real = threading.Event(), threading.Event(), json.loads

    def slow(text, *a, **k):   # deploy A reads the list of `old`, and deploy B comes with a new build
        if threading.current_thread().name == "A":
            looking.set()
            go.wait(1)
        return real(text, *a, **k)
    monkeypatch.setattr(dp.json, "loads", slow)
    got = {}
    a = threading.Thread(target=lambda: got.update(a=dp.compat_store(root, "old", build)), name="A")
    b = threading.Thread(target=lambda: got.update(b=dp.compat_store(root, "new", build)), name="B")
    a.start()
    assert looking.wait(20)
    b.start()
    b.join(0.3)
    go.set()
    a.join(20)
    b.join(20)
    assert got == {"a": old, "b": root / "new"} and len(built) == 3
    assert (old / "compat-core/data/tgl/a.agl").is_file() and not gone.exists()


@pytest.mark.parametrize("rel", ["art.fst", "data/objects/object2.pak"])
def test_installs_with_other_stock_tables_of_the_same_size_get_their_own_pack(tmp_path, monkeypatch, rel):
    """1103 review: DamageLvlForBurn 6 -> 1 leaves object2.pak at the same size, and the second install got the first one's values."""
    monkeypatch.setattr(dp, "install_roots", lambda: (str(tmp_path),))
    source, packs = tmp_path / "src", tmp_path / "packs"
    for name in ("mco_import/compat_core.py", "mc2x_import/a.py"):
        (source / "tools" / name).parent.mkdir(parents=True)
        (source / "tools" / name).write_text("")
    for mod in ("mc2x-compat", "mco-compat"):
        (packs / mod / "data").mkdir(parents=True)
        (packs / mod / "mod.json").write_text("{}")
    monkeypatch.setenv("MC2_COMPAT_PACKS_DIR", str(packs))
    lanes = [tmp_path / n for n in ("one", "two", "same-as-one")]
    for lane, value in zip(lanes, (b"6", b"1", b"6")):
        for table in ("art.fst", "data/objects/object2.pak"):
            (lane / table).parent.mkdir(parents=True, exist_ok=True)
            (lane / table).write_bytes(b"burn " + (value if table == rel else b"0"))
            os.utime(lane / table, (1e9, 1e9))

    def build(argv, **_):
        stock, out = (Path(argv[argv.index(flag) + 1]) for flag in ("--stock", "--out"))
        pack(out)
        (out / "compat-core/data/tgl/a.agl").write_bytes((stock / rel).read_bytes())
    monkeypatch.setattr(dp.subprocess, "run", build)
    got = [{r: Path(s) for s, r, _ in dp.compat_core_payload(source, lane)}["mods/compat-core/data/tgl/a.agl"] for lane in lanes]
    assert [g.read_bytes() for g in got] == [b"burn 6", b"burn 1", b"burn 6"] and got[0] == got[2] != got[1]
    monkeypatch.setattr(dp, "sha256_file", lambda p: pytest.fail(f"{p} was read again"))
    dp.compat_core_payload(source, lanes[0])      # its receipt answers


def test_a_failed_build_leaves_no_store(tmp_path):
    def broken(out):
        pack(out)
        raise RuntimeError("no")
    with pytest.raises(RuntimeError):
        dp.compat_store(tmp_path / "s", "k", broken)
    assert [p.name for p in (tmp_path / "s").iterdir()] == ["locks"]


def test_the_owners_installs_get_no_store(tmp_path, monkeypatch):
    monkeypatch.setattr(dp, "install_roots", lambda: (str(tmp_path),))
    assert dp.compat_store_root(tmp_path / "some-lane") == tmp_path.resolve() / dp.COMPAT_STORE
    assert dp.compat_store_root(tmp_path / "merge-standing") is None
    assert dp.compat_store_root(tmp_path.parent / "mc2-win64-v0.4") is None


def test_only_store_files_are_linked(tmp_path):
    src, dst = tmp_path / "a", tmp_path / "b"
    src.write_text("x")
    assert not dp.link_from_store(str(src), str(dst)) and not dst.exists()
    held = tmp_path / dp.COMPAT_STORE / "k/compat-core/data/tgl/a.agl"
    held.parent.mkdir(parents=True)
    held.write_text("x")
    dst.write_text("the install's own")
    assert not dp.link_from_store(str(held), str(dst)) and dst.read_text() == "the install's own"


@pytest.mark.skipif(sys.platform != "win32", reason="the full stamp with ChangeTime is NTFS's")
def test_a_link_to_the_seed_is_not_read_again_and_any_change_is(tmp_path):
    """12-23: the first deploy into a new lane install read 14 GB that the seed's check had just read."""
    import importlib.util
    import kit_payload
    spec = importlib.util.spec_from_file_location("iso_receipts", Path(dp.__file__).with_name("make-isolated-deploy.py"))
    iso = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(iso)
    seed, lane = tmp_path / "_lean-seed", tmp_path / "lane"
    seed.mkdir()
    lane.mkdir()
    for name in ("Big.pak", "edited.pak", "own.pak"):
        (seed / name).write_bytes(b"seed")
        os.link(seed / name, lane / name)
    rows = {n.casefold(): {"stamp": iso.content_stamp(seed / n), "sha256": "of-the-seed"} for n in ("Big.pak", "edited.pak", "own.pak")}
    (seed / ".seed-parity-verification.json").write_text(json.dumps(rows))
    st = (lane / "edited.pak").stat()
    (lane / "edited.pak").write_bytes(b"SEED")                       # same size, and the old mtime put back
    os.utime(lane / "edited.pak", ns=(st.st_atime_ns, st.st_mtime_ns))
    (lane / "own.pak").unlink()
    (lane / "own.pak").write_bytes(b"seed")
    receipts = kit_payload.HashReceipts(lane / ".deploy-receipts.json")
    assert receipts.digest(lane / "Big.pak") == "of-the-seed"
    assert receipts.digest(lane / "Big.pak", force=True) == sha(b"seed")
    assert receipts.digest(lane / "edited.pak") == sha(b"SEED") and receipts.digest(lane / "own.pak") == sha(b"seed")
    assert kit_payload.HashReceipts(lane / "source-receipts.json").digest(lane / "own.pak") == sha(b"seed")


def test_a_deploy_puts_back_the_seed_data_a_lane_install_lacks(new_folder, monkeypatch, capsys):
    """12-23: slot05 had no gaea_peaks_01 and nobody said so before its saveload rows went red."""
    seed, installs, _ = new_folder
    monkeypatch.setattr(dp.subprocess, "run", RUN)
    lane = installs / "lane"
    retired = next(r for r in dp.RETIRED_SEED_PAYLOAD if r.startswith("data/tgl/") and r.endswith(".ini"))
    stock = ["data/missions/gaea_peaks_01.fit", "data/tgl/1024/cook.json", "data/objects/edited.csv", "data/objects/dropped.csv", retired,
             "data/missions/x.beauty/map.json", "data/tgl/128/a.tga"]
    for rel in stock:
        (seed / rel).parent.mkdir(parents=True, exist_ok=True)
        (seed / rel).write_text("seed")
    (seed / dp.MANIFEST_NAME).write_text("manifest_version,v1,,,,\nrelpath,sha256,bytes,src_commit,timestamp,mtime_ns,dest_mtime_ns\n"
                                         f"data/objects/dropped.csv,{sha(b'seed')},4,c,t,0,0\n")
    (lane / "data/objects").mkdir(parents=True)
    (lane / "data/objects/edited.csv").write_text("the lane's edit")
    assert sorted(dp.restore_seed_files(str(lane))) == ["data/missions/gaea_peaks_01.fit", "data/tgl/1024/cook.json"]
    assert "data/missions/gaea_peaks_01.fit" in capsys.readouterr().out
    assert (lane / "data/objects/edited.csv").read_text() == "the lane's edit" and not (lane / "data/objects/dropped.csv").exists()
    assert dp.restore_seed_files(str(lane)) == [] and dp.restore_seed_files(str(seed)) == []
    assert dp.restore_seed_files(str(installs.parent / "v0.4")) == []


def test_the_data_a_deploy_puts_back_is_what_the_fingerprint_counts():
    sys.path.append(str(Path(dp.__file__).parents[1] / "tools"))
    import sim_determinism as sd
    assert dp.SIM_DATA_TREES == sd.FINGERPRINT_TREES and set(sd.PACKED_RENDER_ONLY_EXTS) < set(dp.NOT_SIM_DATA)
