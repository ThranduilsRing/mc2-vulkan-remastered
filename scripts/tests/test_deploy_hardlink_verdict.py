"""Trigger: deploy_payload.py; hardlinked-target replace under a lock, and the --verdict acceptance matrix."""
import json
import os
import re
import sys
from types import SimpleNamespace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import deploy_payload as dp
import pytest
import console_child  # noqa: E402


@pytest.fixture
def linked(tmp_path):
    pool, dst, src = tmp_path / "pool.dll", tmp_path / "x.dll", tmp_path / "new.dll"
    pool.write_bytes(b"old")
    os.link(pool, dst)
    src.write_bytes(b"new")
    return pool, dst, src


def _refuse_replace(monkeypatch, src, dst, times):
    """os.replace(src, dst) raises PermissionError the first `times` calls."""
    real, left = os.replace, [times]

    def replace(a, b, *args, **k):
        if os.path.abspath(a) == os.path.abspath(src) and os.path.abspath(b) == os.path.abspath(dst) and left[0]:
            left[0] -= 1
            raise PermissionError(13, "in use")
        return real(a, b, *args, **k)
    monkeypatch.setattr(os, "replace", replace)


def test_refused_hardlink_is_renamed_aside_and_pool_untouched(linked, monkeypatch, tmp_path):
    pool, dst, src = linked
    _refuse_replace(monkeypatch, src, dst, 1)
    dp.replace_file(str(src), str(dst))
    assert dst.read_bytes() == b"new"
    assert pool.read_bytes() == b"old" and pool.stat().st_nlink == 1
    assert not list(tmp_path.glob("x.dll.old-*"))


def test_seed_privatization_renames_a_locked_dll_aside(linked, monkeypatch, tmp_path):
    pool, dst, src = linked
    monkeypatch.setattr(dp, "ensure_engine_normal_cooks", lambda target: None)   # the real cook wrote 400 MB in every run of this test
    monkeypatch.setattr(dp, "ensure_terrain_materials", lambda target: {})   # 197 MB of pictures
    monkeypatch.setattr(dp, "seed_receipt_rows", lambda target: {})
    monkeypatch.setenv("MC2_COOK_CACHE", str(tmp_path / "cook-cache"))   # the receipts it saves are this test's own
    original = os.replace

    def replace(a, b):
        if Path(b) == dst and ".private-" in Path(a).name and dst.exists():
            raise PermissionError(13, "mapped DLL", str(dst), 5)
        return original(a, b)

    monkeypatch.setattr(os, "replace", replace)
    dp.prepare_seed_delta([(str(src), dst.name, "support")], str(tmp_path), allow_legacy=True)
    dp.deploy([(str(src), dst.name, "support")], str(tmp_path), False)
    assert dst.read_bytes() == b"new" and pool.read_bytes() == b"old"
    assert dst.stat().st_nlink == pool.stat().st_nlink == 1


def test_held_aside_is_recorded_and_deleted_by_next_deploy_foreign_survives(linked, monkeypatch, tmp_path):
    pool, dst, src = linked
    foreign = [tmp_path / "mc2.exe.old-1234", tmp_path / "options.cfg.old-2024"]
    for f in foreign:
        f.write_bytes(b"owner")
    _refuse_replace(monkeypatch, src, dst, 1)
    real_unlink = os.unlink
    monkeypatch.setattr(os, "unlink", lambda p, *a, **k: (_ for _ in ()).throw(PermissionError(13, "held")))
    dp.replace_file(str(src), str(dst))
    assert dst.read_bytes() == b"new"
    held = list(tmp_path.glob("x.dll.old-[0-9]*"))
    assert len(held) == 1 and re.search(r"\.old-\d+-\d+$", held[0].name)
    assert json.loads((tmp_path / dp.ASIDE_RECEIPT).read_text()) == [str(held[0])]
    dp.sweep_asides(str(tmp_path))  # still held: stays listed
    assert held[0].exists() and (tmp_path / dp.ASIDE_RECEIPT).exists()
    monkeypatch.setattr(os, "unlink", real_unlink)
    dp.sweep_asides(str(tmp_path))  # the next deploy
    assert not list(tmp_path.glob("x.dll.old-[0-9]*")) and pool.read_bytes() == b"old"
    assert not (tmp_path / dp.ASIDE_RECEIPT).exists()
    assert all(f.read_bytes() == b"owner" for f in foreign)


def test_receipt_cannot_delete_foreign_or_outside_paths(tmp_path):
    inside, other = tmp_path / "keep.txt", tmp_path.parent / f"{tmp_path.name}-outside.old-5"
    inside.write_bytes(b"x")
    other.write_bytes(b"y")
    (tmp_path / dp.ASIDE_RECEIPT).write_text(json.dumps([str(inside), str(other)]))
    dp.sweep_asides(str(tmp_path))
    assert inside.exists() and other.exists()


@pytest.mark.parametrize("shape", ["preset_target", "allow_new_target", "positional"])
def test_v04_publish_needs_a_verdict_in_every_argument_shape(tmp_path, monkeypatch, shape):
    v04 = tmp_path / "v04"
    v04.mkdir()
    monkeypatch.setitem(dp.TARGET_PRESETS["game"], "target_dir", str(v04))
    assert dp.is_v04_game_publish(str(v04), "mc2.exe") and dp.is_v04_game_publish(str(v04), "MC2")
    assert not dp.is_v04_game_publish(str(tmp_path / "other"), "mc2.exe")
    assert not dp.is_v04_game_publish(str(v04), "Mission Editor.exe")
    kw = {"target": "game" if shape == "preset_target" else None, "allow_new_target": shape == "allow_new_target",
          "allow_unverified_exe": False, "verdict": None, "require_clean": False}
    build = tmp_path / "build"
    build.mkdir()
    (build / "mc2.exe").write_bytes(b"exe")
    monkeypatch.setattr(dp, "git_head", lambda *a: HEAD)
    with pytest.raises(SystemExit):
        dp.run_deploy(SimpleNamespace(**kw), str(tmp_path), str(build), str(v04), "mc2.exe", "mc2.pdb")


def test_unverified_flag_on_v04_warns_and_forces_clean(tmp_path, monkeypatch, capsys):
    v04 = tmp_path / "v04"
    v04.mkdir()
    monkeypatch.setitem(dp.TARGET_PRESETS["game"], "target_dir", str(v04))
    monkeypatch.setattr(dp, "git_head", lambda *a: HEAD)
    monkeypatch.setattr(dp, "seed_build_dlls", lambda *a, **k: (_ for _ in ()).throw(RuntimeError("past the gate")))
    args = SimpleNamespace(target="game", allow_new_target=False, allow_unverified_exe=True, verdict=None, require_clean=False)
    with pytest.raises(RuntimeError, match="past the gate"):
        dp.run_deploy(args, str(tmp_path), str(tmp_path), str(v04), "mc2.exe", "mc2.pdb")
    assert args.require_clean and "WARNING: --allow-unverified-exe" in capsys.readouterr().out
    record = v04 / ".deployed_manifest.unverified.json"
    assert not record.exists()                     # it describes the installed exe, so it is written with the first write, not before the last check
    dp.record_unverified_publish(str(v04), str(tmp_path))
    assert json.loads(record.read_text())["allow_unverified_exe"] is True
    dp.record_unverified_publish(str(v04), None)
    assert not record.exists()


def test_failed_second_replace_puts_the_old_entry_back(linked, monkeypatch):
    pool, dst, src = linked
    _refuse_replace(monkeypatch, src, dst, 2)
    monkeypatch.setattr(dp, "HELD_RETRY_S", 0)     # one try; a second one would get through (test_deploy_refusal_leaves_nothing.py)
    with pytest.raises(PermissionError):
        dp.replace_file(str(src), str(dst))
    assert dst.read_bytes() == b"old"


def test_rename_failure_names_the_file(linked, monkeypatch):
    pool, dst, src = linked
    monkeypatch.setattr(os, "replace", lambda *a, **k: (_ for _ in ()).throw(PermissionError(13, "x")))
    with pytest.raises(PermissionError, match="hardlinked.*in use by another process"):
        dp.replace_file(str(src), str(dst))
    assert pool.read_bytes() == b"old"


def test_unshared_permission_error_still_raises(tmp_path, monkeypatch):
    dst, src = tmp_path / "x.dll", tmp_path / "new.dll"
    dst.write_bytes(b"old")
    src.write_bytes(b"new")
    _refuse_replace(monkeypatch, src, dst, 1)
    monkeypatch.setattr(dp, "HELD_RETRY_S", 0)
    with pytest.raises(PermissionError):
        dp.replace_file(str(src), str(dst))
    assert dst.read_bytes() == b"old"


HEAD = "a" * 40


def _verdict(path, exe, verdict="PASS", head=HEAD, good=True):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({"verdict": verdict, "head": head,
                                "artifacts": {"exe_sha256": dp.sha256_file(exe) if good else "0" * 64}}))


@pytest.mark.parametrize("kw,ok", [({}, True), ({"good": False}, False), ({"head": "b" * 40}, False),
                                   ({"verdict": "FAIL"}, False)])
def test_verdict_path_matrix(tmp_path, kw, ok):
    exe = tmp_path / "mc2.exe"
    exe.write_bytes(b"exe")
    vp = tmp_path / "stage" / "gate-verdict.json"
    _verdict(vp, exe, **kw)
    why = dp.verdict_exe_refusal(str(tmp_path / "nowhere"), str(exe), HEAD, str(vp))
    assert (why is None) == ok
    assert ok or "newest" not in why


def test_missing_verdict_path_refuses_even_with_default_pass(tmp_path):
    exe = tmp_path / "mc2.exe"
    exe.write_bytes(b"exe")
    _verdict(tmp_path / "build64-ninja" / "gate-verdict.json", exe)
    assert dp.verdict_exe_refusal(str(tmp_path), str(exe), HEAD) is None
    assert dp.verdict_exe_refusal(str(tmp_path), str(exe), HEAD, str(tmp_path / "none.json"))


def test_tests_only_commit_after_the_gate_keeps_the_verdict(tmp_path):
    import subprocess
    import console_child
    r = str(tmp_path / "r")
    def g(*a):
        return console_child.run_console(subprocess.run, ["git", "-C", r, *a], check=True, capture_output=True, text=True).stdout.strip()
    console_child.run_console(subprocess.run, ["git", "init", "-q", r], check=True)
    g("config", "user.email", "t@t"); g("config", "user.name", "t")
    for rel in ("code/a.cpp", "scripts/tests/test_x.py", "tools/mc2texcook/cook.py"):
        p = Path(r, rel); p.parent.mkdir(parents=True, exist_ok=True); p.write_text("1\n")
    g("add", "-A"); g("commit", "-qm", "gated"); gated = g("rev-parse", "HEAD")
    Path(r, "scripts/tests/test_x.py").write_text("2\n"); g("commit", "-qam", "tests"); tests = g("rev-parse", "HEAD")
    assert dp.tests_only_since(r, gated, tests) == ["scripts/tests/test_x.py"]
    Path(r, "tools/mc2texcook/cook.py").write_text("2\n"); g("commit", "-qam", "cooker"); cooker = g("rev-parse", "HEAD")
    assert dp.tests_only_since(r, gated, cooker) is None          # a deploy cooker changes the payload: re-gate
    assert dp.tests_only_since(r, tests, gated) is None           # not an ancestor
