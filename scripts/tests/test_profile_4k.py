"""profile_4k hardening: nearest-rank percentiles, coverage, duplicate/stale input, receipt identity, missing scenes."""
import argparse
import json
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import run_battle_bench as bench  # noqa: E402
import profile_4k  # noqa: E402

EXE, SHA = "e" * 64, "a" * 40


def frames(n=2000, gpu_bad=(), dup=False):
    rows = [{"type": "clock", "frame": 0}]
    for f in range(n):
        rows.append({"type": "cpu", "frame": f, "ms": 10.0})
        rows.append({"type": "gpu", "frame": f, "ms": 2.0, "passes": {"P": 2.0}, "recorded": 3, "valid": 2 if f in gpu_bad else 3})
    if dup:
        rows.append({"type": "cpu", "frame": 900, "ms": 10.0})
    return rows


def scene_dir(tmp_path, name, rows, **receipt):
    d = tmp_path / name
    d.mkdir()
    (d / "frames.jsonl").write_text("\n".join(json.dumps(r) for r in rows) + "\n", encoding="utf-8")
    rec = {"quiet_gate_passed": True, "exe_sha256": EXE, "expected_sha": SHA, "size": [3840, 2160], "gpu": "xtx"} | receipt
    (d / "machine-load.json").write_text(json.dumps(rec), encoding="utf-8")
    return d


def test_nearest_rank_matches_hand_computation():
    v = [5, 1, 4, 2, 3, 9, 8, 7, 6, 10]
    assert profile_4k.nearest_rank(v, 50) == 5      # ceil(0.5*10)=5th smallest, not the interpolated 5.5
    assert profile_4k.nearest_rank(v, 99) == 10
    assert profile_4k.nearest_rank(v, 100) == 10
    assert profile_4k.dist(v)["p50_ms"] == 5 and profile_4k.dist(v)["median_ms"] == 5.5
    with pytest.raises(ValueError):
        profile_4k.nearest_rank([], 50)
    with pytest.raises(ValueError):
        profile_4k.nearest_rank(v, 0)


def test_incomplete_gpu_rows_are_counted_not_silent(monkeypatch, tmp_path):
    monkeypatch.setattr(bench, "read_frames", lambda _: frames(gpu_bad={700, 701, 702}))
    cpu, gpu, _, counts = profile_4k.load_scene_full(tmp_path)
    assert counts["gpu_rejected_incomplete"] == 3 and counts["cpu_frames_without_gpu"] == 3
    assert len(cpu) - len(gpu) == 3


def test_coverage_rejects_short_and_gappy_scenes(monkeypatch, tmp_path):
    ok = {"cpu_frames": 2000, "cpu_frames_without_gpu": 5}
    profile_4k.check_scene("s", [1.0] * 1500, [1.0] * 1500, ok)
    with pytest.raises(ValueError, match="need 1000"):
        profile_4k.check_scene("s", [1.0] * 999, [1.0] * 1500, ok)
    with pytest.raises(ValueError, match="lack a complete GPU row"):
        profile_4k.check_scene("s", [1.0] * 1500, [1.0] * 1500, ok | {"cpu_frames_without_gpu": 50})
    with pytest.raises(ValueError, match="nonfinite"):
        profile_4k.check_scene("s", [1.0] * 1499 + [float("nan")], [1.0] * 1500, ok)


def test_duplicate_cpu_frames_are_rejected(monkeypatch, tmp_path):
    monkeypatch.setattr(bench, "read_frames", lambda _: frames(dup=True))
    with pytest.raises(ValueError, match="duplicate cpu frame"):
        profile_4k.load_scene_full(tmp_path)


@pytest.mark.parametrize("change,match", [({"exe_sha256": "f" * 64}, "exe_sha256"), ({"expected_sha": "b" * 40}, "expected_sha"),
                                          ({"size": [1920, 1080]}, "size"), ({"quiet_gate_passed": False}, "quiet gate")])
def test_receipt_identity_rejects_stale_or_mixed(tmp_path, change, match):
    d = scene_dir(tmp_path, "s", frames(10), **change)
    with pytest.raises(ValueError, match=match):
        profile_4k.check_receipt(d, EXE, SHA, (3840, 2160))


def test_missing_receipt_is_rejected(tmp_path):
    (tmp_path / "s").mkdir()
    with pytest.raises(ValueError, match="no machine-load.json"):
        profile_4k.check_receipt(tmp_path / "s", EXE, SHA, (3840, 2160))


def args_for(out, scenes):
    return argparse.Namespace(out=out, sha=SHA, scenes=scenes, width=3840, height=2160, dwell=8.0, gpu="xtx", onscreen=False, min_samples=1000)


def test_analyze_reports_and_rejects_missing_scene(tmp_path, capsys):
    scene_dir(tmp_path, "mc2_01", frames())
    assert profile_4k.analyze(args_for(tmp_path, "mc2_01,mc2_10")) == 1
    assert "mc2_10 is missing" in capsys.readouterr().out
    assert not (tmp_path / "profile-4k.md").exists()
    assert profile_4k.analyze(args_for(tmp_path, "mc2_01")) == 0
    rep = json.loads((tmp_path / "profile-4k.json").read_text(encoding="utf-8"))["scenes"][0]
    assert rep["cpu_frame"]["p50_ms"] == 10.0 and rep["meta"]["gpu"] == "xtx" and rep["counts"]["cpu_frames"] == 1501
    assert "| mc2_01 | 1501 |" in (tmp_path / "profile-4k.md").read_text(encoding="utf-8")


def test_analyze_rejects_mixed_executables(tmp_path, capsys):
    scene_dir(tmp_path, "mc2_01", frames())
    scene_dir(tmp_path, "mc2_10", frames(), exe_sha256="f" * 64)
    assert profile_4k.analyze(args_for(tmp_path, "mc2_01,mc2_10")) == 1
    assert "mixed executables" in capsys.readouterr().out


def test_owner_scenes_use_the_owner_poses():
    mission, pose = profile_4k.owner_pose("owner_100933")
    assert mission == "mc2_01" and pose["alt"] == 1729.8385 and pose["park_frame"] == 30000
    assert profile_4k.owner_pose("owner_wolfman")[0] == "mc2_10"
    assert {"owner_100933", "owner_wolfman"} <= set(profile_4k.ALL_SCENES)


def test_elevation_scene_pose_order():
    mission, pose, night = profile_4k.elevation_scene("mc2_10@p12+night")
    assert (mission, pose["name"], pose["proj"], night) == ("mc2_10", "p12", 12, True)
    mission, poses, night = profile_4k.elevation_scene("mc2_10@p25_p12_p60")
    assert [p["name"] for p in poses] == ["p25", "p12", "p60"] and [p["proj"] for p in poses][:2] == [25, 12] and not night


def hitch_scene(monkeypatch, tmp_path, cpu_base, spikes, name="s"):
    """2000 frames at cpu_base ms (gpu 2 ms, pass A 1 + pass B 1); spikes = {frame: (cpu_ms, gpu_ms, passA, passB)}."""
    rows = [{"type": "clock", "frame": 0}]
    for f in range(2000):
        c, g, a, b = spikes.get(f, (cpu_base, 2.0, 1.0, 1.0))
        rows.append({"type": "cpu", "frame": f, "ms": c})
        rows.append({"type": "gpu", "frame": f, "ms": g, "passes": {"A": a, "B": b}, "recorded": 3, "valid": 3})
    monkeypatch.setattr(bench, "read_frames", lambda _: rows)
    return profile_4k.analyze_scene(name, tmp_path, {})


def test_threshold_is_or_not_max(monkeypatch, tmp_path):
    # median 4: threshold min(8, 16.7) = 8, so 9 ms flags and 7.9 does not (old max() rule needed 16.7)
    s = hitch_scene(monkeypatch, tmp_path, 4.0, {1500: (9.0, 2.0, 1.0, 1.0), 1501: (7.9, 2.0, 1.0, 1.0)})
    assert s["hitch_threshold_ms"]["cpu"] == 8.0
    assert [h["frame"] for h in s["hitches"] if h["kind"] == "cpu"] == [1500]
    # median 10: threshold min(20, 16.7) = 16.7, so 17 flags and 16.0 does not (old max() rule needed 20)
    s = hitch_scene(monkeypatch, tmp_path, 10.0, {1500: (17.0, 2.0, 1.0, 1.0), 1501: (16.0, 2.0, 1.0, 1.0)})
    assert s["hitch_threshold_ms"]["cpu"] == 16.7
    assert [h["frame"] for h in s["hitches"] if h["kind"] == "cpu"] == [1500]
    assert s["hitches"][0]["threshold_ms"] == 16.7 and s["hitches"][0]["excess_ms"] == 7.0


def test_gpu_attribution_and_tie_break(monkeypatch, tmp_path):
    # gpu median 2 -> threshold 4; frame 1500 spikes A by 3, frame 1501 spikes A and B equally: tie breaks to the lower zone name
    s = hitch_scene(monkeypatch, tmp_path, 10.0, {1500: (10.0, 5.0, 4.0, 1.0), 1501: (10.0, 5.0, 2.5, 2.5)})
    gpu = {h["frame"]: h["zone"] for h in s["hitches"] if h["kind"] == "gpu"}
    assert gpu == {1500: "A", 1501: "A"}


def test_ranking_order_and_per_scene_groups():
    def h(scene, zone, ms, ex, frame, kind="gpu"):
        return {"scene": scene, "frame": frame, "kind": kind, "ms": ms, "excess_ms": ex, "zone": zone, "threshold_ms": 4.0, "pose": None}
    scenes = [{"hitches": [h("s1", "Z", 9, 7, 10), h("s1", "Z", 12, 10, 11), h("s2", "Z", 8, 6, 5), h("s2", "Y", 8, 6, 6), h("s1", "X", 30, 17, 3)]}]
    r = profile_4k.rank_hitches(scenes)
    # excess: s1/Z 17, s1/X 17 (tie -> zone X first), s2/Y 6 and s2/Z 6 (tie -> zone Y first)
    assert [(g["scene"], g["zone"]) for g in r] == [("s1", "X"), ("s1", "Z"), ("s2", "Y"), ("s2", "Z")]
    z = r[1]
    assert z["count"] == 2 and z["excess"] == 17 and z["max_ms"] == 12 and z["worst_frame"] == 11 and "s1 frame 11" in z["repro"]


def test_audit_identity_and_seed_rows(monkeypatch, tmp_path):
    s = hitch_scene(monkeypatch, tmp_path, 10.0, {1500: (17.0, 5.0, 4.0, 1.0), 1501: (30.0, 2.0, 1.0, 1.0)}, name="battle-night")
    audit = profile_4k.hitch_audit([s])
    cpu = next(a for a in audit if a["kind"] == "cpu")
    # both cpu spikes have no phase counter excess: unattributed, still counted
    assert (cpu["flagged"], cpu["grouped"], cpu["unattributed"], cpu["ok"]) == (2, 0, 2, True)
    gpu = next(a for a in audit if a["kind"] == "gpu")
    assert (gpu["flagged"], gpu["grouped"], gpu["unattributed"]) == (1, 1, 0)
    ranked = profile_4k.rank_hitches([s])
    seeds = {a: b for a, b, _ in profile_4k.seed_table([s], ranked)}
    assert seeds["night-battle spikes"] == "RECONCILED"
    assert seeds["mc2_m05 p99 89 ms (box-sweep-1)"] == "NOT IN PROFILE SET"
    assert seeds["separateOverlappingPlacement 3.4 ms (tree-hitch-1)"] == "NOT IN PROFILE SET"
    out = tmp_path / "out"
    out.mkdir()
    profile_4k.write_reports(out, "abc", [s], "note")
    text = (out / "HITCHES.md").read_text(encoding="utf-8")
    assert "min(2 x median" in text and "suspected lever" in text and "Seed reconciliation" in text and "MISMATCH" not in text


# PERF-54 (plans/PERF-54-first-pose-intro-camera-fix-1217.md): the timed pose must be the drawn pose.
def _view(frame, x=10.0, y=20.0, yaw=90.0, alt=150.0, pitch=12.0):
    return {"type": "view", "frame": frame, "pos": [x, y], "yaw": yaw, "alt": alt, "pitch": pitch}


def _cam(frame, x=10.0, y=20.0, yaw=90.0, alt=150.0, pitch=12.0, movie=0):
    return {"type": "camera", "frame": frame, "pos": [x, y, 5.0], "yaw": yaw, "alt": alt, "pitch": pitch, "movie": movie}


def test_camera_matching_the_commanded_pose_passes():
    rows = [_view(100)] + [_cam(f) for f in range(100, 400)] + [_view(400, yaw=270.0)] + [_cam(f, yaw=270.0) for f in range(400, 700)]
    assert profile_4k.camera_problems(rows) == []


def test_intro_script_override_is_an_invalid_capture():
    # r07: bench_view acked, then the deferred script write moved the camera (pitch 24.5, yaw 178.75) and movie mode stayed on.
    rows = [_view(100)] + [_cam(f, x=-1788.6, y=791.1, pitch=24.5, yaw=178.75, movie=1) for f in range(100, 400)]
    assert profile_4k.camera_problems(rows) == ["pose 0 (view frame 100): movie mode never ended"]
    rows = [_view(100)] + [_cam(f, x=-1788.6, y=791.1, pitch=24.5, yaw=178.75) for f in range(100, 400)]
    problems = profile_4k.camera_problems(rows)
    assert len(problems) == 1 and "pose 0" in problems[0] and "'pitch': 12.5" in problems[0]


def test_letterbox_end_after_the_pose_moves_the_settled_frame():
    # lane 172 run2 (mc2_01): the pose drew at once, the skipped intro's letterbox ended 58 frames later; a later movie frame is refused.
    rows = [_view(430)] + [_cam(f, movie=int(f < 488)) for f in range(430, 700)]
    assert profile_4k.camera_problems(rows) == [] and profile_4k._pose_windows(rows)[2][0][2] == 488
    assert "movie=1" in profile_4k.camera_problems(rows + [_cam(700, movie=1)])[0]


def test_settle_window_and_yaw_wrap():
    rows = [_view(100, yaw=359.9)] + [_cam(f, yaw=0.1 if f >= 130 else 45.0) for f in range(100, 400)]
    assert profile_4k.camera_problems(rows) == []   # the first POSE_SETTLE_FRAMES are not judged; 359.9 vs 0.1 is 0.2 deg


def test_views_without_camera_rows_are_refused():
    assert profile_4k.camera_problems([_view(100)])[0].startswith("no camera rows")


def test_stock_scene_skips_the_intro_before_the_first_pose(monkeypatch, tmp_path):
    written = {}

    class Stop(Exception):
        pass

    monkeypatch.setattr(profile_4k.rbb, "environment", lambda channel, w, h: {})
    monkeypatch.setattr(profile_4k.rbb.capture, "build_capture_env", lambda *a, **k: ({}, {}))

    def fake_run(cfg):
        written["commands"] = (tmp_path / "commands.txt").read_text(encoding="utf-8").splitlines()
        written["intro"] = cfg.timing_intro_skipped
        raise Stop

    monkeypatch.setattr(profile_4k.rbb.runner, "run_one", fake_run)
    pose = {"name": "p12", "pos": [1.0, 2.0, 0], "rot": 0.0, "proj": 12, "alt": 150}
    with pytest.raises(Stop):
        profile_4k.stock_scene("mc2.exe", tmp_path, "mc2_10", (4096, 2160), 8.0, pose=pose, night=True)
    cmds = written["commands"]
    assert cmds[1] == "set_light night" and cmds[2] == f"at +{profile_4k.INTRO_SKIP_AT} skip_intro"
    assert cmds[3].startswith(f"at +{profile_4k.FIRST_POSE_AT} bench_view ")
    assert profile_4k.FIRST_POSE_AT > profile_4k.INTRO_SKIP_AT + 238 and written["intro"] is True   # r08: movie=0 by skip +238


def test_timing_run_does_not_grade_intro_state_rules():
    from smoke_lib.gates import GateConfig, evaluate
    from smoke_lib.logparse import parse_log

    def run(**kw):
        s = parse_log("")
        s.mission_ready_ms = 5000.0
        return evaluate(s, GateConfig(stem="mc2_10", vegetation_expected=False, duration_s=25, **kw), exit_code=0, walltime_s=31)

    assert "video_floor_missing" in run().buckets                                   # smoke and gate runs still grade it
    assert "video_floor_missing" not in run(timing_intro_skipped=True).buckets      # an intro-skipped timing run never requests the video


# PERF-03.10 acceptance preset (plans/PERF-03.10-accept-table-1217.md).
def test_accept_preset_expands_in_place():
    names = profile_4k.scene_names("battle-day,accept-3ms")
    assert names[0] == "battle-day" and names[1:] == list(profile_4k.ACCEPT_SCENES)
    assert {"mc2_01@p12", "mc2_10@p25+night", "mc2_24@p25"} <= set(names)


def test_accept_rows_judge_missions_and_only_report_battles():
    def scene(name, p50):
        return {"scene": name, "gpu_frame": {"p50_ms": p50, "p99_ms": p50 + 1}, "passes": {"Terrain": {"p50_ms": p50 / 2}, "SMAA": {"p50_ms": 0.2}}}
    rows = profile_4k.accept_rows([scene("mc2_01@p12", 2.4), scene("mc2_10@p25+night", 7.9), scene("battle-day", 16.4)])
    assert [r[3] for r in rows] == ["PASS", "FAIL (+4.90)", "REPORTED"]
    assert rows[1][4].startswith("Terrain 3.95")


def test_pass_table_keeps_nested_and_gap_rows_out_of_top_level_but_visible(monkeypatch, tmp_path):
    # Audit 12-17 item 2: the top-level table hid Water.Absorb/Terrain.DepthPrepass/Post.FroxelComposite entirely and listed gap: idle rows as passes.
    rows = [{"type": "clock", "frame": 0}]
    for f in range(2000):  # the first SKIP_S of frame time is skipped
        rows.append({"type": "cpu", "frame": f, "ms": 4.0})
        rows.append({"type": "gpu", "frame": f, "ms": 3.0, "recorded": 3, "valid": 3,
                     "passes": {"VKIsl.Water": 1.0, "VKIsl.Water.Absorb": 0.5, "VKIsl.Post.Fog": 1.0, "VKIsl.Post.FroxelComposite": 0.25,
                                "gap:VKIsl.Water": 0.5, "gap:VKIsl.Post.Fog": 0.25}})
    monkeypatch.setattr(bench, "read_frames", lambda _: rows)
    s = profile_4k.analyze_scene("s", tmp_path, {})
    assert set(s["passes"]) == {"VKIsl.Water", "VKIsl.Post.Fog"}
    assert set(s["nested_passes"]) == {"VKIsl.Water.Absorb", "VKIsl.Post.FroxelComposite"}
    assert s["gpu_gap_sum"]["p50_ms"] == 0.75


# Astra HIGH 12-19 (#38, #39, #40): acceptance guard scope, contended verdicts, kept-capture identity.
def run_args(tmp_path, scenes, width):
    return argparse.Namespace(exe=tmp_path / "mc2.exe", out=tmp_path / "o", scenes=scenes, width=width, height=2160, gpu="2070", quiet_pct=None,
                              arm=[], pairs=3, onscreen=False, sha=None)


@pytest.mark.parametrize("scenes,width,guarded", [
    (",".join(profile_4k.ALL_SCENES), 3840, False),     # default invocation: ordinary battle profiling at 3840
    ("battle-day,battle-night", 3840, False),
    ("mc2_01@p12", 3840, True),
    ("accept-3ms", 3840, True),
    ("accept-3ms", 4096, False)])
def test_acceptance_guard_only_for_acceptance_poses_or_preset(tmp_path, monkeypatch, scenes, width, guarded):
    monkeypatch.setattr(profile_4k, "preflight", lambda *a, **k: (_ for _ in ()).throw(ValueError("stop")))
    args = run_args(tmp_path, scenes, width)
    if guarded:
        with pytest.raises(RuntimeError, match="4096"):
            profile_4k.run(args)
    else:
        assert profile_4k.run(args) == 1   # past the guard, stopped by the stubbed preflight


def test_contended_acceptance_scene_is_warn_not_pass_and_report_names_evidence(monkeypatch, tmp_path):
    rows = [{"type": "clock", "frame": 0}]
    for f in range(2000):
        rows.append({"type": "cpu", "frame": f, "ms": 4.0})
        rows.append({"type": "gpu", "frame": f, "ms": 2.0, "recorded": 3, "valid": 3, "passes": {"P": 2.0}})
    monkeypatch.setattr(bench, "read_frames", lambda _: rows)
    evidence = ["other engine pid 7 on the XTX"]
    s = profile_4k.analyze_scene("mc2_01@p12", tmp_path, {"gpu_contention": evidence})
    verdict = profile_4k.accept_rows([s])[0][3]
    assert verdict.startswith("WARN") and "contended" in verdict
    assert profile_4k.accept_rows([profile_4k.analyze_scene("mc2_01@p12", tmp_path, {})])[0][3] == "PASS"
    profile_4k.write_reports(tmp_path, SHA, [s], "note")
    md = (tmp_path / "profile-4k.md").read_text(encoding="utf-8")
    assert "WARN" in md and evidence[0] in md


@pytest.mark.parametrize("kw,match", [({"arm_env": {"MC2_X": "2"}}, "arm_env"), ({"gpu": "2070"}, "gpu")])
def test_kept_capture_must_match_requested_arm_env_and_gpu(tmp_path, kw, match):
    d = scene_dir(tmp_path, "s", frames(10), arm_env={"MC2_X": "1"})
    kept = {"arm_env": {"MC2_X": "1"}, "gpu": "xtx"} | kw
    with pytest.raises(ValueError, match=match):
        profile_4k.check_receipt(d, EXE, SHA, (3840, 2160), **kept)
    profile_4k.check_receipt(d, EXE, SHA, (3840, 2160), arm_env={"MC2_X": "1"}, gpu="xtx")


def test_a_mission_without_a_camera_set_is_seen_from_the_players_start(tmp_path, monkeypatch):
    sys.path.insert(0, str(ROOT / "tools" / "mc2data"))
    import stock_missions
    fit = b"[Part1]\nb PlayerPart = FALSE\nf PositionX = 1.0\nf PositionY = 2.0\n\n[Part2]\nb PlayerPart = TRUE\nf PositionX = -6208.0\nf PositionY = -5525.5\n\n[Part3]\n"
    monkeypatch.setattr(stock_missions, "fst_members", lambda p: (b"", [("data/missions/mc2_18.fit", 0, 0, 0)]))
    monkeypatch.setattr(stock_missions, "fst_blob", lambda *a: fit)
    poses = profile_4k.camera_poses("mc2_18", tmp_path)
    assert [p["name"] for p in poses] == list(profile_4k.CAMERA_SET) and all(p["pos"] == [-6208.0, -5525.5, 0] for p in poses)
    assert profile_4k.elevation_scene("mc2_18@p12", tmp_path)[1]["proj"] == 12
    assert profile_4k.camera_poses("mc2_01", tmp_path)[0]["pos"] == [2496, -1941, 0]   # its own set, as before
    with pytest.raises(ValueError, match="no player unit for mc2_19"):
        profile_4k.camera_poses("mc2_19", tmp_path)


# 910 review 12-22 #7: a ColourGrade 0/1 A/B is refused unless --vary names it, and --vary admits only the keys it names.
@pytest.mark.parametrize("b_spec,vary,ok", [
    ("ColourGrade=1", (), False),
    ("ColourGrade=1", ("ColourGrade",), True),
    ("ColourGrade=1,DaylightBoost=1", ("ColourGrade",), False)])
def test_preflight_vary_admits_only_the_named_options(tmp_path, monkeypatch, b_spec, vary, ok):
    monkeypatch.setattr(profile_4k.rbb.ms, "exe_block", lambda exe: {"sha256": "0" * 64})
    exe = tmp_path / "mc2.exe"
    plan = [("mc2_01@p12", tmp_path / "a", exe, {"MC2_OPTIONS_OVERRIDE": "ColourGrade=0"}, "A"),
            ("mc2_01@p12", tmp_path / "b", exe, {"MC2_OPTIONS_OVERRIDE": b_spec}, "B")]
    if ok:
        assert profile_4k.preflight(plan, None, vary) == {exe: "0" * 64}
    else:
        with pytest.raises(profile_4k.render_options_pin.OptionsMismatch):
            profile_4k.preflight(plan, None, vary)
