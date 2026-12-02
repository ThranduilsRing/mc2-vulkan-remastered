from hashlib import sha256
from functools import partial
from http.server import BaseHTTPRequestHandler, SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
from threading import Thread

import pytest

from scripts.installer import mc2_setup as setup


def manifest():
    part = {"name": "payload-0000.part", "bytes": 6, "sha256": sha256(b"abcdef").hexdigest()}
    files = []
    for i, path in enumerate(["mc2.exe", "shaders/one.spv"]):
        span = {"name": part["name"], "offset": 0, "part_offset": 3 * i, "bytes": 3}
        files.append({"path": path, "bytes": 3, "parts": [span],
                      "sha256": sha256(b"abcdef"[3*i:3*i+3]).hexdigest()})
    return {"version": "v1", "build_sha": "a" * 40, "mods": [], "files": files, "parts": [part]}


def test_builder_format_supports_shared_and_split_parts():
    doc = manifest()
    file = doc["files"][1]
    part = {**doc["parts"][0], "name": "payload-0001.part"}
    doc["parts"].append(part)
    file["parts"].append({"name": part["name"], "offset": 3, "part_offset": 1, "bytes": 2})
    file.update(bytes=5, sha256=sha256(b"defbc").hexdigest())
    setup.validate_manifest(doc)


@pytest.mark.parametrize("field,value", [("offset", 1), ("part_offset", 4), ("bytes", 2), ("name", "missing")])
def test_invalid_span(field, value):
    doc = manifest()
    doc["files"][1]["parts"][0][field] = value
    with pytest.raises(ValueError):
        setup.validate_manifest(doc)


def test_reject_oversize_part_and_duplicate_destinations():
    doc = manifest()
    doc["parts"][0]["bytes"] = 2040109466
    with pytest.raises(ValueError, match="1.9"):
        setup.validate_manifest(doc)
    doc = manifest()
    doc["files"][1]["path"] = "MC2.EXE"
    with pytest.raises(ValueError, match="duplicate"):
        setup.validate_manifest(doc)


@pytest.mark.parametrize("path", ["Options.CFG", "prefsPlayer.cfg", "mods_active.cfg", "launcher_env.json",
    "mods/mine/mech.fit", "saves/slot1", "data/savegame/a.fit", "saved_bookmarks/01",
    ".mc2-setup/state.json", "cache/file", "../file", "data/CON.txt"])
def test_player_and_unsafe_paths_rejected(path):
    doc = manifest()
    doc["files"][0]["path"] = path
    with pytest.raises(ValueError):
        setup.validate_manifest(doc)
    assert setup.protected(path)


def test_explicit_mod_selection():
    assert not setup.protected("mods/campaign/data/item.fit", ("campaign",))
    assert setup.protected("mods/personal/data/item.fit", ("campaign",))


@pytest.mark.parametrize("action", ["install", "update", "repair", "verify", "rollback"])
def test_cli_routes_actions_without_writing(action, tmp_path, monkeypatch):
    calls = []
    mirror = "https://example.invalid/releases/v1"
    if action in ("verify", "rollback"):
        monkeypatch.setattr(setup, action, lambda root: calls.append(root) or [])
        assert setup.main([action, str(tmp_path)]) == 0
        assert calls == [tmp_path]
    else:
        monkeypatch.setattr(setup, "apply_release",
                            lambda *args, selected_mods: calls.append((*args, selected_mods)))
        assert setup.main([action, str(tmp_path), mirror, "--mod", "campaign"]) == 0
        assert calls == [(action, tmp_path, mirror, ("campaign",))]
    assert not list(tmp_path.iterdir())


@pytest.mark.xfail(strict=True, raises=NotImplementedError, reason="github-installer: signed manifest trust")
def test_reject_tampered_manifest_before_parsing():
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    raw = json.dumps(manifest()).encode()
    key = Ed25519PrivateKey.generate()
    signature = key.sign(raw)
    public = key.public_key().public_bytes_raw()
    assert setup.read_signed_manifest(raw, signature, public) == manifest()
    with pytest.raises(ValueError):
        setup.read_signed_manifest(raw + b" ", signature, public)


@pytest.mark.xfail(strict=True, raises=NotImplementedError, reason="github-installer: verified Range resume")
def test_resume_a_partial_from_a_local_release(tmp_path):
    requests = []

    class Mirror(BaseHTTPRequestHandler):
        def do_GET(self):
            requests.append((self.path, self.headers.get("Range")))
            self.send_response(206)
            self.send_header("Content-Range", "bytes 2-5/6")
            self.send_header("Content-Length", "4")
            self.end_headers()
            self.wfile.write(b"cdef")

    part = manifest()["parts"][0]
    (tmp_path / (part["sha256"] + ".partial")).write_bytes(b"ab")
    with ThreadingHTTPServer(("127.0.0.1", 0), Mirror) as server:
        thread = Thread(target=server.serve_forever)
        thread.start()
        try:
            path = setup.download_part(f"http://127.0.0.1:{server.server_port}/v1/", part, tmp_path)
        finally:
            server.shutdown()
            thread.join()
    assert requests == [("/v1/payload-0000.part", "bytes=2-")]
    assert path.read_bytes() == b"abcdef"


@pytest.mark.xfail(strict=True, raises=NotImplementedError, reason="github-installer: owned generations and rollback")
def test_repair_update_and_rollback_preserve_player_files(tmp_path, monkeypatch):
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    key = Ed25519PrivateKey.generate()
    public = key.public_key().public_bytes_raw()
    authenticate = setup.read_signed_manifest
    monkeypatch.setattr(setup, "read_signed_manifest", lambda raw, sig, _: authenticate(raw, sig, public))
    for version, payload in (("v1", b"abcdef"), ("v2", b"ABCdef")):
        root = tmp_path / version
        root.mkdir()
        doc = manifest()
        doc.update(version=version, build_sha=("a" if version == "v1" else "b") * 40)
        doc["parts"][0]["sha256"] = sha256(payload).hexdigest()
        doc["files"][0]["sha256"] = sha256(payload[:3]).hexdigest()
        raw = json.dumps(doc).encode()
        (root / "manifest.json").write_bytes(raw)
        (root / "manifest.json.sig").write_bytes(key.sign(raw))
        (root / "payload-0000.part").write_bytes(payload)

    install = tmp_path / "player"
    player_files = ["options.cfg", "saves/personal.fit", "mods/mine/tree.fit"]
    for path in player_files:
        (install / path).parent.mkdir(parents=True, exist_ok=True)
        (install / path).write_bytes(path.encode())
    handler = partial(SimpleHTTPRequestHandler, directory=str(tmp_path))
    with ThreadingHTTPServer(("127.0.0.1", 0), handler) as server:
        thread = Thread(target=server.serve_forever)
        thread.start()
        try:
            mirror = f"http://127.0.0.1:{server.server_port}"
            setup.apply_release("install", install, mirror + "/v1/")
            exe = install / "mc2.exe"
            assert exe.read_bytes() == b"abc"
            exe.write_bytes(b"bad")
            assert setup.verify(install) == ["mc2.exe"]
            setup.apply_release("repair", install, mirror + "/v1/")
            assert setup.verify(install) == [] and exe.read_bytes() == b"abc"
            setup.apply_release("update", install, mirror + "/v2/")
            assert exe.read_bytes() == b"ABC"
            setup.rollback(install)
            assert setup.verify(install) == [] and exe.read_bytes() == b"abc"
        finally:
            server.shutdown()
            thread.join()
    for path in player_files:
        assert (install / path).read_bytes() == path.encode()
