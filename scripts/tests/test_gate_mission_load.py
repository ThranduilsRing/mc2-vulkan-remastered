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
    assert command[command.index("--duration") + 1] == "1"
    assert "--headless" not in command and "--keep-logs" in command
    tier = command[command.index("--tier") + 1]
    maps = {e.stem for e in parse_manifest(gate.ROOT / "tests/smoke/smoke_missions.txt") if e.tier == tier}
    assert maps == ({f"mc2_{i:02}" for i in range(1, 25)}
                    | {f"mc2_m{i:02}" for i in range(1, 11)} | {"mc2_m02a", "mc2_m02b"})
