"""REPO-ROOT-CLEANUP P1d: art/, licenses/ and examples/mods/ fold out of the repo root; the zip and install names stay."""
from __future__ import annotations

import importlib.util
import subprocess
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import release_packer as packer  # noqa: E402


def load_script(filename, name):
    spec = importlib.util.spec_from_file_location(name, ROOT / "scripts" / filename)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def test_notice_entries_read_release_licenses_and_keep_the_zip_name(tmp_path):
    (tmp_path / "release" / "licenses" / "sub").mkdir(parents=True)
    (tmp_path / "release" / "licenses" / "x.txt").write_text("lgpl", encoding="utf-8")
    (tmp_path / "release" / "licenses" / "sub" / "y.txt").write_text("mit", encoding="utf-8")
    names = [e.name for e in packer.notice_entries(tmp_path)]
    assert "licenses/x.txt" in names and "licenses/sub/y.txt" in names
    assert not any(n.startswith("release/") for n in names)


def git(repo, *args):
    subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True)


def doc_links(tmp_path, monkeypatch):
    checker = load_script("check-doc-links.py", "check_doc_links_fold")
    monkeypatch.setattr(checker, "REPO_ROOT", str(tmp_path))
    return checker


def test_notice_links_resolve_against_release_dir(tmp_path, monkeypatch):
    """Shipped notice texts link zip-relative `licenses/x.txt`; the repo copy lives under release/licenses/."""
    (tmp_path / "release" / "notices").mkdir(parents=True)
    (tmp_path / "release" / "licenses").mkdir(parents=True)
    (tmp_path / "release" / "licenses" / "SDL3.txt").write_text("zlib", encoding="utf-8")
    (tmp_path / "release" / "notices" / "N.md").write_text(
        "[ok](licenses/SDL3.txt)\n[gone](licenses/missing.txt)\n", encoding="utf-8")
    (tmp_path / "docs").mkdir()
    (tmp_path / "docs" / "other.md").write_text("[no](licenses/SDL3.txt)\n", encoding="utf-8")
    checker = doc_links(tmp_path, monkeypatch)
    assert checker.check_file("release/notices/N.md")[0] == [(2, "licenses/missing.txt")]
    assert checker.check_file("docs/other.md")[0] == [(1, "licenses/SDL3.txt")]


def test_cmake_installs_release_licenses_under_the_zip_name():
    """install(DIRECTORY <dir>) without a trailing slash copies the dir NAME under DESTINATION: `licenses/` in the install."""
    text = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    assert 'install(DIRECTORY release/licenses DESTINATION "." COMPONENT LinuxBeta)' in text
    assert "install(DIRECTORY licenses " not in text


def test_build_release_script_stages_licenses_from_release_dir():
    text = (ROOT / "scripts" / "build_release.sh").read_text(encoding="utf-8")
    assert 'cp -r "$REPO/release/licenses" "$STAGE/licenses"' in text
