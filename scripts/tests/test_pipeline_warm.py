import json
import os
from pathlib import Path
from types import SimpleNamespace

import pytest
from tools import pipeline_warm as warm


def test_pipeline_warm_process_env_status_and_freshness(tmp_path, monkeypatch, capsys):
    install = tmp_path / "install"
    install.mkdir()
    exe = install / "mc2.exe"
    exe.write_bytes(b"exe")
    sha = "a" * 40
    (install / ".deployed_manifest.csv").write_text(
        f"manifest_version,v1\nrelpath,src_commit\nmc2.exe,{sha}\n", encoding="utf-8")
    monkeypatch.delenv("MC2_OPTIONS_OVERRIDE", raising=False)
    monkeypatch.setattr(warm.deploy_payload, "_enumerate_matching_processes", lambda _: [(123, str(exe))])
    with pytest.raises(RuntimeError, match="pid=123"):
        warm.warm(install, ["mc2_01", "mc2_10"])

    monkeypatch.setattr(warm.deploy_payload, "_enumerate_matching_processes", lambda _: [])
    calls, releases = [], []
    monkeypatch.setattr(warm.host_lease, "hold", lambda *a, **k: None)
    monkeypatch.setattr(warm.host_lease, "release_batch", lambda tag: releases.append(tag))
    cache = install / "cache/vulkan/current.bin"
    cache.parent.mkdir(parents=True)

    def smoke(command, **kwargs):
        calls.append(command)
        env = kwargs["env"]
        assert "MC2_OPTIONS_OVERRIDE" not in env   # the install's own options.cfg decides
        assert env["MC2_SMOKE_FIXED_TIMESTEP"] == "0"
        assert command[command.index("--ref-commit") + 1] == sha
        assert "--headless" not in command
        assert "--no-lease" not in command
        root = Path(env["MC2_SMOKE_ARTIFACT_ROOT"])
        root.mkdir(parents=True)
        mission = command[command.index("--mission") + 1]
        (root / f"{mission}.log").write_text(
            f"[VK_PIPECACHE] status={'rejected' if len(calls) == 1 else 'warm'} reason=none\n"
            "[VK_LOAD_RESOURCE v1] pipeline_creation_ms=12.5\n"
            "[TIMING v1] event=mission_ready elapsed_ms=100\n")
        cache.write_bytes(b"cache")
        os.utime(cache, ns=(exe.stat().st_mtime_ns + 1000000,) * 2)
        return SimpleNamespace(returncode=0, stdout="", stderr="")

    monkeypatch.setattr(warm.subprocess, "run", smoke)
    warm.warm(install, ["mc2_01", "mc2_10"])
    assert len(calls) == 2 and len(releases) == 1
    assert "status_before=rejected creation_ms_first=12.500 cache_bytes=5" in capsys.readouterr().out
    os.utime(cache, ns=(exe.stat().st_mtime_ns,) * 2)
    with pytest.raises(RuntimeError, match="newer than mc2.exe"):
        warm.cache_bytes(install)
    with pytest.raises(RuntimeError, match="missing pipeline"):
        warm.parse_metrics("[VK_PIPECACHE] status=warm")


def test_pipeline_warm_explicit_override_passes_through():
    env = warm.warm_env({"MC2_CLOUD_SHADOW": "0", "MC2_OPTIONS_OVERRIDE": "ShadowQuality=1"})
    assert env["MC2_CLOUD_SHADOW"] == "0"
    assert env["MC2_OPTIONS_OVERRIDE"] == "ShadowQuality=1"


def test_validate_whitelists_image_gather_extended_behind_the_device_feature():
    # PERF-32: terrain_tier1_baked.frag declares ImageGatherExtended (SPIR-V capability 25); validate() must accept it only when the feature is enabled.
    root = Path(__file__).resolve().parents[2] / "GameOS" / "gameos"
    warm_cpp = (root / "vk_pipeline_warm.cpp").read_text(encoding="utf-8")
    assert 'case 25: if (!c.shaderImageGatherExtended) return "spv_image_gather_extended"; break;' in warm_cpp
    ctx = (root / "vulkan_context.cpp").read_text(encoding="utf-8")
    assert "enableFeatures.features.shaderImageGatherExtended = q.features.shaderImageGatherExtended;" in ctx   # the feature is really enabled
    assert "dc.shaderImageGatherExtended = enableFeatures.features.shaderImageGatherExtended == VK_TRUE;" in ctx   # and reported, so an unsupported device drops the recipe
    assert "shaderImageGatherExtended = false" in (root / "vk_pipeline_warm.h").read_text(encoding="utf-8")
