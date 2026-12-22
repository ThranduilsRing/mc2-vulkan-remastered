"""Frame tails, catch-up bursts and failed workloads must survive the report boundary."""
import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import run_battle_bench as bench


@pytest.mark.parametrize("value", [None, "0", "1", "invalid"])
def test_building_path_override_is_explicit(monkeypatch, tmp_path, value):
    monkeypatch.delenv("MC2_FORCE_DYNAMIC_BUILDINGS", raising=False)
    if value is not None:
        monkeypatch.setenv("MC2_FORCE_DYNAMIC_BUILDINGS", value)
    declared = bench.environment(tmp_path / "commands.txt", 1920, 1080)
    assert declared.get("MC2_FORCE_DYNAMIC_BUILDINGS") == (value if value in ("0", "1") else None)


@pytest.fixture
def evidence(tmp_path):
    rows = [{"type": "world", "frame": 1, "sim_s": 0, "movers": 50, "units_alive": 50, "mechs": 48, "destroyed": 7},
            {"type": "world", "frame": 10, "sim_s": 3, "movers": 50, "units_alive": 49, "mechs": 48, "destroyed": 8},
            {"type": "orders", "sim_s": 1, "attacks": 48}]
    for frame in range(10, 110):
        ms = 100 if frame == 109 else 1
        rows += [{"type": "gpu", "frame": frame, "ms": ms, "recorded": 1, "valid": 1, "passes": {"VKIsl.Terrain": ms}},
                 {"type": "cpu", "frame": frame, "ms": ms, "ticks": 3 if frame == 109 else 1, "tick_total_ms": ms},
                 {"type": "tick", "frame": frame, "ms": ms}]
    (tmp_path / "commands.txt.ack").write_text("spawn clone 0 0 -> ok (spawned id=1 hp=1.000)\n", encoding="utf-8")
    return tmp_path, rows


def summarize(evidence):
    path, rows = evidence
    (path / "frames.jsonl").write_text("\n".join(json.dumps(r) for r in rows), encoding="utf-8")
    return bench.summarize(path, "[TIMING v1] event=mission_ready elapsed_ms=123.4", {"spawn": {"count": 1}})


def test_frame_tails_spikes_and_bursts_are_not_window_means(evidence):
    report = summarize(evidence)
    assert report["gpu_frame"]["p99_ms"] == 1
    assert report["gpu_frame"]["max_ms"] == 100
    assert report["gpu_frame"]["n"] == 100
    assert report["gpu_passes"]["terrain"]["timing"] == report["gpu_frame"]
    assert report["gpu_passes"]["water"]["timing"] is None
    assert len(report["tick_spikes_over_1ms"]) == 1
    assert report["catch_up_bursts"][0]["ticks"] == 3
    assert report["world"]["new_destructions"] == 1  # initial wrecks do not count
    assert report["load_ms"] == 123.4


def test_props_bucket_includes_separate_late_fringe_pass(evidence):
    # Trigger: scripts/run_battle_bench.py PASSES / summarize.
    for row in evidence[1]:
        if row["type"] == "gpu":
            row["passes"] = {"VKIsl.Props": 2, "VKIsl.Props.Late": 48}
    props = summarize(evidence)["gpu_passes"]["props"]
    assert set(props["scopes"]) == {"VKIsl.Props", "VKIsl.Props.Late"}
    assert props["timing"]["max_ms"] == 50


def test_incomplete_timestamp_frame_refused(evidence):
    for r in [r for r in evidence[1] if r["type"] == "gpu"][:5]:   # 5 of 100 frames: over the 1% tolerance
        r["valid"] = 0
    with pytest.raises(ValueError, match="incomplete"):
        summarize(evidence)


def test_delayed_memory_samples_keep_peak_and_unavailable_meaning(evidence):
    # gpu_memory_report.cpp publishes completed worker samples after newer frames.
    evidence[1].extend([
        {"type": "memory", "frame": 10, "working_set_peak_bytes": 8192,
         "gpu": {"proc_dedicated_mb": -1, "vk_allocated_mb": 100}},
        {"type": "memory", "frame": 130, "working_set_peak_bytes": 16384,
         "gpu": {"proc_dedicated_mb": -1, "vk_allocated_mb": 80}},
    ])
    memory = summarize(evidence)["memory"]
    assert memory["vram_peak_mib"] == -1
    assert memory["vk_allocated_peak_mib"] == 100
    assert memory["working_set_peak_bytes"] == 16384


def test_idle_workload_refused(evidence):
    evidence[1][1]["destroyed"] = 7
    with pytest.raises(ValueError, match="battle did not"):
        summarize(evidence)


def test_inert_clone_refused(evidence):
    (evidence[0] / "commands.txt.ack").write_text("spawn clone 0 0 -> ok (hp=0 WARNING:bad hp)\n", encoding="utf-8")
    with pytest.raises(ValueError, match="health"):
        summarize(evidence)


def test_diff_refuses_content_changes():
    before = {"scenario_sha256": "x", "content": {"sha256": "a"}}
    after = {"scenario_sha256": "x", "content": {"sha256": "b"}}
    with pytest.raises(ValueError, match="not comparable"):
        bench.diff(before, after)


def test_inactive_mod_bytes_do_not_change_stock_identity(tmp_path):
    (tmp_path / "mission.fst").write_bytes(b"stock")
    mod = tmp_path / "mods/inactive"
    mod.mkdir(parents=True)
    (mod / "mod.json").write_text('{"id":"inactive"}', encoding="utf-8")
    payload = mod / "unused.fst"
    payload.write_bytes(b"before")
    before = bench.content_identity(tmp_path)
    payload.write_bytes(b"after")
    after = bench.content_identity(tmp_path)
    assert before["sha256"] == after["sha256"]
    assert before["installed_mod_manifests"] == after["installed_mod_manifests"]
    assert before["active_mod"] is None


def test_shader_edits_change_build_identity_and_preserve_workload_identity(tmp_path):
    (tmp_path / "mission.fst").write_bytes(b"stock")
    shader = tmp_path / "shaders/test.comp"
    shader.parent.mkdir()
    shader.write_bytes(b"before")
    before = bench.content_identity(tmp_path)
    shader.write_bytes(b"after")
    after = bench.content_identity(tmp_path)
    assert before["sha256"] == after["sha256"]
    assert before["shaders_sha256"] != after["shaders_sha256"]


def test_first_seconds_tick_spikes_are_preserved(evidence):
    evidence[1].append({"type": "tick", "frame": 2, "ms": 500})
    report = summarize(evidence)
    assert report["sim_tick"]["max_ms"] == 500
    assert len(report["tick_spikes_over_1ms"]) == 2
    assert report["warmup_sim_seconds"] == 0


def test_scenario_uses_an_authored_mission_pilot(tmp_path):
    scenario = json.loads(bench.SCENARIO.read_text(encoding="utf-8"))
    channel = bench.prepare(tmp_path, scenario, "day")
    assert "spawn clone -980 2350 0 0 pmp_dagger" in channel.read_text(encoding="utf-8")
    assert "set_light day" not in channel.read_text(encoding="utf-8")


@pytest.mark.parametrize("sha,dirty", [("b" * 12, 0), ("a" * 12, 1)])
def test_runtime_build_substitution_is_rejected(sha, dirty):
    log = f"[BUILD_FINGERPRINT v1] sha={sha} dirty={dirty} branch=test built=2026-10-22 src=A:/test"
    with pytest.raises(ValueError, match="runtime build mismatch"):
        bench.verify_runtime(log, "a" * 40)


def test_runtime_build_accepts_a_short_expected_sha_and_rejects_a_wrong_one():
    log = "[BUILD_FINGERPRINT v1] sha=4f2d11f978e2 dirty=0 branch=test built=2026-10-22 src=A:/test"
    bench.verify_runtime(log, "4f2d11f978")          # the 10-char sha a lane passes is a prefix of the 12-char fingerprint
    bench.verify_runtime(log, "4f2d11f978e2" + "0" * 28)
    with pytest.raises(ValueError, match="runtime build mismatch"):
        bench.verify_runtime(log, "4f2d11f979")


def test_bench_defaults_are_the_iteration_shape_until_acceptance():
    assert bench.resolve_lengths(None, None, False) == (1, 20)
    assert bench.resolve_lengths(None, None, True) == (2, 30)
    assert bench.resolve_lengths(3, 25, False) == (3, 25)


def test_bench_scrub_preserves_overlap_ab_gate(tmp_path, monkeypatch):
    monkeypatch.setattr(bench.os, "environ", bench.os.environ.copy())
    monkeypatch.setattr(sys, "argv", ["run_battle_bench.py", "--out", str(tmp_path / "report")])
    monkeypatch.setenv("MC2_SIM_OVERLAP", "0")
    monkeypatch.setenv("MC2_SIM_OVERLAP_AUDIT", "1")
    monkeypatch.setenv("MC2_VULKAN_VALIDATION", "1")
    monkeypatch.setenv("MC2_RENDER_SCALE", "0.25")
    monkeypatch.setattr(bench, "hold_install", lambda _: None)
    monkeypatch.setattr(bench.ms, "identity_block", lambda **_: {
        "binary_provenance": {"available": True, "dirty": False, "source_head_matches_binary": True},
        "git": {"commit": "a" * 40}})
    monkeypatch.setattr(bench.stages, "preflight", lambda _: None)

    def after_scrub(*args):
        assert bench.environment(tmp_path / "commands", 1920, 1080)["MC2_SIM_OVERLAP"] == "0"
        assert bench.environment(tmp_path / "commands", 1920, 1080)["MC2_SIM_OVERLAP_AUDIT"] == "1"
        assert bench.environment(tmp_path / "commands", 1920, 1080)["MC2_VULKAN_VALIDATION"] == "1"
        assert "MC2_RENDER_SCALE" not in bench.os.environ
        raise RuntimeError("checked scrub before launch")

    monkeypatch.setattr(bench.render_options_pin, "record", after_scrub)
    with pytest.raises(RuntimeError, match="checked scrub before launch"):
        bench.main()


def test_visual_capture_default_duration_is_about_15s_and_grows_only_for_big_sweeps():
    capture = bench.capture
    # 647cd78a4: the budget assumes a 5 fps floor by default (the box renders ~9 fps), so the 15 s floor and the growth with the
    # sweep size are pinned at an explicit 15 fps; the default floor is checked separately.
    assert capture.default_duration(1, 120, 30, min_fps=15) == 15
    assert capture.default_duration(6, 120, 30, min_fps=15) == 25
    assert capture.default_duration(1, 120, 30, min_fps=15) <= 15 < capture.default_duration(12, 120, 30, min_fps=15)
    assert capture.default_duration(1, 120, 30, min_fps=5) == 35


def test_run_smoke_falls_back_to_15s():
    import run_smoke
    assert run_smoke.DEFAULT_DURATION_S == 15



def test_pass_sum_excludes_nested_scopes_but_keeps_separate_compute(evidence):
    for row in evidence[1]:
        if row["type"] == "gpu":
            row["passes"] = {"VKIsl.Terrain": 2, "VKIsl.Terrain.CullCompute": 1,
                             "VKIsl.Props": 3, "VKIsl.Props.Core": 1,
                             "VKIsl.Vfx": 4, "VKIsl.Vegetation": 2, "VKIsl.Vegetation.Shade": 1}
    report = summarize(evidence)
    assert report["gpu_pass_sum"]["p50_ms"] == 12
    assert report["gpu_frame"]["p50_ms"] == 1
    report["machine_load"] = {phase: {"cpu_percent": 42, "other_mc2_processes": [{"pid": 123}]}
                              for phase in ("before", "after")}
    table = "\n".join(bench.table({"runs": [{"index": 1, "perf": {"day": report}}]}))
    assert "Pass sum" in table and "42/42" in table and "[123]/[123]" in table


def test_machine_load_records_other_engine_pids(monkeypatch):
    import types
    import sys
    fake = types.SimpleNamespace(cpu_percent=lambda interval: 37.5,
        process_iter=lambda fields: [types.SimpleNamespace(info={"pid": 9, "name": "mc2.exe", "exe": "other/mc2.exe"}),
                                    types.SimpleNamespace(info={"pid": 10, "name": "ninja.exe", "exe": "ninja.exe"})])
    monkeypatch.setitem(sys.modules, "psutil", fake)
    load = bench.machine_load()
    assert load["cpu_percent"] == 37.5
    assert [p["pid"] for p in load["other_mc2_processes"]] == [9]


def test_every_bench_scope_name_exists_in_gameos_source():
    # Trigger: scripts/run_battle_bench.py PASSES / NESTED_GPU_SCOPES and GameOS/gameos/*.cpp scope literals.
    text = "".join(p.read_text(encoding="utf-8", errors="replace") for p in (Path(__file__).resolve().parents[2] / "GameOS/gameos").glob("*.cpp"))
    names = {n for prefixes in bench.PASSES.values() for n in prefixes if not n.endswith(".")} | set(bench.NESTED_GPU_SCOPES)
    assert [n for n in sorted(names) if f'"{n}"' not in text] == []


def _budget_report(p99, mx):
    cpu = {"n": 10, "p50_ms": 1.0, "p95_ms": 1.0, "p99_ms": p99, "max_ms": mx}
    return {"sha": "0" * 40, "runs": [{"index": 1, "perf": {"day-4k": {"cpu_frame": cpu}}}]}


@pytest.mark.parametrize("budget,p99,mx,verdict", [
    ({"p99_ms": 5.0, "max_ms": 15.0}, 4.0, 14.0, "PASS"),
    ({"p99_ms": 5.0, "max_ms": 15.0}, 4.0, 16.0, "FAIL"),
    ({"p99_ms": None, "max_ms": 15.0}, 4.0, 14.0, "UNSET"),
    ({"p99_ms": None, "max_ms": 15.0}, 4.0, 16.0, "FAIL"),
])
def test_frame_budget_row_verdicts(budget, p99, mx, verdict):
    row = bench.frame_budget_rows(_budget_report(p99, mx), budget)[0]
    assert row.startswith("FRAME BUDGET p99=") and f": {verdict} (non-blocking" in row


def test_frame_budget_default_is_unset_and_fail_does_not_change_exit_status(tmp_path):
    assert bench.FRAME_BUDGET_MS["p99_ms"] is None
    report = _budget_report(40.0, 90.0)
    assert ": FAIL (non-blocking" in bench.frame_budget_rows(report)[0]
    report.update(variance={}, budget_violations=[])
    run = report["runs"][0]["perf"]["day-4k"]
    run.update(gpu_frame=run["cpu_frame"], gpu_pass_sum=None, sim_tick=run["cpu_frame"], gpu_passes={}, memory={"vram_peak_mib": 0},
               load_ms=0, tick_spikes_over_1ms=[], catch_up_bursts=[], max_ticks_per_frame=1, world={"new_destructions": 0, "movers_peak": 0})
    assert bench.write_report(report, tmp_path) is None  # no SystemExit, nothing returned to main()
    assert "FRAME BUDGET" in (tmp_path / "battle-bench.md").read_text(encoding="utf-8")


# Audit 12-17 (astra-perf-audit-nextgen item 2): these children were missing from NESTED_GPU_SCOPES, so the pass sum counted them twice.
AUDIT_MISSED_NESTED = ("VKIsl.Terrain.Refl", "VKIsl.Props.Refl", "VKIsl.Props.Refl.Cull", "VKIsl.Post.AtmosphereComposite",
                       "VKIsl.Post.FroxelComposite", "VKIsl.Post.ValleyFog", "VKIsl.Present.Compass", "VKIsl.Water.Absorb",
                       "VKIsl.Terrain.DepthPrepass")


def test_nested_scope_list_equals_gameos_scan_plus_cross_function():
    # Trigger: a new MC2_VK_GPU_SCOPE opened inside another scope in GameOS/gameos/*.cpp must be added to NESTED_GPU_SCOPES.
    names, nested = bench.scan_gpu_scopes()
    assert set(AUDIT_MISSED_NESTED) <= bench.NESTED_GPU_SCOPES
    assert sorted(nested - bench.NESTED_GPU_SCOPES) == [], "nested in GameOS but missing from NESTED_GPU_SCOPES"
    assert sorted(bench.NESTED_GPU_SCOPES - nested - bench.CROSS_FUNCTION_NESTED_GPU_SCOPES) == [], "stale NESTED_GPU_SCOPES entry"
    assert bench.CROSS_FUNCTION_NESTED_GPU_SCOPES <= names and not (bench.CROSS_FUNCTION_NESTED_GPU_SCOPES & nested)
    assert {"VKIsl.Terrain", "VKIsl.Post.Fog", "VKIsl.Water", "VKIsl.Props.Cull", "VKIsl.Mech.Skin", "VKIsl.AA.SMAA1x"} <= names - nested


def test_scope_scan_follows_blocks_end_calls_ternaries_and_name_arrays(tmp_path):
    (tmp_path / "a.cpp").write_text('''
static void one(VkCommandBuffer cb, bool e, int q) {
    MC2_VK_GPU_SCOPE(cull, cb, e ? "X.Refl.Cull" : "X.Cull");   // "X.Comment" { not a brace
    cull.end();
    ::mc2vk::gpuprof::Scope parent(cb, e ? "X.Refl" : "X", __FILE__, __LINE__, true);
    if (q) { MC2_VK_GPU_SCOPE_TRIS(child, cb, "X.Child"); }
    static constexpr const char* names[] = {"X.Q0", "X.Q1"};
    for (int i = 0; i < 2; ++i) { MC2_VK_GPU_SCOPE(part, cb, names[i]); }
    parent.end();
    MC2_VK_GPU_SCOPE(after, cb, "X.After");
}
static void two(VkCommandBuffer cb) {
    { MC2_VK_GPU_SCOPE(s, cb, "Y.First"); }
    MC2_VK_GPU_SCOPE_CENSUS(t, cb, "Y.Second");  // gpu-census macro (2a422febb7)
}
''', encoding="utf-8")
    names, nested = bench.scan_gpu_scopes.__wrapped__(tmp_path)
    assert names == {"X.Refl.Cull", "X.Cull", "X.Refl", "X", "X.Child", "X.Q0", "X.Q1", "X.After", "Y.First", "Y.Second"}
    assert nested == {"X.Child", "X.Q0", "X.Q1"}


def _with_passes(evidence, passes):
    for row in evidence[1]:
        if row["type"] == "gpu":
            row["passes"] = dict(passes)
    return summarize(evidence)


def test_pass_sum_and_post_bucket_count_fog_children_once_and_skip_gaps(evidence):
    # Trigger: scripts/run_battle_bench.py gpu_pass_sum / pass_bucket_scopes. Old code: pass sum 12.875, post 4.5 (fog children twice).
    report = _with_passes(evidence, {
        "VKIsl.Post.Fog": 2.0, "VKIsl.Post.AtmosphereComposite": 0.25, "VKIsl.Post.FroxelComposite": 0.5, "VKIsl.Post.ValleyFog": 0.75,
        "VKIsl.Present.Composite": 1.0, "VKIsl.Present.Hud": 0.5, "VKIsl.Present.Compass": 0.25,
        "VKIsl.Terrain": 3.0, "VKIsl.Terrain.DepthPrepass": 0.5, "VKIsl.Terrain.Patches": 2.0,
        "VKIsl.Water.Reflection": 1.0, "VKIsl.Terrain.Refl": 0.25, "VKIsl.Props.Refl": 0.25, "VKIsl.Props.Refl.Cull": 0.125,
        "VKIsl.Water": 1.5, "VKIsl.Water.Absorb": 0.5, "gap:VKIsl.Water": 0.375, "gap:VKIsl.Post.Fog": 0.125})
    assert report["gpu_pass_sum"]["p50_ms"] == 9.0   # Fog 2 + Composite 1 + Hud 0.5 + Terrain 3 + Reflection 1 + Water 1.5
    assert report["gpu_gap_sum"]["p50_ms"] == 0.5
    post = report["gpu_passes"]["post"]
    assert set(post["scopes"]) == {"VKIsl.Post.Fog", "VKIsl.Present.Composite"} and post["timing"]["p50_ms"] == 3.0
    assert report["gpu_scope_check"] == {"unknown": [], "nested_with_gap": []}


def test_scope_check_flags_unscanned_scope_and_nested_scope_with_gap(evidence, capsys):
    report = _with_passes(evidence, {"VKIsl.Terrain": 1.0, "VKIsl.NotInGameOS": 1.0, "VKIsl.Water.Absorb": 1.0, "gap:VKIsl.Water.Absorb": 0.5})
    assert report["gpu_scope_check"] == {"unknown": ["VKIsl.NotInGameOS"], "nested_with_gap": ["VKIsl.Water.Absorb"]}
    assert "WARNING GPU pass sum classification is unverified" in capsys.readouterr().out


# --- PERF-03.7 GPU budget: the 3 ms GPU target split per pass group (owner 12-17 08:49) ---

def test_checked_in_gpu_budget_covers_every_group_and_sums_to_target():
    budget = bench.load_gpu_budget()
    assert budget["target_ms"] == 3.0 and budget["resolution"] == [4096, 2160]
    assert set(budget["passes"]) == set(bench.PASSES) | {bench.OTHER_PASS}
    assert sum(budget["passes"].values()) == pytest.approx(3.0, abs=1e-9)


@pytest.mark.parametrize("change,match", [
    (lambda b: b["passes"].pop("water"), "pass groups"),
    (lambda b: b["passes"].update(terrain=2.5), "sum to"),
    (lambda b: b.update(pass_statistic="p42_ms"), "distribution"),
])
def test_bad_gpu_budget_file_is_refused(tmp_path, change, match):
    budget = bench.load_gpu_budget()
    change(budget)
    path = tmp_path / "budget.json"
    path.write_text(json.dumps(budget), encoding="utf-8")
    with pytest.raises(ValueError, match=match):
        bench.load_gpu_budget(path)


def test_summarize_puts_unclaimed_top_level_scopes_in_other(evidence):
    for row in evidence[1]:
        if row["type"] == "gpu":
            row["passes"] = {"VKIsl.Terrain": 2.0, "VKIsl.Terrain.Patches": 1.5, "VKIsl.Sky": 0.25, "VKIsl.LightLists": 0.5}
    report = summarize(evidence)
    assert sorted(report["gpu_other_scopes"]) == ["VKIsl.LightLists", "VKIsl.Sky"]   # the nested Patches stays inside Terrain
    assert report["gpu_other"]["p50_ms"] == pytest.approx(0.75)


def _gpu_report(scene="day-4096", frame_p99=2.5, terrain_p50=2.4, other_p50=0.1):
    dist = lambda v: {"n": 10, "mean_ms": v, "p50_ms": v, "p95_ms": v, "p99_ms": v, "max_ms": v}
    passes = {name: {"scopes": [], "timing": None} for name in bench.PASSES}
    passes["terrain"]["timing"] = dist(terrain_p50)
    return {"runs": [{"index": 1, "perf": {scene: {"gpu_frame": dist(frame_p99), "gpu_passes": passes, "gpu_other": dist(other_p50)}}}]}


def test_gpu_budget_rows_pass_fail_and_unmeasured():
    rows = bench.gpu_budget_rows(_gpu_report(), bench.load_gpu_budget())
    assert rows[0] == "GPU BUDGET frame p99=2.500 vs 3.00 : PASS (non-blocking; run 1 day-4096)"
    terrain = next(r for r in rows if r.startswith("GPU BUDGET terrain"))
    assert terrain == "GPU BUDGET terrain p50=2.400 vs 1.80 : FAIL, +0.600 (non-blocking; run 1 day-4096)"
    assert "GPU BUDGET water unmeasured vs 0.20 : UNMEASURED" in next(r for r in rows if " water " in r)
    assert next(r for r in rows if " other " in r).endswith(": PASS (non-blocking; run 1 day-4096)")
    assert len(rows) == 1 + len(bench.PASSES) + 1


def test_gpu_budget_rows_skip_1080p_and_never_raise_on_a_bad_file(monkeypatch, tmp_path):
    assert bench.gpu_budget_rows(_gpu_report(scene="day-1080p"), bench.load_gpu_budget()) == []
    monkeypatch.setattr(bench, "GPU_BUDGET_FILE", tmp_path / "missing.json")
    assert bench.gpu_budget_rows(_gpu_report())[0].startswith("GPU BUDGET unavailable:")


def test_proportional_split_of_the_perf03_profile_sums_to_target():
    measured = {"terrain": 3.32, "post": 0.80, "water": 0.33, "props": 0.25, "shadows": 0.18, "vegetation": 0.10,
                "mechs": 0.10, "vfx": 0.08, "other": 0.36}
    split = bench.proportional_split(measured, 3.0)
    assert sum(split.values()) == pytest.approx(3.0, abs=1e-9)
    assert max(split, key=split.get) == "terrain" and split["terrain"] == pytest.approx(1.80, abs=0.06)
    with pytest.raises(ValueError):
        bench.proportional_split({"terrain": 0.0}, 3.0)


def test_split_from_a_bench_report_needs_every_group(tmp_path):
    report = _gpu_report()
    path = tmp_path / "battle-bench.json"
    path.write_text(json.dumps(report), encoding="utf-8")
    with pytest.raises(ValueError, match="unmeasured groups"):
        bench.split_from(path)
    for entry in report["runs"][0]["perf"]["day-4096"]["gpu_passes"].values():
        entry["timing"] = entry["timing"] or {"p50_ms": 0.1}
    path.write_text(json.dumps(report), encoding="utf-8")
    split = bench.split_from(path)
    assert sum(split.values()) == pytest.approx(3.0, abs=1e-9) and split["terrain"] > split["water"]


def test_gpu_budget_section_lands_in_the_report(tmp_path):
    report = _budget_report(4.0, 14.0)
    report["runs"][0]["perf"] = {"day-4096": dict(_gpu_report()["runs"][0]["perf"]["day-4096"], cpu_frame=report["runs"][0]["perf"]["day-4k"]["cpu_frame"])}
    report.update(variance={}, budget_violations=[])
    run = report["runs"][0]["perf"]["day-4096"]
    run.update(gpu_pass_sum=None, sim_tick=run["cpu_frame"], memory={"vram_peak_mib": 0}, load_ms=0, tick_spikes_over_1ms=[],
               catch_up_bursts=[], max_ticks_per_frame=1, world={"new_destructions": 0, "movers_peak": 0})
    assert bench.write_report(report, tmp_path) is None
    text = (tmp_path / "battle-bench.md").read_text(encoding="utf-8")
    assert "GPU BUDGET frame p99=2.500 vs 3.00 : PASS" in text and "GPU BUDGET terrain p50=2.400 vs 1.80 : FAIL" in text


@pytest.mark.parametrize("mutate", [
    lambda b: b["passes"].update(terrain="1.8"),
    lambda b: b["passes"].update(terrain=None),
    lambda b: b["passes"].update(terrain=float("nan")),
    lambda b: b["passes"].update(terrain=-1.0, post=b["passes"]["post"] + b["passes"]["terrain"] + 1.0),
    lambda b: b.update(target_ms="3"),
    lambda b: b.update(passes=[1, 2]),
])
def test_bad_budget_files_are_unavailable_rows_not_exceptions(monkeypatch, tmp_path, mutate):
    budget = json.loads(bench.GPU_BUDGET_FILE.read_text(encoding="utf-8"))
    mutate(budget)
    path = tmp_path / "b.json"
    path.write_text(json.dumps(budget), encoding="utf-8")
    monkeypatch.setattr(bench, "GPU_BUDGET_FILE", path)
    assert bench.gpu_budget_rows(_gpu_report())[0].startswith("GPU BUDGET unavailable:")


@pytest.mark.parametrize("flat", [{"bogus": 1.0}, {"terrain": -1.0}, {"terrain": float("nan")}])
def test_split_from_rejects_extra_and_invalid_measurements(tmp_path, flat):
    full = {name: 0.1 for name in [*bench.PASSES, bench.OTHER_PASS]}
    path = tmp_path / "flat.json"
    path.write_text(json.dumps({**full, **flat}), encoding="utf-8")
    with pytest.raises(ValueError):
        bench.split_from(path)
