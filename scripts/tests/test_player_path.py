"""run_player_path.py: scenario parsing, env hygiene, and an end-to-end run against a fake engine (no game launch)."""
import sys
import pytest

if sys.platform != "win32":
    pytest.skip("Windows play-path window messages and process handles", allow_module_level=True)
import textwrap
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import run_player_path as pp  # noqa: E402


# mechlab_parts: the mech lab with a purchased Starslayer; quickload_cursor: mission 2, the first mission with a capturable building (mission 1 has none)
BOOT_SHORTCUT_SCENARIOS = {"mechlab_parts", "quickload_cursor"}


def test_stock_scenarios_parse_and_end_with_mark_done():
    names = sorted(p.stem for p in pp.SCEN_DIR.glob("*.pp"))
    assert {"new_campaign", "load_game"} <= set(names)
    for n in names:
        sc = pp.parse_scenario(pp.SCEN_DIR / f"{n}.pp")
        assert sc["steps"][-1] == "mark done", n
        assert sc["expect"], f"{n}: a scenario without an expected log line proves nothing"
        assert not any(s.startswith("MC2_BOOT_TO") for s in sc["steps"]), "no boot shortcuts: the menu must be clicked"
        shortcuts = sorted(set(sc["env"]) & (set(pp.STRIP_ENV) | {"MC2_BOOT_TO_MECHLAB", "MC2_SOAK_AUTO_PURCHASE", "MC2_PURCHASE_ALL"}))
        # A boot shortcut set through `#! env` is the same shortcut: only these scenarios may use one, each for a state the menu clicks cannot reach.
        assert not shortcuts or n in BOOT_SHORTCUT_SCENARIOS, f"{n}: boot shortcut env {shortcuts}: the menu must be clicked"
    for n in BOOT_SHORTCUT_SCENARIOS:
        assert set(pp.parse_scenario(pp.SCEN_DIR / f"{n}.pp")["env"]) & set(pp.STRIP_ENV), f"{n}: no longer needs a shortcut, take it off the list"


def test_mod_scenarios_are_outside_the_stock_dir_and_assert_something():
    mods = ROOT / "tests" / "player_path_mods"
    for f in sorted(mods.glob("*.pp")):
        assert not (pp.SCEN_DIR / f.name).exists(), f"{f.name}: mod scenario also in the stock dir"
        sc = pp.parse_scenario(f)
        assert sc["steps"][-1] == "mark done" and sc["expect"], f.name


def test_parse_scenario_directives(tmp_path):
    f = tmp_path / "x.pp"
    f.write_text("#! timeout 12\n#! expect foo\n#! forbid bar\n# comment\nawait ready 5\nclick 1 2\nmark done\n", encoding="utf-8")
    sc = pp.parse_scenario(f)
    assert sc["timeout"] == 12.0 and sc["expect"] == ["foo"] and "bar" in sc["forbid"]
    assert sc["steps"] == ["await ready 5", "click 1 2", "mark done"]


def test_scenario_env_directive_is_parsed_and_malformed_one_is_refused(tmp_path):
    f = tmp_path / "x.pp"
    f.write_text("#! env MC2_CURSOR_LOG=1" + chr(10) + "#! env A=b=c" + chr(10) + "mark done", encoding="utf-8")
    assert pp.parse_scenario(f)["env"] == {"MC2_CURSOR_LOG": "1", "A": "b=c"}
    f.write_text("#! env NOVALUE" + chr(10) + "mark done", encoding="utf-8")
    with pytest.raises(ValueError):
        pp.parse_scenario(f)


def test_env_strips_smoke_and_boot_shortcuts(monkeypatch, tmp_path):
    for k in ("MC2_SMOKE_MODE", "MC2_BOOT_TO_BAY", "MC2_BOOT_TO_MISSION", "MC2_BOOT_VIDEO", "MC2_MENU_CANARY_SKIP_INTRO"):
        monkeypatch.setenv(k, "1")
    env = pp.build_env({"MC2_SIM_OVERLAP": "0"}, tmp_path / "s.script")
    assert not any(k in env for k in ("MC2_SMOKE_MODE", "MC2_BOOT_TO_BAY", "MC2_BOOT_TO_MISSION", "MC2_BOOT_VIDEO"))
    assert env["MC2_INPUT_SCRIPT"].endswith("s.script") and env["MC2_LOG"] == "1" and env["MC2_SIM_OVERLAP"] == "0"
    assert "FIRST60" in env["MC2_DIAG_TAGS"].split(",")
    # a scenario without `#! watch` still learns a relaunched child's pid (a lost child left solo_pick orphaned, 11-28)
    assert "CAMPAIGN_PICKER" in env["MC2_DIAG_TAGS"].split(",")


def test_refuses_owner_install(capsys):
    assert pp.main(["--install", "D:/mc2-installs/owner-test-2026-10-26"]) == 2


def test_fresh_options_refuses_the_owner_installs(tmp_path):
    for inst in ("A:/Games/mc2-opengl/mc2-win64-v0.4", "A:/Games/mc2-opengl/mc2-win64-v0.4c", "A:/Games/mc2-opengl/mc2-win64-v0.4/"):
        assert pp.owner_options_install(inst), inst
        assert pp.main(["--install", inst, "--scenario", "load_game", "--fresh-options"]) == 2
    lane = tmp_path / "pc-lane-01"
    lane.mkdir()
    (lane / "options.cfg").write_text("keep", encoding="utf-8")
    assert not pp.owner_options_install(lane)
    assert pp.main(["--install", str(lane), "--scenario", "load_game", "--fresh-options"]) == 2   # no mc2.exe: refused later
    assert (lane / "options.cfg").exists()


def test_gate_runs_the_mco_walks_only_where_mco_is_staged(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_GATE_NIGHTLY", raising=False)
    import merge_gate as gate
    steps = [("playpath", ["py", "scripts/run_player_path.py", "--scenario", "playpath"], {})]
    assert gate.install_plan(steps, tmp_path)[0][1][-1] == "playpath"
    (tmp_path / "mods" / "MechCommanderOmnitech").mkdir(parents=True)
    assert gate.install_plan(steps, tmp_path)[0][1][-1] == "playpath,mods_switch"
    steps = [(n, c, dict(e, MC2_GATE_NIGHTLY="1")) for n, c, e in steps]
    assert gate.install_plan(steps, tmp_path)[0][1][-1] == "playpath,mods_save,mods_load,mods_switch"
    for n in gate.MCO_PLAYPATHS:
        assert (ROOT / "tests" / "player_path_mods" / f"{n}.pp").exists() and not (pp.SCEN_DIR / f"{n}.pp").exists()


def test_save_redirect_is_required_and_per_run(tmp_path):
    import pytest
    with pytest.raises(SystemExit):
        pp.require_save_redirect({}, tmp_path)
    with pytest.raises(SystemExit):
        pp.require_save_redirect({"MC2_SAVE_DIR": str(pp.REAL_SAVE_DIR)}, tmp_path)
    with pytest.raises(SystemExit):
        pp.require_save_redirect({"MC2_SAVE_DIR": str(tmp_path.parent)}, tmp_path)
    ok = tmp_path / "savegame"
    assert pp.require_save_redirect({"MC2_SAVE_DIR": str(ok)}, tmp_path) == ok.resolve()


def test_fingerprint_must_match_head(monkeypatch, tmp_path):
    """merge-1119a gate1: player-path recorded PASS on the seed exe because it never checked the build fingerprint."""
    monkeypatch.delenv("MC2_SMOKE_REQUIRE_FINGERPRINT", raising=False)
    head = "a" * 40
    monkeypatch.setattr(pp.fingerprint, "resolve_reference", lambda root: {"mode": "head", "sha": head})
    banner = "[BUILD_FINGERPRINT v1] sha=%s dirty=0 branch=b built=now src=A:/x"
    assert pp.fingerprint_problems(banner % head[:12], tmp_path / "mc2.exe") == []
    assert any("MISMATCH" in p for p in pp.fingerprint_problems(banner % ("b" * 12), tmp_path / "mc2.exe"))
    assert pp.fingerprint_problems("no banner here", tmp_path / "mc2.exe")


def test_hitch_policy_is_explicit_from_merge_gate(tmp_path, monkeypatch):
    import merge_gate as gate
    monkeypatch.delenv('MC2_IN_GATE', raising=False)
    monkeypatch.setenv('MC2_GATE_HOST', 'pc')
    monkeypatch.setattr(gate, 'git', lambda *a: 'head')
    seen = []
    monkeypatch.setattr(gate, 'execute', lambda steps, *a: seen.extend(steps) or 0)
    for nightly in (False, True):
        seen.clear()
        args = ['--dry-run', '--full', '--stages', 'playpath', '--proofs-dir', str(tmp_path)]
        assert gate.main(args + (['--nightly'] if nightly else [])) == 0
        cmd = next(c for n, c, _ in seen if n == 'playpath')
        assert ('--warn-hitches' in cmd) is (not nightly)


def test_player_path_forwards_explicit_hitch_policy(tmp_path, monkeypatch):
    (tmp_path / 'mc2.exe').touch()
    seen = []
    def run(exe, sc, out, extra, **kw):
        seen.append(kw['warn_hitches'])
        return dict(result='PASS', wall_s=0, videos_opened=[], problems=[])
    monkeypatch.setattr(pp, 'run_scenario', run)
    for flag in ([], ['--warn-hitches']):
        assert pp.main(['--install', str(tmp_path), '--scenario', 'load_game', '--out', str(tmp_path)] + flag) == 0
    assert seen == [False, True]


def test_only_a_scenario_that_judges_frame_times_asks_for_the_card_alone(tmp_path, monkeypatch):
    (tmp_path / 'mc2.exe').touch()
    asked = []
    def run(*a, **kw):
        asked.append(pp.os.environ.get('MC2_HOST_LEASE_EXCLUSIVE'))
        return dict(result='PASS', wall_s=0, videos_opened=[], problems=[])
    monkeypatch.setattr(pp, 'run_scenario', run)
    for args in (['load_game'], ['rules_modrow_click', '--warn-hitches'], ['rules_modrow_click']):
        monkeypatch.setenv('MC2_HOST_LEASE_EXCLUSIVE', '')
        assert pp.main(['--install', str(tmp_path), '--out', str(tmp_path), '--scenario'] + args) == 0
    assert asked == ['', '', '1']


@pytest.mark.parametrize("first,second,expected,calls", [
    ("HARNESS", None, "PASS", 2),
    ("HARNESS", "HARNESS", "FAIL HARNESS", 2),
    ("HARNESS", "PRODUCT", "FAIL PRODUCT", 2),
    ("PRODUCT", None, "FAIL PRODUCT", 1),
])
def test_only_harness_failure_retries(tmp_path, monkeypatch, capsys, first, second, expected, calls):
    import json

    (tmp_path / "mc2.exe").touch()
    outcomes = iter((first, second))
    paths = []

    def run(exe, sc, out, extra, **kw):
        paths.append(out)
        kind = next(outcomes)
        out.mkdir(parents=True)
        return dict(result="FAIL" if kind else "PASS", failure_class=kind,
                    wall_s=0, videos_opened=[], problems=[])

    monkeypatch.setattr(pp, "run_scenario", run)
    assert pp.main(["--install", str(tmp_path), "--scenario", "load_game",
                    "--out", str(tmp_path)]) == (expected != "PASS")
    assert len(set(paths)) == calls
    assert f"[PLAYER_PATH] {expected} evidence=" in capsys.readouterr().out
    attempts = json.loads((tmp_path / "summary.json").read_text())[0]["attempts"]
    assert [a["failure_class"] for a in attempts] == [first, second][:calls]


def test_orphan_record_from_first_attempt_does_not_fail_retry(tmp_path, monkeypatch):
    from types import SimpleNamespace

    scenario = tmp_path / "retry.pp"
    scenario.write_text(r"#! forbid \[CRASHBUNDLE\]" + "\nmark done\n", encoding="utf-8")
    orphan = "[CRASHBUNDLE] Reason: unclean exit: session pid 123 bundle=previous"
    proc = SimpleNamespace(pid=456, stdout=iter([
        orphan + "\n",
        "[INPUT_SCRIPT v1] frame=1 cmd=mark harness-attached\n",
        "[INPUT_SCRIPT v1] frame=2 cmd=mark done\n",
    ]), poll=lambda: None, terminate=lambda: None, wait=lambda timeout: 0)
    monkeypatch.setattr(pp.nofocus, "spawn", lambda *a, **kw: proc)
    monkeypatch.setattr(pp.via_menu, "lease_check", lambda: {})
    monkeypatch.setattr(pp, "fingerprint_problems", lambda *a: [])
    monkeypatch.setattr(pp, "REAL_SAVE_DIR", tmp_path / "real-saves")
    out = tmp_path / "proof"
    result = pp.run_scenario(tmp_path / "mc2.exe", pp.parse_scenario(scenario), out, {})
    assert result["result"] == "PASS"
    assert orphan in (out / "game.log").read_text(encoding="utf-8")


def _fake_game(monkeypatch, tmp_path, rc=None):
    import time
    from types import SimpleNamespace
    import smoke_lib.playpath_checks as ppc
    gone = []

    def stdout():
        yield "[INPUT_SCRIPT v1] frame=1 cmd=mark harness-attached\n"
        script = tmp_path / "proof" / "input.script"
        for _ in range(100):   # the engine acknowledges `mark done` only once the harness has fed it
            if "mark done" in script.read_text(encoding="utf-8"):
                break
            time.sleep(0.05)
        yield "[INPUT_SCRIPT v1] frame=2 cmd=mark done\n"
        gone.append(1)   # the game exits by itself after acknowledging `mark done`

    proc = SimpleNamespace(pid=456, stdout=stdout(), poll=lambda: rc if gone and rc is not None else None,
                           terminate=lambda: None, wait=lambda timeout: 0, kill=lambda: None)
    proc.returncode = rc
    monkeypatch.setattr(pp.nofocus, "spawn", lambda *a, **kw: proc)
    monkeypatch.setattr(pp.via_menu, "lease_check", lambda: {})
    monkeypatch.setattr(pp, "fingerprint_problems", lambda *a: [])
    monkeypatch.setattr(pp, "REAL_SAVE_DIR", tmp_path / "real-saves")
    monkeypatch.setattr(ppc, "child_pids", lambda pid: [])


def test_nonzero_exit_after_mark_done_fails(tmp_path, monkeypatch):
    scenario = tmp_path / "exit.pp"
    scenario.write_text("mark done\n", encoding="utf-8")
    _fake_game(monkeypatch, tmp_path, rc=3)
    result = pp.run_scenario(tmp_path / "mc2.exe", pp.parse_scenario(scenario), tmp_path / "proof", {})
    assert result["result"] == "FAIL" and any("exit code 3" in p for p in result["problems"])


def test_zero_exit_after_mark_done_passes(tmp_path, monkeypatch):
    scenario = tmp_path / "exit0.pp"
    scenario.write_text("mark done\n", encoding="utf-8")
    _fake_game(monkeypatch, tmp_path, rc=0)
    result = pp.run_scenario(tmp_path / "mc2.exe", pp.parse_scenario(scenario), tmp_path / "proof", {})
    assert result["result"] == "PASS", result["problems"]


def test_stale_captures_in_reused_out_do_not_satisfy_nonblank(tmp_path, monkeypatch):
    pil = pytest.importorskip("PIL.Image")
    scenario = tmp_path / "shot.pp"
    scenario.write_text("#! nonblank shot\nmark done\n", encoding="utf-8")
    out = tmp_path / "proof"
    out.mkdir()
    import random
    img = pil.new("RGB", (64, 64))
    img.putdata([(random.randrange(256), random.randrange(256), random.randrange(256)) for _ in range(64 * 64)])
    img.save(out / "shot.tga")
    _fake_game(monkeypatch, tmp_path)
    result = pp.run_scenario(tmp_path / "mc2.exe", pp.parse_scenario(scenario), out, {})
    assert result["result"] == "FAIL" and any("screen shot" in p for p in result["problems"])
    assert not (out / "shot.tga").exists()
