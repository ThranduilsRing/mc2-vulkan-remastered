"""The report keeps the latest state and requires an explicit engine verdict."""
import importlib.util
from pathlib import Path
import pytest


def test_scripted_move_requires_the_named_part_at_the_waypoint_before_deadline(monkeypatch):
    monkeypatch.setitem(driver.ISSUE_10_WAYPOINTS, "test", [(11, "Mobile HQ", 400, 400, 500, 600)])
    before = ("[MOVER v2 begin] t=14.0 count=2\n[MOVER v2] id=711 name=Flea team=1 pos=500,600,0\n"
              "[MOVER v2] id=709 name=MobileHQ team=1 pos=400,400,0\n")
    after = "[MOVER v2 begin] t=16.0 count=2\n[MOVER v2] id=709 name=MobileHQ team=1 pos=500,600,0\n"
    adjacent = "[MOVER v2 begin] t=15.0 count=2\n[MOVER v2] id=709 name=MobileHQ team=1 pos=513,600,0\n"
    assert not driver.check_waypoints(before + after, "test", "stock", 15)
    assert not driver.check_waypoints(before + adjacent, "test", "stock", 15)
    assert driver.check_waypoints(before + after, "test", "stock", 16)
    assert not driver.check_waypoints(adjacent, "test", "stock", 15)

spec = importlib.util.spec_from_file_location("play_mission", Path(__file__).resolve().parents[2] / "tools/play_mission.py")
driver = importlib.util.module_from_spec(spec)
spec.loader.exec_module(driver)


def test_state_changes_and_timeout():
    verdict, rows = driver.parse_report("""
[MISSION_OBJECTIVES v1] id=2 text_key=42 state=PENDING primary=true hidden=false
[MISSION_OBJECTIVES v1] id=2 text_key=42 state=PASS primary=true hidden=false
[MISSION_OBJECTIVES v1] id=3 text_key=43 state=FAIL primary=false hidden=false
[MISSION_VERDICT v1] verdict=TIMEOUT passed=1 failed=1 pending=0 time=60.00
""")
    assert rows[2]["state"] == "PASS"
    assert rows[3]["state"] == "FAIL"
    assert "verdict=TIMEOUT" in verdict


def test_missing_verdict_is_not_success():
    assert driver.parse_report("[HEADLESS] tick budget reached") == (None, {})


def test_driver_uses_headless_harness_and_requested_budget(monkeypatch, capsys):
    def run(cmd, **kwargs):
        assert "run_smoke.py" in cmd[1]
        assert "--headless" in cmd
        assert cmd[cmd.index("--ticks") + 1] == "1860"
        assert cmd[cmd.index("--sim-speed") + 1] == "1"
        assert cmd[cmd.index("--duration") + 1] == "90"
        assert kwargs["env"]["MC2_PLAY_MISSION_SECONDS"] == "60"
        assert kwargs["env"]["MC2_RNG_SEED"] == "42"
        return type("Result", (), {"returncode": 1, "stdout":
            "[MISSION_VERDICT v1] verdict=PASS passed=2 failed=0 pending=0 time=45.00\n"
            "[SMOKE v1] event=tick_budget ticks=1860\n"
            "[SMOKE v1] event=summary result=pass\n"
            "| mc2_01 | FAIL | heartbeat_freeze_play |\n"})()
    monkeypatch.setattr(driver.subprocess, "run", run)
    assert driver.main(["--mission", "mc2_01", "--minutes", "1"]) == 0
    assert "verdict=PASS" in capsys.readouterr().out


def test_batch_repeats_and_continues_after_failure(monkeypatch, capsys):
    calls = []
    def run(name, install, seconds, batch):
        calls.append((name, seconds, batch))
        return name == "mc2_01"
    monkeypatch.setattr(driver, "run_mission", run)
    assert driver.main(["--batch", "mc2_01,mc2_03", "mc2_01", "--minutes", "1"]) == 1
    assert calls == [("mc2_01", 60, True), ("mc2_03", 60, True), ("mc2_01", 60, True)]
    assert "passed=2 failed=1 total=3" in capsys.readouterr().out


def test_harness_failure_overrides_engine_pass(monkeypatch, capsys):
    monkeypatch.setattr(driver.subprocess, "run", lambda *a, **k: type("Result", (), {
        "returncode": 2, "stdout": "[MISSION_VERDICT v1] verdict=PASS time=1.00"})())
    assert driver.main(["--batch", "mc2_01"]) == 1
    text = capsys.readouterr().out
    assert "verdict=ERROR" in text
    assert "passed=0 failed=1 total=1" in text


@pytest.mark.parametrize("failure", [
    "| mc2_01 | FAIL | sim_overlap_violation |\n",
    "[RULES] HARD FAIL: unexpected policy\n",
])
def test_tick_budget_does_not_hide_real_guard_failures(monkeypatch, capsys, failure):
    text = ("[MISSION_VERDICT v1] verdict=PASS passed=1\n"
            "[SMOKE v1] event=tick_budget ticks=1860\n"
            "[SMOKE v1] event=summary result=pass\n"
            "| mc2_01 | FAIL | heartbeat_freeze_play |\n" + failure)
    monkeypatch.setattr(driver.subprocess, "run", lambda *a, **k: type("Result", (), {
        "returncode": 1, "stdout": text})())
    assert driver.main(["--batch", "mc2_01"]) == 1
    assert "reason=harness_failed" in capsys.readouterr().out


def test_goto_and_mod_flags_set_env_and_allow_any_mission(monkeypatch):
    def run(cmd, **kwargs):
        env = kwargs["env"]
        assert env["MC2_PLAY_MISSION_GOTO"] == "1706,5560"
        assert (env["MC2_ACTIVE_MOD"], env["MC2_MOD_DEPS"], env["MC2_BOOT_TO_BAY"]) == ("MC2X-DEE", "mc2x-compat", "campaign")
        assert "--allow-any-mission" in cmd
        return type("Result", (), {"returncode": 0, "stdout": "[MISSION_VERDICT v1] verdict=PASS passed=1\n"})()
    monkeypatch.setattr(driver.subprocess, "run", run)
    assert driver.main(["--mission", "basindrylands", "--goto", "1706,5560", "--mod", "MC2X-DEE:mc2x-compat:campaign"]) == 0


def test_no_goto_or_mod_leaves_run_unchanged(monkeypatch):
    def run(cmd, **kwargs):
        assert "MC2_PLAY_MISSION_GOTO" not in kwargs["env"] or kwargs["env"]["MC2_PLAY_MISSION_GOTO"] == __import__("os").environ.get("MC2_PLAY_MISSION_GOTO")
        assert "--allow-any-mission" not in cmd
        return type("Result", (), {"returncode": 0, "stdout": "[MISSION_VERDICT v1] verdict=PASS passed=1\n"})()
    monkeypatch.setattr(driver.subprocess, "run", run)
    monkeypatch.delenv("MC2_PLAY_MISSION_GOTO", raising=False)
    assert driver.main(["--mission", "mc2_01"]) == 0


@pytest.mark.parametrize("ai,reason,value", [
    ("stock", "player-stock", 0), ("smarter", "player-smarter-magic-1.45", 1)])
def test_ai_selects_options_and_requires_matching_policy(tmp_path, monkeypatch, ai, reason, value):
    options = tmp_path / "options.cfg"
    original = b"FITini\r\n[MechCommander2]\r\nl GameRulesAI = 0\r\n"
    options.write_bytes(original)
    monkeypatch.setenv("MC2_BRAIN_POLICY", "techbrain")
    def run(cmd, **kwargs):
        assert options.read_text().count("GameRulesAI") == 1
        assert f"l GameRulesAI = {value}" in options.read_text()
        assert "MC2_BRAIN_POLICY" not in kwargs["env"]
        assert "--allow-nondefault-rules" in cmd
        return type("Result", (), {"returncode": 0, "stdout":
            f"[BRAIN_POLICY] mission=mc2_01 policy=legacy reason={reason}\n"
            "[MISSION_OBJECTIVES v1] id=0 text_key=42 state=PASS primary=true hidden=false\n"
            "[MISSION_VERDICT v1] verdict=PASS time=30\n"})()
    monkeypatch.setattr(driver.subprocess, "run", run)
    assert driver.main(["--mission", "mc2_01", "--install", str(tmp_path), "--ai", ai]) == 0
    assert options.read_bytes() == original


@pytest.mark.parametrize("policy,extra,objective", [
    ("techbrain reason=player-commander", "", "PASS"),
    ("legacy reason=player-smarter-magic-1.45 magic-profile-missing,stock-brain", "", "PASS"),
    ("legacy reason=player-smarter-magic-1.45", "[ABL_FALLBACK]", "PASS"),
    ("legacy reason=player-smarter-magic-1.45", "[ABL_FATAL]", "PASS"),
    ("legacy reason=player-smarter-magic-1.45", "", "PENDING")])
def test_ai_rejects_invalid_proof(tmp_path, monkeypatch, policy, extra, objective):
    (tmp_path / "options.cfg").write_text("[MechCommander2]\n")
    monkeypatch.setattr(driver.subprocess, "run", lambda *a, **k: type("Result", (), {
        "returncode": 0, "stdout": f"[BRAIN_POLICY] mission=mc2_01 policy={policy}\n{extra}\n"
        f"[MISSION_OBJECTIVES v1] id=0 text_key=42 state={objective} primary=true hidden=false\n"
        "[MISSION_VERDICT v1] verdict=PASS time=30\n"})())
    assert driver.main(["--mission", "mc2_01", "--install", str(tmp_path), "--ai", "smarter"]) == 1


def test_ai_restores_options_when_harness_raises(tmp_path, monkeypatch):
    options = tmp_path / "options.cfg"
    original = b"[MechCommander2]\r\n"
    options.write_bytes(original)
    def fail(*args, **kwargs):
        raise OSError("launch failed")
    monkeypatch.setattr(driver.subprocess, "run", fail)
    with pytest.raises(OSError):
        driver.main(["--mission", "mc2_01", "--install", str(tmp_path), "--ai", "stock"])
    assert options.read_bytes() == original


def test_overlapping_ai_batches_leave_options_cfg_untouched(tmp_path, monkeypatch):
    import threading
    original = b"[MechCommander2]\r\nl GameRulesAI = 0\r\nb Other = TRUE\r\n"
    (tmp_path / "options.cfg").write_bytes(original)
    state = {"active": 0, "overlap": False}

    def run(cmd, **kwargs):
        state["active"] += 1
        state["overlap"] |= state["active"] > 1
        threading.Event().wait(0.2)
        state["active"] -= 1
        return type("Result", (), {"returncode": 0, "stdout": "[MISSION_VERDICT v1] verdict=PASS\n"})()
    monkeypatch.setattr(driver.subprocess, "run", run)
    threads = [threading.Thread(target=driver.run_mission, args=("mc2_01", str(tmp_path), 1), kwargs={"ai": ai})
               for ai in ("smarter", "stock", "smarter")]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not state["overlap"]
    assert (tmp_path / "options.cfg").read_bytes() == original


def _mover_log(rows):
    """Rows of (t, x, y, status, pstep cur, pstep total) as the audit prints them."""
    return "".join(
        f"[MOVER v2 begin] t={t:.1f} count=1\n[MOVER v2] id=33 name=Starslayer team=1 pos={x:.1f},{y:.1f},0.0 hp=1.00 "
        f"pilot=Reg order={st}/x target=-1 brain=0 mstate=1 pgoal=0.0,0.0,0.0 pstep={cur}/{tot} pcost=0 "
        "tgtpos=0.0,0.0,0.0\n" for t, x, y, st, cur, tot in rows)


_SPAWN = (-6208.0, -2069.0)


@pytest.mark.parametrize("rows", [
    # C1 displaced by a pursue path, never closing on the waypoint
    [(0, *_SPAWN, 0, 0, 0), (6, *_SPAWN, 0, 0, 40), (10, -6100.0, -2200.0, 0, 8, 40), (12, -6080.0, -2230.0, 4, 8, 40)],
    # C2 advanced two cells, froze, then died
    [(0, *_SPAWN, 0, 0, 0), (4, -6165.3, -2069.0, 0, 1, 60), (6, -6122.7, -2069.0, 0, 2, 60), (20, -6122.7, -2069.0, 4, 2, 60)],
    # C3 killed at spawn after collision bounces, path step never advanced
    [(0, *_SPAWN, 0, 0, 0), (4, -6165.3, -2069.0, 0, 0, 60), (6, -6122.7, -2069.0, 0, 0, 60), (8, -6122.7, -2069.0, 4, 0, 60)],
    # C4 teleported with a frozen path, then died
    [(0, *_SPAWN, 0, 0, 0), (4, -5400.0, -1400.0, 0, 0, 60), (6, -5400.0, -1400.0, 4, 0, 60)],
    # killed at spawn
    [(0, *_SPAWN, 0, 0, 0), (4, *_SPAWN, 4, 0, 60)],
    # progress made only after the death sample does not count; dead line prints pstep=-1/0 (A3)
    [(0, *_SPAWN, 0, 0, 0), (4, *_SPAWN, 4, -1, 0), (6, -5400.0, -1400.0, 4, -1, 0)],
])
def test_scripted_move_death_without_progress_fails(monkeypatch, rows):
    monkeypatch.setitem(driver.ISSUE_10_WAYPOINTS, "t", [(33, "Starslayer", *_SPAWN, -5312, -1216)])
    assert not driver.check_waypoints(_mover_log(rows), "t", "stock", 1200)


def test_scripted_move_progressed_then_killed_passes(monkeypatch):
    monkeypatch.setitem(driver.ISSUE_10_WAYPOINTS, "t", [(33, "Starslayer", *_SPAWN, -5312, -1216)])
    rows = [(0, *_SPAWN, 0, 0, 0), (4, -6000.0, -1900.0, 0, 3, 60), (8, -5800.0, -1700.0, 0, 7, 60),
            (10, -5800.0, -1700.0, 4, -1, 0)]
    assert driver.check_waypoints(_mover_log(rows), "t", "stock", 1200)


def test_scripted_move_guard_units_that_die_holding_pass_but_others_do_not(monkeypatch):
    """mc2_17 guards hold their post until the retreat order; the same death on any other unit is still a stall."""
    guard = [(0, *_SPAWN, 0, 0, 0), (6, *_SPAWN, 0, 0, 0), (9, *_SPAWN, 4, -1, 0)]
    row = (33, "Highlander (guard)", *_SPAWN, -5312, -1216)
    monkeypatch.setitem(driver.ISSUE_10_WAYPOINTS, "t", [row])
    assert not driver.check_waypoints(_mover_log(guard), "t", "stock", 1200)
    monkeypatch.setitem(driver.HOLDING_GUARD_PARTS, "t", (33,))
    assert driver.check_waypoints(_mover_log(guard), "t", "stock", 1200)
    survivor = guard[:2]  # a guard still alive at the deadline never reached its waypoint
    assert not driver.check_waypoints(_mover_log(survivor), "t", "stock", 1200)


@pytest.mark.parametrize("argv", [
    ["--batch", "issue-10", "--only", ""],            # an empty list used to mean "everything"
    ["--batch", "issue-10", "--only", "nonesuch"],    # an unknown token used to be dropped silently
    ["--batch", "issue-10", "--only", " , "],
    ["--mission", "mc2_01", "--only", "mc2_03"],      # --only used to be ignored outside the scripted batch
])
def test_only_is_validated_instead_of_silently_widening_or_ignored(monkeypatch, argv):
    monkeypatch.setattr(driver.subprocess, "run", lambda *a, **k: pytest.fail("a rejected --only must not launch the game"))
    with pytest.raises(SystemExit) as e:
        driver.main(argv)
    assert e.value.code == 2


def test_only_tolerates_spaces_around_known_missions(monkeypatch):
    ran = []
    monkeypatch.setattr(driver, "run_mission", lambda mission, *a, **k: ran.append(mission) or True)
    first = next(iter(driver.ISSUE_10_WAYPOINTS))
    assert driver.main(["--batch", "issue-10", "--only", f" {first} ,"]) == 0
    assert set(ran) == {first} and len(ran) == 2   # stock + smarter
