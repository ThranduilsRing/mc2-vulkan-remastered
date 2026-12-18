import hashlib
import json
from pathlib import Path

import pytest

from tools.mc1_convert import polyhaven_fetch as pf
from tools.mc1_convert.errors import ConvertError

ROOT = Path(__file__).resolve().parents[2] / "tools" / "mc1_convert"


def _sets():
    return pf.load_sets(ROOT / "polyhaven_sets.json")


def test_schema():
    s = _sets()
    assert s["schema"] == 1 and s["resolution"] == "2k"
    for fam, e in s["families"].items():
        if "alias_of" in e:
            assert e["alias_of"] in s["families"] and "alias_of" not in s["families"][e["alias_of"]]
            continue
        assert e["licence"] == "CC0-1.0" and e["licence_url"] == "https://polyhaven.com/license"
        assert e["authors"] and e["retrieved"]
        slugs = {e["primary"]} | ({e["alt"]} if e["alt"] else set())
        assert {r["slug"] for r in e["files"]} == slugs
        for r in e["files"]:
            assert r["map"] in ("Diffuse", "nor_gl")
            assert len(r["sha256"]) == 64 and r["bytes"] > 0
            assert r["url"].startswith("https://dl.polyhaven.org/") and r["file"].startswith(r["slug"] + "/")
        assert {r["map"] for r in e["files"]} == {"Diffuse", "nor_gl"}


def test_every_tile_family_has_a_set():
    fams = json.loads((ROOT / "tile_families.json").read_text(encoding="utf-8"))["families"]
    s = _sets()["families"]
    for f in fams:
        assert f in s
        base = s[f].get("alias_of", f)
        assert s[base]["primary"]


def _fake_cache(tmp_path, s):
    for e in s["families"].values():
        for r in e.get("files", []):
            p = tmp_path / r["file"]
            p.parent.mkdir(parents=True, exist_ok=True)
            data = r["file"].encode()
            p.write_bytes(data)
            r["bytes"] = len(data)
            r["sha256"] = hashlib.sha256(data).hexdigest()
    return s


def test_verify_ok_and_detects_problems(tmp_path):
    s = _fake_cache(tmp_path, _sets())
    assert pf.verify_cached(s, tmp_path) == []
    pf.require_cached(s, tmp_path)
    rec = s["families"]["grass"]["files"][0]
    (tmp_path / rec["file"]).write_bytes(b"x" * rec["bytes"])  # same size, other content
    assert any("sha256" in p for p in pf.verify_cached(s, tmp_path))
    with pytest.raises(ConvertError):
        pf.require_cached(s, tmp_path)
    (tmp_path / rec["file"]).write_bytes(b"short")
    assert any("bytes" in p for p in pf.verify_cached(s, tmp_path))
    (tmp_path / rec["file"]).unlink()
    assert any("missing" in p for p in pf.verify_cached(s, tmp_path))
    assert pf.verify_cached(s, tmp_path, families=["snow"]) == []
