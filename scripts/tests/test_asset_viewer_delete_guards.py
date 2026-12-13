"""hunt 095-01 / 095-02: source-contract guards for the asset viewer's delete/overwrite paths (the C++ cannot be built by pytest;
these pin the guards so a revert fails CI). Temp dirs only; nothing real is touched."""
import os
import re

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
AV = os.path.join(ROOT, "tools", "asset_viewer")


def _read(name):
    with open(os.path.join(AV, name), encoding="utf-8") as f:
        return f.read()


def test_export_smoke_never_removes_model_overrides_dir(tmp_path):
    src = _read("AssetViewerApp.cpp")
    body = src[src.index("int AssetViewerApp::runSmokeWorkbenchExport"):]
    body = body[:body.index("\n}\n")]
    removed = re.findall(r'root\s*=\s*std::string\(tmpDir\)\s*\+\s*"([^"]+)"', body)
    assert removed, "export smoke must derive its scratch root from tmpDir"
    assert all(r.strip("/") != "model_overrides" for r in removed)   # the default tmpDir "." must not hit ./model_overrides
    # simulate: a real ./model_overrides next to the scratch root survives the scratch name used by the smoke
    (tmp_path / "model_overrides").mkdir()
    (tmp_path / "model_overrides" / "models.json").write_text("{}")
    scratch = tmp_path / removed[0].strip("/")
    assert scratch != tmp_path / "model_overrides" and not str(scratch).startswith(str(tmp_path / "model_overrides") + os.sep)


def test_central_merge_refuses_empty_or_shrunk_and_unknown_shape():
    src = _read("CentralManifestMerge.cpp")
    assert "refusing to overwrite" in src and "has no 'overrides' array" in src
    assert "countBefore" in src and "empty or shrink" in src
    assert src.index("empty or shrink") < src.index("fs::rename(tmp, manifestPath")   # checked before publish
    assert "cannot write .bak backup" in src                                           # failed backup aborts
