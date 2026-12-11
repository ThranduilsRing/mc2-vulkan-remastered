"""The vast box is retired (owner 12-08, SSH refused): the BOX file says so, box_run fails fast, merge_gate runs every row on the PC.

Before: `box_run --probe` ssh'd, answered 0 in 4 s while real rows hung, so merge_gate trusted it and the PC fallback never fired."""
import os
import subprocess
import sys
from pathlib import Path
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import box_run  # noqa: E402
import merge_gate  # noqa: E402


def _box_file(tmp_path, monkeypatch, text):
    path = tmp_path / "BOX"
    path.write_text(text, encoding="utf-8")
    monkeypatch.setattr(box_run, "BOX_FILE", str(path))
    monkeypatch.delenv("MC2_BOX_RETIRED", raising=False)
    return path


def test_retired_flag_read_from_the_box_file_on_every_call(tmp_path, monkeypatch):
    path = _box_file(tmp_path, monkeypatch, "# c\nretired=1\nhost=root@x\n")
    assert box_run.box_retired()
    path.write_text("host=root@x\nretired=0\n", encoding="utf-8")
    assert not box_run.box_retired()
    path.write_text("host=root@x\n", encoding="utf-8")
    assert not box_run.box_retired()
    monkeypatch.setenv("MC2_BOX_RETIRED", "1")
    assert box_run.box_retired()


def test_probe_fails_fast_without_touching_ssh(tmp_path, monkeypatch, capsys):
    _box_file(tmp_path, monkeypatch, "retired=1\n")
    monkeypatch.setattr(box_run, "run", lambda *a, **k: (_ for _ in ()).throw(AssertionError("ssh must not be spawned")))
    assert box_run.probe() == box_run.RETIRED_EXIT != 0
    assert "RETIRED" in capsys.readouterr().err


def test_every_box_only_command_is_refused_when_retired(tmp_path, monkeypatch, capsys):
    _box_file(tmp_path, monkeypatch, "retired=1\n")
    monkeypatch.setattr(box_run, "run", lambda *a, **k: (_ for _ in ()).throw(AssertionError("no ssh")))
    for argv in (["--probe"], ["--status"], ["--seed"], ["--cleanup", "x"], ["--resume", "a/b/c"], ["--wait", "1"]):
        monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(ROOT), *argv])
        assert box_run.main() == box_run.RETIRED_EXIT, argv
    assert "RETIRED" in capsys.readouterr().err


def test_rows_route_to_pc_run_by_default_when_retired_with_no_ssh_probe(tmp_path, monkeypatch, capsys):
    _box_file(tmp_path, monkeypatch, "retired=1\n")
    monkeypatch.setattr(box_run, "run", lambda *a, **k: (_ for _ in ()).throw(AssertionError("no ssh")))
    monkeypatch.setattr(box_run, "probe", lambda: (_ for _ in ()).throw(AssertionError("no probe when retired")))
    import pc_run
    seen = []
    monkeypatch.setattr(pc_run, "run_rows", lambda rows, repo, **k: seen.append((list(rows), k)) or 0)
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(ROOT), "--", "smoke-lite", "unit"])
    assert box_run.main() == 0
    assert seen == [(["smoke-lite", "unit"], {"dry_run": False})]
    assert "retired" in capsys.readouterr().err


def test_rows_pc_run_cannot_do_end_in_an_explicit_nonzero_when_retired(tmp_path, monkeypatch, capsys):
    _box_file(tmp_path, monkeypatch, "retired=1\n")
    monkeypatch.setattr(box_run, "run", lambda *a, **k: (_ for _ in ()).throw(AssertionError("no ssh")))
    import pc_run
    monkeypatch.setattr(pc_run, "PROOFS", tmp_path / "proofs")
    # syncval:imgui|resize|canary and unit-san now run on the PC (local_syncval/WSL); only these stay unsupported
    for row in ("nvprof:mc2_01", "syncval:no_such_arm", "no-such-row"):
        monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(ROOT), "--", row])
        assert box_run.main() == 2, row
    assert "NOT SUPPORTED on the PC" in capsys.readouterr().out


def test_merge_gate_never_probes_a_retired_box_and_falls_back_to_the_pc(tmp_path, monkeypatch):
    _box_file(tmp_path, monkeypatch, "retired=1\n")
    asked = []
    runner = lambda command, cwd=None, env=None: asked.append(command) or SimpleNamespace(returncode=0, stdout="")
    assert merge_gate.box_available(ROOT, {}, runner) is False
    assert asked == []                                   # no probe subprocess at all
    assert merge_gate.box_mission_load(["x", "--mission", "mc2_01"], ROOT, {}, runner) is None   # -> the PC mission-load row runs
    assert asked == []


def test_run_contracts_runs_on_the_pc_when_retired(tmp_path, monkeypatch, capsys):
    _box_file(tmp_path, monkeypatch, "retired=1\n")
    import contracts_cache as cc
    monkeypatch.setattr(cc, "clean_tip", lambda cwd: "t" * 40)
    monkeypatch.setattr(cc, "tip_passed", lambda *a: False)
    monkeypatch.setattr(cc, "affected_rows", lambda root, paths: {"gate_gen"})
    monkeypatch.setattr(merge_gate.console_child, "run_console", lambda f, cmd, **k: "b" * 40 if "rev-parse" in cmd else "")
    seen = []
    runner = lambda command, cwd=None, env=None: seen.append(command) or SimpleNamespace(returncode=0, stdout="pc")
    board = ROOT / "scripts/check-contracts.sh"
    assert board.is_file()
    command = ["bash", "scripts/check-contracts.sh", "--rows", "gate_gen"]
    # a row the box could take is run through the PC command unchanged
    monkeypatch.setattr(merge_gate, "box_command", lambda *a, **k: (_ for _ in ()).throw(AssertionError("box_run must not be invoked")))
    result = merge_gate.run_contracts(command, ROOT, {"MC2_GATE_BASE": "b" * 40}, runner)
    assert result.returncode == 0 and seen and seen[0] == command
