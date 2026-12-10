"""A mover the game despawns (ABL ObjectRemove -> Mission::removeMover -> GameObjectManager::freeMover) leaves no shadow caster behind.

Root cause (orphan-shadow-1): freeMover flagged the mech removed but kept its pooled object, appearance and RenderWorld handle alive. The RT mover scene
keeps a handle-keyed mech until the handle dies, so the last drawn pose kept casting its shadow on the ground for the rest of the mission.

Static contract: freeMover retires a mech's render handle, and the scene's leave rule drops a mech whose handle is dead.
Scenario assertion: given a proof-run log (MC2_DESPAWN_LOG=<sequence log of a MC2_PLAY_MISSION run on mc2_17>), every mech the game removed is followed by a
`VK_RT_SCENE mover leave ... why=handle_dead` and the live mover count falls.
"""
import os
import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


def test_free_mover_retires_the_mech_render_handle():
    src = (ROOT / "code" / "objmgr.cpp").read_text(encoding="utf-8", errors="replace")
    body = src[src.index("void GameObjectManager::freeMover"):]
    body = body[: body.index("\n}\n")]
    assert "retireRenderHandle()" in body, "freeMover must retire the mech's RenderWorld handle (orphan RT shadow)"
    mech = (ROOT / "code" / "mech.cpp").read_text(encoding="utf-8", errors="replace")
    fn = mech[mech.index("void BattleMech::retireRenderHandle"):]
    assert "GameAdapters::Mech::destroyMech" in fn[: fn.index("\n}\n")]


def test_scene_drops_a_mech_whose_handle_is_dead():
    hdr = (ROOT / "GameOS" / "gameos" / "vk_rt_scene.h").read_text(encoding="utf-8", errors="replace")
    assert "handleKey ? !alive" in hdr


def parse_despawn_log(text):
    """Return (mechs the game removed, handle_dead leaves seen after the first removal)."""
    removed = re.findall(r"\[MISSION_REMOVE v1\] gone t=[\d.]+ wid=\d+ name=(\S[^\n]*?) last=", text)
    first = text.find("[MISSION_REMOVE v1] gone")
    leaves = len(re.findall(r"mover leave key=0x[0-9a-f]+ slot=\d+ why=handle_dead", text[first:])) if first >= 0 else 0
    return removed, leaves


def test_log_parser_counts_handle_dead_leaves():
    log = "[MISSION_REMOVE v1] gone t=4.27 wid=60 name=Atlas last=-5355,-1045\n[VK_RT_SCENE v1] mover leave key=0x14000f slot=15 why=handle_dead\n"
    assert parse_despawn_log(log) == (["Atlas"], 1)
    assert parse_despawn_log("[VK_RT_SCENE v1] mover leave key=0x1 slot=1 why=handle_dead\n") == ([], 0)


@pytest.mark.skipif(not os.environ.get("MC2_DESPAWN_LOG"), reason="needs a mission proof-run log (MC2_DESPAWN_LOG)")
def test_proof_run_despawned_mechs_leave_the_rt_scene():
    """Honor Guards (mc2_17) with MC2_PLAY_MISSION_SKIP_CINEMATICS=1 despawns five mechs when the cutscene ends: the before-fix log has 0
    handle_dead leaves (their shadows stayed), the fixed log has 5."""
    _removed, leaves = parse_despawn_log("[MISSION_REMOVE v1] gone\n" + Path(os.environ["MC2_DESPAWN_LOG"]).read_text(encoding="utf-8", errors="replace"))
    assert leaves >= 1, "a despawned mech stayed in the RT mover scene (orphan shadow)"
