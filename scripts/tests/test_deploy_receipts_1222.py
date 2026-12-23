"""MERGE-PATH 12-22: the deploy and the gate read the same 9 GB up to five times per merge window. What the deploy hashed is now believed while the
file's full stamp (size, mtime, birth time, inode, NTFS ChangeTime) is the one taken with the hash. Every case here changes a file the way a
size+mtime check would miss, and must still be refused."""
import hashlib
import json
import os
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import asset_parity  # noqa: E402
import deploy_payload as dp  # noqa: E402
import gate_reuse  # noqa: E402
import pak_pin  # noqa: E402

HEAD = "a" * 40


def digest_of(data):
    return hashlib.sha256(data).hexdigest()


def rewrite(path, data, how):
    """Change a file but keep its size and mtime: written in place, or another file renamed over it."""
    st = path.stat()
    assert len(data) == st.st_size
    if how == "in place":
        path.write_bytes(data)
    else:
        other = path.with_name(path.name + ".new")
        other.write_bytes(data)
        os.replace(other, path)
    os.utime(path, ns=(st.st_atime_ns, st.st_mtime_ns))
    now = path.stat()
    assert (now.st_size, now.st_mtime_ns) == (st.st_size, st.st_mtime_ns)


def record(install, *paths):
    with dp.installed_digest(install) as digest:
        for path in paths:
            digest(str(path))


@pytest.fixture
def reads(monkeypatch):
    seen, real = [], dp.sha256_file
    monkeypatch.setattr(dp, "sha256_file", lambda p: seen.append(Path(p).name) or real(p))
    return seen


@pytest.fixture
def published(tmp_path, monkeypatch):
    """A tiny build and an install that a deploy has just written: manifest and hash receipts."""
    import exe_fingerprint
    monkeypatch.setattr(exe_fingerprint, "extract", lambda p: dict(present=True, dirty=0, sha=HEAD))
    monkeypatch.setattr(dp, "IDENTITY_SAMPLE", 0)
    repo, install = tmp_path / "repo", tmp_path / "install"
    files = {"mc2.exe": b"EXE", "shaders/test.frag": b"shader", "shaders/vulkan/test.spv": b"SPV",
             "SDL3.dll": b"library", "data/stock.bin": b"stock data", "mods/kit/model.glb": b"kit model"}
    for rel, data in files.items():
        dst = install / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
    for rel, data in {"build64-ninja/mc2.exe": b"EXE", "shaders/test.frag": b"shader", "build64-ninja/shaders/vulkan/test.spv": b"SPV"}.items():
        src = repo / rel
        src.parent.mkdir(parents=True, exist_ok=True)
        src.write_bytes(data)
    dp.write_manifest(install, {rel: (digest_of(data), len(data)) for rel, data in files.items()}, HEAD)
    record(install, *(install / rel for rel in files))
    return repo, install


def test_the_gate_reads_only_the_exe_and_the_shaders_after_the_deploy(published, reads):
    repo, install = published
    assert gate_reuse.install_current(install, repo, HEAD)
    assert sorted(set(reads)) == ["mc2.exe", "test.frag", "test.spv"] and len(reads) == 6   # both sides


def test_a_changed_stamp_is_read_and_its_new_receipt_kept(published, reads):
    repo, install = published
    os.link(install / "mods/kit/model.glb", install / "clone.glb")   # the sims' clone does this to every mod file: same bytes, new ChangeTime
    (install / "clone.glb").unlink()
    assert gate_reuse.install_current(install, repo, HEAD)
    assert reads.count("model.glb") <= 1   # not on every file system
    reads.clear()
    assert gate_reuse.install_current(install, repo, HEAD) and "model.glb" not in reads


@pytest.mark.parametrize("how", ["in place", "renamed over"])
@pytest.mark.parametrize("rel, data", [("mc2.exe", b"EXF"), ("shaders/test.frag", b"shadeR"), ("shaders/vulkan/test.spv", b"SPX"),
                                       ("SDL3.dll", b"librarx"), ("data/stock.bin", b"stock datb"), ("mods/kit/model.glb", b"kit modem")])
def test_a_file_changed_after_the_deploy_is_refused(published, rel, data, how):
    repo, install = published
    rewrite(install / rel, data, how)
    assert not gate_reuse.install_current(install, repo, HEAD)


def test_missing_receipts_mean_every_file_is_read(published, reads):
    repo, install = published
    (install / ".deploy-receipts.json").unlink()
    assert gate_reuse.install_current(install, repo, HEAD)
    assert {"SDL3.dll", "stock.bin", "model.glb"} <= set(reads)


def test_the_sample_is_read_whatever_the_receipt_says(published, monkeypatch):
    """Bytes that rot on the disk move no stamp. The receipt here is made to look current for changed bytes."""
    repo, install = published
    rewrite(install / "SDL3.dll", b"librarx", "in place")
    table = install / ".deploy-receipts.json"
    rows = json.loads(table.read_text())
    key = ":" + os.path.abspath(install / "SDL3.dll")
    from kit_payload import HashReceipts
    rows[key] = [*HashReceipts.stamp(install / "SDL3.dll"), digest_of(b"library")]
    table.write_text(json.dumps(rows))
    assert gate_reuse.install_current(install, repo, HEAD)   # sample of 0: the receipt alone is fooled
    monkeypatch.setattr(dp, "IDENTITY_SAMPLE", 64)
    assert not gate_reuse.install_current(install, repo, HEAD)


def test_every_other_caller_still_reads_every_file(published, reads):
    repo, install = published
    dp.verify_published_identity(install, repo, HEAD)
    assert {"SDL3.dll", "stock.bin", "model.glb"} <= set(reads)


def test_a_stamp_that_never_settles_is_read_and_not_recorded(tmp_path, monkeypatch):
    """Lane installs link one seed: their links move the ChangeTime of a 5 GB pak while it is hashed. The deploy used to read it plainly."""
    from kit_payload import HashReceipts
    ticks = iter(range(10 ** 6))
    monkeypatch.setattr(HashReceipts, "stamp", staticmethod(lambda _p: [next(ticks)]))
    path = tmp_path / "x.pak"
    path.write_bytes(b"pak")
    with dp.installed_digest(tmp_path) as digest:
        assert digest(str(path)) == digest_of(b"pak")
    assert asset_parity.known_digest(tmp_path)(path) == digest_of(b"pak")
    assert not (tmp_path / ".deploy-receipts.json").exists()


@pytest.fixture
def packed(tmp_path, monkeypatch):
    """An install with its pinned pak and no loose file left; the pak holds data/a.tga and data/b.tga."""
    install = tmp_path / "install"
    (install / "paks").mkdir(parents=True)
    (install / "data").mkdir()
    manifest = json.dumps({"units": {"paks/loose.mc2pak": {"sha256": digest_of(b"PAK-BYTES")}},
                           "remove": {"data/a.tga": digest_of(b"texture a"), "data/b.tga": digest_of(b"texture b")}}).encode()
    files = {"paks/loose.mc2pak": b"PAK-BYTES", "paks/pack-manifest.json": manifest}
    for rel, data in files.items():
        (install / rel).write_bytes(data)
    pin = tmp_path / "pak-pin.json"
    pin.write_text(json.dumps({"store": str(tmp_path / "store"), "files": {rel: {"sha256": digest_of(d), "size": len(d)} for rel, d in files.items()}}))
    monkeypatch.setattr(pak_pin, "PIN_FILE", pin)
    monkeypatch.setattr(pak_pin, "ALARM_LOG", tmp_path / "pak-rewrite.jsonl")
    monkeypatch.delenv(pak_pin.TOKEN_ENV, raising=False)
    monkeypatch.delenv("MC2_PAK_PIN_FILE", raising=False)
    monkeypatch.setattr(dp, "ensure_terrain_materials", lambda _: {})
    monkeypatch.setattr(dp, "ensure_engine_normal_cooks", lambda _: None)
    record(install, *(install / rel for rel in files))
    return install


def pins_of(install):
    with dp.installed_digest(install) as digest:
        return pak_pin.superseded(install, digest)


def apply_pins(install, hashes=None):
    with dp.installed_digest(install) as digest:
        return pak_pin.apply(install, {} if hashes is None else hashes, dp.sha256_file, dp.hash_with_stamp, lambda *_: None, digest=digest)


def test_an_unchanged_pak_is_not_read_again(packed, reads):
    assert "kept=2" in apply_pins(packed) and set(pins_of(packed)) == {"data/a.tga", "data/b.tga"}
    assert reads == []


@pytest.mark.parametrize("how", ["in place", "renamed over"])
def test_a_changed_pak_is_found_and_nothing_is_left_to_it(packed, how):
    rewrite(packed / "paks/loose.mc2pak", b"PAK-BYTEX", how)
    assert pins_of(packed) == {}
    loose = packed / "data/a.tga"
    loose.write_bytes(b"texture a")
    assert "differs=1" in apply_pins(packed) and loose.is_file()


def test_a_pack_manifest_for_another_pak_supersedes_nothing(packed):
    data = json.dumps({"units": {"paks/loose.mc2pak": {"sha256": digest_of(b"ANOTHER")}}, "remove": {"data/a.tga": digest_of(b"texture a")}}).encode()
    (packed / "paks/pack-manifest.json").write_bytes(data)
    pins = json.loads(pak_pin.PIN_FILE.read_text())
    pins["files"]["paks/pack-manifest.json"] = {"sha256": digest_of(data), "size": len(data)}
    pak_pin.PIN_FILE.write_text(json.dumps(pins))
    assert pins_of(packed) == {}


@pytest.mark.parametrize("code_only", [False, True])
def test_only_bytes_the_pak_holds_are_left_to_it(packed, tmp_path, code_only):
    """a is in the pak: not copied. b changed in the source: copied, and the pak step keeps it as a loose override."""
    for name, data in (("a", b"texture a"), ("b", b"texture B")):
        (tmp_path / name).write_bytes(data)
    items = [(str(tmp_path / n), f"data/{n}.tga", "data") for n in "ab"]
    hashes = dp.deploy(items, str(packed), False, packed=pins_of(packed), **({"code_only": True, "verify_normals": False} if code_only else {}))
    assert not (packed / "data/a.tga").exists() and (packed / "data/b.tga").read_bytes() == b"texture B"
    assert "1 loose overrides" in apply_pins(packed, hashes)
    assert (packed / "data/b.tga").read_bytes() == b"texture B" and set(hashes) >= {"data/b.tga"} and "data/a.tga" not in hashes


def test_a_code_only_deploy_asks_what_the_pak_holds_too(tmp_path, monkeypatch):
    """12-23: it did not, and wrote 154 files, 249 MB, that the full deploy before it had left to the pak."""
    import pak_pin
    monkeypatch.setattr(pak_pin, "superseded", lambda target, digest: {"data/a.tga": "hash"})
    ask = lambda code_only, v04: dp.held_by_the_paks(str(tmp_path), True, code_only, v04)  # noqa: E731
    assert ask(True, False) == ask(False, False) == ask(False, True) == {"data/a.tga": "hash"} and ask(True, True) == {}
    assert "packed = held_by_the_paks(target, every_byte, reuse, v04)" in Path(dp.__file__).read_text(encoding="utf-8")


def test_a_loose_file_that_would_hide_the_pak_is_replaced_and_removed(packed, tmp_path):
    (tmp_path / "a").write_bytes(b"texture a")
    loose = packed / "data/a.tga"
    loose.write_bytes(b"left over override")
    hashes = dp.deploy([(str(tmp_path / "a"), "data/a.tga", "data")], str(packed), False, packed=pins_of(packed))
    assert loose.read_bytes() == b"texture a"
    apply_pins(packed, hashes)
    assert not loose.exists()


def test_the_same_install_results_with_and_without_the_shortcut(packed, tmp_path):
    for name, data in (("a", b"texture a"), ("b", b"texture B"), ("c", b"not packed")):
        (tmp_path / name).write_bytes(data)
    items = [(str(tmp_path / n), f"data/{n}.tga", "data") for n in "abc"]
    seen = []
    for shortcut in (False, True):
        hashes = dp.deploy(items, str(packed), False, packed=pins_of(packed) if shortcut else None)
        apply_pins(packed, hashes)
        seen.append(({rel: row[0] for rel, row in hashes.items()},
                     {p.relative_to(packed).as_posix(): p.read_bytes() for p in packed.rglob("*") if p.is_file() and p.name != ".deploy-receipts.json"}))
    assert seen[0] == seen[1]


@pytest.mark.parametrize("how", ["in place", "renamed over"])
def test_asset_parity_finds_a_payload_file_changed_after_its_hash(tmp_path, how):
    path = tmp_path / "data/x.bin"
    path.parent.mkdir()
    path.write_bytes(b"payload")
    record(tmp_path, path)
    payload = {"data/x.bin": digest_of(b"payload")}
    assert asset_parity.owned_paths(tmp_path, payload, {}) == {"data/x.bin"}
    rewrite(path, b"payloaD", how)
    with pytest.raises(ValueError, match="hash mismatch"):
        asset_parity.owned_paths(tmp_path, payload, {})
    with pytest.raises(ValueError, match="hash mismatch"):
        asset_parity.owned_paths(tmp_path, {}, payload)


def test_a_declared_asset_in_the_pak_is_not_fetched_from_the_reference(packed, tmp_path):
    ref = tmp_path / "ref"
    (ref / "data").mkdir(parents=True)
    declared = {"data/a.tga": digest_of(b"texture a")}
    assert asset_parity.enforce(packed, ref, declared=declared, payload={}).ok   # a packed reference has no loose copy to give
    assert not (packed / "data/a.tga").exists()
    with pytest.raises(ValueError, match="reference hash mismatch"):   # other bytes than the pak's: they must come from somewhere
        asset_parity.enforce(packed, ref, declared={"data/a.tga": digest_of(b"texture A")}, payload={})


def test_the_declared_asset_check_reads_a_file_changed_after_its_hash(tmp_path, monkeypatch, reads):
    source, target, store = (tmp_path / n for n in ("source", "target", "store"))
    for folder in (source, target, store):
        folder.mkdir()
    sha = digest_of(b"cooked")
    (store / sha).write_bytes(b"cooked")
    monkeypatch.setattr(dp, "declared_assets", lambda _root: {"data/tree.glb": sha})
    dp.intentional_payload(source, target, store)
    reads.clear()
    dp.intentional_payload(source, target, store, dry_run=True)
    assert reads == []
    rewrite(store / sha, b"cooKed", "in place")
    with pytest.raises(SystemExit):
        dp.intentional_payload(source, target, store, dry_run=True)
