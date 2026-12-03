from hashlib import sha256
from errno import ENOSPC
from functools import partial
from http.server import BaseHTTPRequestHandler, SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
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


def test_manifest_requires_pinned_key_and_exact_bytes(monkeypatch):
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    raw = json.dumps(manifest()).encode()
    key = Ed25519PrivateKey.generate()
    signature = key.sign(raw)
    monkeypatch.setattr(setup, "RELEASE_PUBLIC_KEY", None)
    with pytest.raises(ValueError, match="no pinned release public key"):
        setup.read_signed_manifest(raw, signature)
    monkeypatch.setattr(setup, "RELEASE_PUBLIC_KEY", key.public_key().public_bytes_raw())
    assert setup.read_signed_manifest(raw, signature) == manifest()
    with pytest.raises(ValueError, match="signature"):
        setup.read_signed_manifest(raw + b" ", signature)
    with pytest.raises(ValueError, match="signature"):
        setup.read_signed_manifest(raw, Ed25519PrivateKey.generate().sign(raw))


@pytest.mark.parametrize("retry", ["resume", "http200", "bad-range", "bad-length", "changed-prefix"])
def test_resume_a_partial_from_a_local_release(tmp_path, retry):
    requests = []

    class Mirror(BaseHTTPRequestHandler):
        def do_GET(self):
            interval = self.headers.get("Range")
            requests.append((self.path, interval))
            first = len(requests) == 1
            resumed = interval and retry != "http200"
            self.send_response(206 if resumed else 200)
            if resumed:
                assert self.headers.get("If-Range") == '"fixture"'
                self.send_header("Content-Range", "bytes 1-5/6" if retry == "bad-range" else "bytes 2-5/6")
            self.send_header("ETag", '"fixture"')
            self.send_header("Content-Length", "5" if resumed and retry == "bad-length" else
                             "4" if resumed else "6")
            self.end_headers()
            self.wfile.write(b"ab" if first else b"cdef" if resumed else b"abcdef")

    part = manifest()["parts"][0]
    partial_path = tmp_path / (part["sha256"] + ".partial")
    with ThreadingHTTPServer(("127.0.0.1", 0), Mirror) as server:
        thread = Thread(target=server.serve_forever)
        thread.start()
        try:
            url = f"http://127.0.0.1:{server.server_port}/v1/"
            with pytest.raises(OSError, match="interrupted part"):
                setup.download_part(url, part, tmp_path)
            assert partial_path.read_bytes() == b"ab"
            if retry == "changed-prefix":
                partial_path.write_bytes(b"xb")
            if retry in ("bad-range", "bad-length"):
                with pytest.raises(ValueError, match="response"):
                    setup.download_part(url, part, tmp_path)
                assert partial_path.read_bytes() == b"ab"
            else:
                path = setup.download_part(url, part, tmp_path)
                assert path.read_bytes() == b"abcdef"
                assert setup.download_part(url, part, tmp_path) == path
        finally:
            server.shutdown()
            thread.join()
    assert requests == [("/v1/payload-0000.part", None),
                        ("/v1/payload-0000.part", None if retry == "changed-prefix" else "bytes=2-")]
    print(f"{retry}: {requests}")


@pytest.mark.parametrize("launcher", ["mc2.exe", "mc2"])
def test_repair_update_and_rollback_preserve_player_files(tmp_path, monkeypatch, launcher):
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
    key = Ed25519PrivateKey.generate()
    monkeypatch.setattr(setup, "RELEASE_PUBLIC_KEY", key.public_key().public_bytes_raw())
    for version, payload in (("v1", b"abcdef"), ("v2", b"ABCdef")):
        root = tmp_path / version
        root.mkdir()
        doc = manifest()
        doc.update(version=version, build_sha=("a" if version == "v1" else "b") * 40)
        doc["files"][0]["path"] = launcher
        doc["mods"] = ["campaign"]
        doc["files"].append({**doc["files"][1], "path": "prefs.cfg"})
        doc["files"].append({**doc["files"][1], "path": "mods/campaign/shipped.fit"})
        doc["files"].append({**doc["files"][1], "path": f"shaders/{version}.spv"})
        doc["parts"][0]["sha256"] = sha256(payload).hexdigest()
        doc["files"][0]["sha256"] = sha256(payload[:3]).hexdigest()
        raw = json.dumps(doc).encode()
        (root / "manifest.json").write_bytes(raw)
        (root / "manifest.json.sig").write_bytes(key.sign(raw))
        (root / "payload-0000.part").write_bytes(payload)

    install = tmp_path / "player"
    player_files = ["options.cfg", "prefs.cfg", "saves/personal.fit", "mods/mine/tree.fit",
                    "saved_bookmarks/a", "prefsPlayer.cfg", "mods_active.cfg", "mods/campaign/user.fit"]
    for path in player_files:
        (install / path).parent.mkdir(parents=True, exist_ok=True)
        (install / path).write_bytes(path.encode())
    hashes = {path: sha256(path.encode()).hexdigest() for path in player_files}

    def assert_player():
        assert {path: sha256((install / path).read_bytes()).hexdigest() for path in player_files} == hashes

    handler = partial(SimpleHTTPRequestHandler, directory=str(tmp_path))
    with ThreadingHTTPServer(("127.0.0.1", 0), handler) as server:
        thread = Thread(target=server.serve_forever)
        thread.start()
        try:
            mirror = f"http://127.0.0.1:{server.server_port}"
            clean = tmp_path / "clean"
            setup.apply_release("install", clean, mirror + "/v1/")
            assert (clean / "prefs.cfg").read_bytes() == b"def"
            assert setup.verify(clean) == []
            if launcher == "mc2" and setup.os.name != "nt":
                assert (clean / launcher).stat().st_mode & 0o111
            collision = install / "mods/campaign/shipped.fit"
            collision.write_bytes(b"unowned")
            with pytest.raises(ValueError, match="unowned"):
                setup.apply_release("install", install, mirror + "/v1/", selected_mods=("campaign",))
            assert collision.read_bytes() == b"unowned"
            collision.unlink()
            setup.apply_release("install", install, mirror + "/v1/", selected_mods=("campaign",))
            assert collision.read_bytes() == b"def"
            exe = install / launcher
            shader = install / "shaders/one.spv"
            state = install / ".mc2-setup/state.json"
            assert exe.read_bytes() == b"abc"
            exe.write_bytes(b"bad")
            assert setup.verify(install) == [launcher]
            shader_stat = shader.stat()
            setup.apply_release("repair", install, mirror + "/v1/")
            assert setup.verify(install) == [] and exe.read_bytes() == b"abc"
            assert shader.stat().st_ino == shader_stat.st_ino
            print(f"install/verify/repair: {launcher} restored to {exe.read_bytes()!r}")
            exe.unlink()
            os.link(install / "options.cfg", exe)
            assert setup.verify(install) == [launcher]
            with pytest.raises(ValueError, match="unsafe install path"):
                setup.apply_release("repair", install, mirror + "/v1/")
            assert_player()
            exe.unlink()
            setup.apply_release("repair", install, mirror + "/v1/")

            try:
                exe.with_name("player-link").symlink_to(install / "options.cfg")
            except OSError:
                print("symlink privilege unavailable; exercised hardlink protection")
            else:
                exe.unlink()
                exe.with_name("player-link").rename(exe)
                with pytest.raises(ValueError, match="unsafe install path"):
                    setup.apply_release("repair", install, mirror + "/v1/")
                assert_player()
                exe.unlink()
                setup.apply_release("repair", install, mirror + "/v1/")

            v2 = tmp_path / "v2"
            signature = (v2 / "manifest.json.sig").read_bytes()
            payload = v2 / "payload-0000.part"
            old_shader = install / "shaders/v1.spv"
            new_shader = install / "shaders/v2.spv"
            before = {path: path.read_bytes() for path in (exe, shader, state, collision, old_shader)}

            def failed_update(error, match):
                with pytest.raises(error, match=match):
                    setup.apply_release("update", install, mirror + "/v2/")
                assert {path: path.read_bytes() for path in before} == before
                assert not new_shader.exists()
                assert setup.verify(install) == []
                assert_player()
                print(f"{match}: v1 still active, {launcher}={exe.read_bytes()!r}")

            (v2 / "manifest.json.sig").write_bytes(bytes([signature[0] ^ 1]) + signature[1:])
            failed_update(ValueError, "signature")
            (v2 / "manifest.json.sig").write_bytes(signature)
            payload.write_bytes(b"AXCdef")
            failed_update(ValueError, "part sha256 mismatch")
            payload.write_bytes(b"ABCdef")
            signed_doc = (v2 / "manifest.json").read_bytes()
            wrong_file = json.loads(signed_doc)
            wrong_file["files"][0]["sha256"] = "0" * 64
            invalid = json.dumps(wrong_file).encode()
            (v2 / "manifest.json").write_bytes(invalid)
            (v2 / "manifest.json.sig").write_bytes(key.sign(invalid))
            failed_update(ValueError, "reconstructed file sha256 mismatch")
            (v2 / "manifest.json").write_bytes(signed_doc)
            (v2 / "manifest.json.sig").write_bytes(signature)

            for failure, error, label in [(OSError(ENOSPC, "disk full"), OSError, "disk full"),
                                          (KeyboardInterrupt("cancelled"), KeyboardInterrupt, "cancelled")]:
                write_json = setup._write_json

                def fail_commit(path, data):
                    if path == state:
                        assert exe.read_bytes() == b"ABC"
                        raise failure
                    write_json(path, data)

                with monkeypatch.context() as patch:
                    patch.setattr(setup, "_write_json", fail_commit)
                    failed_update(error, label)

            setup.apply_release("update", install, mirror + "/v2/")
            assert setup.verify(install) == [] and exe.read_bytes() == b"ABC"
            assert new_shader.read_bytes() == b"def" and not old_shader.exists()
            setup.apply_release("update", install, mirror + "/v2/")
            assert_player()
            print(f"update: {launcher}={exe.read_bytes()!r}")
            setup.rollback(install)
            assert setup.verify(install) == [] and exe.read_bytes() == b"abc"
            assert old_shader.read_bytes() == b"def" and not new_shader.exists()
            print(f"rollback: {launcher}={exe.read_bytes()!r}")
        finally:
            server.shutdown()
            thread.join()
    assert_player()
    print(f"player SHA-256: {json.dumps(hashes, sort_keys=True)}")
