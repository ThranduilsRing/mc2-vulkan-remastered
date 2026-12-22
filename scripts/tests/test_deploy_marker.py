"""deploy in-progress marker (.deploy_in_progress): written before the first write, refused by every entry point that enforces coherence (item 7)."""
from __future__ import annotations

import importlib.util
import io
import re
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import deploy_coherence_gate as gate  # noqa: E402


def test_marker_roundtrip_and_refusal_even_under_the_override(tmp_path, monkeypatch):
    assert gate.in_progress(tmp_path) is None
    gate.write_marker(tmp_path, "deploy_payload x --ninja")
    assert "deploy_payload x" in gate.in_progress(tmp_path)
    monkeypatch.setenv(gate.OVERRIDE_ENV, "1")        # the incoherent-install override must NOT lift an interrupted deploy
    err = io.StringIO()
    with pytest.raises(SystemExit) as ex:
        gate.enforce(tmp_path, "run_smoke", "mc2.exe", out=err)
    assert ex.value.code == gate.EXIT_INCOHERENT and "never finished" in err.getvalue()
    gate.clear_marker(tmp_path)
    assert gate.in_progress(tmp_path) is None
    gate.clear_marker(tmp_path)                       # idempotent


def test_unmarked_install_without_a_manifest_is_still_unknowable_not_refused(tmp_path):
    assert gate.enforce(tmp_path, "run_smoke", "mc2.exe", out=io.StringIO()) is False


def test_deploy_payload_writes_the_marker_before_any_mutation_and_clears_it_only_after_the_manifest():
    src = (ROOT / "scripts" / "deploy_payload.py").read_text(encoding="utf-8", errors="replace")
    body = src[src.index("\ndef main():"):src.index("\ndef rebuild_command")]
    w = body.index("_MARKER_DUE[0] = (target")                       # begin_install_writes() writes it, right before the first write
    assert w < body.index("run_deploy(args") and w < body.index("deploy_shaders_only(") and w < body.index("deploy_from_payload(")
    assert body.index("full_verify = True") < w                     # a marked install is re-verified in full before the new marker replaces the old
    for part, first_write in (("\ndef _run_deploy", "REUSE_NAME).unlink"), ("\ndef deploy_from_payload", "mkdir("), ("\ndef deploy_shaders_only", "NamedTemporaryFile(")):
        text = src[src.index(part):]
        assert text.index("begin_install_writes()") < text.index(first_write), part
    assert body.index("clear_marker(target)") < body.index("release_folder_lease(target)")   # the next holder of the folder never sees it go
    rd = src[src.index("\ndef run_deploy"):src.index("\ndef fail_status") if "\ndef fail_status" in src else len(src)]
    assert "clear_marker" not in rd                                  # run_deploy (manifest written inside) never clears it itself
    assert body.index("clear_marker(target)") > body.index("run_deploy(args")


def test_isolated_deploy_refuses_to_clone_a_marked_seed(tmp_path, capsys):
    spec = importlib.util.spec_from_file_location("iso_marker", ROOT / "scripts/make-isolated-deploy.py")
    iso = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(iso)
    seed = tmp_path / "seed"
    seed.mkdir()
    gate.write_marker(seed, "x")
    with pytest.raises(SystemExit) as ex:
        iso.main(["--from", str(seed), "--to", str(tmp_path / "lane")])
    assert ex.value.code == 2 or ex.value.code == 1
    assert re.search(r"deploy_in_progress", capsys.readouterr().err)
