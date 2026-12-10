"""Contract for the scenario verbs in code/missiongui_uicmd_verbs.cpp: test-gated, net-refused, replay-blocked, tag registered, documented."""
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
VERBS = ("destroy-building", "kill-generator", "select-object", "walk-unit-offscreen")


def _read(rel: str) -> str:
    return (REPO / rel).read_text(encoding="utf-8")


def test_every_verb_is_gated_before_it_acts():
    src = _read("code/missiongui_uicmd_verbs.cpp")
    body = src[src.index("bool MissionInterfaceManager::uiCmdVerbs"):]
    for verb in VERBS:
        i = body.index(f'"{verb}')
        j = body.index("testGate(c)", i)
        assert j - i < 400, f"{verb}: testGate must be the first thing the branch does"
    gate = src[src.index("bool testGate"):src.index("findMover(std::string_view")]
    assert "MC2_TEST_SPAWN" in gate and "mc2::net::active()" in gate


def test_verbs_are_wired_into_the_chain_and_blocked_while_recording():
    assert "uiCmdVerbs(c)" in _read("code/missiongui_uicmd_fixture.cpp")
    assert "commandVerbsTick();" in _read("code/missiongui_uicmd.cpp")
    replay = _read("code/command_replay.h")
    for verb in VERBS:
        assert verb not in replay, "a world-mutating verb must stay off the recording allow-list (fail closed)"


def test_log_tag_registered_and_docs_list_the_verbs():
    assert '"CMD_VERB"' in _read("GameOS/gameos/diagnostic_trace.cpp")
    doc = _read("docs/tier1_env_vars.md")
    for verb in VERBS:
        assert verb in doc
