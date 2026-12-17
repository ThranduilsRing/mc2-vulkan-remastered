"""MC2_LAPTOP_HOST overrides the laptop address; the default is the 11-29 DHCP address."""
import importlib
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))

import laptop_gate  # noqa: E402


def test_host_default_and_env_override(monkeypatch, capsys):
    monkeypatch.delenv("MC2_LAPTOP_HOST", raising=False)
    assert importlib.reload(laptop_gate).HOST == "laptopuser@lan-host"
    monkeypatch.setenv("MC2_LAPTOP_HOST", "laptopuser@10.0.0.9")
    mod = importlib.reload(laptop_gate)
    assert mod.HOST == "laptopuser@10.0.0.9"
    monkeypatch.setattr(mod.subprocess, "run", lambda *a, **k: type("R", (), {"returncode": 255})())
    assert mod.laptop_reachable() is False
    err = capsys.readouterr().err
    assert "laptop not reachable at laptopuser@10.0.0.9" in err and "set MC2_LAPTOP_HOST" in err
    monkeypatch.delenv("MC2_LAPTOP_HOST")
    importlib.reload(mod)
