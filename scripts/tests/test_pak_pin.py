"""Pinned game paks (owner 12-17 12:08: "never rewrite the game asset pak. it is correct").

A deploy keeps a pinned pak, installs a missing one from the store, never replaces one that differs (alarm instead), leaves a changed loose
asset loose (it overrides the pak), and every pak-writing path refuses without the owner's logged token."""
import hashlib
import json
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import pak_pin  # noqa: E402


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def stamp(p, sha256_file):
    p = Path(p)
    return sha256_file(p), p.stat().st_size, p.stat().st_mtime_ns


@pytest.fixture
def world(tmp_path, monkeypatch):
    store, install = tmp_path / "store", tmp_path / "install"
    store.mkdir()
    (install / "paks").mkdir(parents=True)
    (install / "data").mkdir()
    pak, packed_tex = b"PAK-BYTES", b"original texture"
    manifest = json.dumps({"units": {"paks/loose.mc2pak": {"sha256": hashlib.sha256(pak).hexdigest(), "bytes": len(pak)}},
                           "remove": {"data/a.tga": hashlib.sha256(packed_tex).hexdigest(),
                                      "data/b.tga": hashlib.sha256(packed_tex).hexdigest()}}).encode()
    files = {"paks/loose.mc2pak": pak, "paks/pack-manifest.json": manifest}
    pins = {"store": str(store), "files": {}}
    for rel, data in files.items():
        d = hashlib.sha256(data).hexdigest()
        pins["files"][rel] = {"sha256": d, "size": len(data)}
        (store / f"{d}-{Path(rel).name}").write_bytes(data)
    pin_file = tmp_path / "pak-pin.json"
    pin_file.write_text(json.dumps(pins), encoding="utf-8")
    monkeypatch.setattr(pak_pin, "PIN_FILE", pin_file)
    monkeypatch.setattr(pak_pin, "ALARM_LOG", tmp_path / "pak-rewrite.jsonl")
    monkeypatch.setattr(pak_pin, "DIRECTIVES", tmp_path / "owner-directives.md")
    monkeypatch.delenv(pak_pin.TOKEN_ENV, raising=False)
    monkeypatch.delenv("MC2_PAK_PIN_FILE", raising=False)
    (install / "data/a.tga").write_bytes(packed_tex)          # identical to what was packed: superseded
    (install / "data/b.tga").write_bytes(b"retextured by a lane")   # changed: stays loose, overrides the pak
    return tmp_path, install, files


def alarms(tmp_path):
    f = tmp_path / "pak-rewrite.jsonl"
    return [json.loads(x) for x in f.read_text(encoding="utf-8").splitlines()] if f.exists() else []


def test_missing_paks_come_from_the_store_once_then_are_kept_unwritten(world):
    tmp_path, install, files = world
    hashes = {"data/a.tga": 1, "data/b.tga": 2}
    status = pak_pin.apply(install, hashes, sha, stamp, log=lambda *_: None)
    assert status.startswith("OK") and "installed-from-store=2" in status
    assert (install / "paks/loose.mc2pak").read_bytes() == files["paks/loose.mc2pak"]
    assert not (install / "data/a.tga").exists() and "data/a.tga" not in hashes
    assert (install / "data/b.tga").read_bytes() == b"retextured by a lane" and "data/b.tga" in hashes
    before = (install / "paks/loose.mc2pak").stat().st_mtime_ns
    again = pak_pin.apply(install, {}, sha, stamp, log=lambda *_: None)
    assert "kept=2 installed-from-store=0" in again and (install / "paks/loose.mc2pak").stat().st_mtime_ns == before
    assert alarms(tmp_path) == []


def test_an_installed_pak_off_its_pin_is_never_rewritten_and_alarms(world):
    tmp_path, install, _ = world
    (install / "paks/loose.mc2pak").write_bytes(b"SOME OTHER PAK")
    status = pak_pin.apply(install, {}, sha, stamp, log=lambda *_: None)
    assert "differs=1" in status and (install / "paks/loose.mc2pak").read_bytes() == b"SOME OTHER PAK"
    assert [a["kind"] for a in alarms(tmp_path)] == ["differs"]


def test_every_pak_writer_refuses_without_the_logged_owner_token(world, monkeypatch):
    tmp_path, install, _ = world
    with pytest.raises(pak_pin.PakRewriteRefused, match="REFUSED"):
        pak_pin.guard_write("pack_target", install)
    monkeypatch.setenv(pak_pin.TOKEN_ENV, "owner-2026-12-17")
    with pytest.raises(pak_pin.PakRewriteRefused):      # set but not in owner-directives.md: still refused
        pak_pin.guard_write("pack_target", install)
    (tmp_path / "owner-directives.md").write_text("- 2026-12-17 owner: rebuild the pak, token owner-2026-12-17\n", encoding="utf-8")
    pak_pin.guard_write("pack_target", install)
    assert [a["kind"] for a in alarms(tmp_path)] == ["refused", "refused", "owner_rebuild"]


def test_an_accepted_game_target_pak_is_kept_without_an_alarm(world, monkeypatch):
    tmp_path, install, files = world
    data = pak_pin.pins()
    data["files"]["paks/loose.mc2pak"]["accept"] = [sha_bytes(b"V04-PAK")]
    (tmp_path / "pak-pin.json").write_text(json.dumps(data), encoding="utf-8")
    (install / "paks/loose.mc2pak").write_bytes(b"V04-PAK")
    status = pak_pin.apply(install, {}, sha, stamp, log=lambda *_: None)
    assert "kept=1" in status and "differs=0" in status and alarms(tmp_path) == []
    assert (install / "paks/loose.mc2pak").read_bytes() == b"V04-PAK"


def sha_bytes(b):
    return hashlib.sha256(b).hexdigest()


def test_deploy_payload_pak_writers_are_guarded(monkeypatch):
    """The guards sit in the code paths themselves, so a caller that skips the pinned deploy step is still refused."""
    src = (ROOT / "scripts" / "deploy_payload.py").read_text(encoding="utf-8")
    body = src[src.index("def pack_target("):src.index("pa, ap = pack_tools(src_root)", src.index("def pack_target("))]
    assert "pak_pin.guard_write(" in body
    stock = src[src.index("def _ensure_stock_pak("):src.index("py = _mc2pak_python()", src.index("def _ensure_stock_pak("))]
    assert "pak_pin.guard_write(" in stock
    assert "pak_pin.guard_write(" in (ROOT / "tools" / "assets" / "apply_pack.py").read_text(encoding="utf-8")
    monkeypatch.delenv("MC2_PAK_PIN_FILE", raising=False)
    pins = pak_pin.pins(pak_pin.PIN_FILE)
    assert set(pins["files"]) >= {"paks/loose.mc2pak", "paks/stock.mc2pak"}
    assert pins["files"]["paks/loose.mc2pak"]["accept"]   # the v0.4 / lean-seed game-target pak


def _accept(tmp_path, rel, data):
    pins = json.loads((tmp_path / "pak-pin.json").read_text(encoding="utf-8"))
    pins["files"][rel].setdefault("accept", []).append(sha_bytes(data))
    (tmp_path / "pak-pin.json").write_text(json.dumps(pins), encoding="utf-8")


@pytest.mark.parametrize("case", ["pak_off_pin", "accepted_pak_other_manifest", "manifest_without_units"])
def test_loose_files_are_kept_unless_the_manifest_matches_the_installed_paks(world, case):
    """Astra #34: pruning trusted the manifest even when the installed pak failed its pin or belongs to another manifest variant,
    deleting loose assets the retained pak may not hold. Every pinned file must be on its pin and every manifest unit must be the
    pak actually installed; else the loose files stay."""
    tmp_path, install, files = world
    if case == "pak_off_pin":
        (install / "paks/loose.mc2pak").write_bytes(b"UNRELATED PAK")
    elif case == "accepted_pak_other_manifest":   # the v0.4 pak is accepted, but the store manifest describes the merge pak
        _accept(tmp_path, "paks/loose.mc2pak", b"V04-PAK")
        (install / "paks/loose.mc2pak").write_bytes(b"V04-PAK")
    else:
        bare = json.dumps({"remove": json.loads(files["paks/pack-manifest.json"])["remove"]}).encode()
        _accept(tmp_path, "paks/pack-manifest.json", bare)
        (install / "paks/pack-manifest.json").write_bytes(bare)
    hashes = {"data/a.tga": 1}
    logs = []
    status = pak_pin.apply(install, hashes, sha, stamp, log=logs.append)
    assert (install / "data/a.tga").read_bytes() == b"original texture" and "data/a.tga" in hashes
    assert "0 superseded loose files removed" in status and "prune skipped" in status
    assert any("NOT pruned" in line for line in logs)


@pytest.mark.parametrize("problem", ["missing", "malformed", "schema", "empty_files"])
def test_an_unreadable_or_invalid_pin_file_fails_closed(world, monkeypatch, problem):
    """Astra #35: an unreadable/malformed pak-pin.json made pins() return {}, so guard_write allowed a repack without the owner token."""
    tmp_path, install, _ = world
    bad = tmp_path / "bad-pin.json"
    if problem == "malformed":
        bad.write_text("{not json", encoding="utf-8")
    elif problem == "schema":
        bad.write_text(json.dumps({"store": 3, "files": ["paks/loose.mc2pak"]}), encoding="utf-8")
    elif problem == "empty_files":
        bad.write_text(json.dumps({"store": str(tmp_path), "files": {}}), encoding="utf-8")
    monkeypatch.setenv("MC2_PAK_PIN_FILE", str(bad))
    with pytest.raises(pak_pin.PakRewriteRefused, match="PAK_PIN"):
        pak_pin.guard_write("pack_target", install)
    with pytest.raises(pak_pin.PakRewriteRefused):
        pak_pin.pins()
    monkeypatch.setenv("MC2_PAK_PIN_FILE", "none")   # the explicit, intentional off switch still works
    assert pak_pin.pins() == {}
    pak_pin.guard_write("pack_target", install)
