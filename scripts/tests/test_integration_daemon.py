"""Local Git fixture for the CLI. No network, build, deploy or push."""
import os
import subprocess
import sys
from pathlib import Path
from unittest.mock import Mock

import pytest

TOOLS = Path(__file__).resolve().parents[2] / "tools"
sys.path.insert(0, str(TOOLS))
import integration_daemon as daemon
from integration_journal import lease, read, write


def git(repo, *args):
    return subprocess.check_output(["git", "-C", repo, *args], text=True).strip()


@pytest.fixture
def fixture(tmp_path):
    repo = tmp_path / "repo"
    repo.mkdir()
    git(repo, "init", "-q", "-b", "lane")
    git(repo, "config", "user.name", "fixture")
    git(repo, "config", "user.email", "fixture@example.invalid")
    git(repo, "config", "commit.gpgsign", "false")
    (repo / "file").write_text("base")
    git(repo, "add", "file")
    git(repo, "commit", "-qm", "base")
    git(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    (repo / "file").write_text("reviewed")
    git(repo, "commit", "-qam", "reviewed")
    return repo, dict(item="fixture", worktree=str(repo), kind="CODE",
                      branch="lane", reviewed=git(repo, "rev-parse", "HEAD"))


def submit(state, row):
    write(state / "integration-queue.json", [row])
    write(state / "reviews/fixture.json", dict(row, verdict="PASS", evidence=[str(Path(row["worktree"]) / "file")]))


def history(folder):
    return [read(path)["state"] for path in sorted(folder.glob("events/*/*.json"))]


def test_cli(fixture, tmp_path):
    repo, row = fixture
    submit(tmp_path, row)
    trace = tmp_path / "trace"
    subprocess.run([sys.executable, TOOLS / "integration_daemon.py", "--dry-run", "--once",
                    "--state", tmp_path], cwd=repo, check=True, env=dict(os.environ, GIT_TRACE=trace.as_posix()))
    assert "git push" not in trace.read_text()
    assert history(tmp_path / "integration-dry") == [
        "CLAIMED", "REVIEW_RECEIPT_VALID", "REBASED", "GATING", "GATED"]
    assert not (tmp_path / "integration").exists()
    assert git(repo, "rev-parse", "lane") == row["reviewed"]


@pytest.mark.parametrize("outcome", ["STALE_REVIEW", "AWAIT_OWNER", "CONFLICT", "ALREADY_LANDED"])
def test_alternates(fixture, tmp_path, outcome, monkeypatch):
    repo, row = fixture
    folder = tmp_path / "dry"
    monkeypatch.setattr(daemon, "push", lambda *a: pytest.fail("dry push"))
    if outcome == "STALE_REVIEW":
        git(repo, "commit", "--allow-empty", "-qm", "later")
    if outcome == "AWAIT_OWNER":
        row["kind"] = "LOOK"
    if outcome == "ALREADY_LANDED":
        git(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
    if outcome == "CONFLICT":
        git(repo, "switch", "-qc", "other", "HEAD~")
        (repo / "file").write_text("other")
        git(repo, "commit", "-qam", "conflicting")
        git(repo, "update-ref", "refs/remotes/origin/main", "HEAD")
        git(repo, "switch", "-q", "lane")
    submit(tmp_path, row)
    daemon.cycle(repo, tmp_path, folder, tmp_path / "slot", True)
    assert history(folder)[-1] == outcome
    assert (folder / "escalations").exists() == (outcome in daemon.queue.BLOCKED)


def test_lock(tmp_path):
    with lease(tmp_path):
        with pytest.raises(OSError):
            with lease(tmp_path):
                pytest.fail("second writer")


@pytest.mark.parametrize("scenario", ["deliver", "push_crash", "red", "moved", "retry", "changed"])
def test_live_machine(tmp_path, monkeypatch, scenario):
    row = dict(item="x", reviewed="a" * 40, worktree=str(tmp_path), branch="lane", kind="CODE")
    submit(tmp_path, row)
    folder = tmp_path / "live"
    base, candidate = "b" * 40, "c" * 40
    remote = [base]
    records = {base: {"status": "PASS"}}
    review = Mock(return_value=["evidence"])
    monkeypatch.setattr(daemon, "reviewed", review)
    monkeypatch.setattr(daemon, "current", lambda *args: remote[0])
    monkeypatch.setattr(daemon.alarm, "load", lambda: records)
    monkeypatch.setattr(daemon.alarm, "record", lambda sha, status, note: records.update({sha: {"status": status}}))
    monkeypatch.setattr(daemon.alarm, "guard", lambda *args, **kw: [])
    monkeypatch.setattr(daemon.lane_merge, "git_out", lambda *args: "")
    monkeypatch.setattr(daemon.lane_merge, "prepare_candidate", lambda *args: candidate)
    monkeypatch.setattr(daemon.receipts, "rev", lambda *args: candidate)
    monkeypatch.setattr(daemon.receipts, "missing_on_main", lambda *args: ["patch"])
    monkeypatch.setattr(daemon, "verify_patches", lambda *args: None)
    monkeypatch.setattr(daemon.checks, "validate", lambda *args: None)
    gate = Mock(return_value="digest")
    monkeypatch.setattr(daemon.checks, "gate", gate)
    if scenario == "red":
        gate.side_effect = daemon.checks.Red("regression")
    if scenario == "moved":
        gate.side_effect = ["digest", "fresh"]
        monkeypatch.setattr(daemon, "current", Mock(side_effect=[base, "d" * 40, base, base, candidate,
                                                                candidate, candidate, candidate, candidate]))
    if scenario == "retry":
        gate.side_effect = [OSError("infra"), "digest"]
    if scenario == "changed":
        review.side_effect = [["proof"], ["proof"], []]

    def send(*args):
        remote[0] = candidate
        if scenario == "push_crash":
            raise KeyboardInterrupt

    push = Mock(side_effect=send)
    monkeypatch.setattr(daemon, "push", push)
    monkeypatch.setattr(daemon.delivery, "safe", Mock(side_effect=[False, True, True]))
    deploy = Mock(return_value="exe")
    monkeypatch.setattr(daemon.delivery, "deploy", deploy)
    monkeypatch.setattr(daemon.delivery, "smoke", Mock())

    def once():
        return daemon.cycle(tmp_path, tmp_path, folder, tmp_path, False)

    if scenario == "push_crash":
        with pytest.raises(KeyboardInterrupt):
            once()
        assert history(folder)[-1] == "GATED"
    if scenario in ("retry", "moved"):
        once()
        assert history(folder)[-1] == ("INFRA_RETRY" if scenario == "retry" else "MAIN_MOVED")
    if scenario in ("red", "changed"):
        assert once() == 1
        assert history(folder)[-1] == ("GATE_RED" if scenario == "red" else "STALE_REVIEW")
        assert list((folder / "escalations").glob("*.json"))
        push.assert_not_called()
        return
    once()
    assert history(folder)[-1] == "DEPLOY_DEFERRED"
    once()
    assert history(folder)[-6:] == ["PUSHED", "REMOTE_VERIFIED", "MAIN_VERIFIED",
                                    "DEPLOY_DEFERRED", "DEPLOYED", "DELIVERED"]
    push.assert_called_once()
    deploy.assert_called_once()
    assert records[candidate]["status"] == "PASS"


def test_gate_binding(tmp_path):
    gate = daemon.checks
    rows = ["contracts", "deploy", "mission-load", "harnesses", "tier1"]
    verdict = dict(head="tip", base="base", full=True, complete=True, written=2, required=rows, promoted=[],
                   skipped={}, not_run=[], failed=[], cleanup_errors=[], crashes=[], verdict="PASS",
                   executed={name: {"status": "PASS"} for name in rows})
    for change in ({}, {"head": "other"}, {"base": "other"}, {"full": False}, {"written": 0},
                   {"promoted": ["saveload"]}, {"executed": {}}, {"not_run": ["deploy"]}, {"verdict": "INFRA"}):
        write(tmp_path / "gate-verdict.json", {**verdict, **change})
        for name in ("finish.log", "pc.log"):
            write(tmp_path / name, "ok")
        write(tmp_path / "receipt.json", dict(started=1, candidate="tip", base="base",
              files={p: gate.digest(tmp_path / p) for p in ("finish.log", "pc.log", "gate-verdict.json")}))
        seal = gate.digest(tmp_path / "receipt.json")
        if not change:
            gate.validate(tmp_path, "tip", "base", seal)
            write(tmp_path / "pc.log", "tampered")
        with pytest.raises(gate.Red):
            gate.validate(tmp_path, "tip", "base", seal)

def test_missing_or_wrong_review(fixture, tmp_path):
    repo, row = fixture
    assert not daemon.reviewed(repo, tmp_path, row)
    submit(tmp_path, row)
    assert daemon.reviewed(repo, tmp_path, row)
    for change in ({"kind": "LOOK"}, {"verdict": "FAIL"}, {"evidence": []}, {"reviewed": "f" * 40}):
        receipt = dict(row, verdict="PASS", evidence=[str(repo / "file")])
        write(tmp_path / "reviews/fixture.json", {**receipt, **change})
        assert not daemon.reviewed(repo, tmp_path, row)


def test_resume_installed_manifest(tmp_path, monkeypatch):
    target = tmp_path / "game"
    target.mkdir()
    monkeypatch.setattr(daemon.delivery, "TARGET", target)
    monkeypatch.setattr(daemon.delivery, "run", lambda *args: pytest.fail("duplicate publish"))
    exe = target / "mc2.exe"
    exe.write_bytes(b"fixture")
    sha = daemon.checks.digest(exe)
    write(target / ".deployed_manifest.csv",
          f"manifest_version,1\nrelpath,sha256,src_commit\nmc2.exe,{sha},candidate\n")
    assert daemon.delivery.deploy(tmp_path, tmp_path, "candidate") == sha
    exe.write_bytes(b"changed")
    assert daemon.delivery.installed("candidate") is None


def test_age_uses_ref_arrival(monkeypatch, tmp_path):
    monkeypatch.setattr(daemon.alarm, "git", lambda *args: (0, "tip origin/main@{1000}"))
    path = str(tmp_path / "record")
    assert daemon.alarm.observed_at(tmp_path, "tip", path) == 1000
    monkeypatch.setattr(daemon.alarm, "git", lambda *args: (0, ""))
    first = daemon.alarm.observed_at(tmp_path, "other", path)
    assert daemon.alarm.observed_at(tmp_path, "other", path) == first


def test_live_authority(tmp_path, monkeypatch):
    send = Mock()
    monkeypatch.setattr(daemon.lane_merge, "git_out", send)
    with pytest.raises(FileNotFoundError):
        daemon.push(tmp_path, tmp_path, "tip")
    send.assert_not_called()
    write(tmp_path / "integration-authority.json", daemon.AUTHORITY)
    daemon.push(tmp_path, tmp_path, "tip")
    send.assert_called_once_with(tmp_path, "push", "origin", "tip:refs/heads/main")
