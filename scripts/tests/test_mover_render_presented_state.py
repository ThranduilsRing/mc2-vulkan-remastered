"""Mech3D/GV render() draws the presented pose and never the sim staging block the tick writes.

The write oracle (sep-movers-fx-2) found the tick overlapping the draw writes only these appearance members:
Mech3DAppearance sim*/pendingSim*/simPose* and GVAppearance simPosition_/simRotation_/simStatus_. render() may run
while the tick is in flight only as long as it reads none of them, nor the sim-side animation copy (unitAnim() while
simPresentationPass is false returns the tick-written simAnim_).
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# (file, signature of the function under test)
RENDER_FUNCTIONS = [
    ("mclib/mech3d_render.cpp", "long Mech3DAppearance::render"),
    ("mclib/gvactor_render.cpp", "long GVAppearance::render"),
    ("mclib/bdactor_render.cpp", "long TreeAppearance::render"),   # the tick writes no Tree member (oracle: 0 bytes)
]

SIM_STAGING = re.compile(
    r"\bsim[A-Z]\w*_\b|\bpendingSim\w*|\bbuildingSimPose_\b|\bsimulationAnimation\s*\(|\bpinnedSimulationAnimation\s*\("
    r"|\bsimAnim_\b|\bsimStatusView\s*\(|\bunitAnim\s*\(|\bupdateSimPose\s*\(")


def function_body(text: str, signature: str) -> str:
    start = text.index(signature)
    brace = text.index("{", start)
    depth = 0
    for i in range(brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[brace:i + 1]
    raise AssertionError("unbalanced braces after " + signature)


def code_only(body: str) -> str:
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    return re.sub(r"//[^\n]*", "", body)


def test_mover_render_reads_no_sim_staging():
    for rel, signature in RENDER_FUNCTIONS:
        body = code_only(function_body((ROOT / rel).read_text(encoding="utf-8", errors="replace"), signature))
        hits = sorted(set(SIM_STAGING.findall(body)))
        assert not hits, f"{signature} reads tick-owned state {hits}: take it from the presented pose or extract it"


def test_mover_render_has_no_overlap_marker_to_hide_a_live_read():
    for rel, signature in RENDER_FUNCTIONS:
        body = code_only(function_body((ROOT / rel).read_text(encoding="utf-8", errors="replace"), signature))
        assert "assertSimQuiescent" not in body, f"{signature}: the marker was retired with the write-oracle evidence"


def test_guard_catches_a_staging_read():
    bad = "long X::render() { return unitAnim().inJump + simPosition_.x + pendingSimRot_.w; }"
    found = {m.group(0).strip() for m in SIM_STAGING.finditer(code_only(function_body(bad, "long X::render")))}
    assert found == {"unitAnim(", "simPosition_", "pendingSimRot_"}
    assert not SIM_STAGING.search("presentedAnimation().inJump + position.x + hazeFactor")


def test_bldg_render_reads_its_extract_record_not_the_tick_members():
    """BldgAppearance::render: the tick writes position, rotation, selected, teamId, homeTeamRelationship and the animation
    state, so the body reads them only through drawRecord_ (locals shadow the members) and never calls the live IsStaticNow()."""
    text = (ROOT / "mclib/bdactor_render.cpp").read_text(encoding="utf-8", errors="replace")
    body = code_only(function_body(text, "long BldgAppearance::render"))
    for name, member in (("position", "rec.position"), ("rotation", "rec.rotation"), ("selected", "rec.selected"),
                         ("teamId", "rec.teamId"), ("homeTeamRelationship", "rec.homeTeamRelationship")):
        assert re.search(rf"const\s+\w+(?:::\w+)?\s+{name}\s*=\s*{re.escape(member)}\s*;", body), f"{name} must shadow the member with the record copy"
    assert not re.search(r"\bIsStaticNow\s*\(", body), "render must use isStaticNowInState(rec.animationState)"
    # unitAnim() is allowed once: filling the fallback record for a draw that never went through an extract
    assert len(re.findall(r"\bunitAnim\s*\(", body)) == 1,"unitAnim() only in the no-extract fallback record"
    assert "!drawRecord_.valid" in body


def test_bldg_extract_reads_unit_anim_const():
    """The non-const unitAnim() marks the terrain presentation dirty and clears animSettled_. captureDrawRecord runs at
    the extract for every object every frame, so a non-const read there kept every extracted building out of the
    static-resident set (marked again before the draw could settle it). Both record readers use the const overload."""
    sources = (("mclib/bdactor_static.cpp", "void BldgAppearance::captureDrawRecord"),
               ("mclib/bdactor_render.cpp", "long BldgAppearance::render"))
    for rel, signature in sources:
        body = code_only(function_body((ROOT / rel).read_text(encoding="utf-8", errors="replace"), signature))
        calls = list(re.finditer(r"\bunitAnim\s*\(", body))
        assert calls, f"{signature}: expected one unitAnim() read"
        for m in calls:
            assert body[:m.start()].rstrip().endswith("std::as_const(*this)."), f"{signature}: unitAnim() must go through std::as_const(*this)"
