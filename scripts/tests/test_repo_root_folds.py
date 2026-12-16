"""REPO-ROOT-CLEANUP P1d: art/, licenses/ and examples/mods/ fold out of the repo root; the zip and install names stay."""
from __future__ import annotations

import importlib.util
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools" / "visual_verify"))

import ab  # noqa: E402
import deploy_payload  # noqa: E402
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


def test_repo_path_to_install_maps_both_example_mod_prefixes():
    assert ab.repo_path_to_install("examples/mods/demo/a") == "mods/demo/a"
    assert ab.repo_path_to_install("mods/examples/demo/a") == "mods/demo/a"
    assert ab.repo_path_to_install("mods/other/a") == "mods/other/a"
    assert ab.repo_path_to_install("data/a") == "data/a"


def test_eol_source_candidates_try_the_new_path_before_the_historical_one():
    assert ab.example_source_candidates("mods/demo/data/a.json") == ["mods/examples/demo/data/a.json",
                                                                       "examples/mods/demo/data/a.json"]
    assert ab.example_source_candidates("data/a.json") == ["data/a.json"]


def test_eol_equivalence_witnessed_from_the_example_mod_source(tmp_path):
    import hashlib
    body = b"a,b\r\n1,2\r\n"
    lf = body.replace(b"\r\n", b"\n")
    src = tmp_path / "mods" / "examples" / "demo" / "data" / "a.csv"
    src.parent.mkdir(parents=True)
    src.write_bytes(lf)
    sha_a, sha_b = hashlib.sha256(body).hexdigest(), hashlib.sha256(lf).hexdigest()
    proof = ab.eol_equivalence_from_source("mods/demo/data/a.csv", sha_a, sha_b, tmp_path)
    assert proof and proof["sha256_A"] == sha_a and proof["sha256_B"] == sha_b
    old = tmp_path / "old"
    (old / "examples" / "mods" / "demo" / "data").mkdir(parents=True)
    (old / "examples" / "mods" / "demo" / "data" / "a.csv").write_bytes(lf)
    assert ab.eol_equivalence_from_source("mods/demo/data/a.csv", sha_a, sha_b, old)
    assert ab.eol_equivalence_from_source("mods/demo/data/a.csv", sha_a, sha_b, tmp_path / "empty") is None


def make_example(repo, mod, files):
    for rel in files:
        path = repo / "mods" / "examples" / mod / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("x", encoding="utf-8")


def test_example_mods_payload_enumerates_mods_examples(tmp_path):
    make_example(tmp_path, "demo", ["mod.json", "data/x", "README.md"])
    make_example(tmp_path, "fixture", ["mod.json"])
    (tmp_path / "mods" / "examples" / "README.md").write_text("index", encoding="utf-8")
    dests = sorted(dest for _src, dest, _kind in deploy_payload.example_mods_payload(str(tmp_path)))
    assert dests == ["mods/demo/README.md", "mods/demo/data/x", "mods/demo/mod.json"]


def test_deploy_inputs_and_src_constant_agree():
    assert deploy_payload.EXAMPLE_MODS_SRC == "mods/examples" == ab.EXAMPLE_MODS_SRC


def test_launcher_ascii_scans_mods_examples(tmp_path):
    checker = load_script("check-launcher-ascii.py", "check_launcher_ascii")
    mod = tmp_path / "mods" / "examples" / "demo"
    mod.mkdir(parents=True)
    (mod / "mod.json").write_bytes('{"name": "a \u2014 b"}'.encode("utf-8"))
    assert checker.run([tmp_path], quiet=True) == 1
    (mod / "mod.json").write_bytes(b'{"name": "a - b"}')
    assert checker.run([tmp_path], quiet=True) == 0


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


# Actual enumerator output at the frozen post-P1a base ad9dcb2d10 (identical before and after the fold; game and editor
# enumerate_payload DEST sets, 3621 / 3639 entries, compared whole): data-less mods are skipped, qualifying mods ship
# their own READMEs, core_unlocks qualifies.
PINNED_EXAMPLE_DESTS = """
mods/core_unlocks/README.md
mods/core_unlocks/data/defs/equipment/core/clan_gauss_rifle/equipmentdef.fit
mods/core_unlocks/data/defs/equipment/core/er_ppc/equipmentdef.fit
mods/core_unlocks/mod.json
mods/core_unlocks/modlint/clan_gauss_rifle.facts.json
mods/core_unlocks/modlint/er_ppc.facts.json
mods/magic-ballistic-weapons/README.txt
mods/magic-ballistic-weapons/data/objects/compbas.csv
mods/magic-ballistic-weapons/data/objects/effects.csv
mods/magic-ballistic-weapons/mod.json
mods/magic-gamesys-tweaks/README.txt
mods/magic-gamesys-tweaks/data/missions/gamesys.fit
mods/magic-gamesys-tweaks/mod.json
mods/sample_equipment/README.md
mods/sample_equipment/data/defs/equipment/sample/hot_medium_laser/equipmentdef.fit
mods/sample_equipment/mod.json
mods/sample_equipment/modlint/hot_medium_laser.facts.json
mods/sample_new_variant/README.md
mods/sample_new_variant/data/objects/atlas.csv
mods/sample_new_variant/mod.json
mods/sample_variant/README.md
mods/sample_variant/data/defs/units/sample/atlas/laserboat/unit.fit
mods/sample_variant/mod.json
mods/sample_variant/modlint/atlas_laserboat.facts.json
""".split()


def test_real_repo_example_payload_dests_are_pinned():
    items = deploy_payload.example_mods_payload(str(ROOT))
    assert sorted(dest for _src, dest, _kind in items) == PINNED_EXAMPLE_DESTS
    assert all(Path(src).is_file() for src, _dest, _kind in items)
