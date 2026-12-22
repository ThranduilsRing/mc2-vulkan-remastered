"""proof_gc + symbol/crash disk fixes (DISK-G-RCA-1211 fixes 2 and 4). Fake dirs only: nothing here touches G:."""
from __future__ import annotations

import os
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "scripts"))
import deploy_payload as dp  # noqa: E402
import lane_slot  # noqa: E402
import proof_gc  # noqa: E402

DAY = 86400
NOW = 1_800_000_000.0


def mk(path: Path, size=10, age_days=0.0):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(b"x" * size)
    t = NOW - age_days * DAY
    os.utime(path, (t, t))
    return path


def world(tmp_path):
    root = tmp_path / "proofs"
    ops = tmp_path / "ops"
    (ops / "plans").mkdir(parents=True)
    # old lane: raw scratch + logs
    mk(root / "old-lane/a.png", 100, 10)
    mk(root / "old-lane/b.tga", 200, 10)
    mk(root / "old-lane/sheet.png", 50, 10)
    mk(root / "old-lane/run.log", 30, 10)
    mk(root / "old-lane/summary.json", 5, 10)
    # young lane
    mk(root / "young/a.png", 1000, 1)
    # KEEP marker
    mk(root / "marked/a.png", 400, 20)
    mk(root / "marked/KEEP", 1, 20)
    # cited
    mk(root / "cited-lane/a.png", 800, 20)
    (ops / "owner-directives.md").write_text("see E:/mc2-live/proofs/cited-lane/a.png for the look\n")
    # box container: dead part and a live part
    mk(root / "box/job1/.final.part", 5000, 3)
    mk(root / "box/job1/final.log", 10, 3)
    mk(root / "box/job2/.final.part", 7000, 0)  # written now: an active download
    return root, ops


def test_dry_run_deletes_nothing_and_reports(tmp_path):
    root, ops = world(tmp_path)
    before = sorted(str(p) for p in root.rglob("*"))
    res = proof_gc.sweep(root, ops, days=7, apply=False, now=NOW)
    assert sorted(str(p) for p in root.rglob("*")) == before
    assert res["part"] == 5000 and res["raw"] == 300
    assert res["kept_cited"] == 1 and res["kept_marker"] == 1
    assert "DRY-RUN" in proof_gc.format_report(res, False)


def test_apply_strips_raw_keeps_logs_sheets_marked_cited_and_live_parts(tmp_path):
    root, ops = world(tmp_path)
    proof_gc.sweep(root, ops, days=7, apply=True, now=NOW)
    assert not (root / "old-lane/a.png").exists() and not (root / "old-lane/b.tga").exists()
    for kept in ("old-lane/sheet.png", "old-lane/run.log", "old-lane/summary.json", "young/a.png", "marked/a.png",
                 "cited-lane/a.png", "box/job1/final.log", "box/job2/.final.part"):
        assert (root / kept).exists(), kept
    assert not (root / "box/job1/.final.part").exists()


def test_cited_path_forms(tmp_path):
    ops = tmp_path / "ops"
    (ops / "plans").mkdir(parents=True)
    (ops / "STATUS-x.md").write_text("`E:\\mc2-live\\proofs\\lane-a\\sub\\f.png`, also E:/mc2-live/proofs/box/job9/ and (mc2-proofs/lane-b).")
    c = proof_gc.cited_paths(ops)
    assert {"lane-a/sub/f.png", "box/job9", "lane-b"} <= c
    assert proof_gc._is_cited("lane-a", c) and proof_gc._is_cited("box/job9", c) and not proof_gc._is_cited("lane-c", c)


def test_launch_hook_is_lease_first_detached_and_never_sweeps_inline(tmp_path, monkeypatch):
    state = tmp_path / "state"
    monkeypatch.setattr(proof_gc, "sweep", lambda *a, **k: (_ for _ in ()).throw(AssertionError("inline sweep")))
    spawned = []

    class P:
        pid = 4242

    def spawn(argv):
        assert (state / "proof-gc.until").exists()   # lease written before the spawn
        spawned.append(argv)
        return P()
    line = proof_gc.proof_gc_launch(state, now=NOW, spawn=spawn)
    assert "detached" in line and "4242" in line and spawned[0][-2:] == ["--apply", "--symbols"]
    assert proof_gc.proof_gc_launch(state, now=NOW + 3600, spawn=spawn) is None and len(spawned) == 1   # lease held
    assert proof_gc.proof_gc_launch(state, now=NOW + DAY + 1, spawn=spawn) and len(spawned) == 2

    def boom(argv):
        raise OSError("no")
    assert "could not start" in proof_gc.proof_gc_launch(tmp_path / "s2", now=NOW, spawn=boom)


def test_dirty_sha_is_not_archived(tmp_path):
    (tmp_path / "mc2.stripped.pdb").write_bytes(b"x")
    assert dp.archive_symbols(str(tmp_path), "mc2.exe", "mc2.pdb", "abc-dirty") is False
    assert not (tmp_path / "symbols").exists()


def test_crash_pdbs_only_with_a_dump():
    assert lane_slot._pdbs_only_with_dump(["a/mc2.pdb", "a/x.exe"]) == ["a/x.exe"]
    assert lane_slot._pdbs_only_with_dump(["a/mc2.pdb", "a/x.dmp"]) == ["a/mc2.pdb", "a/x.dmp"]


def test_copy_part_unlinks_part_on_final_failure(tmp_path, monkeypatch):
    import box_run
    monkeypatch.setattr(box_run.time, "sleep", lambda s: None)
    monkeypatch.setattr(box_run, "run", lambda *a, **k: None)
    (tmp_path / ".final.part").write_bytes(b"abc")
    try:
        box_run.copy_part("job", "final", 999, tmp_path)
    except OSError:
        pass
    else:
        raise AssertionError("expected OSError")
    assert not (tmp_path / ".final.part").exists()


def test_missing_ledger_stops_the_deletes_and_names_the_file(tmp_path, capsys):
    root, ops = world(tmp_path)
    (ops / "owner-directives.md").unlink()
    before = sorted(str(p) for p in root.rglob("*"))
    code = proof_gc.main(["--apply", "--root", str(root), "--ops", str(ops), "--days", "7"])
    assert code != 0
    assert sorted(str(p) for p in root.rglob("*")) == before
    assert "owner-directives.md" in capsys.readouterr().out
    assert proof_gc.main(["--root", str(root), "--ops", str(ops)]) == 0  # the dry run goes on


def test_unreadable_plan_stops_the_deletes(tmp_path, monkeypatch, capsys):
    root, ops = world(tmp_path)
    (ops / "plans/p.md").write_text("plan")
    real = Path.read_text
    def read_text(self, *a, **k):
        if self.name == "p.md":
            raise PermissionError("locked")
        return real(self, *a, **k)
    monkeypatch.setattr(Path, "read_text", read_text)
    before = sorted(str(p) for p in root.rglob("*"))
    assert proof_gc.main(["--apply", "--root", str(root), "--ops", str(ops)]) != 0
    assert sorted(str(p) for p in root.rglob("*")) == before
    assert "p.md" in capsys.readouterr().out
