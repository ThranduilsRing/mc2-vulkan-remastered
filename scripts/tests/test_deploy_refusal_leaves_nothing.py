"""A deploy that is refused leaves the install as it was; one that stops after its first write leaves the marker; a reader of a moment stops neither.

merge-1222-014857: a scripts-only merge had no gate verdict, the v0.4 publish was refused after the marker was written, and every run on an intact
install was refused until the next deploy."""
import csv
import hashlib
import json
import os
import sys
import threading
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from scripts import deploy_payload as dp  # noqa: E402
import deploy_coherence_gate as gate  # noqa: E402  (deploy_payload put scripts/ on the path)
import exe_fingerprint  # noqa: E402
import seed_parity  # noqa: E402

lease = dp._deploy_lease_module()
begin = getattr(dp, "begin_install_writes", lambda: None)


@pytest.fixture()
def deploy(tmp_path, monkeypatch):
    """deploy(*arguments) -> exit code of deploy_payload.main() on tmp_path/install as if it were the v0.4 install."""
    from smoke_lib import lane_pin
    install, build = tmp_path / "install", tmp_path / "build"
    for folder in (install, build):
        folder.mkdir()
        (folder / "mc2.exe").write_bytes(b"exe")
    (install / dp.REUSE_NAME).write_text("{}", encoding="utf-8")
    (install / ".deployed_manifest.unverified.json").write_text("{}", encoding="utf-8")
    monkeypatch.setattr(lease, "LEASE_REGISTRY_PATH", tmp_path / "leases.json")
    monkeypatch.setattr(lane_pin, "pin_self", lambda *a: None)
    for name in ("require_allowed_target", "sweep_deploy_packs", "check_locks"):
        monkeypatch.setattr(dp, name, lambda *a, **k: None)
    monkeypatch.setattr(dp, "is_v04_game_publish", lambda *a: True)
    monkeypatch.setattr(seed_parity, "after_v04_deploy", lambda target: None)
    monkeypatch.setattr(gate, "enforce", lambda *a, **k: False)

    def run(*arguments):
        monkeypatch.setattr(sys, "argv", ["deploy_payload", str(install), "--build-dir", str(build), *arguments])
        try:
            dp.main()
        except SystemExit as ended:
            return ended.code or 0
        return 0
    run.install = install
    return run


def _files(folder):
    return {str(p.relative_to(folder)): (p.stat().st_mtime_ns, p.read_bytes()) for p in Path(folder).rglob("*") if p.is_file()}


def test_a_publish_without_a_verdict_leaves_the_install_untouched(deploy, tmp_path, capsys):
    before = _files(deploy.install)
    assert deploy("--verdict", str(tmp_path / "no-such-verdict.json")) != 0
    out = capsys.readouterr()
    assert "no readable gate verdict" in out.out + out.err
    assert _files(deploy.install) == before and gate.in_progress(deploy.install) is None
    assert json.loads((tmp_path / "leases.json").read_text(encoding="utf-8")) == {}


def test_a_refused_deploy_keeps_the_marker_of_an_earlier_broken_one(deploy, tmp_path):
    gate.write_marker(deploy.install, "the broken one")
    before = _files(deploy.install)
    assert deploy("--verdict", str(tmp_path / "no-such-verdict.json")) != 0
    assert _files(deploy.install) == before


def test_a_deploy_that_stops_after_its_first_write_leaves_the_marker(deploy, monkeypatch):
    def broken(*a):
        begin()
        dp.fail("the copy broke")
    monkeypatch.setattr(dp, "run_deploy", broken)
    assert deploy() != 0 and "deploy_payload" in gate.in_progress(deploy.install)


def test_the_marker_is_gone_before_the_folder_is_free(deploy, monkeypatch):
    """Else the next holder of the folder stamps the install with the marker and sees it vanish: a false VOID."""
    seen, release = [], dp.release_folder_lease
    monkeypatch.setattr(dp, "run_deploy", lambda *a: (begin(), seen.append(gate.in_progress(deploy.install) is not None)))
    monkeypatch.setattr(dp, "release_folder_lease", lambda target: (seen.append(gate.in_progress(target)), release(target)))
    assert deploy("--no-pack") == 0
    assert seen == [True, None]


def _payload(tmp_path, files):
    payload, target = tmp_path / "payload", tmp_path / "target"
    (payload / "files").mkdir(parents=True)
    target.mkdir()
    with (payload / ".deployed_manifest.csv").open("w", newline="", encoding="utf-8") as f:
        writer = csv.writer(f)
        writer.writerow(["manifest_version", "v1"])
        writer.writerow(["relpath", "sha256", "bytes"])
        for rel, data in files.items():
            writer.writerow([rel, hashlib.sha256(data).hexdigest(), len(data)])
    return payload, target


@pytest.mark.parametrize("fault", ["drifted file", "wrong build"])
def test_a_refused_payload_copies_nothing(tmp_path, monkeypatch, fault):
    payload, target = _payload(tmp_path, {"a.dat": b"new", "b.dat": b"kept", "mc2.exe": b"exe"})
    (payload / "files" / "a.dat").write_bytes(b"new")
    for rel, data in {"a.dat": b"old", "b.dat": b"xxxx" if fault == "drifted file" else b"kept", "mc2.exe": b"exe"}.items():
        (target / rel).write_bytes(data)
    monkeypatch.setattr(exe_fingerprint, "extract", lambda p: {"present": True, "sha": "0" * 40})
    monkeypatch.setattr(exe_fingerprint, "build_current", lambda *a: fault != "wrong build")
    monkeypatch.setattr(dp, "_MARKER_DUE", [(str(target), "x")], raising=False)
    before = _files(target)
    with pytest.raises(SystemExit):
        dp.deploy_from_payload(payload, target, tmp_path, "0" * 40)
    assert _files(target) == before


@pytest.fixture()
def reader(tmp_path):
    """A process that reads the file, as a smoke run's check does: reader(seconds) opens it and lets go after that time."""
    path, timers = tmp_path / "read.dat", []
    path.write_bytes(b"old")

    def hold(seconds):
        handle = open(path, "rb")
        timers.append(threading.Timer(seconds, handle.close))
        timers[-1].start()
        return path
    yield hold
    for timer in timers:
        timer.join()


@pytest.mark.skipif(os.name != "nt", reason="only Windows refuses to replace an open file")
def test_a_reader_of_a_moment_does_not_break_a_deploy(tmp_path, reader):
    new = tmp_path / "new.dat"
    new.write_bytes(b"new")
    path = reader(0.6)
    assert not dp.is_file_locked_windows(str(path))
    path = reader(0.6)
    dp.replace_file(str(new), str(path))
    assert path.read_bytes() == b"new" and not new.exists()


@pytest.mark.skipif(os.name != "nt", reason="only Windows refuses to replace an open file")
def test_a_file_that_stays_open_still_ends_the_deploy(tmp_path, reader, monkeypatch):
    monkeypatch.setattr(dp, "HELD_RETRY_S", 0.2, raising=False)
    new = tmp_path / "new.dat"
    new.write_bytes(b"new")
    path = reader(3)
    assert dp.is_file_locked_windows(str(path))
    with pytest.raises(PermissionError):
        dp.replace_file(str(new), str(path))
    assert path.read_bytes() == b"old"


def test_only_a_deploy_holding_the_folder_counts_as_a_writer(tmp_path, monkeypatch):
    monkeypatch.setattr(lease, "LEASE_REGISTRY_PATH", tmp_path / "leases.json")
    dp.take_folder_lease(str(tmp_path), 0)
    assert not lease.held_by_deploy(str(tmp_path))                 # our own
    monkeypatch.setattr(lease, "_ours", lambda entry: False)
    assert lease.held_by_deploy(str(tmp_path))
    monkeypatch.undo()
    monkeypatch.setattr(lease, "LEASE_REGISTRY_PATH", tmp_path / "other.json")
    lease.acquire_lease(str(tmp_path), "mc2_01")
    monkeypatch.setattr(lease, "_ours", lambda entry: False)
    assert lease.held_by_other(str(tmp_path)) and not lease.held_by_deploy(str(tmp_path))
