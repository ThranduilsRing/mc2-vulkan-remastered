"""tools/toy_scene/toy_cost.py: the PERF-17.1 per-pass toy-cost verdict (shadows, post, water) is strict and gates on pass cost."""
import importlib.util
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("toy_cost", ROOT / "tools/toy_scene/toy_cost.py")
tc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tc)

BASE = {"terrain": 3.0, "shadow": 0.9, "post": 1.1, "water": 1.4, "total": 9.0}
COST = {"shadows_off": {"shadow": -0.6, "terrain": -1.2}, "post_off": {"post": -0.8}, "water_refl_off": {"water": -0.5}}


def doc(scale=1.0, drop=(), poses=tc.BOOKMARKS, base=BASE, target="x", gpu="xtx", res="1920x1080"):
    def run(toggle=None):
        groups = {g: {"median": v + scale * COST.get(toggle, {}).get(g, 0.0)} for g, v in base.items() if g not in drop}
        return {"groups": groups, "scopes": {}}
    return {"target": target, "gpu": gpu, "res": res, "poses": {p: {"base": run(), **{t: run(t) for t in COST}} for p in poses}}


def test_matching_costs_pass_every_pass():
    rows, bad = tc.cost_rows(doc(), doc(1.1))
    assert bad == 0
    assert tc.per_pass_verdict(rows) == {"shadows": "PASS", "post": "PASS", "water": "PASS"}


def test_cost_outside_tolerance_fails_that_pass_only():
    toy = doc()
    for pose in toy["poses"].values():
        pose["post_off"]["groups"]["post"]["median"] = BASE["post"] - 0.4   # the toy's post costs half the game's
    rows, bad = tc.cost_rows(doc(), toy)
    assert bad == len(tc.BOOKMARKS)
    assert tc.per_pass_verdict(rows) == {"shadows": "PASS", "post": "FAIL", "water": "PASS"}


def test_absolute_ms_are_not_gated():
    cheap = {k: v * 0.5 for k, v in BASE.items()}   # the toy's bare patch is cheaper in absolute terms
    rows, bad = tc.cost_rows(doc(), doc(base=cheap))
    assert bad == 0
    info = tc.base_rows(doc(), doc(base=cheap))
    assert any(r["group"] == "terrain" and math.isclose(r["ratio"], 0.5) for r in info)


def test_missing_group_on_one_side_fails():
    rows, bad = tc.cost_rows(doc(), doc(drop=("water",)))
    assert bad == len(tc.BOOKMARKS)
    assert all("MISSING" in r["verdict"] for r in rows if r["pass_"] == "water")


def test_optional_pass_absent_on_both_sides_is_skipped_but_must_be_compared_somewhere():
    rows, bad = tc.cost_rows(doc(drop=("water",)), doc(drop=("water",)), optional=("water",))
    assert bad == 0
    assert tc.per_pass_verdict(rows)["water"] == "NOT COMPARED"


def test_no_signal_fails():
    flat = doc(scale=0.0)
    rows, bad = tc.cost_rows(flat, flat)
    assert bad > 0 and all(r["verdict"] == "NO SIGNAL" for r in rows)


def test_cli_exit_codes_and_report(tmp_path):
    g, t = tmp_path / "g.json", tmp_path / "t.json"
    g.write_text(json.dumps(doc(target="game")))
    t.write_text(json.dumps(doc(1.05, target="toy")))
    md, js = tmp_path / "r.md", tmp_path / "r.json"
    assert tc.main([str(g), str(t), "--md", str(md), "--json", str(js)]) == 0
    assert "| shore_low | water | water |" in md.read_text()
    assert json.loads(js.read_text())["verdict"]["water"] == "PASS"
    t.write_text(json.dumps(doc(drop=("water",), target="toy")))
    assert tc.main([str(g), str(t)]) == 1
    g.write_text(json.dumps(doc(drop=("water",), target="game")))
    assert tc.main([str(g), str(t), "--optional", "water"]) == 1   # water never compared: the done test is not met


def test_commands_cover_the_bookmark_set():
    cmds = tc.commands("D:/mc2-installs/x", "xtx")
    assert '--cwd "D:/mc2-installs/x"' in cmds[0]
    assert "--patch-side 49" in cmds[0]
    assert all(",".join(tc.BOOKMARKS) in c for c in cmds[:2])
    assert all(f"--toggle {t}" in cmds[0] and f"--toggle {t}" in cmds[1] for t in tc.TOGGLES)


def _measure():
    s = importlib.util.spec_from_file_location("toy_measure", ROOT / "tools/toy_scene/measure.py")
    m = importlib.util.module_from_spec(s)
    s.loader.exec_module(m)
    return m


def test_every_shader_toggle_matches_exactly_once_in_the_current_slang_sources():
    m = _measure()
    assert set(m.SHADER_TOGGLES) == {"detail_off", "hex_off", "pom_off", "albedo_only", "shadows_off"}
    assert m.check_toggle_sources() == []


def test_toggle_that_matches_nothing_is_a_hard_error_naming_it(tmp_path):
    import pytest
    m = _measure()
    m.SHADER_TOGGLES = {"ghost_off": [("terrain_tier1_baked.frag.slang", r"#define NO_SUCH_THING_\d+", "x")]}
    assert m.check_toggle_sources() == [("ghost_off", "terrain_tier1_baked.frag.slang", 0)]
    (tmp_path / "spv").mkdir()
    with pytest.raises(SystemExit, match="ghost_off"):
        m.variant_dir(tmp_path / "spv", ["ghost_off"], [], tmp_path)


def test_unknown_toggle_is_an_error(tmp_path):
    import pytest
    with pytest.raises(SystemExit, match="unknown toggle 'nope'"):
        _measure().variant_dir(tmp_path, ["nope"], [], tmp_path)


def _arity(text, name, decl):
    """Argument count of the first `name(...)` call (decl=False) or declaration (decl=True) in text, commas at paren depth 1."""
    import re
    m = re.search(r"\b" + name + r"\s*\(", text)
    assert m, name
    depth, n, i, seen = 1, 1, m.end(), False
    while depth:
        c = text[i]
        depth += (c == "(") - (c == ")")
        n += (c == "," and depth == 1)
        i += 1
    return n


def test_toy_shadow_run_movers_call_matches_the_engine_signature():
    """The toy stopped building at main (main.cpp:1439, run_movers gained stableKey/stableProps): a cheap source check keeps the call in step
    with the declaration so the toy cannot rot again between toy builds (the full build is pc_run's needs_toy rows)."""
    hdr = (ROOT / "GameOS/gameos/vulkan_shadow_island_live.h").read_text(encoding="utf-8")
    toy = (ROOT / "tools/toy_scene/main.cpp").read_text(encoding="utf-8")
    assert _arity(toy, "mc2_vk_shadow_island_run_movers", False) == _arity(hdr, "mc2_vk_shadow_island_run_movers", True)


def test_species_toggles_are_directory_safe_env_gates_and_pilot_poses_are_game_only(tmp_path):
    import pytest
    m = _measure()
    assert set(m.ENV_TOGGLES) == {"hide_jacaranda", "hide_island_tree_01", "hide_island_tree_03", "hide_tree_small_02",
                                "sunray_a", "sunray_b", "sunray_c", "sunray_b25", "sunray_c25", "sunray_c60"}
    assert all(":" not in k and "=" not in k and "/" not in k for k in m.ENV_TOGGLES)
    _, env, _ = m.variant_dir(tmp_path, ["hide_jacaranda"], [], tmp_path)
    assert env == {"MC2_TREE_HIDE": "jacaranda"}
    assert {"pilot_chase", "pilot_cockpit"} <= set(m.POSES) and set(m.PILOT_SCRIPTS) == {"pilot_chase", "pilot_cockpit"}
    with pytest.raises(SystemExit, match="game only"):
        m.run_toy(type("A", (), {"spv_dir": str(tmp_path)})(), "pilot_chase", [], tmp_path, "t")


# --- Astra HIGH 12-19 #169 / #170 (measure.py) ------------------------------------------------------------------------------------------
def _variant_env(tmp_path, m, monkeypatch):
    """A tiny fake repo + SPIR-V directory so variant_dir runs without slangc; bake just writes the variant's SPIR-V."""
    root = tmp_path / "repo"
    (root / "shaders" / "vulkan").mkdir(parents=True)
    (root / "shaders" / "include").mkdir(parents=True)
    (root / "shaders" / "vulkan" / "t.frag.slang").write_text("#define HEX_1 1\n", encoding="utf-8")
    (root / "shaders" / "include" / "common.slangh").write_text("// v1\n", encoding="utf-8")
    base = tmp_path / "spv"
    base.mkdir()
    (base / "base.spv").write_bytes(b"one")
    monkeypatch.setattr(m, "ROOT", root)
    monkeypatch.setattr(m, "SHADER_TOGGLES", {"hex_off": [("t.frag.slang", r"#define HEX_\d+ 1", "#define HEX_1 0")]})
    monkeypatch.setattr(m, "TERRAIN_VARIANTS", {"v.spv": ("t.frag.slang", [])})
    monkeypatch.setattr(m.slang_compile, "find_slangc", lambda: "slangc-fake")
    monkeypatch.setattr(m.shader_common, "find_tool", lambda n: "cross-fake")

    def bake(src, out, **kw):
        Path(out).write_bytes(Path(src).read_bytes())
        return True, ""
    monkeypatch.setattr(m.slang_compile, "bake", bake)
    return root, base


def test_variant_cache_is_not_reused_after_the_base_spirv_or_sources_change(tmp_path, monkeypatch):
    m = _measure()
    root, base = _variant_env(tmp_path, m, monkeypatch)
    first, _, _ = m.variant_dir(base, ["hex_off"], [], tmp_path)
    (base / "base.spv").write_bytes(b"two")          # the shaders were rebuilt at the same path
    second, _, _ = m.variant_dir(base, ["hex_off"], [], tmp_path)
    assert second != first and (second / "base.spv").read_bytes() == b"two"
    (root / "shaders" / "include" / "common.slangh").write_text("// v2\n", encoding="utf-8")
    third, _, _ = m.variant_dir(base, ["hex_off"], [], tmp_path)
    assert third not in (first, second)
    again, _, _ = m.variant_dir(base, ["hex_off"], [], tmp_path)
    assert again == third                            # unchanged inputs still hit the cache


def test_variant_cache_is_not_reused_after_the_compiler_changes(tmp_path, monkeypatch):
    m = _measure()
    _, base = _variant_env(tmp_path, m, monkeypatch)
    first, _, _ = m.variant_dir(base, ["hex_off"], [], tmp_path)
    monkeypatch.setattr(m.slang_compile, "find_slangc", lambda: "slangc-other")
    second, _, _ = m.variant_dir(base, ["hex_off"], [], tmp_path)
    assert second != first


def _fake_smoke(monkeypatch, m, rc):
    def run(cmd, env=None, **kw):
        d = Path(env["MC2_SMOKE_ARTIFACT_ROOT"])
        (d / "game.log").write_text("[CAMERA_PARK v1] frame=60\n", encoding="utf-8")
        return type("R", (), {"returncode": rc, "stdout": "", "stderr": "crashed"})()
    monkeypatch.setattr(m.subprocess, "run", run)
    monkeypatch.setattr(m, "variant_dir", lambda *a, **k: (None, {}, []))
    monkeypatch.setattr(m, "parse_log", lambda *a, **k: {})
    monkeypatch.setattr(m, "summarize", lambda s: {"groups": {}})


def _game_args(tmp_path):
    return type("A", (), dict(install=str(tmp_path), mission="mc2_01", duration=1, gpu="xtx", timeout=5, skip_windows=0, settle=0,
                              park_frame=60, res=(64, 64), patch=None))()


def test_game_run_with_nonzero_smoke_exit_is_rejected(tmp_path, monkeypatch):
    import pytest
    m = _measure()
    _fake_smoke(monkeypatch, m, 3)
    with pytest.raises(SystemExit, match="exited 3"):
        m.run_game(_game_args(tmp_path), "inland_low", ["base"], tmp_path, "t")


def test_game_run_with_zero_smoke_exit_is_accepted(tmp_path, monkeypatch):
    m = _measure()
    _fake_smoke(monkeypatch, m, 0)
    assert m.run_game(_game_args(tmp_path), "inland_low", ["base"], tmp_path, "t")["rc"] == 0


# --- Astra HIGH 12-19 #171 / #172 / #173 (toy_cost.py) ----------------------------------------------------------------------------------
def test_game_missing_a_bookmark_the_toy_has_fails_the_default_certification():
    rows, bad = tc.cost_rows(doc(poses=("inland_low",)), doc(poses=("inland_low", "shore_low")), poses=None)
    assert bad > 0
    v = tc.per_pass_verdict(rows)
    assert all(x == "FAIL" for x in v.values()), v
    assert any(r["pose"] == "shore_low" and "MISSING pose in game" in r["verdict"] for r in rows)


def test_default_certification_requires_every_bookmark_on_both_sides():
    only = ("inland_low",)
    rows, bad = tc.cost_rows(doc(poses=only), doc(poses=only))
    assert bad > 0 and set(tc.per_pass_verdict(rows).values()) == {"FAIL"}


def test_explicit_subset_reports_limited_coverage(tmp_path):
    g, t, js = tmp_path / "g.json", tmp_path / "t.json", tmp_path / "r.json"
    g.write_text(json.dumps(doc(target="game")))
    t.write_text(json.dumps(doc(1.05, target="toy")))
    assert tc.main([str(g), str(t), "--poses", "inland_low,shore_low", "--json", str(js)]) == 0
    assert json.loads(js.read_text())["uncovered"] == ["close", "inland_mid"]


def test_same_game_measurement_as_both_inputs_is_rejected(tmp_path):
    g = tmp_path / "g.json"
    g.write_text(json.dumps(doc(target="game")))
    assert tc.main([str(g), str(g)]) == 1
    assert tc.input_problems(doc(target="game"), doc(target="game"))


def test_gpu_or_resolution_mismatch_is_rejected(tmp_path):
    g, t = tmp_path / "g.json", tmp_path / "t.json"
    g.write_text(json.dumps(doc(target="game")))
    t.write_text(json.dumps(doc(1.05, target="toy", gpu="2070")))
    assert tc.main([str(g), str(t)]) == 1
    t.write_text(json.dumps(doc(1.05, target="toy", res="2560x1440")))
    assert tc.main([str(g), str(t)]) == 1
    t.write_text(json.dumps(doc(1.05, target="toy")))
    assert tc.main([str(g), str(t)]) == 0


def test_missing_pose_fails_every_pass_not_just_the_exit_code(tmp_path):
    toy = doc(1.05, poses=("inland_low", "close", "inland_mid"))
    rows, bad = tc.cost_rows(doc(), toy)
    assert tc.per_pass_verdict(rows) == {"shadows": "FAIL", "post": "FAIL", "water": "FAIL"}
    g, t, js = tmp_path / "g.json", tmp_path / "t.json", tmp_path / "r.json"
    g.write_text(json.dumps(doc(target="game")))
    t.write_text(json.dumps(dict(toy, target="toy")))
    assert tc.main([str(g), str(t), "--json", str(js)]) == 1
    assert set(json.loads(js.read_text())["verdict"].values()) == {"FAIL"}


# --- brief 887 (PERF-TREES S1): jacaranda-cluster poses and the tree census ---------------------------------------------------------------
def test_jacaranda_cluster_poses_are_game_only_and_match_842(tmp_path):
    import pytest
    m = _measure()
    for name, el, dist in (("jl25", 25.0, 60.0), ("jl12", 12.0, 60.0), ("jpull", 30.0, 700.0)):
        p = m.POSES[name]
        assert (p["x"], p["y"], p["yaw"], p["elev"], p["dist"]) == (-106.667, 2581.333, 35.0, el, dist) and p["game_only"]
    with pytest.raises(SystemExit, match="game only"):
        m.run_toy(type("A", (), {"spv_dir": str(tmp_path)})(), "jl25", [], tmp_path, "t")


def test_tree_group_parse_and_census_row():
    m = _measure()
    log = ("[TREE_LOD_GROUP v1] frame=100 base=140 inst=1 0 0 0 0 tris=9 0 0 0 0\n"
           "[TREE_LOD_GROUP v1] frame=300 base=140 inst=5 0 0 0 0 tris=1500000 0 0 0 0\n")
    assert m.parse_tree_groups(log, 200) == {"140": (300, [5, 0, 0, 0, 0], [1500000, 0, 0, 0, 0])}
    mk = lambda v: {"scopes": {"VKIsl.Props.Core": {"median": v}}}
    row = m.census_row([mk(3.6), mk(3.62), mk(3.58)], [mk(1.0), mk(1.0), mk(1.0)])["VKIsl.Props.Core"]
    assert row["tree_ms"] == 2.6 and row["spread_pct"] < 5


def test_px_height_and_distance_are_inverse():
    m = _measure()
    assert abs(m.px_height(30, m.dist_for_px(30, 400, 40, 2160), 40, 2160) - 400) < 1e-6
