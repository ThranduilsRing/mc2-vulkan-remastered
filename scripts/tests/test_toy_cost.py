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


def doc(scale=1.0, drop=(), poses=("inland_low", "shore_low"), base=BASE):
    def run(toggle=None):
        groups = {g: {"median": v + scale * COST.get(toggle, {}).get(g, 0.0)} for g, v in base.items() if g not in drop}
        return {"groups": groups, "scopes": {}}
    return {"target": "x", "poses": {p: {"base": run(), **{t: run(t) for t in COST}} for p in poses}}


def test_matching_costs_pass_every_pass():
    rows, bad = tc.cost_rows(doc(), doc(1.1))
    assert bad == 0
    assert tc.per_pass_verdict(rows) == {"shadows": "PASS", "post": "PASS", "water": "PASS"}


def test_cost_outside_tolerance_fails_that_pass_only():
    toy = doc()
    for pose in toy["poses"].values():
        pose["post_off"]["groups"]["post"]["median"] = BASE["post"] - 0.4   # the toy's post costs half the game's
    rows, bad = tc.cost_rows(doc(), toy)
    assert bad == 2
    assert tc.per_pass_verdict(rows) == {"shadows": "PASS", "post": "FAIL", "water": "PASS"}


def test_absolute_ms_are_not_gated():
    cheap = {k: v * 0.5 for k, v in BASE.items()}   # the toy's bare patch is cheaper in absolute terms
    rows, bad = tc.cost_rows(doc(), doc(base=cheap))
    assert bad == 0
    info = tc.base_rows(doc(), doc(base=cheap))
    assert any(r["group"] == "terrain" and math.isclose(r["ratio"], 0.5) for r in info)


def test_missing_group_on_one_side_fails():
    rows, bad = tc.cost_rows(doc(), doc(drop=("water",)))
    assert bad == 2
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
    g.write_text(json.dumps(doc()))
    t.write_text(json.dumps(doc(1.05)))
    md, js = tmp_path / "r.md", tmp_path / "r.json"
    assert tc.main([str(g), str(t), "--md", str(md), "--json", str(js)]) == 0
    assert "| shore_low | water | water |" in md.read_text()
    assert json.loads(js.read_text())["verdict"]["water"] == "PASS"
    t.write_text(json.dumps(doc(drop=("water",))))
    assert tc.main([str(g), str(t)]) == 1
    g.write_text(json.dumps(doc(drop=("water",))))
    assert tc.main([str(g), str(t), "--optional", "water"]) == 1   # water never compared: the done test is not met


def test_commands_cover_the_bookmark_set():
    cmds = tc.commands("F:/mc2-installs/x", "xtx")
    assert '--cwd "F:/mc2-installs/x"' in cmds[0]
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
