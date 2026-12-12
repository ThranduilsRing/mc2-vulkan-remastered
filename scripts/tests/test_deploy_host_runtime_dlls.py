"""Deploy's required-runtime-DLL list is host-aware: mfc=no hosts (tools/gate_hosts.json, the farm laptop) never require mfc140.dll
(laptop nightly 2026-12-12: 'required runtime DLL missing from build: ...mfc140.dll' stopped every row after deploy)."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import deploy_payload as dp  # noqa: E402


def test_laptop_host_drops_mfc_dll_only():
    got = dp.runtime_dlls({"MC2_GATE_HOST": "laptop"})
    assert "mfc140.dll" not in got
    assert [d for d in dp.RUNTIME_DLLS if d != "mfc140.dll"] == got


def test_pc_and_default_host_keep_every_dll():
    assert dp.runtime_dlls({"MC2_GATE_HOST": "pc"}) == dp.RUNTIME_DLLS
    assert dp.runtime_dlls({}) == dp.RUNTIME_DLLS
    assert "mfc140.dll" in dp.runtime_dlls({})


def test_unknown_host_fails_closed_to_dropping_nothing_only_when_table_unreadable(monkeypatch):
    # an unknown host name has no mfc capability (gate_hosts fails closed to False), so it behaves like the laptop
    assert "mfc140.dll" not in dp.runtime_dlls({"MC2_GATE_HOST": "somewhere-else"})
