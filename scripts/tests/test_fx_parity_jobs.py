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


def _bg_arm(tmp_path, name, t, fired=False, shift=False):
    d = tmp_path / name
    d.mkdir()
    (d / "run_sequence.log").write_text("[FX_FORCE_SPAWN loop] event=mech_fire slot=0 scenarioTime=1.0\n" if fired else "")
    (d / "seq_0003.json").write_text(json.dumps({"sim_identity": {"scenario_time": t}}))
    bg = np.full((200, 300, 3), 60, np.uint8)
    if shift:
        bg[20:160, 20:200] += 90
    Image.fromarray(bg).save(d / "seq_0003.png")
    return d


def _report_same_time(tmp_path, game, toy, manifest, *bg_dirs):
    rc = fpj.main(["report", "--manifest", str(manifest), "--game-dir", str(game), "--toy-dir", str(toy), "--out", str(tmp_path / "out"),
                   "--bg-dir", *map(str, bg_dirs)])
    return rc, (tmp_path / "out" / "parity.md").read_text()


def test_same_time_no_fire_arm_is_the_background(tmp_path):
    game, toy, manifest = _fixture(tmp_path)
    rc, md = _report_same_time(tmp_path, game, toy, manifest, _bg_arm(tmp_path, "bgA", 5.3), _bg_arm(tmp_path, "bgB", 5.29))
    assert rc == 0 and "| ppc | low12 | 1 |" in md and "match" in md


def test_same_time_arm_that_fired_or_is_off_time_is_rejected(tmp_path):
    game, toy, manifest = _fixture(tmp_path)
    rc, md = _report_same_time(tmp_path, game, toy, manifest, _bg_arm(tmp_path, "bgF", 5.3, fired=True))
    assert rc == 1 and "INVALID: BACKGROUND ARM FIRED" in md
    rc, md = _report_same_time(tmp_path, game, toy, manifest, _bg_arm(tmp_path, "bgT", 9.0))
    assert rc == 1 and "INVALID: NO SAME-TIME BACKGROUND" in md


def test_same_time_arm_with_a_moved_scene_is_a_cluttered_mask(tmp_path):
    game, toy, manifest = _fixture(tmp_path)
    rc, md = _report_same_time(tmp_path, game, toy, manifest, _bg_arm(tmp_path, "bgS", 5.3, shift=True))
    assert rc == 1 and "INVALID: MASK COVERS" in md


def test_fx_line_from_the_fire_log():
    log = ("[FX_FORCE_SPAWN bank] slot=0 master=145 name=PPC rc=0 mech=-4928.0,-5397.3,400.8 facing=1.000,0.000 aim=-4552.2,-5397.3,400.8\n"
           "[FX_FORCE_SPAWN packet] kind=bolt pos=-4903.5,-5383.6,440.2 tip=-4902.5,-5383.6,440.0 hit=-4552.2,-5397.3,400.8 aim=0,0,0 heading=87.77\n")
    assert fpj.fx_line_from_log(log) == ("24.5,13.7,39.4,375.8,0.0,0.0", (-4928.0, -5397.3))
    assert fpj.fx_line_from_log("no volley") is None


def test_opposite_signed_deltas_are_not_a_parity_match(tmp_path):
    fxp = importlib.util.module_from_spec(spec_fx := importlib.util.spec_from_file_location("fx_parity", ROOT / "tools/toy_scene/fx_parity.py"))
    spec_fx.loader.exec_module(fxp)
    bg = np.full((60, 80, 3), 128, np.uint8)
    up, down = bg.copy(), bg.copy()
    up[20:30, 10:60] += 100
    down[20:30, 10:60] -= 100
    for name, arr in (("bg", bg), ("up", up), ("down", down)):
        Image.fromarray(arr).save(tmp_path / f"{name}.png")
    p = lambda n: str(tmp_path / f"{n}.png")
    same = fxp.compare(p("up"), [p("bg")], p("up"), [p("bg")], 12)
    assert same["px_diff_pct"] == 0
    opp = fxp.compare(p("up"), [p("bg")], p("down"), [p("bg")], 12)
    assert opp["px_diff_pct"] == 100.0


def _run(tmp_path, name, fire_t, bolt):
    """A game fire run (own dir, filenames seq_0001/seq_0007 shared with every other run) plus its toy captures."""
    game = tmp_path / name
    game.mkdir()
    (game / "run_sequence.log").write_text(f"[FX_FORCE_SPAWN loop] event=mech_fire slot=0 scenarioTime={fire_t}\n")
    for n, t in (("seq_0001", fire_t - 0.1), ("seq_0007", fire_t + 0.297)):
        (game / f"{n}.json").write_text(json.dumps({"sim_identity": {"scenario_time": t}}))
    _png(game / "seq_0001.png")
    _png(game / "seq_0007.png", bolt)
    return game


def test_accumulated_manifest_keeps_each_rows_game_run(tmp_path):
    a = _run(tmp_path, "runA", 5.0, (80, 84, 100, 150))
    b = _run(tmp_path, "runB", 7.0, (30, 34, 10, 200))
    jobs, manifest, toy = tmp_path / "jobs.json", tmp_path / "manifest.json", tmp_path / "toy"
    toy.mkdir()
    for eff, game, bolt in (("ppc", a, (80, 84, 100, 150)), ("laser", b, (30, 34, 10, 200))):
        assert fpj.main(["jobs", "--game-dir", str(game), "--effect", eff, "--tag", "low12", "--camera", "1,1,1",
                         "--cam-target", "0,0,0", "--out", str(jobs), "--manifest", str(manifest)]) == 0
        _png(toy / f"toybg_{eff}_low12_seq_0007.png")
        _png(toy / f"toy_{eff}_low12_seq_0007.png", bolt)
    rows = json.loads(manifest.read_text())
    assert [Path(r["game_dir"]).name for r in rows] == ["runA", "runB"]
    out = tmp_path / "out"
    rc = fpj.main(["report", "--manifest", str(manifest), "--game-dir", str(a), "--toy-dir", str(toy), "--out", str(out), "--game-bg", "seq_0001.png"])
    md = (out / "parity.md").read_text()
    assert rc == 0, md   # the laser row is compared against run B's pixels, not run A's
    assert "| laser | low12 | 1 |" in md and "| ppc | low12 | 1 |" in md


def test_row_bg_dirs_are_persisted_and_used(tmp_path):
    game, toy, manifest = _fixture(tmp_path)
    arm = _bg_arm(tmp_path, "bgA", 5.3)
    rows = json.loads(manifest.read_text())
    rows[0]["bg_dirs"] = [str(arm)]
    manifest.write_text(json.dumps(rows))
    rc = fpj.main(["report", "--manifest", str(manifest), "--game-dir", str(game), "--toy-dir", str(toy), "--out", str(tmp_path / "out")])
    assert rc == 0, (tmp_path / "out" / "parity.md").read_text()


def test_background_arm_without_a_log_is_invalid_in_the_report(tmp_path):
    game, toy, manifest = _fixture(tmp_path)
    arm = _bg_arm(tmp_path, "bgN", 5.3)
    (arm / "run_sequence.log").unlink()
    rc, md = _report_same_time(tmp_path, game, toy, manifest, arm)
    assert rc == 1 and "NO SEQUENCE LOG" in md
