"""Second-compiler stage coverage and legacy MSVC command contracts, without temp dirs."""
from pathlib import Path
import json
import re
import sys
from types import SimpleNamespace
from unittest.mock import Mock

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_all_targets as bat
import build_contract_harnesses as bch
import build_driver as bd


@pytest.fixture(autouse=True)
def production_seam(monkeypatch, tmp_path):
    import contracts_cache
    monkeypatch.setattr(contracts_cache, "clean_tip", lambda *a: None)
    # These are MSVC command contracts even when pytest runs on the Linux box.
    monkeypatch.setattr(bd, "os", SimpleNamespace(name="nt", environ=sys.modules["os"].environ))
    monkeypatch.setattr(bch, "prepare_unit_tree", lambda *a: (False, tmp_path / "receipt", "[]"))
    seam = Mock(return_value=True)
    monkeypatch.setattr(bch, "build_and_run_order_seam", seam)
    return seam


def record_runs(monkeypatch, module):
    calls = []
    def run(cmd, root, stage, phase, *args, **kwargs):
        kwargs["log_dir"] = args[0] if args else kwargs.get("log_dir")
        calls.append((cmd, stage, phase, kwargs))
        return 0, ""
    monkeypatch.setattr(module.bd, "run", run)
    monkeypatch.setattr(module.bd, "verify_compiler", lambda *args: None)
    return calls


@pytest.mark.parametrize("preset", bd.PRESETS)
def test_selection_reaches_root_standalones_and_harness_child(monkeypatch, preset):
    calls = record_runs(monkeypatch, bat)
    children = []
    monkeypatch.setattr(bat.subprocess, "run", lambda cmd, **kw: children.append(cmd) or SimpleNamespace(returncode=0))
    assert bat.main(["--preset", preset, "--reconfigure", "--keep-going", "-j", "3"]) == 0
    assert calls[0][0][1:3] == ["--preset", preset]
    assert any(arg.endswith(bd.tree_name(bat.TREE, preset)) for arg in calls[1][0])
    assert ("/K" if preset == "clang-cl-nmake" else "-k") in calls[1][0]
    for src, tree, target in bat.STANDALONE:
        cfg, build = [c for c in calls if c[1] == target]
        assert cfg[0][cfg[0].index("-B") + 1].endswith(bd.tree_name(tree, preset))
        assert cfg[0][cfg[0].index("-G") + 1] == ("NMake Makefiles" if preset == "clang-cl-nmake" else "Ninja")
        assert cfg[3]["vcvars"] and build[3]["vcvars"]
        if bd.is_clang(preset):
            assert any("clangcl-toolchain.cmake" in arg for arg in cfg[0])
        else:
            assert "-DCMAKE_CXX_COMPILER=cl" in cfg[0]
        assert build[0][-2:] == ["--", "/K"] if preset == "clang-cl-nmake" else build[0][-3:] == ["--", "-k", "0"]
    assert children[0][-5:] == ["--preset", preset, "-j", "3", "--keep-going"]
    assert "--unit" in children[0]


def test_default_msvc_commands_unchanged(monkeypatch):
    calls = record_runs(monkeypatch, bat)
    children = []
    monkeypatch.setattr(bat.subprocess, "run", lambda cmd, **kw: children.append(cmd) or SimpleNamespace(returncode=0))
    assert bat.main(["--reconfigure", "--no-compile-cache"]) == 0
    root_cfg = calls[0][0]
    assert "--preset" not in root_cfg
    assert "-DMC2_COMPILE_CACHE=ON" not in root_cfg
    assert root_cfg[root_cfg.index("-B") + 1].endswith("/build-alltargets")
    assert calls[1][0][-2:] == ["all", "ui_editor"]
    for src, tree, target in bat.STANDALONE:
        cfg, build = [c for c in calls if c[1] == target]
        assert cfg[0][cfg[0].index("-G") + 1] == "Visual Studio 17 2022"
        assert cfg[0][cfg[0].index("-B") + 1].endswith(tree)
        assert "-A" in cfg[0] and not cfg[3]["vcvars"]
        assert "-k" not in build[0]
    assert children == [[sys.executable, str(ROOT / "tools" / "build_contract_harnesses.py"), "--unit", "--seam"]]


def test_default_run_goes_through_the_compile_cache(monkeypatch):
    calls = record_runs(monkeypatch, bat)
    fake_env = {"SCCACHE_DIR": "cache"}
    monkeypatch.setattr(bat.cn, "cache_cmake_args", lambda root: (["-DMC2_COMPILE_CACHE=ON"], fake_env))
    monkeypatch.setattr(bat.cn, "tree_uses_cache", lambda root, tree: True)
    monkeypatch.setattr(bat.cn, "tree_cache_current", lambda root, tree: True)
    monkeypatch.setattr(bat.cn, "compile_cache_env", lambda root: fake_env)
    children = []
    monkeypatch.setattr(bat.subprocess, "run", lambda cmd, **kw: children.append(cmd) or SimpleNamespace(returncode=0))
    assert bat.main(["--reconfigure", "-j", "2"]) == 0
    root_cfg = calls[0][0]
    assert "-DMC2_COMPILE_CACHE=ON" in root_cfg and "-DMC2_PCH=OFF" in root_cfg and "-DMC2_PCH=ON" not in root_cfg
    assert calls[0][3]["env"] is fake_env and calls[1][3]["env"]["SCCACHE_DIR"]
    assert calls[1][0][-3:] == ["all", "ui_editor", "mc2_authored_order_seam"]
    for src, tree, target in bat.STANDALONE:
        cfg, build = [c for c in calls if c[1] == target]
        assert cfg[0][cfg[0].index("-G") + 1] == "Ninja" and "-DMC2_COMPILE_CACHE=ON" in cfg[0]
        assert cfg[0][cfg[0].index("-B") + 1].endswith(bat.cc_tree(tree))
        assert cfg[3]["vcvars"] and cfg[3]["env"] is fake_env
    tail = children[0]
    assert "--compile-cache" in tail and tail[tail.index("--seam-tree") + 1] == bat.TREE and "--seam-prebuilt" in tail


@pytest.mark.parametrize("preset", [None, *bd.PRESETS])
def test_shared_corpus_receives_selection(monkeypatch, preset):
    calls = record_runs(monkeypatch, bch)
    verified = Mock()
    monkeypatch.setattr(bd, "verify_compiler", verified)
    argv = ["--unit", "--keep-going", "-j", "3", "--log-dir", "logs"] + (["--preset", preset] if preset else [])
    assert bch.main(argv) == 0
    assert [c[1:3] for c in calls] == [("mc2_tests", "configure"), ("mc2_tests", "build")]
    for cmd, stage, phase, kw in calls:
        tree = bd.tree_name("build64-tests", preset)
        assert any(arg.endswith(tree) for arg in cmd)
        assert kw["vcvars"] == bool(preset)
        assert kw["log_dir"] == "logs"
        if phase == "configure":
            if preset:
                assert ("NMake Makefiles" if preset == "clang-cl-nmake" else "Ninja") in cmd and kw["vcvars"]
                assert "-DCMAKE_BUILD_TYPE=RelWithDebInfo" in cmd
                assert (any("clangcl-toolchain.cmake" in arg for arg in cmd)) == bd.is_clang(preset)
            else:
                assert "-A" in cmd and "-G" not in cmd and not kw["vcvars"]
        else:
            if preset:
                assert cmd[-2:] == ["--", "/K"] if preset == "clang-cl-nmake" else cmd[-3:] == ["--", "-k", "0"]
            if preset == "clang-cl-nmake":
                assert "--parallel" not in cmd
            else:
                assert cmd[cmd.index("--parallel") + 1] == "3"
    if preset:
        verified.assert_called_once_with(ROOT / bd.tree_name("build64-tests", preset), preset)
    else:
        verified.assert_not_called()


def test_no_compiler_shares_any_default_tree():
    defaults = [bat.TREE, *[t for _, t, _ in bat.STANDALONE], "build64-tests", "build64-tests-asan"]
    all_trees = defaults + [bd.tree_name(t, p) for p in bd.PRESETS for t in defaults]
    assert len(all_trees) == len(set(all_trees))


@pytest.mark.parametrize("asan", [False, True])
def test_default_corpus_commands_and_output_unchanged(monkeypatch, capsys, asan):
    calls = []
    def run(cmd, **kwargs):
        calls.append((cmd, kwargs))
        return SimpleNamespace(returncode=0, stdout="", stderr="")
    monkeypatch.setattr(bch.subprocess, "run", run)
    monkeypatch.setattr(bch, "cmake_exe", lambda: "cmake")
    monkeypatch.setattr(bch.time, "monotonic", lambda: 0)
    driver = Mock()
    monkeypatch.setattr(bd, "run", driver)
    assert bch.main(["--asan"] if asan else ["--unit", "--seam"]) == 0
    tree = ROOT / ("build64-tests-asan" if asan else "build64-tests")
    assert [c[0] for c in calls] == [
        ["cmake", "-S", str(ROOT / "tests/unit"), "-B", str(tree), "-A", "x64", "-DMC2_ASAN=" + ("ON" if asan else "OFF"), "-DMC2_UNIT_ONLY_SOURCES="],
        ["cmake", "--build", str(tree), "--config", "RelWithDebInfo", "--target", "mc2_tests"],
    ]
    expected_kwargs = dict(capture_output=True, text=True, cwd=ROOT,
                           **bch.console_child.child_kwargs(redirected=True))
    assert all(kw == expected_kwargs for _, kw in calls)
    driver.assert_not_called()
    assert capsys.readouterr().out == "  [PASS] mc2_tests: built in 0s\n" + (
        "" if asan else "  [PASS] mc2_authored_order_seam\n")


@pytest.mark.parametrize("argv,python_runs", [
    (["--run", "--unit", "--seam"], True),
    (["--run", "--unit-only", "--seam"], False),
    (["--run", "--asan"], False),
    (["--run", "--only", "camera_frustum_harness"], False),
])
def test_python_suite_selection_remains_compatible(monkeypatch, argv, python_runs, production_seam):
    monkeypatch.setattr(bch, "build_and_run_unit_tests", lambda *a, **kw: (True, "passed"))
    python = Mock(return_value=False)
    monkeypatch.setattr(bch, "run_python_harnesses", python)
    assert bch.main(argv) == (1 if python_runs else 0)
    assert python.call_count == int(python_runs)
    assert production_seam.call_count == int("--seam" in argv)


def test_root_preset_trees_match_cli_and_keep_full_product_scope():
    presets = json.loads((ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
    configure = {p["name"]: p for p in presets["configurePresets"]}
    build = {p["name"]: p for p in presets["buildPresets"]}
    for name in bd.PRESETS:
        assert configure[name]["binaryDir"] == "${sourceDir}/" + bd.tree_name(bat.TREE, name)
        assert build[name]["configurePreset"] == name
        assert build[name]["targets"] == ["all", "ui_editor"]
    variables = configure["windows-alltargets"]["cacheVariables"]
    assert variables["CMAKE_BUILD_TYPE"] == "RelWithDebInfo"
    assert variables["MC2_CXX_STANDARD"] == "23"
    for flag in ["MC2_EDITOR", "ENABLE_MC2FX", "ENABLE_MC2FX_PREVIEW", "ENABLE_MC2WEAPON_GUI"]:
        assert variables[flag] == "ON"
    # The editor stays configured (EditRel is an explicit target: `build_all_targets.py --preset msvc-ninja-dev all ui_editor EditRel`) but
    # is not in `all`: gameos_editor recompiles every GameOS source. The preset-less build_all_targets path still passes MC2_EDITOR_IN_ALL=ON.
    assert variables["MC2_EDITOR_IN_ALL"] == "OFF"


def test_root_configure_failure_does_not_skip_later_stages(monkeypatch, capsys):
    calls = record_runs(monkeypatch, bat)
    original = bd.run
    def run(cmd, root, stage, phase, *args, **kwargs):
        rc, output = original(cmd, root, stage, phase, *args, **kwargs)
        return (1 if stage == "root" and phase == "configure" else rc), output
    monkeypatch.setattr(bd, "run", run)
    child = Mock(return_value=SimpleNamespace(returncode=0))
    monkeypatch.setattr(bat.subprocess, "run", child)
    assert bat.main(["--preset", "clang-cl-dev", "--reconfigure", "--keep-going"]) == 1
    assert {c[1] for c in calls} == {"root", *[t for _, _, t in bat.STANDALONE]}
    assert not any(c[1:3] == ("root", "build") for c in calls)
    child.assert_called_once()
    assert "FAILED: root tree" in capsys.readouterr().err


@pytest.mark.parametrize("run_suite", [False, True])
def test_failed_corpus_is_not_reported_as_success(monkeypatch, run_suite):
    monkeypatch.setattr(bch, "build_and_run_unit_tests", lambda *a, **kw: (False, "build failed"))
    python = Mock()
    monkeypatch.setattr(bch, "run_python_harnesses", python)
    assert bch.main(["--unit"] + (["--run"] if run_suite else [])) == 1
    python.assert_not_called()


def test_unknown_requested_harness_cannot_be_silently_skipped(monkeypatch):
    monkeypatch.setattr(bch, "REGISTERED_HARNESSES", ["known"])
    build = Mock()
    monkeypatch.setattr(bch, "build_and_run_unit_tests", build)
    with pytest.raises(SystemExit) as exc:
        bch.main(["--only", "known", "--only", "typo"])
    assert exc.value.code == 2
    build.assert_not_called()


@pytest.mark.parametrize("evidence", ["", 'set(CMAKE_CXX_COMPILER_ID "MSVC")',
                                     'set(CMAKE_CXX_COMPILER_ID "Clang")\nset(CMAKE_CXX_COMPILER "clang.exe")'])
def test_compiler_evidence_rejects_fallback(monkeypatch, evidence):
    monkeypatch.setattr(Path, "glob", lambda self, pattern: [SimpleNamespace(read_text=lambda **kw: evidence)] if "CXX" in pattern else [])
    with pytest.raises(RuntimeError):
        bd.verify_compiler("build-clangcl-alltargets", "clang-cl-dev")


def test_verified_clangcl_evidence(monkeypatch, capsys):
    evidence = '\n'.join(f'set({key} "{value}")' for key, value in {
        "CMAKE_CXX_COMPILER_ID": "Clang", "CMAKE_CXX_COMPILER": "C:/LLVM/bin/clang-cl.exe",
        "CMAKE_CXX_COMPILER_FRONTEND_VARIANT": "MSVC", "CMAKE_CXX_COMPILER_VERSION": "22.1.0"}.items())
    monkeypatch.setattr(Path, "glob", lambda self, pattern: [SimpleNamespace(read_text=lambda **kw: evidence)] if "CXX" in pattern else [])
    bd.verify_compiler("build-clangcl-alltargets", "clang-cl-dev")
    assert "Clang 22.1.0" in capsys.readouterr().out


@pytest.mark.parametrize("layout", ["config", "flat", "missing"])
def test_preset_run_uses_only_selected_corpus_tree(monkeypatch, layout):
    record_runs(monkeypatch, bch)
    monkeypatch.setattr(bch, "matched_case_count", lambda *args: 1)
    tree = ROOT / bd.tree_name("build64-tests", "clang-cl-dev")
    binary = "mc2_tests_selected" + (".exe" if bch.os.name == "nt" else "")
    selected = tree / "RelWithDebInfo" / binary if layout == "config" else tree / binary
    monkeypatch.setattr(Path, "is_file", lambda path: path == selected if layout != "missing" else "build64-tests" in str(path))
    runtime = Mock(return_value=0)
    monkeypatch.setattr(bch, "run_with_tree_timeout", runtime)
    ok, info = bch.build_and_run_unit_tests("RelWithDebInfo", True, only=["camera_frustum_harness"], preset="clang-cl-dev")
    assert ok == (layout != "missing")
    if layout == "missing":
        runtime.assert_not_called()
        assert "requested compiler binary missing" in info
    else:
        assert runtime.call_args.args[0] == [str(selected), "--no-breaks", "--test-case=camera_frustum_harness/*"]


def test_c_compiler_fallback_is_rejected(monkeypatch):
    cxx = '\n'.join(f'set({key} "{value}")' for key, value in {
        "CMAKE_CXX_COMPILER_ID": "Clang", "CMAKE_CXX_COMPILER": "clang-cl.exe",
        "CMAKE_CXX_COMPILER_FRONTEND_VARIANT": "MSVC"}.items())
    def glob(self, pattern):
        evidence = cxx if "CXX" in pattern else 'set(CMAKE_C_COMPILER_ID "MSVC")'
        return [SimpleNamespace(read_text=lambda **kw: evidence)]
    monkeypatch.setattr(Path, "glob", glob)
    with pytest.raises(RuntimeError, match="C compiler does not match"):
        bd.verify_compiler("build-clangcl-alltargets", "clang-cl-dev")


@pytest.mark.parametrize("failure", ["configure", "compiler", "build"])
def test_failed_corpus_stage_prevents_runtime(monkeypatch, capsys, failure):
    calls = record_runs(monkeypatch, bch)
    original = bd.run
    def run(cmd, root, stage, phase, *args, **kwargs):
        original(cmd, root, stage, phase, *args, **kwargs)
        return (1, "bad stage") if phase == failure else (0, "")
    monkeypatch.setattr(bd, "run", run)
    if failure == "compiler":
        monkeypatch.setattr(bd, "verify_compiler", Mock(side_effect=RuntimeError("bad compiler")))
    runtime = Mock()
    monkeypatch.setattr(bch.subprocess, "run", runtime)
    assert bch.main(["--run", "--unit", "--preset", "clang-cl-dev", "--keep-going"]) == 1
    assert [c[2] for c in calls] == (["configure", "build"] if failure == "build" else ["configure"])
    runtime.assert_not_called()
    assert "[FAIL] mc2_tests:" in capsys.readouterr().out


def test_vcvars_preserves_quoted_paths_repo_cwd_and_failure_code(monkeypatch):
    run = Mock(return_value=SimpleNamespace(returncode=7))
    monkeypatch.setattr(bd.subprocess, "run", run)
    rc, _ = bd.run(["C:/Program Files/CMake/cmake.exe", "--preset", "clang-cl-dev"],
                   "A:/Games/mc2-s1", "root", "configure", vcvars=True)
    assert rc == 7
    command = run.call_args.args[0]
    assert command.startswith(f'call "{bd.cn.VCVARS}" >nul && "C:/Program Files/CMake/cmake.exe"')
    assert run.call_args.kwargs["cwd"] == "A:/Games/mc2-s1"
    assert run.call_args.kwargs["shell"] is True


def test_cache_launcher_rewrites_replayed_include_paths(tmp_path, monkeypatch, capsys):
    """A cache hit replays the first checkout's /showIncludes lines; the launcher maps them onto this checkout."""
    sys.path.insert(0, str(ROOT / "scripts"))
    import cc_launcher as cl
    own, other = tmp_path / "own", tmp_path / "other"
    for base in (own, other):
        (base / "mclib").mkdir(parents=True)
        (base / "mclib" / "a.h").write_text("x")
    (own / "bld" / "generated").mkdir(parents=True)
    (own / "bld" / "generated" / "fp.h").write_text("x")
    replayed = [other / "mclib/a.h", other / "oldbld/generated/fp.h", other / "unrelated/a.h"]
    output = b"".join(cl.PREFIX + b" " + p.as_posix().encode() + b"\n" for p in replayed)
    monkeypatch.chdir(own / "bld")
    monkeypatch.setattr(sys, "argv", ["cc_launcher.py", str(own), "sccache", "cl",
                                      "-Igenerated", "/I", str(own / "mclib")])
    monkeypatch.setattr(cl.subprocess, "run", lambda *a, **k: SimpleNamespace(stdout=output, returncode=0))
    assert cl.main() == 0
    paths = [Path(line.split("file:", 1)[1].strip()) for line in capsys.readouterr().out.splitlines()]
    assert paths == [own / "mclib/a.h", own / "bld/generated/fp.h", replayed[-1]]


def test_external_build_root_reaches_every_output_without_moving_sources(monkeypatch, tmp_path):
    calls = record_runs(monkeypatch, bat)
    children = []
    monkeypatch.setattr(bat.subprocess, "run", lambda cmd, **kw: children.append(cmd) or SimpleNamespace(returncode=0))
    monkeypatch.setattr(bat.cn, "cache_cmake_args", lambda root: (["-DMC2_COMPILE_CACHE=ON"], {}))
    monkeypatch.setattr(bat.cn, "compile_cache_env", lambda root: {})
    external = tmp_path / "external trees"
    assert bat.main(["--reconfigure", "--build-root", str(external), "-j2"]) == 0
    for command, stage, phase, kwargs in calls:
        if phase == "configure":
            assert Path(command[command.index("-B") + 1]).is_relative_to(external)
            assert Path(command[command.index("-S") + 1]).is_relative_to(ROOT)
        elif stage == "root":
            assert Path(command[command.index("-C") + 1]).is_relative_to(external)
        else:
            assert Path(command[command.index("--build") + 1]).is_relative_to(external)
    child = children[0]
    assert Path(child[child.index("--seam-tree") + 1]) == external / bat.TREE
    assert Path(child[child.index("--build-root") + 1]) == external


def test_cached_header_only_units_share_configure_but_build_distinct_targets(monkeypatch, tmp_path):
    monkeypatch.setattr(bch.cn, "cache_cmake_args", lambda root: ([], {}))
    calls = record_runs(monkeypatch, bch)
    for name in ("test_vk_rt_scene", "test_missile_model_core", "test_part_archive"):
        args = ["--unit-only", "--compile-cache", "--build-root", str(tmp_path), "--only", name]
        assert bch.main(args) == 0
    assert calls[0][0] == calls[2][0]
    assert "mc2_test_vk_rt_scene" in calls[1][0]
    assert "mc2_test_missile_model_core" in calls[3][0]
    assert "-DMC2_UNIT_ONLY_SOURCES=test_part_archive.cpp" in calls[4][0]
    assert "mc2_tests_selected" in calls[5][0]


def test_external_doctest_output_uses_source_checkout(monkeypatch, tmp_path):
    monkeypatch.setattr(bch.cn, "cache_cmake_args", lambda root: (["-DMC2_COMPILE_CACHE=ON"], {}))
    calls = record_runs(monkeypatch, bch)
    assert bch.main(["--unit-only", "--compile-cache", "--build-root", str(tmp_path), "-j2"]) == 0
    configure = calls[0][0]
    assert Path(configure[configure.index("-B") + 1]) == tmp_path / "build-cc-tests"
    assert Path(configure[configure.index("-S") + 1]) == ROOT / "tests/unit"


def test_warm_detaches_the_build_and_refuses_a_dirty_base_switch(monkeypatch, tmp_path, capsys):
    sys.path.insert(0, str(ROOT / "scripts"))
    import ninja_build as nb
    monkeypatch.setattr(nb, "warm_should_yield", lambda: False)   # other lanes' builds and gates must not decide this test
    (tmp_path / "tree").mkdir()
    (tmp_path / "tree" / "build.ninja").write_text("")
    git = []
    def fake_run(cmd, **kw):
        git.append(cmd)
        return SimpleNamespace(returncode=0, stdout=" M code/x.cpp" if "status" in cmd and len(git) == 1 else "", stderr="")
    monkeypatch.setattr(nb.subprocess, "run", fake_run)
    with pytest.raises(SystemExit, match="tracked changes"):
        nb.warm(str(tmp_path), ["--base", "main"], "tree")
    popen = Mock(return_value=SimpleNamespace(pid=42))
    monkeypatch.setattr(nb.subprocess, "Popen", popen)
    nb.warm(str(tmp_path), ["--base", "main", "-j3"], "tree")
    assert ["git", "-C", str(tmp_path), "switch", "--detach", "main"] in git
    cmd = popen.call_args[0][0]
    assert cmd[-2:] == ["-j3", "--warm-run"] and "--base" not in cmd
    assert "warm: pid 42" in capsys.readouterr().out


@pytest.mark.parametrize("active", ["ninja.exe", "cl.exe", "link.exe", "inventory-error"])
def test_compile_cache_never_restarts_during_another_build(monkeypatch, active):
    cn = bat.cn
    if cn.os.name != "nt":
        pytest.skip("Windows process inventory")
    calls = []
    def child(cmd, **kw):
        calls.append(cmd)
        return SimpleNamespace(stdout="old cache", returncode=0)
    def names():
        if active == "inventory-error":
            raise cn.proc.InventoryUnavailable("snapshot failed")
        return {"sccache.exe", active}
    monkeypatch.setattr(cn.subprocess, "run", child)
    monkeypatch.setattr(cn.proc, "names", names)
    cn.ensure_cache_server("A:/Games/test", {"SCCACHE_DIR": "A:/mc2-build/compile-cache"})
    assert len(calls) == 1
    assert not any("--stop-server" in c for c in calls)


def test_compile_cache_restarts_when_idle_and_location_changed(monkeypatch):
    cn = bat.cn
    monkeypatch.setattr(cn, "pin_cache_server", lambda: None)
    monkeypatch.setattr(cn.proc, "names", lambda: set())
    calls = []
    def child(cmd, **kw):
        calls.append(cmd)
        return SimpleNamespace(stdout="no build processes", returncode=0)
    monkeypatch.setattr(cn.subprocess, "run", child)
    cn.ensure_cache_server("A:/Games/test", {"SCCACHE_DIR": "A:/mc2-build/compile-cache"})
    assert calls[-2:] == [[cn.SCCACHE_EXE, "--stop-server"], [cn.SCCACHE_EXE, "--start-server"]]


@pytest.mark.parametrize("failure", ["psutil", "oserror"])
def test_compile_cache_defers_restart_when_inventory_unavailable(monkeypatch, capsys, failure):
    cn = bat.cn
    if cn.os.name != "nt":
        pytest.skip("Windows process inventory")
    calls = []
    def child(cmd, **kw):
        calls.append(cmd)
        return SimpleNamespace(stdout="old cache", returncode=0)
    def names():
        raise cn.proc.InventoryUnavailable("snapshot failed") if failure == "psutil" else OSError("inventory unavailable")
    monkeypatch.setattr(cn.subprocess, "run", child)
    monkeypatch.setattr(cn.proc, "names", names)
    cn.ensure_cache_server("A:/Games/mc2-slot10", {"SCCACHE_DIR": cn.SCCACHE_DIR})
    assert len(calls) == 1
    assert "restart deferred" in capsys.readouterr().out


@pytest.mark.parametrize("mismatch", [None, "roots", "cache"])
def test_compile_cache_real_pc_stats(monkeypatch, mismatch):
    # Captured on this PC with sccache 0.18.0, 2026-11-08.
    cn = bat.cn
    shown = (ROOT / "scripts/tests/fixtures/sccache-stats-tasklist-timeout.txt").read_text()
    shown = shown.replace("A:/mc2-build/compile-cache", cn.SCCACHE_DIR)   # the capture predates the 12-17 move to the C: cache
    # Keep the captured stats, remapping the precheck root for the drive migration.
    shown = shown.replace("e:/mc2-installs/_precheck/tree", cn._norm_root(cn.INSTALL_ROOT) + "/_precheck/tree")
    # The captured server predates the nightly root (the fixed list grew); keep the rest of the capture as taken.
    shown = shown.replace("a:/games/mc2-main/,", "a:/games/mc2-main/, a:/games/mc2-nightly/, a:/games/mc2-maintools/,", 1)
    # ... and the wt-pool roots (the fixed list grew again 12-08, and 12-21: the old roots stay covered while lanes sit in them).
    shown = shown.replace("a:/games/mc2-main/,", "a:/games/mc2-main/, " + ", ".join(
        r.lower() + "/" for r in (*cn.WT_POOL_ROOTS, *cn.WT_POOL_OLD_ROOTS)) + ",", 1)
    shown = re.sub(r"a:/games/mc2-slot(\d{2})/, ",
                   lambda m: m[0] if int(m[1]) <= cn.SLOT_COUNT else "", shown)
    assert cn.server_base_dirs(shown.lower()) == {cn._norm_root(r) for r in cn.SCCACHE_FIXED_ROOTS}
    if mismatch == "roots":
        shown = shown.replace(f"a:/games/mc2-slot{cn.SLOT_COUNT:02d}/", "a:/games/old-slot/")
    elif mismatch == "cache":
        shown = shown.replace(cn.SCCACHE_DIR, "G:/old-cache")
    calls = []
    def child(cmd, **kw):
        calls.append(cmd)
        return SimpleNamespace(stdout=shown if cmd[-1] == "-s" else "", returncode=0)
    monkeypatch.setattr(cn.subprocess, "run", child)
    monkeypatch.setattr(cn.proc, "names", lambda: set())
    monkeypatch.setattr(cn, "pin_cache_server", lambda: None)
    cn.ensure_cache_server("A:/Games/mc2-slot10", {"SCCACHE_DIR": cn.SCCACHE_DIR})
    if mismatch:
        assert calls[-2:] == [[cn.SCCACHE_EXE, "--stop-server"], [cn.SCCACHE_EXE, "--start-server"]]
    else:
        assert calls == [[cn.SCCACHE_EXE, "-s"]]


def test_cache_server_pinning_tolerates_an_unavailable_inventory(monkeypatch):
    import lint_slots
    import proc
    if lint_slots.os.name != "nt":
        pytest.skip("Windows process inventory")
    def boom(*_, **__):
        raise proc.InventoryUnavailable("snapshot failed")
    monkeypatch.setattr(proc, "find", boom)
    assert lint_slots.sccache_server_pids() == []


def test_python_contract_selection_never_rebuilds_native_units(monkeypatch):
    monkeypatch.setattr(bch, "build_and_run_unit_tests", lambda *a, **k: pytest.fail("native rebuild"))
    runs = []
    monkeypatch.setattr(bch, "run_python_harnesses", lambda: runs.append("python") or True)
    assert bch.main(["--run", "--python-only"]) == 0
    assert runs == ["python"]
    for args in (["--python-only"], ["--run", "--python-only", "--unit-only"], ["--run", "--python-only", "--only", "something"]):
        with pytest.raises(SystemExit):
            bch.main(args)


@pytest.mark.parametrize("legacy", ["E:/mc2-compile-cache", "e:\\mc2-compile-cache\\", "A:/mc2-build/compile-cache", "G:/mc2-build/compile-cache"])
def test_old_shell_cache_setting_migrates_to_c_cache_with_hard_cap(monkeypatch, legacy):
    """12-17: the cache is C:/mc2-build-cache, capped at 55 GB (owner 12-22); an old shell/user env (A:, G:, E:, SCCACHE_CACHE_SIZE=25G)
    never points elsewhere or changes the cap."""
    cn = bat.cn
    monkeypatch.setattr(cn, "SCCACHE_DIR", legacy)
    monkeypatch.setenv("SCCACHE_CACHE_SIZE", "25G")
    monkeypatch.setattr(cn.cache_budget, "SIZE_CAP_FILE", "no such file")
    env = cn.compile_cache_env(str(ROOT))
    assert env["SCCACHE_DIR"] == "C:/mc2-build-cache"
    assert env["SCCACHE_CACHE_SIZE"] == "55G" and env["SCCACHE_IDLE_TIMEOUT"] == "0"
    monkeypatch.setattr(cn, "SCCACHE_DIR", "C:\\mc2-build-cache\\")
    assert cn.compile_cache_env(str(ROOT))["SCCACHE_CACHE_SIZE"] == "55G"


@pytest.mark.parametrize("busy", [False, True])
def test_a_cache_server_with_the_wrong_size_is_named_and_restarted_when_idle(monkeypatch, capsys, busy):
    """12-22: a server that an old tree starts with 25G deletes 30 GB at its first lookup."""
    cn = bat.cn
    if cn.os.name != "nt":
        pytest.skip("Windows process inventory")
    env = dict(cn.compile_cache_env(str(ROOT)), SCCACHE_CACHE_SIZE="55G")
    calls, limit = [], ["25 GiB"]
    def child(cmd, **kw):
        calls.append(cmd[-1])
        return SimpleNamespace(stdout=f"Cache location  Local disk: \"{env['SCCACHE_DIR']}\"\nBase directories  {env['SCCACHE_BASEDIRS'].replace(';', ', ')}\n"
                                      f"Cache size  25 GiB\nMax cache size  {limit[0]}\n", returncode=0)
    monkeypatch.setattr(cn.subprocess, "run", child)
    monkeypatch.setattr(cn.proc, "names", lambda: {"cl.exe"} if busy else set())
    monkeypatch.setattr(cn, "pin_cache_server", lambda: None)
    cn.ensure_cache_server("A:/Games/mc2-slot01", env)
    assert "WRONG SIZE: the running cache server keeps 25 gib, the limit is 55G" in capsys.readouterr().out
    assert ("--start-server" in calls) == (not busy)
    limit[0] = "55 GiB"
    calls.clear()
    cn.ensure_cache_server("A:/Games/mc2-slot01", env)
    assert calls == ["-s"] and "WRONG SIZE" not in capsys.readouterr().out


def test_cache_server_restart_also_stops_the_read_only_server(monkeypatch):
    cn = bat.cn
    monkeypatch.setattr(cn, "pin_cache_server", lambda: None)
    monkeypatch.setattr(cn.proc, "names", lambda: set())
    calls = []
    monkeypatch.setattr(cn.subprocess, "run", lambda cmd, **kw: calls.append((cmd, kw.get("env") or {})) or SimpleNamespace(stdout="", returncode=0))
    cn.ensure_cache_server("A:/Games/mc2-slot01", cn.compile_cache_env("A:/Games/mc2-slot01"))
    stops = [env.get("SCCACHE_SERVER_PORT") for cmd, env in calls if cmd[-1] == "--stop-server"]
    assert stops == [cn.cache_budget.RO_PORT, None]
