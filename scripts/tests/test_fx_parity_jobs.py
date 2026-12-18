"""tools/toy_scene/fx_parity_jobs.py (MECHS-FX-08): toy jobs from a game fire capture, and the per-effect parity table."""
import importlib.util
import json
from pathlib import Path

import pytest

np = pytest.importorskip("numpy")
Image = pytest.importorskip("PIL.Image")

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("fx_parity_jobs", ROOT / "tools/toy_scene/fx_parity_jobs.py")
fpj = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fpj)


def test_jobs_pair_fire_and_background_at_the_same_age():
    jobs, manifest = fpj.build_jobs("ppc", "low12", [("seq_0007.png", 0.297)], "90,12,520", "0,181.3,0", "15.3,4.5,33.4,0,375.7,0")
    assert [j["out"] for j in jobs] == ["toybg_ppc_low12_seq_0007.png", "toy_ppc_low12_seq_0007.png"]
    assert "--fx ppc --fx-line 15.3,4.5,33.4,0,375.7,0 --time 0.297" in jobs[1]["args"]
    assert "--fx" not in jobs[0]["args"] and jobs[0]["args"].endswith("--time 0.297")
    assert all("--camera 90,12,520 --cam-target 0,181.3,0" in j["args"] for j in jobs)
    assert manifest == [{"effect": "ppc", "tag": "low12", "game": "seq_0007.png", "age": 0.297,
                         "toy": "toy_ppc_low12_seq_0007.png", "toy_bg": ["toybg_ppc_low12_seq_0007.png"]}]


def test_camera_from_the_209_pose():
    pose = {"name": "low12", "pos": [2496.0, -1760.0, 0.0], "rot": 270.0, "proj": 12.0, "alt": 520.0}
    assert fpj.camera_from_pose(pose, (2496.0, -1941.3)) == ("270,12,520", "0.0,181.3,0")
    assert fpj.camera_from_pose(dict(pose, rot=45.0), (2500.0, -1760.0))[0].startswith("45,")


def test_every_fx08_effect_is_a_toy_preset():
    for eff in ("mlaser", "pulse", "ppc", "explosion", "smoke"):
        assert eff in fpj.EFFECTS
        assert f'"{fpj.EFFECTS[eff]}"' in (ROOT / "tools/toy_scene/toy_fx.cpp").read_text()
    with pytest.raises(ValueError):
        fpj.build_jobs("flamer", "x", [], "", "", "")


def test_summary_verdicts():
    good = {"effect": "smoke", "tag": "low12", "px_diff_pct": 10.0, "iou": 0.8, "game_len_px": 100.0, "toy_len_px": 105.0}
    bad = dict(good, effect="ppc", toy_len_px=50.0)
    s = {r["effect"]: r for r in fpj.summarize([good, bad, {"effect": "pulse", "tag": "low12", "px_diff_pct": None}])}
    assert s["smoke"]["verdict"] == "match"
    assert s["ppc"]["verdict"] == "MISMATCH" and s["ppc"]["len_ratio"] == 0.5
    assert s["pulse"]["verdict"] == "NO EFFECT PIXELS"


def _png(path, bolt=None):
    a = np.full((200, 300, 3), 60, np.uint8)
    if bolt:
        y0, y1, x0, x1 = bolt
        a[y0:y1, x0:x1] = (255, 120, 40)
    Image.fromarray(a).save(path)


def test_jobs_then_report_end_to_end(tmp_path):
    game, toy, out = tmp_path / "game", tmp_path / "toy", tmp_path / "out"
    game.mkdir(); toy.mkdir()
    (game / "run_sequence.log").write_text("[FX_FORCE_SPAWN loop] event=mech_fire slot=0 scenarioTime=5.0\n")
    for n, t in (("seq_0001", 4.9), ("seq_0007", 5.297)):
        (game / f"{n}.json").write_text(json.dumps({"sim_identity": {"scenario_time": t}}))
    _png(game / "seq_0001.png")
    _png(game / "seq_0007.png", (18, 22, 5, 55))
    jobs, manifest = tmp_path / "jobs.json", tmp_path / "manifest.json"
    assert fpj.main(["jobs", "--game-dir", str(game), "--effect", "mlaser", "--tag", "low12", "--camera", "90,12,520",
                     "--cam-target", "0,181.3,0", "--out", str(jobs), "--manifest", str(manifest)]) == 0
    rows = json.loads(manifest.read_text())
    assert [r["game"] for r in rows] == ["seq_0007.png"] and rows[0]["age"] == 0.297
    _png(toy / rows[0]["toy_bg"][0])
    _png(toy / rows[0]["toy"], (18, 22, 6, 54))
    rc = fpj.main(["report", "--manifest", str(manifest), "--game-dir", str(game), "--toy-dir", str(toy), "--out", str(out), "--game-bg", "seq_0001.png"])
    md = (out / "parity.md").read_text()
    assert rc == 0, md
    assert "| mlaser | low12 | 1 |" in md and "match" in md
    assert (out / "mlaser_low12_seq_0007_pick.png").exists()
    # a missing toy capture is reported, never silently skipped
    (toy / rows[0]["toy"]).unlink()
    assert fpj.main(["report", "--manifest", str(manifest), "--game-dir", str(game), "--toy-dir", str(toy), "--out", str(out), "--game-bg", "seq_0001.png"]) == 1
    assert "missing" in (out / "parity.csv").read_text()


def _fixture(tmp_path, bg_t=4.9, fire_t=5.297, scene_shift=False):
    game, toy = tmp_path / "game", tmp_path / "toy"
    game.mkdir(); toy.mkdir()
    (game / "run_sequence.log").write_text("[FX_FORCE_SPAWN loop] event=mech_fire slot=0 scenarioTime=5.0\n")
    for n, t in (("seq_0001", bg_t), ("seq_0007", fire_t)):
        (game / f"{n}.json").write_text(json.dumps({"sim_identity": {"scenario_time": t}}))
    bg = np.full((200, 300, 3), 60, np.uint8)
    fire = bg.copy()
    fire[80:84, 100:150] = (255, 120, 40)
    if scene_shift:
        fire[20:160, 20:200] += 90   # a moved mech / clutter that the no-fire frame does not have
    Image.fromarray(bg).save(game / "seq_0001.png")
    Image.fromarray(fire).save(game / "seq_0007.png")
    jobs, manifest = tmp_path / "jobs.json", tmp_path / "manifest.json"
    assert fpj.main(["jobs", "--game-dir", str(game), "--effect", "ppc", "--tag", "low12", "--camera", "1,1,1",
                     "--cam-target", "0,0,0", "--out", str(jobs), "--manifest", str(manifest)]) == 0
    row = json.loads(manifest.read_text())[0]
    Image.fromarray(bg).save(toy / row["toy_bg"][0])
    toyfire = bg.copy()
    toyfire[80:84, 100:150] = (255, 120, 40)
    Image.fromarray(toyfire).save(toy / row["toy"])
    return game, toy, manifest


def _report(tmp_path, game, toy, manifest):
    rc = fpj.main(["report", "--manifest", str(manifest), "--game-dir", str(game), "--toy-dir", str(toy), "--out", str(tmp_path / "out"),
                   "--game-bg", "seq_0001.png"])
    return rc, (tmp_path / "out" / "parity.md").read_text()


def test_identical_fixture_matches(tmp_path):
    rc, md = _report(tmp_path, *_fixture(tmp_path))
    assert rc == 0 and "| ppc | low12 | 1 |" in md and "match" in md


def test_missing_background_is_invalid_not_a_false_match_or_mismatch(tmp_path):
    rc, md = _report(tmp_path, *_fixture(tmp_path, scene_shift=True))
    assert rc == 1 and "INVALID: MASK COVERS" in md and "| match |" not in md


def test_background_after_the_volley_is_rejected(tmp_path):
    rc, md = _report(tmp_path, *_fixture(tmp_path, bg_t=5.1))
    assert rc == 1 and "INVALID: BACKGROUND IS NOT PRE-VOLLEY" in md


def test_wrong_toy_age_is_rejected(tmp_path):
    game, toy, manifest = _fixture(tmp_path)
    rows = json.loads(manifest.read_text())
    rows[0]["age"] = 0.5   # the toy would be drawn at 0.5 s for a 0.297 s game frame
    manifest.write_text(json.dumps(rows))
    rc, md = _report(tmp_path, game, toy, manifest)
    assert rc == 1 and "INVALID: WRONG AGE" in md


def test_not_run_rows_fail_the_matrix(tmp_path):
    game, toy, manifest = _fixture(tmp_path)
    rc = fpj.main(["report", "--manifest", str(manifest), "--game-dir", str(game), "--toy-dir", str(toy), "--out", str(tmp_path / "out"),
                   "--game-bg", "seq_0001.png", "--not-run", "smoke:low12:no loadout"])
    assert rc == 1 and "NOT RUN: no loadout" in (tmp_path / "out" / "parity.md").read_text()


@pytest.mark.parametrize(("drift", "verdict"), [
    ({}, "match"),
    ({"scenario_time": 5.298}, "INVALID: BACKGROUND TICK"),
    ({"sim_frame": 160}, "INVALID: BACKGROUND TICK"),
    ({"cap_rot": 45.0}, "INVALID: BACKGROUND POSE"),
    ({"forced_fire": True}, "INVALID: BACKGROUND ARM"),
])
def test_separate_game_arms_require_same_tick_and_pose(tmp_path, drift, verdict):
    game, toy, manifest = _fixture(tmp_path)
    background = tmp_path / "background"
    background.mkdir()
    name = "seq_0007"
    pose = {"mission": "mc2_01", "cap_pos": [1.0, 2.0, 3.0], "cap_rot": 90.0,
            "cap_proj": 12.0, "cap_alt": 520.0}
    sim = {"scenario_time": 5.297, "sim_frame": 159}
    (game / f"{name}.json").write_text(json.dumps(dict(pose, sim_identity=sim)))
    bg_sim = {key: drift.get(key, value) for key, value in sim.items()}
    bg_pose = {key: drift.get(key, value) for key, value in pose.items()}
    (background / f"{name}.json").write_text(json.dumps(dict(bg_pose, sim_identity=bg_sim)))
    (background / f"{name}.png").write_bytes((game / "seq_0001.png").read_bytes())
    (background / "run_sequence.log").write_text(
        "[FX_FORCE_SPAWN v1] event=mech_fire slot=0 scenarioTime=5.0\n"
        if drift.get("forced_fire") else "no-fire sequence\n"
    )
    out = tmp_path / "out"
    rc = fpj.main(["report", "--manifest", str(manifest), "--game-dir", str(game),
                   "--game-bg-dir", str(background), "--toy-dir", str(toy), "--out", str(out)])
    assert rc == (0 if verdict == "match" else 1)
    assert verdict in (out / "parity.md").read_text()
