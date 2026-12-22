"""scripts/restore_release_inputs.py: release inputs come back out of the 0.1.4 payload sha-verified, never substituted."""
from __future__ import annotations

import hashlib
import io
import json
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import install_sky_tiers  # noqa: E402
import release_packer  # noqa: E402
import restore_release_inputs as rri  # noqa: E402


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def zip_bytes(members: dict[str, bytes], method=zipfile.ZIP_DEFLATED) -> bytes:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", method) as z:
        for name, data in members.items():
            z.writestr(name, data)
    return buf.getvalue()


def make_release(tmp_path: Path, monkeypatch, *, sand=b"sand-normal", ui_override: bytes | None = None) -> Path:
    """A miniature 0.1.4: base-pt2 holds the sand and UI art loose, the update zip holds extras.mc2pak (sky tiers, tree files,
    an aliased tree texture) plus the tree manifests. The pins are written for the true bytes."""
    monkeypatch.setattr(release_packer, "LATE_DATA", {release_packer.SAND_LAYER: sha(b"sand-normal")})
    pins = tmp_path / "pins"
    pins.mkdir()
    ui = {"loading": {"mcl_loadingscreen_1.tga": b"load-1"}, "menu": {"ui/mcl_mm_1/x4/mcl_mm.static0.png": b"menu-0"}}
    for name, files in ui.items():
        (pins / f"release-ui-remaster-{name}.sha256").write_text("".join(f"{sha(d)}  {f}\n" for f, d in files.items()))
    monkeypatch.setattr(release_packer, "UI_REMASTER_PIN_DIR", pins)
    base = {release_packer.SAND_LAYER: sand}
    for files in ui.values():
        for f, d in files.items():
            base[f"data/art/{f}"] = d
    if ui_override is not None:
        base["data/art/mcl_loadingscreen_1.tga"] = ui_override
    tree = {"tm_x_1_l0.glb": b"glb", "tm_x_1_l0_0.ktx2": b"tex", "tm_x_2_l0_0.ktx2": b"tex"}
    models = b'{"models": []}'
    manifest = json.dumps({"schema_version": 1, "models_sha256": sha(models), "variants": {
        "x_1": {"files": {n: {"sha256": sha(d)} for n, d in tree.items() if "_1_" in n}},
        "x_2": {"files": {n: {"sha256": sha(d)} for n, d in tree.items() if "_2_" in n}}}}).encode()
    pak = {f"data/hdr/{n}": n.encode() for n in install_sky_tiers.required(8)}
    pak.update({"data/tree_maker/tm_x_1_l0.glb": b"glb", "data/tree_maker/tm_x_1_l0_0.ktx2": b"tex",
                "mc2pak.aliases": b"data/tree_maker/tm_x_2_l0_0.ktx2\tdata/tree_maker/tm_x_1_l0_0.ktx2\tname\n"})
    update = {"paks/extras.mc2pak": zip_bytes(pak, zipfile.ZIP_STORED),
              "data/tree_maker/manifest.json": manifest, "data/tree_maker/models.json": models}
    zips = tmp_path / "zips"
    zips.mkdir()
    (zips / "mc2-base-pt2.zip").write_bytes(zip_bytes(base))
    (zips / "mc2-update-0.1.4.zip").write_bytes(zip_bytes(update))
    (zips / rri.SUMS).write_text("".join(f"{sha((zips / n).read_bytes())} *{n}\n" for n in rri.ZIPS))
    return zips


def test_restores_every_input_in_the_cut_layout(tmp_path, monkeypatch):
    zips = make_release(tmp_path, monkeypatch)
    out = tmp_path / "inputs"
    assert rri.main(["--zips", str(zips), "--out", str(out), "--log", str(tmp_path / "restore.log")]) == 0
    assert (out / "shoreline-sand/beach_sand_normal.ktx2").read_bytes() == b"sand-normal"
    assert (out / "ui-remaster-4x/loading/mcl_loadingscreen_1.tga").read_bytes() == b"load-1"
    assert (out / "ui-remaster-4x/menu/mcl_mm.static0.png").read_bytes() == b"menu-0"
    pack = out / rri.TREE_DIR
    assert {p.name for p in pack.iterdir()} == {"manifest.json", "models.json", "tm_x_1_l0.glb", "tm_x_1_l0_0.ktx2", "tm_x_2_l0_0.ktx2"}
    assert (pack / "tm_x_2_l0_0.ktx2").read_bytes() == b"tex"   # read through the pak's alias table
    # install_sky_tiers reads the written manifest and accepts every restored 8K tier.
    manifest = install_sky_tiers.read_manifest(out / "sky-ship-1")
    assert set(manifest) == set(install_sky_tiers.required(8))
    target = tmp_path / "install"
    assert install_sky_tiers.main([str(target), "--source", str(out / "sky-ship-1")]) == 0
    assert install_sky_tiers.main([str(target), "--source", str(out / "sky-ship-1"), "--check"]) == 0
    log = (tmp_path / "restore.log").read_text()
    assert "MISSING (optional) sky-ship-1/hdr-tiers/NightSkyHDRI008_4k.ktx2" in log
    assert f"{sha(b'sand-normal')}" in log
    # A second run finds everything in place and rewrites nothing.
    assert rri.main(["--zips", str(zips), "--out", str(out), "--log", str(tmp_path / "again.log")]) == 0
    assert "WROTE   " + sha(b"sand-normal") not in (tmp_path / "again.log").read_text()


def test_bytes_that_differ_from_the_pin_are_missing_not_substituted(tmp_path, monkeypatch):
    zips = make_release(tmp_path, monkeypatch, sand=b"other-sand", ui_override=b"other-art")
    out = tmp_path / "inputs"
    assert rri.main(["--zips", str(zips), "--out", str(out), "--log", str(tmp_path / "restore.log")]) == 1
    assert not (out / "shoreline-sand/beach_sand_normal.ktx2").exists()
    assert not (out / "ui-remaster-4x/loading/mcl_loadingscreen_1.tga").exists()
    log = (tmp_path / "restore.log").read_text()
    assert "MISSING shoreline-sand/beach_sand_normal.ktx2" in log
    assert "MISSING ui-remaster-4x/loading/mcl_loadingscreen_1.tga" in log


def test_a_part_that_differs_from_sha256sums_stops_before_any_write(tmp_path, monkeypatch):
    zips = make_release(tmp_path, monkeypatch)
    with open(zips / "mc2-base-pt2.zip", "ab") as f:
        f.write(b"tampered")
    out = tmp_path / "inputs"
    assert rri.main(["--zips", str(zips), "--out", str(out)]) == 2
    assert not out.exists()


def test_download_only_fetches_absent_parts_read_only(tmp_path, monkeypatch):
    calls = []
    monkeypatch.setattr(rri.console_child, "run_console", lambda launch, argv, **kw: calls.append(argv))
    rri.download(tmp_path)
    assert calls and calls[0][:3] == ["gh", "release", "download"] and rri.TAG in calls[0]
    assert sorted(calls[0][i + 1] for i, a in enumerate(calls[0]) if a == "-p") == sorted([rri.SUMS, *rri.ZIPS])
    for name in (rri.SUMS, *rri.ZIPS):
        (tmp_path / name).write_bytes(b"x")
    calls.clear()
    rri.download(tmp_path)
    assert calls == []


def test_restore_baked_from_read_only_pak(tmp_path, monkeypatch):
    import hashlib
    import zipfile
    import release_incremental as inc
    import restore_release_inputs as restore
    rel = "data/terrain_layers/baked/dirt_D.ktx2"
    monkeypatch.setattr(inc, "baked_pins", lambda: {rel: hashlib.sha256(b"baked").hexdigest()})
    pak = tmp_path / "loose.mc2pak"
    with zipfile.ZipFile(pak, "w") as archive:
        archive.writestr(rel, b"baked")
    before = pak.read_bytes()
    assert restore.main(["--loose-pak", str(pak), "--out", str(tmp_path / "out")]) == 0
    assert (tmp_path / "out/terrain-detail-bake-r3/baked/dirt_D.ktx2").read_bytes() == b"baked"   # the cut's MC2_BAKED_DETAIL_SRC default
    assert pak.read_bytes() == before
    with zipfile.ZipFile(pak, "w") as archive:
        archive.writestr(rel, b"other bake")
    assert restore.main(["--loose-pak", str(pak), "--out", str(tmp_path / "wrong")]) == 1
    assert not (tmp_path / "wrong/terrain-detail-bake-r3/baked/dirt_D.ktx2").exists()
