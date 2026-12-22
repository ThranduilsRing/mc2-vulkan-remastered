"""repin_stale --declared: limits --only to missions a Repin-Sim trailer declares."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import repin_stale  # noqa: E402


def test_declared_refuses_undeclared_only(monkeypatch, capsys):
    monkeypatch.setattr("_git_util.declared_repins", lambda root, rng: {"mc2_10"})
    assert repin_stale.main(["--declared", "a..b", "--only", "mc2_10,mc2_24"]) == 2
    assert "mc2_24" in capsys.readouterr().out
    monkeypatch.setattr(repin_stale, "scan", lambda: [])
    assert repin_stale.main(["--declared", "a..b", "--only", "mc2_10"]) == 0
