"""sweep_campaign's game launch carries a private MC2_SAVE_DIR (the player's savegame folder stays untouched)."""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import sweep_campaign as sc  # noqa: E402


class _FakeProc:
    returncode = 0

    def wait(self, timeout=None):
        return 0


def test_launch_env_has_private_save_dir(tmp_path, monkeypatch):
    seen = {}

    def fake_spawn(cmd, **kw):
        seen["env"] = kw["env"]
        return _FakeProc()

    monkeypatch.setattr(sc.nofocus, "spawn", fake_spawn)
    real = Path.home() / ".mechcommander2" / "savegame"
    monkeypatch.setenv("MC2_SAVE_DIR", str(real))  # a stale parent value must not leak through
    monkeypatch.setattr(sys, "argv", ["sweep_campaign.py", "stock", "5", str(tmp_path)])
    try:
        sc.main()
    except SystemExit:
        pass
    d = Path(seen["env"]["MC2_SAVE_DIR"])
    assert d.is_dir() and d.parent == tmp_path, d
    assert d != real


def test_playthrough_requires_natural_objectives_and_advance(tmp_path):
    receipt = sc.PlaythroughReceipt("Exodus", tmp_path / "status.md")
    receipt.feed("[LOGISTICS_START v1] campaign=exodus mission=a_0_1 cbills=50000")
    assert receipt.mission == "a_0_1"
    receipt.feed("[MISSION_OBJECTIVES v1] id=0 state=PASS primary=true hidden=false")
    receipt.feed("[MISSION_VERDICT v1] verdict=PASS passed=1 failed=0 pending=0")
    assert not receipt.rows
    receipt.feed("[SOAK] launch mission=a_0_2 stage=1")
    assert receipt.rows[0][1:3] == ("a_0_1", "WON")
    receipt.feed("[LOGISTICS_START v1] campaign=exodus mission=stale cbills=50000")
    assert receipt.mission == "a_0_2"
    receipt.feed("[MISSION_OBJECTIVES v1] id=0 state=PENDING primary=true hidden=false")
    assert not receipt.feed("[MISSION_VERDICT v1] verdict=PASS passed=0 pending=1")
    assert receipt.rows[-1][2] == "BLOCKED"


def test_playthrough_rejects_autowin(tmp_path):
    import pytest
    receipt = sc.PlaythroughReceipt("Exodus", tmp_path / "status.md")
    with pytest.raises(RuntimeError, match="forced-win"):
        receipt.feed("[SOAK] autowin mission=a_0_1")


def test_playthrough_records_process_exit_code(tmp_path, monkeypatch):
    monkeypatch.setattr(sc.socket, "gethostname", lambda: "DESKTOP-Q11RABS")
    class CrashedProc:
        def poll(self):
            return 3221225477  # Windows access violation (0xc0000005).

        def wait(self):
            return self.poll()

    monkeypatch.setattr(sc, "resolve", lambda *args: {
        "active_mod": "example", "mc2_mod_deps_string": "", "fit": "campaign"})
    monkeypatch.setattr(sc.nofocus, "spawn", lambda *args, **kwargs: CrashedProc())
    assert sc.play_campaign(tmp_path / "mc2.exe", "example", tmp_path / "proofs") == 1
    assert "| CRASH |" in (tmp_path / "proofs/status.md").read_text()
    assert "process exit code=3221225477" in (tmp_path / "proofs/status.md").read_text()


def test_playthrough_capture_waits_for_simulation_and_camera():
    stages = {}
    def pilot(seconds):
        return f"[PLAYER_PILOT v1] time={seconds} x=12 y=34"
    assert not sc.playthrough_capture("a", "[MISSION_OBJECTIVES v1] id=0", stages)
    assert not sc.playthrough_capture("a", pilot(0), stages)
    assert sc.playthrough_capture("a", pilot(10), stages) == "camera 12 34 0 900 20\n"
    assert not sc.playthrough_capture("a", pilot(10), stages)
    assert sc.playthrough_capture("a", pilot(20), stages) == "screenshot play_a\n"
    assert not sc.playthrough_capture("a", pilot(30), stages)
    assert sc.playthrough_capture("b", pilot(10), stages).startswith("camera ")


def test_campaign_resolver_uses_named_campaign_instead_of_bundled_stock(tmp_path):
    import json
    import resolve_campaign_config as resolver
    mod = tmp_path / "mods" / "exodus"
    campaign = mod / "data/campaign"
    campaign.mkdir(parents=True)
    (mod / "mod.json").write_text(json.dumps({"name": "Exodus", "dependencies": []}))
    (campaign / "campaign.fit").write_text('st CampaignName = "Carver V"\nl MissionCount = 24\n')
    (campaign / "exodus.fit").write_text('st CampaignName = "  EXODUS "\nl MissionCount = 30\n')
    cfg = resolver.resolve_one("exodus", tmp_path / "mods", tmp_path)
    assert cfg["fit"] == "exodus"
    assert cfg["expected_missions"] == 30
    assert resolver.pick_primary_fit(["campaign", "exodus"]) == "campaign"
def test_play_campaign_can_resume_through_load_game(monkeypatch, tmp_path):
    import pytest
    import sweep_campaign as sweep
    monkeypatch.setattr(sweep.socket, "gethostname", lambda: "MacBook-Air-4.local")
    monkeypatch.setenv("MC2_CAMPAIGN_TEST_HOST", "macbook-air-4.local")

    monkeypatch.setenv("MC2_BOOT_TO_SCREEN", "loadgame")
    monkeypatch.setenv("MC2_DIAG_TAGS", "VFX_COMBAT")
    monkeypatch.setenv("MC2_PLAY_MISSION_SECONDS", "12000")
    monkeypatch.setattr(sweep, "resolve", lambda *args: {
        "active_mod": "example", "mc2_mod_deps_string": "", "fit": "campaign"})
    captured = {}

    def spawn(*args, **kwargs):
        captured.update(kwargs["env"])
        raise RuntimeError("environment captured")

    monkeypatch.setattr(sweep.nofocus, "spawn", spawn)
    with pytest.raises(RuntimeError, match="environment captured"):
        sweep.play_campaign(tmp_path / "mc2.exe", "example", tmp_path / "proofs")
    assert captured["MC2_BOOT_TO_SCREEN"] == "loadgame"
    assert "MC2_BOOT_TO_BAY" not in captured
    assert "VFX_COMBAT" in captured["MC2_DIAG_TAGS"].split(",")
    assert captured["MC2_PLAY_MISSION_SECONDS"] == "12000"


def test_play_campaign_refuses_pc_before_creating_files(monkeypatch, tmp_path):
    import pytest
    monkeypatch.setattr(sc.socket, "gethostname", lambda: "OWNER-PC")
    monkeypatch.delenv("MC2_CAMPAIGN_TEST_HOST", raising=False)
    with pytest.raises(RuntimeError, match="restricted to the configured test host DESKTOP-Q11RABS"):
        sc.play_campaign(tmp_path / "mc2.exe", "stock", tmp_path / "proofs")
    assert not (tmp_path / "proofs").exists()
