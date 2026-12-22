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
