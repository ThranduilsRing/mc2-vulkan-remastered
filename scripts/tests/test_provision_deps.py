"""Pinned installs are reused, repaired, and never marked ready after failure."""
import json
from types import SimpleNamespace
import subprocess

import pytest
import provision_deps as deps


@pytest.fixture
def sdk(tmp_path, monkeypatch):
    source = tmp_path / "source"
    (source / "3rdparty").mkdir(parents=True)
    manifest = source / "3rdparty/vcpkg.json"
    manifest.write_text(json.dumps({"builtin-baseline": "pinned", "dependencies": ["sdl3"]}))
    monkeypatch.setattr(deps, "ROOT", source)
    monkeypatch.setattr(deps, "DEPS", tmp_path / "shared")
    monkeypatch.setenv("MC2_DEPS", str(tmp_path / "shared"))
    monkeypatch.setattr(deps.subprocess, "run", lambda *a, **k: SimpleNamespace(stdout="pinned\n"))
    calls = []

    def run(command, env=None):
        command = [str(arg) for arg in command]
        calls.append((command, env))
        checkout = tmp_path / "shared/pinned/vcpkg"
        if command[0] == "git" and "init" in command:
            (checkout / ".git").mkdir(parents=True)
        elif "-disableMetrics" in command:
            (checkout / ("vcpkg.exe" if deps.os.name == "nt" else "vcpkg")).touch()
        elif "install" in command:
            triplet = "x64-windows" if deps.os.name == "nt" else "x64-linux"
            for name in ("sdl3/SDL3Config.cmake", "SDL3_mixer/SDL3_mixerConfig.cmake",
                         "sdl3_ttf/SDL3_ttfConfig.cmake"):
                config = tmp_path / "shared/pinned/installed" / triplet / "share" / name
                config.parent.mkdir(parents=True, exist_ok=True)
                config.touch()
    monkeypatch.setattr(deps, "run", run)
    return calls, manifest


def test_cold_install_then_fast_reuse(sdk):
    calls, _ = sdk
    installed = deps.provision()
    assert installed == deps.DEPS / "pinned/installed"
    assert any("-disableMetrics" in cmd for cmd, _ in calls)
    install, env = next((cmd, env) for cmd, env in calls if "install" in cmd)
    assert f"--x-install-root={installed}" in install
    assert env["VCPKG_MAX_CONCURRENCY"] == "3"
    calls.clear()
    assert deps.provision() == installed
    assert calls == []


def test_changed_manifest_rechecks_install(sdk):
    calls, manifest = sdk
    deps.provision()
    calls.clear()
    manifest.write_text(json.dumps({"builtin-baseline": "pinned", "dependencies": ["sdl3-ttf"]}))
    deps.provision()
    assert len(calls) == 1 and "install" in calls[0][0]


def test_missing_package_repairs_install(sdk):
    calls, _ = sdk
    installed = deps.provision()
    next(installed.rglob("SDL3Config.cmake")).unlink()
    calls.clear()
    deps.provision()
    assert len(calls) == 1 and "install" in calls[0][0]


def test_wrong_checkout_fetches_pin(sdk, monkeypatch):
    calls, _ = sdk
    monkeypatch.setattr(deps.subprocess, "run", lambda *a, **k: SimpleNamespace(stdout="wrong\n"))
    deps.provision()
    assert any("fetch" in cmd and cmd[-1] == "pinned" for cmd, _ in calls)
    assert any("checkout" in cmd and "--detach" in cmd for cmd, _ in calls)


def test_failure_does_not_write_stamp(sdk, monkeypatch):
    deps.provision()
    next(deps.DEPS.rglob("*.stamp")).unlink()
    def fail(*args, **kwargs):
        raise subprocess.CalledProcessError(1, "vcpkg")
    monkeypatch.setattr(deps, "run", fail)
    with pytest.raises(subprocess.CalledProcessError):
        deps.provision()
    assert not list(deps.DEPS.rglob("*.stamp"))


def test_linux_uses_same_manifest_and_shared_override(sdk, monkeypatch):
    calls, _ = sdk
    monkeypatch.setattr(deps, "os", SimpleNamespace(name="posix", environ=dict(deps.os.environ)))
    deps.provision()
    assert any("--triplet=x64-linux" in cmd for cmd, _ in calls)
