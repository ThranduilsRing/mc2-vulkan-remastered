"""run_tools_tests.select_tests: the scripts_tests / tools_tests rows run the test modules the diff reaches by static dependency
(owner 12-17 "why are we running the full test instead of the relevant ones"), and every module when a shared fixture or the
runner itself changes."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import run_tools_tests as rtt  # noqa: E402

TREE = {
    "scripts/console_child.py": "import os\n",
    "scripts/merge_gate.py": "import console_child\nRUN = 'GameOS/gameos/vk_rt_scene.cpp'\n",
    "tools/ops/dispatch.py": "import sys\nsys.path.insert(0, 'scripts')\nimport console_child\n",
    "tools/ops/watchdog.py": "from dispatch import expire_merge\n",
    "tools/ops/draft_feeder.py": "import json\n",
    "tools/pkg/__init__.py": "",
    "tools/pkg/core.py": "from . import util\n",
    "tools/pkg/util.py": "",
    "tools/campaign_globe.py": "ROOT = None\n",
    "data/art/gui/a.tga": "",
    "GameOS/gameos/vk_rt_scene.cpp": "",
    "scripts/check-foo.py": "import console_child\n",
    "scripts/tests/conftest.py": "",
    "scripts/tests/_helpers.py": "FIXTURE = 'data/art/gui'\n",
    "scripts/tests/test_dispatch.py": "import dispatch\n",
    "scripts/tests/test_watchdog.py": "import watchdog\n",
    "scripts/tests/test_feeder.py": "from tools.ops import draft_feeder\n",
    "scripts/tests/test_runs_script.py": "import subprocess\nsubprocess.run(['py', 'check-foo.py'])\n",
    "scripts/tests/test_uses_helper.py": "from _helpers import FIXTURE\n",
    "scripts/tests/test_merge_gate.py": "import merge_gate\n",
    "tools/tests/test_campaign_globe.py": "from tools import campaign_globe\nGUI = 'data/art/gui'\n",
    "tools/ops/test_merge_run.py": "import json\n",
    "tools/pkg/test_core.py": "from tools.pkg.core import x\n",
    "tools/pkg/data.json": "{}",
    "tests/unit/CMakeLists.txt": "",
    "tools/test_lane_merge.py": "FIXTURE = {'tests/unit/CMakeLists.txt': 'x'}\n",
}
MODS = sorted(p for p in TREE if p.rsplit("/", 1)[-1].startswith("test_"))


def _index(tmp_path):
    for rel, text in TREE.items():
        (tmp_path / rel).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / rel).write_text(text, encoding="utf-8")
    return rtt.DepIndex(str(tmp_path), list(TREE))


def _sel(tmp_path, paths, decls=None):
    return rtt.select_tests(MODS, paths, _index(tmp_path), {} if decls is None else decls)[0]


def test_a_module_reaches_its_transitive_importers_only(tmp_path):
    # dispatch.py: its own test, and test_watchdog through watchdog.py; not the other tools/ops tests (no directory rule there)
    assert _sel(tmp_path, ["tools/ops/dispatch.py"]) == ["scripts/tests/test_dispatch.py", "scripts/tests/test_watchdog.py"]
    assert _sel(tmp_path, ["tools/ops/draft_feeder.py"]) == ["scripts/tests/test_feeder.py"]
    # a shared library reaches everything that imports it, however indirectly (and the script a test runs by name)
    assert _sel(tmp_path, ["scripts/console_child.py"]) == ["scripts/tests/test_dispatch.py", "scripts/tests/test_merge_gate.py",
                                                         "scripts/tests/test_runs_script.py", "scripts/tests/test_watchdog.py"]


def test_changed_test_runs_and_nothing_else(tmp_path):
    assert _sel(tmp_path, ["scripts/tests/test_feeder.py"]) == ["scripts/tests/test_feeder.py"]
    assert _sel(tmp_path, ["docs/notes.md"]) == []


def test_literals_name_scripts_and_data_dirs(tmp_path):
    assert _sel(tmp_path, ["scripts/check-foo.py"]) == ["scripts/tests/test_runs_script.py"]
    # a data directory named by the test or by a same-directory helper it imports
    assert _sel(tmp_path, ["data/art/gui/b.tga"]) == ["scripts/tests/test_uses_helper.py", "tools/tests/test_campaign_globe.py"]
    # a literal inside shared library code (merge_gate names a .cpp) is not the test's dependency
    assert _sel(tmp_path, ["GameOS/gameos/vk_rt_scene.cpp"]) == []


def test_native_row_inputs_named_as_fixtures_are_not_dependencies(tmp_path):
    # the unit row owns tests/unit; a python test naming its files as fixture strings does not run for a doctest edit
    assert _sel(tmp_path, ["tests/unit/CMakeLists.txt"]) == []
    assert _sel(tmp_path, ["tests/unit/CMakeLists.txt"], {"lane_merge": ["tests/unit"]}) == ["tools/test_lane_merge.py"]


def test_relative_and_package_imports_and_tool_dir(tmp_path):
    assert _sel(tmp_path, ["tools/pkg/util.py"]) == ["tools/pkg/test_core.py"]
    assert _sel(tmp_path, ["tools/pkg/data.json"]) == ["tools/pkg/test_core.py"]
    # tools/tests/ and tools/ops/ are shared test directories: a tools/ change does not select every test in them
    assert _sel(tmp_path, ["tools/other.py"]) == []


def test_shared_fixtures_and_runner_select_all(tmp_path):
    assert _sel(tmp_path, ["scripts/tests/conftest.py"]) == [m for m in MODS if m.startswith("scripts/tests/")]
    assert _sel(tmp_path, ["conftest.py"]) == MODS
    for runner in rtt.RUNNER_PATHS:
        assert _sel(tmp_path, [runner]) == MODS


def test_row_table_maps_a_stem_to_its_inputs(tmp_path):
    decls = {"merge_gate": ["GameOS", "."]}
    assert _sel(tmp_path, ["GameOS/gameos/vk_rt_scene.cpp"], decls) == ["scripts/tests/test_merge_gate.py"]


def test_real_tree_dispatch_change_is_scoped():
    """bfbae3cc6d (tools/ops/dispatch.py + two tests): the selection holds dispatch's importers, not all of scripts/tests."""
    import run_scripts_tests as rst
    paths = ["scripts/tests/test_dispatch.py", "scripts/tests/test_merge_lease.py", "tools/ops/dispatch.py"]
    mods = rtt.discover("tools") + rst.discover()
    selected = rtt.select_tests(mods, paths)[0]
    assert {"scripts/tests/test_dispatch.py", "scripts/tests/test_merge_lease.py"} <= set(selected)
    assert len(selected) < 40, selected


def test_real_tree_new_tool_file_selects_the_whole_tree_drive_path_ratchet():
    """merge-1217-173141 pushed main red: tip 208 added tools/toy_scene/toy_cost.py with a hardcoded drive path; the scoped scripts_tests row
    reported it UNMAPPED (nightly) and never ran test_new_drive_paths, whose ratchet walks every scripts/ and tools/ .py (the nightly gate is
    disabled). A whole-tree scanner test must be selected by any file it scans (scripts/contracts-cache-inputs.txt row new_drive_paths)."""
    import run_scripts_tests as rst
    mods = rtt.discover("tools") + rst.discover()
    for p in ("tools/toy_scene/toy_cost.py", "scripts/some_new_tool.py", "tools/ops/new_helper.py"):
        assert "scripts/tests/test_new_drive_paths.py" in rtt.select_tests(mods, [p])[0], p


def test_background_launch_allowlist_is_scoped_to_its_checker():
    import run_scripts_tests as rst
    scripts = rst.discover()
    tools = rtt.discover("tools")
    path = "scripts/background-launch-allow.json"
    checker = "scripts/tests/test_check_background_launch.py"
    selected = rtt.scoped_modules(scripts, [path])
    assert checker in selected
    assert len(selected) < len(scripts)
    assert len(rtt.scoped_modules(tools, [path])) < len(tools)
    assert rtt.scoped_modules(scripts, ["unowned/input.new"]) == scripts
    assert rtt.scoped_modules(tools, ["unowned/input.new"]) == tools


def test_a_file_a_library_reads_by_a_built_path_selects_its_tests(tmp_path):
    """GUARD scoped-tests path-literal map 12-19: merge-1219-122905 changed Gates/render_options.h and ran 83 of 453 scoped modules;
    test_render_options_pin reads the header through scripts/smoke_lib/render_options_pin.py (`ROOT / "Gates" / "render_options.h"`),
    a shared library whose literals were skipped, so the pin failure landed on main (76ceb4728c)."""
    tree = dict(TREE)
    tree.update({
        "Gates/render_options.h": "", "Gates/other.h": "", "data/a/b.json": "",
        "scripts/smoke_lib/pin.py": "from pathlib import Path\nROOT = Path(__file__).resolve().parents[2]\n"
                                    "HEADER = ROOT / \"Gates\" / 'render_options.h'\n",
        "scripts/smoke_lib/joiner.py": "import os\nP = os.path.join(ROOT, 'data', \"a\", 'b.json')\n",
        "scripts/smoke_lib/driver.py": "from smoke_lib import pin\n",
        "tests/smoke/test_pin.py": "from scripts.smoke_lib import pin\n",
        "tests/smoke/test_joiner.py": "from scripts.smoke_lib import joiner\n",
        "tests/smoke/test_driver.py": "from scripts.smoke_lib import driver\n",
        "tests/smoke/test_own.py": "X = Path('Gates/other.h').read_text()\n",
    })
    for rel, text in tree.items():
        (tmp_path / rel).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / rel).write_text(text, encoding="utf-8")
    index = rtt.DepIndex(str(tmp_path), list(tree))
    mods = sorted(p for p in tree if p.rsplit("/", 1)[-1].startswith("test_"))

    def sel(paths):
        return rtt.select_tests(mods, paths, index, {})[0]
    # a module the test imports directly reads it: selected. Two imports away (driver -> pin) is that driver's business: not.
    assert sel(["Gates/render_options.h"]) == ["tests/smoke/test_pin.py"]
    assert sel(["data/a/b.json"]) == ["tests/smoke/test_joiner.py"]
    assert sel(["Gates/other.h"]) == ["tests/smoke/test_own.py"]
    # a bare literal in shared library code (merge_gate's RUN = '...cpp') still is not a dependency
    assert sel(["GameOS/gameos/vk_rt_scene.cpp"]) == []


def test_real_tree_render_options_header_selects_its_pin_test():
    import run_scripts_tests as rst
    mods = rtt.discover("all") + rst.discover()
    selected = rtt.select_tests(mods, ["Gates/render_options.h"])[0]
    assert "tests/smoke/test_render_options_pin.py" in selected
    assert len(selected) < len(mods) // 4, len(selected)


def test_real_tree_cpp_diff_selects_the_res_aspect_selftest_through_its_declaration():
    """GUARD gate-gap 12-21: 579 (841dd92045) changed these files, its gate ran 5 of 483 modules and test_res_aspect_selftest, whose checker
    opens present_surface_policy.h from a script it runs by path, went red on main. The declaration is what selects it."""
    import contracts_cache as cc
    import run_scripts_tests as rst
    diff = ["GameOS/gameos/gameos_graphics_capi.cpp", "GameOS/gameos/gameos_graphics_draw.cpp", "GameOS/gameos/gameos_graphics_renderer_internal.h",
            "GameOS/gameos/gos_render.cpp", "GameOS/gameos/gos_render.h", "GameOS/gameos/present_surface_policy.h",
            "tests/unit/test_present_surface_policy.cpp"]
    module = "scripts/tests/test_source_contracts.py"
    with open(os.path.join(rtt.ROOT, module), encoding="utf-8") as f:
        assert "def test_res_aspect_selftest(" in f.read()
    mods, index, decls = rst.discover(), rtt.DepIndex(rtt.ROOT), cc.load_decls(rtt.ROOT)
    assert module in rtt.select_tests(mods, diff, index, decls)[0]
    undeclared = {label: specs for label, specs in decls.items() if label != "source_contracts"}
    assert module not in rtt.select_tests(mods, diff, index, undeclared)[0]
    assert module in rst.select_modules(mods, rst.load_ownership(), active_owners=set())     # and the scoped row runs what is selected


def test_real_tree_new_gameos_file_selects_the_glm_convention_test():
    """bb0d6a7aae (12-20) added GameOS/gameos/cockpit_glb.cpp and left test_check_glm_convention red on main for 36 h: the checker walks the
    source tree, which the import index cannot see, and its only owner row (glm_convention) is run_nightly, which nothing runs."""
    import contracts_cache as cc
    import run_scripts_tests as rst
    diff = ["GameOS/gameos/cockpit_glb.cpp", "GameOS/gameos/cockpit_glb.h", "tests/unit/test_cockpit_glb.cpp"]
    module = "scripts/tests/test_check_glm_convention.py"
    mods, index, decls = rst.discover(), rtt.DepIndex(rtt.ROOT), cc.load_decls(rtt.ROOT)
    assert module in rtt.select_tests(mods, diff, index, decls)[0]
    assert module in rtt.select_tests(mods, ["tools/toy_scene/main.cpp"], index, decls)[0]
    undeclared = {label: specs for label, specs in decls.items() if label != "check_glm_convention"}
    assert module not in rtt.select_tests(mods, diff, index, undeclared)[0]
    assert module in rst.select_modules(mods, rst.load_ownership(), active_owners=set())


def test_the_full_board_runs_modules_owned_only_by_nightly_rows(monkeypatch, capsys):
    """The nightly gate is retired: a module whose only owners are run_nightly rows ran nowhere, and the full board still said "all green"."""
    import run_scripts_tests as rst
    rows, owners = rst.board_window_rows(), {e["module"]: e["owners"] for e in rst.load_ownership()["tests"]}
    monkeypatch.setattr(rst.rtt, "isolate_test_env", lambda: None)
    monkeypatch.delenv("MC2_GATE_BASE", raising=False)
    monkeypatch.setattr(sys, "argv", ["run_scripts_tests.py", "--list"])
    assert rst.main() == 0
    listed = set(capsys.readouterr().out.split())
    assert "scripts/tests/test_check_glm_convention.py" in listed
    unrun = [m for m in rst.discover() if m not in listed and not rows & set(owners.get(m, []))]
    assert unrun == []


# ---------------------------------------------------------- only the tests that can find the fault (owner 12-21 22:41, machine package 1)
def test_a_file_no_python_test_reads_does_not_force_every_test(capsys):
    """tools/mod_load.cpp alone forced four full boards on 12-21 (4,366 s of tests where 69-127 s were mapped). The build, the unit tests and the game
    rows check such a file, and the hourly full board on main runs every test. A python, json or unknown file still forces the full set."""
    import run_scripts_tests as rst
    source = "tools/mod_load" + ".cpp"      # a whole path here would make this module the test that names it
    index = rtt.DepIndex(rtt.ROOT)
    assert source in index.files
    for mods in (rtt.discover("tools"), rst.discover()):
        assert len(rtt.scoped_modules(mods, [source], index)) < len(mods) // 10
        assert "UNMAPPED -> FULL" not in capsys.readouterr().out
        for p in ("nowhere/a.cpp", "nowhere/a.h", "nowhere/a.cs", "nowhere/a.pilot", "nowhere/a.pp"):
            assert rtt.scoped_modules(mods, [p], index) == [], p
            out = capsys.readouterr().out
            assert "NO PYTHON TEST" in out and p in out and "UNMAPPED -> FULL" not in out
        for p in ("nowhere/new_tool.py", "nowhere/new.json", "nowhere/new.txt", "nowhere/noextension"):
            assert rtt.scoped_modules(mods, [source, p], index) == mods, p
            assert f"UNMAPPED -> FULL (no nightly; these files forced every module): {p}" in capsys.readouterr().out


def test_a_data_file_changed_together_with_all_of_its_tests_is_mapped(tmp_path, capsys):
    """A changed test covered only itself, so the file it reads was UNMAPPED: scripts/build_inputs.txt forced 528 + 174 modules in merge-1222-050239 and
    -052731, although a change of that file alone runs its two tests."""
    data, readers = "data/art/gui/a.tga", ["scripts/tests/test_uses_helper.py", "tools/tests/test_campaign_globe.py"]
    index = _index(tmp_path)
    alone = rtt.select_tests(MODS, [data], index, {}, orchestration=())
    assert alone[0] == readers
    for more in ([], ["scripts/tests/conftest.py", "tools/tests/conftest.py"]):
        selected, covered = rtt.select_tests(MODS, [data, *readers, *more], index, {}, orchestration=())
        assert data in covered and set(readers) <= set(selected)
    import run_scripts_tests as rst
    mods, index = rst.discover(), rtt.DepIndex(rtt.ROOT)
    listed = "scripts/" + "build_inputs.txt"      # the whole path would make this module one of its tests
    tests = rtt.select_tests(mods, [listed], index)[0]
    assert "scripts/tests/test_fingerprint.py" in tests
    chosen = rtt.scoped_modules(mods, [listed, *tests], index)
    assert set(tests) <= set(chosen) and len(chosen) < len(mods) // 10
    assert "UNMAPPED -> FULL" not in capsys.readouterr().out


def test_orchestration_tests_run_for_python_and_declared_inputs_not_for_named_data(tmp_path):
    index, own = _index(tmp_path), ["scripts/tests/test_runs_script.py", "tools/tests/test_campaign_globe.py"]

    def sel(paths, decls=None):
        return rtt.select_tests(MODS, paths, index, decls or {}, orchestration=own)[0]
    assert sel(["data/art/gui/b.tga"]) == ["scripts/tests/test_uses_helper.py"]                     # the other reader of that folder is not listed
    assert sel(["tools/campaign_globe.py"]) == ["tools/tests/test_campaign_globe.py"]               # python it imports
    assert sel(["scripts/check-foo.py"]) == ["scripts/tests/test_runs_script.py"]                   # python it runs by path
    assert sel(["tools/tests/test_campaign_globe.py"]) == ["tools/tests/test_campaign_globe.py"]    # the test itself
    assert "tools/tests/test_campaign_globe.py" in sel(["data/art/gui/b.tga"], {"campaign_globe": ["data/art"]})


def test_real_tree_orchestration_tests_follow_their_tool_not_the_gate_table():
    import run_scripts_tests as rst
    mods, index = rtt.discover("tools") + rst.discover(), rtt.DepIndex(rtt.ROOT)
    owned = set(rtt.orchestration_tests())
    assert "tools/ops/test_merge_run.py" in owned

    def sel(path):
        return set(rtt.select_tests(mods, [path], index)[0])
    assert not sel("Gates/gate_table.json") & owned and len(sel("Gates/gate_table.json")) > 20      # the game's own readers still run
    assert not sel("docs/flags.auto.yaml") & owned
    assert "tools/ops/test_merge_run.py" in sel("tools/ops/merge_run.py")
    assert {"tools/test_lane_merge.py", "tools/test_lane_merge_sim.py", "scripts/tests/test_lint.py"} <= sel("tools/lane_merge.py")


def test_a_file_only_orchestration_tests_name_is_mapped(capsys):
    """Read as UNMAPPED, a data file only those tests name would force every test: more than before."""
    import run_scripts_tests as rst
    mods, index = rst.discover(), rtt.DepIndex(rtt.ROOT)
    path, reader = "tools/nowhere/only_orch.json", "tools/test_mkmerge.py"
    assert reader in rtt.orchestration_tests()
    files, dirs = index.closure(reader)
    index._closure[reader] = (files | {path}, dirs)
    assert rtt.scoped_modules(mods, [path], index) != mods
    out = capsys.readouterr().out
    assert "ORCHESTRATION TESTS ONLY" in out and path in out and "UNMAPPED -> FULL" not in out


def test_a_stale_orchestration_line_is_refused(monkeypatch, capsys):
    """A line that outlives its test would keep a new test of that name out of the gate."""
    import run_scripts_tests as rst
    listed = rtt.orchestration_tests()
    assert len(listed) > 50 and rtt.orchestration_problems(listed) == []
    gone = "scripts/tests/test_no_such_orchestration_test.py"
    assert rtt.orchestration_problems([listed[0], gone, listed[0], "tools/lane_merge.py"]) == [
        f"stale orchestration_tests line: {gone} (no such test; delete the line)",
        "stale orchestration_tests line: tools/lane_merge.py (no such test; delete the line)",
        f"duplicate orchestration_tests line: {listed[0]}"]
    monkeypatch.setattr(rtt, "isolate_test_env", lambda: None)
    ownership = dict(rst.load_ownership(), orchestration_tests=[gone])
    monkeypatch.setattr(rst, "load_ownership", lambda: ownership)
    monkeypatch.setattr(rtt, "orchestration_tests", lambda: [gone])
    for runner in (rst, rtt):
        monkeypatch.setattr(sys, "argv", ["runner", "--list"])
        assert runner.main() == 1 and gone in capsys.readouterr().out


def test_a_new_save_reference_runs_the_test_of_the_committed_references():
    """12-23: the reference of mc2_03 merged without this test (its folder counts as covered by the game rows) and turned main red."""
    mod = "scripts/tests/test_saveload_linux_baselines.py"
    assert mod in rtt.scoped_modules([mod, "scripts/tests/test_test_select.py"], ["tests/saveload/baselines/mc2_03.json"])


def test_a_new_vulkan_source_runs_the_test_of_the_pipeline_list():
    """12-23: vulkan_water_wave_field.cpp merged without this test, was not in the list of pipeline sources and turned main red."""
    mod = "scripts/tests/test_pipeline_definition_sources.py"
    assert mod in rtt.scoped_modules([mod, "scripts/tests/test_test_select.py"], ["GameOS/gameos/vulkan_water_wave_field.cpp"])
