"""DISK-CHURN 12-22: a new lane install links what it shares with the seed, a full check copies nothing that is equal, the compat packs are built once per
drive. And the other half: a write into any of these files must stay in the install that wrote it."""
import hashlib
import json
import os
import sys
from pathlib import Path

import pytest

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).parent)]
import deploy_payload as dp  # noqa: E402
from test_isolated_deploy import lean_fixture, lean_tool  # noqa: E402

TGA, SAME, STAMP = "data/textures/mat1_normal.tga", "data/textures/256Overlays/b.jpg", "data/tgl/128/a.tga.cookstamp"
OLD = "data/textures/51844867.00000299.txm"
WRITTEN = ("data/textures/5.6.r64.m1.ab.txm", "data/textures/mc2_01.lst", "data/textures/mat1_normal.ktx2", "data/textures/engine_normals.cookver")
ART = (TGA, SAME, STAMP, OLD, *WRITTEN)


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
    real(str(named), str(copied), "mc2", "mc2.pdb")
    listing = lambda root: {p.relative_to(root).as_posix(): sha(p.read_bytes()) for p in root.rglob("*") if p.is_file()}
    got = listing(installs / "client")
    assert got == listing(copied) and ran == []
    assert got["prefs.cfg"] == sha(b"its own") and got["mods/custom/data/x.fit"] == sha(b"x")


def test_a_failed_link_install_never_falls_back_to_the_copy(new_folder, monkeypatch):
    seed, installs, _ = new_folder
    monkeypatch.setattr(dp.subprocess, "run", lambda cmd, **k: type("R", (), {"returncode": 5}))
    with pytest.raises(SystemExit):
        dp.link_install(str(seed), str(installs / "lane"))
