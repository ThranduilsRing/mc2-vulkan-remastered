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
