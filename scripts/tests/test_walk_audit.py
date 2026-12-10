"""Synthetic glTF test for tools/mech_import/walk_audit.py; no game data. Trigger: tools/mech_import/walk_audit.py."""
import base64
import json
import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.mech_import import walk_audit as W

SIM_MPS = 10.0            # gesture EndVel, metres a second
RUN_MPS = 17.0            # gesture 7 (run) EndVel: distinct, so swapped gesture indices fail
HEIGHT_M = 10.0           # chassis height in the fixture's scale table
FOOT_SWEEP = 0.3          # stance foot travels +-0.3 m about the hip over half a cycle


def _blob(chunks):
    out, views, accessors = b"", [], []
    for kind, count, data, extra in chunks:
        views.append({"buffer": 0, "byteOffset": len(out), "byteLength": len(data)})
        accessors.append({"bufferView": len(views) - 1, "componentType": 5126, "count": count, "type": kind, **extra})
        out += data
    return out, views, accessors


def _fixture(tmp_path, hold=False):
    """A biped whose feet swing +-FOOT_SWEEP along +Z in a 1 s cycle (stance sweeps back, swing returns)."""
    times = [0.0, 0.5, 1.0]
    sweep = [FOOT_SWEEP, -FOOT_SWEEP, FOOT_SWEEP]
    chunks = [("SCALAR", 3, struct.pack("<3f", *times), {"min": [0.0], "max": [1.0]})]
    for z in (sweep, [-v for v in sweep]):
        chunks.append(("VEC3", 3, b"".join(struct.pack("<3f", 0.0, -0.5, z[i] - 0.4) for i in range(3)), {}))
    chunks.append(("VEC3", 3, struct.pack("<9f", 0, 0, 0, 0, 2, 0, 1, 0, 0),
                   {"min": [0, 0, 0], "max": [1, 2, 0]}))
    blob, views, accessors = _blob(chunks)

    def joint(name, translation, children=()):
        return {"name": name, "translation": translation, **({"children": list(children)} if children else {})}
    nodes = [joint("j_Pelvis", [0, 1.0, 0], [1, 2, 5]), {"name": "body", "mesh": 0},
             joint("j_LThigh", [-0.2, 0, 0], [3]), joint("j_LCalf", [0, -0.5, 0.4], [4]), joint("j_LFoot", [0, -0.5, -0.4]),
             joint("j_RThigh", [0.2, 0, 0], [6]), joint("j_RCalf", [0, -0.5, 0.4], [7]), joint("j_RFoot", [0, -0.5, -0.4])]
    clip = {"name": "atlas_moveCoreWalkFwd",
            "samplers": [{"input": 0, "output": 1}, {"input": 0, "output": 2}],
            "channels": [{"sampler": 0, "target": {"node": 4, "path": "translation"}},
                         {"sampler": 1, "target": {"node": 7, "path": "translation"}}]}
    doc = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": nodes,
           "meshes": [{"primitives": [{"attributes": {"POSITION": 3}}]}],
           "buffers": [{"byteLength": len(blob), "uri": "data:application/octet-stream;base64," +
                        base64.b64encode(blob).decode()}],
           "bufferViews": views, "accessors": accessors, "animations": [clip]}
    glb = tmp_path / "mods" / "mw5_mechs" / "data" / "tgl" / "mw5_testmech.glb"
    glb.parent.mkdir(parents=True)
    glb.write_text(json.dumps(doc))                       # parity.Asset reads a JSON glTF as well as a GLB
    glb.with_suffix(".package.json").write_text(json.dumps({"chassisId": "mw5:testmech", "trueHeightM": 2.0}))
    glb.with_suffix(".ini").write_text(f"[Gestures4]\nEndVel={SIM_MPS}\n[Gestures7]\nEndVel={RUN_MPS}\n")
    root = tmp_path / "root" / "mclib"
    root.mkdir(parents=True)
    (root / "mech_import_scale.h").write_text(f'{{"testmech", {HEIGHT_M}f, true}},\n')
    return glb, tmp_path / "root"


def test_audit_reports_stride_locked_cadence_and_the_gain_that_brings_it_down(tmp_path):
    glb, root = _fixture(tmp_path)
    row = W.audit(glb, glb.with_suffix(".ini"), W.heights(root))
    scale = HEIGHT_M * W.WU_PER_METRE_SCALE / 2.0
    cycle_wu = 2 * 2 * FOOT_SWEEP * scale                   # two stances a cycle, each sweeping 2 * FOOT_SWEEP
    sim = SIM_MPS * W.WORLD_UNITS_PER_METER
    assert row["has_walk"] and not row["has_run"]
    assert row["walk_cadence"] == pytest.approx(sim / cycle_wu, rel=0.05)
    assert row["walk_cadence"] > 1.6                        # stride-locked: well over the target cadence
    assert 1.0 < row["walk_gain"] <= W.MAX_GAIN
    assert row["walk_cadence_gain"] == pytest.approx(W.TARGET_CADENCE_HZ, rel=0.03)
    assert row["walk_hold"] == 0.0 and row["walk_seam"] < 0.1


def test_gain_never_shortens_a_stride_and_is_capped_by_reach():
    assert W.strike(120.0, 40.0, 5.0) == pytest.approx(120.0 / (W.TARGET_CADENCE_HZ * 40.0))
    assert W.strike(120.0, 40.0, 1.5) == pytest.approx(1.5)
    assert W.strike(30.0, 40.0, 5.0) == 1.0
    assert W.strike(120.0, 40.0, 1.0) == 1.0


def test_hold_heavy_forward_clip_gives_way_to_the_moving_clip():
    speeds = {W.WALK: 20.0, W.RUN: 60.0}
    assert W.choose(W.WALK, 25.0, speeds) == W.WALK
    assert W.choose(W.WALK, 25.0, speeds, {W.WALK: 0.4, W.RUN: 0.0}) == W.RUN
    assert W.choose(W.WALK, 25.0, speeds, {W.WALK: 0.4, W.RUN: 0.4}) == W.WALK     # nothing better: keep it


def test_walk_and_run_sim_speeds_come_from_their_own_gestures(tmp_path):
    glb, root = _fixture(tmp_path)
    row = W.audit(glb, glb.with_suffix(".ini"), W.heights(root))
    assert row["sim_walk_wu"] == pytest.approx(SIM_MPS * W.WORLD_UNITS_PER_METER)
    assert row["sim_run_wu"] == pytest.approx(RUN_MPS * W.WORLD_UNITS_PER_METER)


def test_world_unit_constants_match_the_engine_sources():
    import re
    root = Path(__file__).resolve().parents[2]
    scale = (root / "mclib" / "mech_import_scale.h").read_text(encoding="utf-8", errors="replace")
    terrain = (root / "mclib" / "terrain.cpp").read_text(encoding="utf-8", errors="replace")
    m = re.search(r"worldUnitsPerMetre\s*=\s*([0-9.]+)f", scale)
    assert m and float(m.group(1)) == pytest.approx(W.WU_PER_METRE_SCALE)
    m = re.search(r"\bworldUnitsPerMeter\s*=\s*([0-9.]+)f", terrain)
    assert m and float(m.group(1)) == pytest.approx(W.WORLD_UNITS_PER_METER)


def test_a_mech_without_an_ini_still_reports_its_clip_seam_and_hold_and_rank_excludes_it(tmp_path):
    glb, root = _fixture(tmp_path)
    row = W.audit(glb, None, W.heights(root))
    assert row["walk_T"] == pytest.approx(1.0)              # clip-intrinsic values survive the missing sim speed
    assert row["walk_seam"] < 0.1 and row["walk_cadence"] == 0.0 and row["walk_rate"] == 0.0
    lines = []
    W.rank([dict(row, mech="noini", pack="mw5")], out=lines.append)
    assert any(l.startswith("incomplete") and "noini" in l for l in lines)
    assert not any(l.startswith("mw5 ") for l in lines)    # no median over zero-filled placeholders


def test_reach_gain_checks_the_segment_end_sample_too():
    hip = [0.0, 0.0, 0.0]
    foot = [[0.0, 0.0, 0.0], [0.0, 0.0, 0.0], [0.0, 0.0, 0.9]]      # frame 1 is planted (segment 1 -> 2); only its end sample is far
    assert W.reach_gain([foot], [[1]], 2, [hip], [1.0]) < W.MAX_GAIN


def test_a_clip_with_no_travel_or_duration_does_not_divide_by_zero():
    assert W.strike(0.0, 0.0, 2.0) == 1.0
