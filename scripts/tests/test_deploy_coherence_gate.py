#!/usr/bin/env python3
# scripts/tests/test_deploy_coherence_gate.py
"""The incoherent-deploy HARD STOP (scripts/deploy_coherence_gate.py), its override, its wiring, and the engine's early prewarm fatal.

Uses temp installs only. Run: py -3 -m pytest scripts/tests/test_deploy_coherence_gate.py -v
"""
from __future__ import annotations

import io
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import deploy_coherence_gate as gate  # noqa: E402
import deploy_payload as dp  # noqa: E402
import exe_fingerprint as fpmod  # noqa: E402

OLD, NEW = "a" * 40, "b" * 40


def _install(tmp_path, commit=NEW):
    d = tmp_path / "inst"
    (d / "shaders" / "vulkan").mkdir(parents=True)
    (d / "mc2.exe").write_bytes(b"EXE")
    (d / "shaders" / "vulkan" / "x.frag.spv").write_bytes(b"SPV1")
    hashes = {}
    for rel in ("mc2.exe", "shaders/vulkan/x.frag.spv"):
        p = d / rel
        hashes[rel] = (dp.sha256_file(str(p)), p.stat().st_size, p.stat().st_mtime_ns, None)
    dp.write_manifest(str(d), hashes, commit)
    return d


@pytest.fixture(autouse=True)
def _fp(monkeypatch):
    monkeypatch.delenv(gate.OVERRIDE_ENV, raising=False)
    state = {"sha": NEW}
    monkeypatch.setattr(fpmod, "extract", lambda exe: {"present": True, "sha": state["sha"], "dirty": False})
    monkeypatch.setattr(fpmod, "build_current", lambda *a, **k: False)
    return state


def test_coherent_install_passes(tmp_path):
    assert gate.problems(_install(tmp_path)) == []
    assert gate.enforce(_install(tmp_path / "again"), "t", out=io.StringIO()) is False


def test_no_manifest_is_unknowable_not_a_stop(tmp_path):
    (tmp_path / "mc2.exe").write_bytes(b"x")
    assert gate.problems(tmp_path) == []


def test_stale_shader_bytes_hard_stop_names_part_and_fix(tmp_path):
    d = _install(tmp_path)
    (d / "shaders" / "vulkan" / "x.frag.spv").write_bytes(b"OLDSPV!!")
    out = io.StringIO()
    with pytest.raises(SystemExit) as e:
        gate.enforce(d, "run_smoke", out=out)
    assert e.value.code == gate.EXIT_INCOHERENT
    text = out.getvalue()
    assert "HARD STOP" in text and "shaders/vulkan/x.frag.spv" in text
    assert "deploy_payload.py" in text and "--ninja" in text and gate.OVERRIDE_ENV in text


def test_missing_shader_hard_stop(tmp_path):
    d = _install(tmp_path)
    (d / "shaders" / "vulkan" / "x.frag.spv").unlink()
    with pytest.raises(SystemExit):
        gate.enforce(d, "run_smoke", out=io.StringIO())


def test_exe_from_other_commit_than_shaders_hard_stop(tmp_path, _fp):
    d = _install(tmp_path, commit=OLD)   # shaders/data deployed from OLD
    out = io.StringIO()
    with pytest.raises(SystemExit):
        gate.enforce(d, "pc_run", out=out)   # exe embeds NEW
    assert "bbbbbbbbbbbb" in out.getvalue() and "aaaaaaaaaaaa" in out.getvalue()


def test_ancestor_build_with_no_build_input_change_is_coherent(tmp_path, monkeypatch):
    d = _install(tmp_path, commit=OLD)
    monkeypatch.setattr(fpmod, "build_current", lambda *a, **k: True)
    assert gate.problems(d) == []


def test_override_runs_and_is_logged(tmp_path, monkeypatch):
    d = _install(tmp_path)
    (d / "shaders" / "vulkan" / "x.frag.spv").write_bytes(b"hidden for a repro")
    monkeypatch.setenv(gate.OVERRIDE_ENV, "1")
    out = io.StringIO()
    assert gate.enforce(d, "run_smoke", out=out) is True
    assert "OVERRIDE" in out.getvalue() and gate.OVERRIDE_ENV in out.getvalue() and "x.frag.spv" in out.getvalue()


def test_override_requires_exact_one(tmp_path, monkeypatch):
    d = _install(tmp_path)
    (d / "mc2.exe").write_bytes(b"changed")
    monkeypatch.setenv(gate.OVERRIDE_ENV, "0")
    with pytest.raises(SystemExit):
        gate.enforce(d, "run_smoke", out=io.StringIO())


@pytest.mark.parametrize("path,needle", [
    ("scripts/run_smoke.py", 'enforce(Path(args.exe).resolve().parent, "run_smoke"'),
    ("scripts/run_pilot_sequence.py", 'enforce(exe.parent, "run_pilot_sequence"'),
    ("tools/pc_run.py", "deploy_coherence_gate.enforce(ctx.install"),
    ("scripts/deploy_payload.py", 'enforce(target, "deploy_payload"'),
    ("tools/box_run.py", 'enforce(install, "box_run payload"'),
])
def test_every_runner_calls_the_gate(path, needle):
    assert needle in (ROOT / path).read_text(encoding="utf-8")


def test_engine_prewarm_failure_is_a_load_time_fatal_naming_the_file():
    infra = (ROOT / "GameOS/gameos/vk_render_infra.cpp").read_text(encoding="utf-8")
    assert "present.prewarmPipelines()" in infra
    seg = infra[infra.index("present.prewarmPipelines()"):][:900]
    assert "fatalBackendFailure" in seg and "fallback_reason" in seg
    eng = (ROOT / "GameOS/gameos/engine_present_vk.cpp").read_text(encoding="utf-8")
    assert "g_lastBadSpv = path" in eng and "missing or unreadable shader file" in eng


def test_box_run_makes_no_claim_the_box_is_gone():
    src = (ROOT / "tools/box_run.py").read_text(encoding="utf-8")
    assert "gone 2026-12-08" not in src and "remote box is gone" not in src
    assert "BOX file carries retired=1" in src


def test_build_current_is_asked_once_per_commit_not_once_per_manifest_row(tmp_path, monkeypatch):
    d = _install(tmp_path, commit=OLD)   # both rows (exe and shader) come from OLD
    calls = []
    monkeypatch.setattr(fpmod, "build_current", lambda *a, **k: calls.append(a[1]) or False)
    assert gate.problems(d) != []
    assert calls == [OLD]


def test_main_does_not_report_coherent_after_an_override(tmp_path, monkeypatch, capsys):
    d = _install(tmp_path)
    (d / "shaders" / "vulkan" / "x.frag.spv").write_bytes(b"hidden for a repro")
    monkeypatch.setenv(gate.OVERRIDE_ENV, "1")
    assert gate.main([str(d)]) == 0
    text = capsys.readouterr()
    assert "overridden" in text.out and "coherent (or no manifest" not in text.out
    monkeypatch.delenv(gate.OVERRIDE_ENV)
    assert gate.main([str(_install(tmp_path / "ok"))]) == 0
    assert "coherent (or no manifest" in capsys.readouterr().out


def test_runtime_written_modindex_cache_is_not_drift(tmp_path):
    d = _install(tmp_path)
    cache = d / "mods" / "m" / ".modindex-cache"
    cache.parent.mkdir(parents=True)
    cache.write_bytes(b"v1")
    hashes = {r: (dp.sha256_file(str(d / r)), (d / r).stat().st_size, (d / r).stat().st_mtime_ns, None)
              for r in ("mc2.exe", "shaders/vulkan/x.frag.spv", "mods/m/.modindex-cache")}
    dp.write_manifest(str(d), hashes, NEW)
    cache.write_bytes(b"rewritten by the game")
    assert gate.problems(d) == []
    cache.unlink()
    assert gate.problems(d) == []
    (d / "shaders" / "vulkan" / "x.frag.spv").write_bytes(b"OLDSPV!!")   # every other file still counts
    assert any("x.frag.spv" in p for p in gate.problems(d))


def test_example_mods_payload_never_ships_modindex_cache(tmp_path):
    mod = tmp_path / "mods" / "magic-gamesys-tweaks"
    (mod / "data").mkdir(parents=True)
    (mod / "mod.json").write_text("{}")
    (mod / "data" / "a.fit").write_text("x")
    (mod / ".modindex-cache").write_text("c")
    (tmp_path / "mods" / "examples").mkdir(parents=True)
    rels = [rel for _sp, rel, _k in dp.example_mods_payload(str(tmp_path))]
    assert "mods/magic-gamesys-tweaks/data/a.fit" in rels
    assert not any(r.endswith(".modindex-cache") for r in rels)

