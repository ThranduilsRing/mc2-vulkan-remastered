import hashlib
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import check_fresh_install_equiv as eq  # noqa: E402


def make(root: Path, extra=None):
    files = {"mc2.exe": b"exe", "data/a.fit": b"a"}
    files.update(extra or {})
    for rel, data in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data if isinstance(data, bytes) else data.encode())
    rows = "manifest_version,v1\nrelpath,sha256,bytes\n" + "".join(
        f"{rel},{hashlib.sha256(files[rel]).hexdigest()},{len(files[rel])}\n" for rel in ("mc2.exe", "data/a.fit"))
    (root / ".deployed_manifest.csv").write_text(rows)


def test_clean_install_passes(tmp_path):
    make(tmp_path / "ref")
    make(tmp_path / "cand", {"cache/prop-mesh/x.pmb": b"c"})
    assert not [r for r in eq.check(tmp_path / "cand", tmp_path / "ref") if r[0] == "FAIL"]


def test_owner_style_drift_fails(tmp_path, capsys):
    make(tmp_path / "ref")
    make(tmp_path / "cand", {
        "launcher_env.json": json.dumps({"MC2_WATER_SKYTINT": "1", "last_campaign": ""}),
        "options.cfg": "[MechCommander2]\nb ShadowCSM = TRUE\nb StaticPropPbr = TRUE\n",
        "glew32.dll": b"stale",
        "mods/mw5_mechs/mod.json": json.dumps({"id": "mw5_mechs", "type": "assets"}),
    })
    steps = {(r[0], r[1]) for r in eq.check(tmp_path / "cand", tmp_path / "ref")}
    assert {("FAIL", "launcher_env"), ("FAIL", "options"), ("FAIL", "residue"), ("FAIL", "mods")} <= steps
    out = " ".join(r[2] for r in eq.check(tmp_path / "cand", tmp_path / "ref"))
    assert "MC2_WATER_SKYTINT" in out and '"1"' not in out


def test_unknown_user_cache_family_fails(tmp_path):
    (tmp_path / "cache/terrain/ground_classes").mkdir(parents=True)
    (tmp_path / "cache/terrain/ground_classes/a.bin").write_bytes(b"x")
    results = eq.check(tmp_path, tmp_path, tmp_path) if False else []
    eq.step_user_cache(tmp_path, results)
    assert ("FAIL", "user-cache") in {(r[0], r[1]) for r in results}
