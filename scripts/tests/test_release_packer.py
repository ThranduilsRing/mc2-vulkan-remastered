"""The release part packer, the player guides it renders and the document/upload cross-check (owner 12-05)."""
from __future__ import annotations

import hashlib
import os
import sys
import zipfile
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import check_release_docs as docs  # noqa: E402
import release_packer as packer  # noqa: E402
import test_release_zip_install as release  # noqa: E402


def test_release_zip_filters_junk_and_guard_rejects_it(tmp_path, monkeypatch):
    guard = release.release_asset_guard
    backup = "mods/sample/data/missions/kept.fit.old"
    monkeypatch.setitem(guard.BACKUP_ALLOWLIST, backup, "mission.pak references kept.fit.old")
    junk = ["art/Thumbs.DB", "tools/.gitattributes", "tools/.gitignore", "tools/.github/workflow.yml",
            "data/map.bak-20260704", "data/map.old", "data/map.orig", "data/map~",
            "data/map.fitold", "data/map_old.fit"]
    paths, _ = packer.write_parts([packer.Entry(name, data=b"fixture") for name in [backup, *junk]],
                                  tmp_path, "mc2-campaigns", [])
    with zipfile.ZipFile(paths[0]) as archive:
        assert archive.namelist() == [backup]
    assert guard.scan(paths[0]) == []
    bad = tmp_path / "bad.zip"
    with zipfile.ZipFile(bad, "w") as archive:
        for name in junk:
            archive.writestr(name, "fixture")
    assert all(any(name.lower() in issue.lower() for issue in guard.scan(bad)) for name in junk)


def test_fill_places_the_biggest_first_into_the_first_part_with_room():
    assert packer.plan_parts([40, 40, 40, 10, 90], cap=100) == [[3, 4], [0, 1], [2]]
    assert packer.plan_parts([10, 10, 10], cap=100) == [[0, 1, 2]]
    assert packer.plan_parts([], cap=100) == []


def test_awkward_order_of_large_entries_still_makes_the_minimum_parts():
    # 0.1's shape: three big paks and many small files; in file order a sequential fill needs 3 parts, first-fit needs 2
    costs = [60, 70, 60, 30, 20, 30]
    assert len(packer.plan_parts(costs, cap=140)) == 2
    assert packer.plan_parts(costs, cap=140) == packer.plan_parts(list(costs), cap=140)


def test_reserves_apply_per_part_and_the_first_part_keeps_room_for_the_guides():
    assert packer.plan_parts([30, 30, 30], cap=100, fixed_each=10, fixed_first=20) == [[0, 1], [2]]
    assert packer.plan_parts([30, 30, 30], cap=100, fixed_each=10) == [[0, 1, 2]]


def test_an_entry_larger_than_a_part_is_refused():
    with pytest.raises(ValueError, match="cannot fit"):
        packer.plan_parts([10, 101], cap=100)
    with pytest.raises(ValueError, match="cannot fit"):
        packer.plan_parts([95], cap=100, fixed_each=10)


def test_the_cap_keeps_a_margin_under_the_github_limit():
    assert packer.PART_CAP < packer.GITHUB_ASSET_LIMIT
    assert packer.GITHUB_ASSET_LIMIT - packer.PART_CAP >= 50 * 1024**2


def _tree(root: Path, files: dict[str, bytes]) -> None:
    for name, data in files.items():
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_bytes(data)


def _stage(tmp_path: Path) -> Path:
    stage = tmp_path / "stage"
    rng = os.urandom
    _tree(stage / "engine", {"mc2.exe": rng(3000), "shaders/a.spv": rng(2000)})
    _tree(stage / "gamedata", {"data/missions/m.fit": b"x" * 5000, "data/art/ui.tga": rng(4000),
                               "paks/stock.mc2pak": rng(9000), "paks/shared-1.mc2pak": rng(500),
                               "paks/sound.mc2pak": rng(7000), "paks/pack-manifest.json": b"{}"})
    _tree(stage / "movies", {"data/movies/a.bik": rng(6000)})
    _tree(stage / "art", {"data/art/big.png": rng(5000)})
    return stage


def _notices(tmp_path: Path) -> list[packer.Entry]:
    return [packer.Entry("license.txt", data=b"terms"), packer.Entry("licenses/x.txt", data=b"lgpl")]


def test_base_entries_cover_every_tree_in_a_fixed_order_and_skip_shared_paks(tmp_path):
    names = [e.name for e in packer.base_entries(_stage(tmp_path))]
    assert names == ["mc2.exe", "shaders/a.spv", "data/art/ui.tga", "data/missions/m.fit", "data/art/big.png",
                     "data/movies/a.bik", "paks/sound.mc2pak", "paks/stock.mc2pak", "paks/pack-manifest.json"]
    assert names == [e.name for e in packer.base_entries(_stage(tmp_path / "again"))]


def test_parts_stay_under_the_cap_carry_the_notices_and_are_deterministic(tmp_path):
    entries = packer.base_entries(_stage(tmp_path))
    first, stored = packer.write_parts(entries, tmp_path / "a", "mc2-base", _notices(tmp_path), cap=16000, first_reserve=0)
    second, _ = packer.write_parts(entries, tmp_path / "b", "mc2-base", _notices(tmp_path), cap=16000, first_reserve=0)
    assert len(first) > 1
    assert [p.name for p in first] == [f"mc2-base-pt{i}.zip" for i in range(1, len(first) + 1)]
    for part in first:
        assert part.stat().st_size < 16000
        with zipfile.ZipFile(part) as package:
            assert {"license.txt", "licenses/x.txt"} <= set(package.namelist())
    for a, b in zip(first, second):
        assert hashlib.sha256(a.read_bytes()).digest() == hashlib.sha256(b.read_bytes()).digest()
    members = [n for part in first for n in zipfile.ZipFile(part).namelist() if n not in {"license.txt", "licenses/x.txt"}]
    assert sorted(members) == sorted(e.name for e in entries)   # every entry exactly once
    assert set(stored) >= {e.name for e in entries}


def test_a_recut_with_fewer_parts_removes_the_stale_part(tmp_path):
    out = tmp_path / "out"
    out.mkdir()
    (out / "mc2-base-pt7.zip").write_bytes(b"stale")
    packer.write_parts(packer.base_entries(_stage(tmp_path)), out, "mc2-base", _notices(tmp_path))
    assert sorted(p.name for p in out.glob("*.zip")) == ["mc2-base-pt1.zip"]


def test_the_planned_cost_never_undercounts_the_real_part_size(tmp_path):
    entries = packer.base_entries(_stage(tmp_path))
    paths, _ = packer.write_parts(entries, tmp_path / "o", "mc2-base", _notices(tmp_path), cap=10**9)
    planned = sum(packer.entry_cost(e.name, packer.deflated_size(e)) for e in entries + _notices(tmp_path))
    assert paths[0].stat().st_size <= planned


def _release_dir(tmp_path: Path) -> Path:
    """A packed base (3 tiny parts) plus two campaign parts, the guides appended and the sums written."""
    out = tmp_path / "release"
    packer.write_parts(packer.base_entries(_stage(tmp_path)), out, "mc2-base", _notices(tmp_path), cap=22000, first_reserve=2048)
    for index in (1, 2):
        packer.write_parts([packer.Entry(f"mods/c{index}/mod.json", data=b"{}" * index)], tmp_path / f"c{index}",
                           "mc2-campaigns", _notices(tmp_path))
        (tmp_path / f"c{index}" / "mc2-campaigns-pt1.zip").replace(out / f"mc2-campaigns-pt{index}.zip")
    return out


def test_guides_are_rendered_from_the_real_parts_and_pass_the_document_check(tmp_path):
    out = _release_dir(tmp_path)
    packer.append_guides(out)
    packer.write_sums(out)
    assert docs.check(out, [], []) == []
    names = sorted(p.name for p in out.glob("*.zip"))
    assert names[0] == "mc2-base-pt1.zip" and names[-2:] == ["mc2-campaigns-pt1.zip", "mc2-campaigns-pt2.zip"]
    assert len(names) >= 4
    last_base = sorted(out.glob("mc2-base-pt*.zip"), key=lambda p: int(p.stem.rsplit("pt", 1)[1]))[-1]
    with zipfile.ZipFile(last_base) as package:
        guide = package.read("INSTALL.txt").decode()
    for name in names:
        assert name in guide
    base = [n for n in names if n.startswith("mc2-base")]
    assert f"all {len(base)} base zips (required), any campaign zips you want (optional)" in guide and "NEW, EMPTY folder" in guide and "SHA256SUMS.txt" in guide
    assert not list(out.glob("*.base"))


def test_the_document_check_fails_on_a_wrong_name_count_size_or_hash(tmp_path):
    out = _release_dir(tmp_path)
    packer.append_guides(out)
    packer.write_sums(out)
    names = sorted(p.name for p in out.glob("*.zip"))
    notes = tmp_path / "notes.md"
    notes.write_text("Download " + ", ".join(names) + ".")
    assert docs.check(out, [notes], []) == []
    notes.write_text("Download " + ", ".join(names[:-1]) + ".")
    assert docs.check(out, [notes], []) == [f"notes.md: does not name {names[-1]}"]
    notes.write_text("Download all of mc2-gamedata.zip, " + ", ".join(names) + f". {names[1]} (9999.0 MB), all 99 zips")
    problems = docs.check(out, [notes], [])
    assert any("mc2-gamedata.zip, which is not in the upload set" in p for p in problems)
    assert any(f"{names[1]} is listed as 9999.0 MB" in p for p in problems)
    assert any("says 99 zips" in p for p in problems)
    (out / names[-1]).write_bytes(b"changed")
    assert any(f"hash of {names[-1]} differs" in p for p in docs.check(out, [], []))
    (out / "SHA256SUMS.txt").unlink()
    assert "SHA256SUMS.txt is missing" in docs.check(out, [], [])


def test_the_document_check_rejects_a_guide_that_names_a_part_the_output_lacks(tmp_path):
    out = _release_dir(tmp_path)
    packer.append_guides(out)
    packer.write_sums(out)
    (out / "mc2-campaigns-pt2.zip").unlink()
    problems = docs.check(out, [], [], hashes=False)
    assert any("names mc2-campaigns-pt2.zip, which is not in the upload set" in p for p in problems)
    assert any("SHA256SUMS.txt: line for mc2-campaigns-pt2.zip" in p for p in problems)


def test_a_linux_guide_may_name_the_tarball_only_when_it_exists(tmp_path):
    out = _release_dir(tmp_path)
    packer.append_guides(out)
    guide = tmp_path / "INSTALL-LINUX.txt"
    guide.write_text("tar -xzf mc2-linux-x86_64-0.1.1.tar.gz")
    assert docs.check(out, [], [guide], hashes=False)[0].startswith("INSTALL-LINUX.txt: names mc2-linux-x86_64-0.1.1.tar.gz")
    (out / "mc2-linux-x86_64-0.1.1.tar.gz").write_bytes(b"x")
    assert not any(p.startswith("INSTALL-LINUX.txt") for p in docs.check(out, [], [guide], hashes=False))


def test_the_verifier_orders_and_validates_the_new_layout(tmp_path):
    for name in ("mc2-base-pt2.zip", "mc2-base-pt10.zip", "mc2-base-pt1.zip", "mc2-campaigns-pt1.zip"):
        (tmp_path / name).touch()
    assert release.archive_order(tmp_path) == [
        ("mc2-base-pt1.zip", True, "mc2-base-pt1"), ("mc2-base-pt2.zip", True, "mc2-base-pt2"),
        ("mc2-base-pt10.zip", True, "mc2-base-pt10"), ("mc2-campaigns-pt1.zip", False, "mc2-campaigns-pt1")]


@pytest.mark.parametrize("defect", [None, "missing", "empty", "stale", "wrong-exe"])
def test_release_symbols_match_the_staged_build_and_stay_beside_the_zips(tmp_path, defect):
    build, engine, out, crashes = [tmp_path / name for name in ("build", "engine", "zip-set", "crashes")]
    engine.mkdir()
    out.mkdir()
    binaries = ("mc2.exe", "out/tools/editor_launcher/Mission Editor Launcher.exe")
    expected = {"mc2.exe": b"game"}
    for name in binaries:
        exe = build / name
        exe.parent.mkdir(parents=True, exist_ok=True)
        exe.write_bytes(b"game" if name == "mc2.exe" else b"editor")
        pdb = exe.with_suffix(".pdb")
        expected[pdb.name] = name.encode()
        if defect == "missing" and name == "mc2.exe":
            continue
        pdb.write_bytes(b"" if defect == "empty" and name == "mc2.exe" else expected[pdb.name])
        if defect == "stale" and name == "mc2.exe":
            old = exe.stat().st_mtime - 60
            os.utime(pdb, (old, old))
    (engine / "mc2.exe").write_bytes(b"other build" if defect == "wrong-exe" else b"game")
    (engine / "Mission Editor.exe").write_bytes(b"editor")
    folders = [crashes / "release-zip-set-12345678", tmp_path / "zip-set-symbols"]
    if defect:
        with pytest.raises(ValueError, match="PDB|staged executable"):
            packer.archive_symbols(engine, build, out, crashes, "123456789abc")
        assert not any(folder.exists() for folder in folders)
    else:
        packer.archive_symbols(engine, build, out, crashes, "123456789abc")
        for folder in folders:
            assert {p.name: p.read_bytes() for p in folder.iterdir() if p.suffix != ".txt"} == expected
            assert set((folder / "SHA256SUMS.txt").read_text().splitlines()) == {
                f"{hashlib.sha256(data).hexdigest()} *{name}" for name, data in expected.items()
            }
    assert list(out.iterdir()) == []


def test_sums_name_every_zip_in_sha256sum_format(tmp_path):
    out = _release_dir(tmp_path)
    lines = packer.write_sums(out).read_text().splitlines()
    assert [line.split(" *")[1] for line in lines] == sorted(p.name for p in out.glob("*.zip"))
    digest, name = lines[0].split(" *")
    assert digest == hashlib.sha256((out / name).read_bytes()).hexdigest()


def test_sums_cover_the_linux_tarball_and_the_docs_check_requires_its_line(tmp_path):
    out = _release_dir(tmp_path)
    packer.append_guides(out)
    (out / "mc2-linux-x86_64.tar.gz").write_bytes(b"tarball")
    packer.write_sums(out)
    assert "*mc2-linux-x86_64.tar.gz" in (out / "SHA256SUMS.txt").read_text()
    assert docs.check(out, [], []) == []
    sums = (out / "SHA256SUMS.txt").read_text().splitlines()
    (out / "SHA256SUMS.txt").write_text("\n".join(line for line in sums if "tar.gz" not in line) + "\n")
    assert any("no line for mc2-linux-x86_64.tar.gz" in p for p in docs.check(out, [], []))


def test_the_first_part_reserve_can_refuse_the_largest_entry():
    with pytest.raises(ValueError, match="cannot fit"):
        packer.plan_parts([90, 10], cap=100, fixed_each=5, fixed_first=10)


def _noise(seed: int) -> bytes:
    """Incompressible but reproducible bytes."""
    return b"".join(hashlib.sha256(f"{seed}-{i}".encode()).digest() for i in range(280))


def _split_stage(tmp_path: Path, exe: bytes) -> Path:
    """Frozen data and paks (incompressible so the sizes are stable) beside a changing engine."""
    stage = tmp_path / "stage"
    files = {"engine/mc2.exe": exe, "engine/shaders/vulkan/a.spv": exe[:50], "engine/INSTALL-NOTE.txt": b"x",
             "gamedata/data/missions/m.fit": b"fit" * 200, "gamedata/paks/stock.mc2pak": _noise(1), "gamedata/paks/loose.mc2pak": _noise(2), "gamedata/paks/pack-manifest.json": b"{}",
             "gamedata/data/art/new.tga": b"late"}
    for name, data in files.items():
        target = stage / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)
    return stage


def _cut(tmp_path: Path, name: str, exe: bytes, flagged=(), mtime=None) -> list[Path]:
    stage = _split_stage(tmp_path / name, exe)
    if mtime:
        for path in stage.rglob("*"):
            os.utime(path, (mtime, mtime))
    return packer.write_parts(packer.base_entries(stage), tmp_path / f"{name}-out", "mc2-base", _notices(tmp_path),
                              cap=14000, first_reserve=500,
                              volatile=lambda n: packer.is_volatile(n, tuple(flagged)))[0]


NOTICE_NAMES = {"license.txt", "licenses/x.txt"}


def test_volatile_names_are_the_engine_build_the_guides_and_the_flagged_data():
    for name in ("mc2.exe", "SDL3.dll", "shaders/vulkan/a.spv", "shaders/vulkan/SPV-MANIFEST.txt", "INSTALL.txt",
                 "RELEASE_README.md", "license.txt", "licenses/x/LICENSE", "tools/x.py", "Mission Editor.exe"):
        assert packer.is_volatile(name), name
    for name in ("paks/stock.mc2pak", "data/missions/m.fit", "data/art/x.tga", "paks/pack-manifest.json"):
        assert not packer.is_volatile(name), name
    assert packer.is_volatile("data/art/shoreline_sand.tga", ("data/art/shoreline_sand*",))
    assert packer.is_volatile("paks/loose.mc2pak", ("PAKS/loose.mc2pak",))


def test_the_split_puts_every_volatile_file_in_the_last_part_and_a_changed_engine_leaves_the_others_identical(tmp_path):
    first = _cut(tmp_path, "one", b"E1" * 40)
    second = _cut(tmp_path, "two", os.urandom(120), mtime=1_000_000_000)   # a different exe, other file mtimes
    assert len(first) == len(second) >= 2
    for part in first[:-1] + second[:-1]:
        names = zipfile.ZipFile(part).namelist()
        assert names and all(not packer.is_volatile(n) for n in names if n not in NOTICE_NAMES), names
        assert NOTICE_NAMES <= set(names)   # every zip carries the licence files (the install gate requires it)
    last = set(zipfile.ZipFile(first[-1]).namelist())
    assert {"mc2.exe", "shaders/vulkan/a.spv", "license.txt", "licenses/x.txt"} <= last
    for a, b in zip(first[:-1], second[:-1]):   # stable parts: byte-identical, timestamps inside the zip included
        assert a.read_bytes() == b.read_bytes()
    assert first[-1].read_bytes() != second[-1].read_bytes()
    every = [n for part in first for n in zipfile.ZipFile(part).namelist() if n not in NOTICE_NAMES]
    assert len(every) == len(set(every))


def test_a_flagged_data_file_moves_to_the_last_part_and_nothing_else_changes_part(tmp_path):
    plain = _cut(tmp_path, "plain", b"E" * 80)
    flagged = _cut(tmp_path, "flag", b"E" * 80, flagged=("data/art/new.tga",))
    assert "data/art/new.tga" in zipfile.ZipFile(flagged[-1]).namelist()
    assert "data/art/new.tga" not in {n for part in flagged[:-1] for n in zipfile.ZipFile(part).namelist()}
    assert len(plain) == len(flagged)


def test_zip_members_never_carry_the_file_mtime_or_mode(tmp_path):
    out = _cut(tmp_path, "t", b"E" * 80, mtime=1_700_000_000)
    for part in out:
        for info in zipfile.ZipFile(part).infolist():
            assert info.date_time == (1980, 1, 1, 0, 0, 0) and info.external_attr == 0o644 << 16


def test_a_missing_or_empty_stage_is_refused_before_the_output_is_touched(tmp_path):
    out = tmp_path / "release"
    packer.write_parts(packer.base_entries(_stage(tmp_path)), out, "mc2-base", _notices(tmp_path), cap=22000, first_reserve=2048)
    before = {p.name: p.read_bytes() for p in out.glob("*.zip")}
    assert len(before) >= 2
    for stage in (tmp_path / "nonexistent", tmp_path / "emptystage"):
        (tmp_path / "emptystage" / "engine").mkdir(parents=True, exist_ok=True)
        with pytest.raises(ValueError, match="stage"):
            packer.pack_base(stage, out)
        assert {p.name: p.read_bytes() for p in out.glob("*.zip")} == before


def test_a_failed_guide_copy_keeps_the_original_part(tmp_path, monkeypatch):
    out = _release_dir(tmp_path)
    parts = sorted(out.glob("mc2-base-pt*.zip"), key=lambda p: int(p.stem.rsplit("pt", 1)[1]))
    original = parts[-1].read_bytes()
    real = packer.shutil.copyfile
    calls = []

    def disk_full(src, dst, *a, **k):
        calls.append(dst)
        if len(calls) == 1:
            Path(dst).write_bytes(original[: len(original) // 2])   # truncated copy, then the disk fills
            raise OSError(28, "No space left on device")
        return real(src, dst, *a, **k)

    monkeypatch.setattr(packer.shutil, "copyfile", disk_full)
    with pytest.raises(OSError):
        packer.append_guides(out)
    assert parts[-1].read_bytes() == original
    assert not list(out.glob("*.base"))


def test_symbols_without_retired_editor(tmp_path, monkeypatch):
    # build_release.sh no longer builds out/editor/Mission Editor.exe (ce9805c02c): asking for it stopped the cut at its very end.
    import types
    archived = []
    monkeypatch.setitem(sys.modules, "symstore", types.SimpleNamespace(archive=lambda exe, *a, **k: archived.append(Path(exe).name)))
    build, engine = tmp_path / "build", tmp_path / "engine"
    engine.mkdir()
    for rel, staged in (("mc2.exe", "mc2.exe"), ("out/tools/editor_launcher/Mission Editor Launcher.exe", "Mission Editor.exe")):
        exe = build / rel
        exe.parent.mkdir(parents=True, exist_ok=True)
        exe.write_bytes(b"exe")
        exe.with_suffix(".pdb").write_bytes(b"symbols")
        (engine / staged).write_bytes(b"exe")
    packer.archive_symbols(engine, build, tmp_path / "out", tmp_path / "crashes", "abcdef12")
    assert (tmp_path / "out-symbols/mc2.pdb").is_file()
    assert archived == ["mc2.exe"]


def _smoke_with_trace(tmp_path, monkeypatch, text):
    import types

    def fake_run(cmd, env, **kwargs):
        trace = Path(env["MC2_SMOKE_ARTIFACT_ROOT"]) / "run" / "lite.log"
        trace.parent.mkdir(parents=True)
        trace.write_text(text, encoding="utf-8")
        return types.SimpleNamespace(returncode=0)
    monkeypatch.setattr(release.subprocess, "run", fake_run)
    return release.run_smoke(tmp_path / "mc2.exe", tmp_path, "--lite", 1)


@pytest.mark.parametrize("line", ["[SPLATTING] baked ground detail: off (old taps)",
                                  "shore foam missing or truncated: shaders/shore_foam.rgba; keeping water with neutral foam."])
def test_release_smoke_fails_on_old_ground_and_missing_foam(tmp_path, monkeypatch, line):
    # The exact lines of mclib/terrtxm2_load.cpp and GameOS/gameos/vulkan_water_island_images.cpp.
    assert _smoke_with_trace(tmp_path, monkeypatch, f"[SPLATTING] baked ground detail: on\n{line}\n") == 1


def test_release_smoke_passes_with_baked_ground_and_foam(tmp_path, monkeypatch):
    assert _smoke_with_trace(tmp_path, monkeypatch, "[SPLATTING] baked ground detail: on\n") == 0


def test_release_tree_requires_the_build_resource_dll(tmp_path):
    build, install = tmp_path / "build", tmp_path / "install"
    build.mkdir()
    install.mkdir()
    (build / "mc2res_64.dll").write_bytes(b"current")
    message = "mc2res_64.dll missing or differs from the build"
    (install / "mc2res_64.dll").write_bytes(b"0.1.4")
    assert message in release.verify_tree(install, build)
    (install / "mc2res_64.dll").write_bytes(b"current")
    assert message not in release.verify_tree(install, build)
    (install / "mc2res_64.dll").unlink()
    assert message in release.verify_tree(install, build)
    assert message not in release.verify_tree(install, Path("none"))
