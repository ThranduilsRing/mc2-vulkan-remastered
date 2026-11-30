"""The fast merge row loads every shipped campaign and multiplayer map."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import merge_gate as gate
from smoke_lib.manifest import parse_manifest


def test_mission_load_wiring():
    steps = gate.plan(1)
    row = next(s for s in steps if s[0] == "mission-load")
    assert gate.tier_includes(row[0], 0)
    for full in (False, True):
        selected = gate.affected_plan([row], ["mclib/bdactor_tree_static.cpp"], full=full)
        assert "MC2_GATE_SKIP_REASON" not in selected[0][2]
    command = gate.install_plan([row], Path("G:/mc2-installs/gate-mission-load-1"))[0][1]
    assert command[1] == "scripts/run_smoke.py"
    assert command[command.index("--exe") + 1].replace("\\", "/") == "G:/mc2-installs/gate-mission-load-1/mc2.exe"
    assert command[command.index("--duration") + 1] == "0"
    assert "--headless" not in command and "--keep-logs" in command
    maps = {command[i + 1] for i, arg in enumerate(command) if arg == "--mission"}
    assert maps == {"mc2_03", "mc2_m08", "mc2_06", "mc2_18"}
    breadth = next(s for s in steps if s[0] == "mission-load-13")
    assert gate.stage_tier(breadth[0]) == 1
    assert breadth[1].count("--mission") == 13
    nightly = next(s for s in steps if s[0] == "mission-load-all")
    assert not gate.tier_includes(nightly[0], 0)
    assert gate.tier_includes(nightly[0], 2)
    command = nightly[1]
    tier = command[command.index("--tier") + 1]
    maps = {e.stem for e in parse_manifest(gate.ROOT / "tests/smoke/smoke_missions.txt") if e.tier == tier}
    assert maps == ({f"mc2_{i:02}" for i in range(1, 25)}
                    | {f"mc2_m{i:02}" for i in range(1, 11)} | {"mc2_m02a", "mc2_m02b"})


def test_load_only_requires_gameplay_but_not_video_or_perf_window():
    from smoke_lib.gates import GateConfig, evaluate
    from smoke_lib.logparse import LogSummary

    summary = LogSummary(instr_banner_seen=True, smoke_summary_result="pass",
                         mission_ready_ms=1000, content_summaries=1)
    summary.perf.samples = 1
    cfg = GateConfig(duration_s=0, stem="mc2_10", diag_tags=frozenset(),
                     window_ceilings={"stems": {"mc2_10": {"draws": 1}}})
    result = evaluate(summary, cfg, exit_code=0, walltime_s=1)
    assert result.passed and not result.warnings
    summary.perf.samples = 0
    assert "gameplay_frame_missing" in evaluate(summary, cfg, exit_code=0, walltime_s=1).buckets
    summary.perf.samples = 1
    summary.mission_ready_ms = None
    assert "gameplay_frame_missing" in evaluate(summary, cfg, exit_code=0, walltime_s=1).buckets
    summary.crash_handler_hit = True
    assert not evaluate(summary, cfg, exit_code=1, walltime_s=1).passed
