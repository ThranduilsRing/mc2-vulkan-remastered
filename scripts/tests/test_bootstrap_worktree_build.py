"""Fresh native worktrees configure from the shared vcpkg SDK: no donor tree, no GL SDK, no vendored SDL2."""
import importlib.util
from pathlib import Path
import sys
from types import SimpleNamespace
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
spec = importlib.util.spec_from_file_location("native_bootstrap", ROOT / "scripts/bootstrap_worktree_build.py")
bootstrap = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bootstrap)


def test_native_cache_arguments_do_not_require_a_gl_sdk():
    args = bootstrap.cache_args("A:/Games/native-lane")
    assert "-DMC2_IMGUI=ON" in args
    assert not any("GLEW" in arg or "OpenGL" in arg for arg in args)
    assert not any("CMAKE_PREFIX_PATH" in arg for arg in args)  # Mc2Vcpkg.cmake prepends the provisioned SDK itself


def test_native_cache_arguments_select_the_required_vulkan_backend():
    """G2: Vulkan is the required renderer backend, so the native lane configures it explicitly."""
    args = bootstrap.cache_args("A:/Games/native-lane")
    assert "-DMC2_VULKAN=ON" in args
    assert "-DMC2_VULKAN=OFF" not in args


def test_ensure_deps_provisions_without_a_donor_tree(monkeypatch):
    calls = []
    monkeypatch.setattr(bootstrap.subprocess, "run",
                        lambda cmd, **kw: calls.append(cmd) or SimpleNamespace(returncode=0, stdout="X:/deps/installed"))
    bootstrap.ensure_deps("lane")
    assert len(calls) == 1 and calls[0][-1].endswith("provision_deps.py")


def test_ensure_deps_fails_when_provisioning_fails(monkeypatch):
    monkeypatch.setattr(bootstrap.subprocess, "run", lambda cmd, **kw: SimpleNamespace(returncode=1, stdout=""))
    with pytest.raises(SystemExit) as error:
        bootstrap.ensure_deps("lane")
    assert error.value.code == 1


def test_no_vendored_sdl2_or_glew_leftovers_remain():
    presets = (ROOT / "CMakePresets.json").read_text(encoding="utf-8")
    assert "GLEW" not in presets and "3rdparty/cmake" not in presets
    assert not (ROOT / "3rdparty" / "include" / "SDL2").exists()


def test_native_render_hosts_require_vulkan_without_cache_options():
    """Vulkan and native regions cannot be disabled by stale cache entries."""
    root = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    assert "option(MC2_VULKAN " not in root
    assert "MC2_VULKAN_ISLAND" not in root
    assert "set(MC2_VULKAN ON)" in root
    assert "find_package(Vulkan REQUIRED)" in root


def test_gameos_requires_vulkan_and_has_no_island_define():
    """G2: Vulkan is required; the island guard macro is gone (always-VK)."""
    gameos = (ROOT / "GameOS" / "gameos" / "CMakeLists.txt").read_text(encoding="utf-8")
    assert "gameos requires MC2_VULKAN=ON" in gameos
    assert "target_compile_definitions(${target} PRIVATE MC2_VULKAN)" in gameos
    assert "mc2_gameos_vulkan(gameos)" in gameos
    assert "mc2_gameos_vulkan(gameos_editor)" in gameos
    assert "if(MC2_VULKAN_ISLAND)" not in gameos
    assert "target_compile_definitions(gameos PUBLIC MC2_VULKAN_ISLAND)" not in gameos
