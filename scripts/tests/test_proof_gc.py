"""proof_gc + symbol/crash disk fixes (DISK-G-RCA-1211 fixes 2 and 4). Fake dirs only: nothing here touches G:."""
from __future__ import annotations

import os
import sys
import time
from contextlib import contextmanager
from pathlib import Path

import pytest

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


@contextmanager
def unlistable(folder: Path):
    """The folder really cannot be listed while the block runs: an unshared handle on Windows (an ACL does not stop a process with the
    backup privilege, which Git Bash turns on), mode 0 elsewhere."""
    if os.name == "nt":
        import _winapi
        backup_semantics = 0x02000000   # needed to open a folder
        handle = _winapi.CreateFile(str(folder), _winapi.GENERIC_READ, 0, 0, _winapi.OPEN_EXISTING, backup_semantics, 0)
    else:
        folder.chmod(0)
    try:
        if os.name != "nt" and os.geteuid() == 0:
            pytest.skip("root lists every folder")
        with pytest.raises(PermissionError):
            os.listdir(folder)
        yield
    finally:
        if os.name == "nt":
            _winapi.CloseHandle(handle)
        else:
            folder.chmod(0o700)


def tree(root: Path):
    return sorted(str(p) for p in root.rglob("*"))


def run_main(monkeypatch, root, ops, *flags):
    """main() as the daily run calls it, at the clock the files of world() are dated by."""
    monkeypatch.setattr(proof_gc.time, "time", lambda: NOW)
    return proof_gc.main([*flags, "--root", str(root), "--ops", str(ops), "--days", "7"])


def assert_blocked(monkeypatch, capsys, root, ops, named):
    before = tree(root)
    assert run_main(monkeypatch, root, ops, "--apply") == 2
    out = capsys.readouterr().out
    assert tree(root) == before
    assert "BLOCKED" in out and named in out
    assert run_main(monkeypatch, root, ops) == 0   # the dry run goes on and says the same
    assert named in capsys.readouterr().out
    assert tree(root) == before


def test_readable_citations_let_main_delete(tmp_path, monkeypatch, capsys):
    """The control of every test below: with the same files and clock the run does delete."""
    root, ops = world(tmp_path)
    assert run_main(monkeypatch, root, ops, "--apply") == 0
    assert not (root / "old-lane/a.png").exists() and not (root / "box/job1/.final.part").exists()
    assert (root / "cited-lane/a.png").exists()
    assert "BLOCKED" not in capsys.readouterr().out


def test_missing_ledger_stops_the_deletes_and_names_the_file(tmp_path, monkeypatch, capsys):
    root, ops = world(tmp_path)
    (ops / "owner-directives.md").unlink()
    assert_blocked(monkeypatch, capsys, root, ops, "owner-directives.md")


def test_empty_ledger_stops_the_deletes(tmp_path, monkeypatch, capsys):
    root, ops = world(tmp_path)
    (ops / "owner-directives.md").write_text("\n")   # cut off by a full disk or a crashed writer
    assert_blocked(monkeypatch, capsys, root, ops, "owner-directives.md")


def test_unreadable_plan_stops_the_deletes(tmp_path, monkeypatch, capsys):
    root, ops = world(tmp_path)
    (ops / "plans/p.md").write_text("plan")
    real = Path.read_text
    def read_text(self, *a, **k):
        if self.name == "p.md":
            raise PermissionError("locked")
        return real(self, *a, **k)
    monkeypatch.setattr(Path, "read_text", read_text)
    assert_blocked(monkeypatch, capsys, root, ops, "p.md")


@pytest.mark.parametrize("folder", ["plans/private", "plans", "."])
def test_a_citation_folder_that_cannot_be_listed_stops_the_deletes(tmp_path, monkeypatch, capsys, folder):
    root, ops = world(tmp_path)
    (ops / "plans/private").mkdir()
    (ops / "plans/private/p.md").write_text("E:/mc2-live/proofs/old-lane/a.png is the proof\n")
    with unlistable(ops / folder):
        assert_blocked(monkeypatch, capsys, root, ops, str(ops / folder))


def test_missing_plans_folder_stops_the_deletes(tmp_path, monkeypatch, capsys):
    root, ops = world(tmp_path)
    (ops / "plans").rmdir()
    assert_blocked(monkeypatch, capsys, root, ops, str(ops / "plans"))


def test_a_linked_folder_below_plans_stops_the_deletes(tmp_path, monkeypatch, capsys):
    root, ops = world(tmp_path)
    mk(tmp_path / "elsewhere/p.md", 10)   # its citations are not read: the walk does not enter links
    link = ops / "plans/linked"
    if os.name == "nt":
        import _winapi
        _winapi.CreateJunction(str(tmp_path / "elsewhere"), str(link))
    else:
        link.symlink_to(tmp_path / "elsewhere", target_is_directory=True)
    assert_blocked(monkeypatch, capsys, root, ops, str(link))


@pytest.fixture
def unclassifiable(monkeypatch):
    """unclassifiable(path): the type of that entry cannot be read, as for a directory link into a folder that may not be opened. Its name is
    still listed. DirEntry.is_dir then raises, and os.walk files the entry under the files and never calls its onerror."""
    denied = set()
    real_scandir = os.scandir

    class Entry:
        def __init__(self, entry):
            self.name, self.path, self._entry = entry.name, entry.path, entry

        def __getattr__(self, attribute):   # is_dir, is_file, stat, ...
            if self.path in denied:
                def deny(*a, **k):
                    raise PermissionError(13, "denied", self.path)
                return deny
            return getattr(self._entry, attribute)

    @contextmanager
    def scandir(path="."):
        with real_scandir(path) as listing:
            yield (Entry(e) for e in list(listing))

    monkeypatch.setattr(os, "scandir", scandir)
    for name in ("stat", "lstat"):
        def look(path, *a, _real=getattr(os, name), **k):
            if str(path) in denied:
                raise PermissionError(13, "denied", str(path))
            return _real(path, *a, **k)
        monkeypatch.setattr(os, name, look)
    return lambda path: denied.add(str(path))


@pytest.mark.parametrize("where", ["plans/private", "plans/a/b/private", "Look-decisions/private", "Look-decisions", "STATUS-x.md"])
def test_a_citation_entry_whose_type_cannot_be_read_stops_the_deletes(tmp_path, monkeypatch, capsys, unclassifiable, where):
    root, ops = world(tmp_path)
    entry = ops / where
    mk(entry / "p.md", 10)
    unclassifiable(entry)
    assert_blocked(monkeypatch, capsys, root, ops, str(entry))


@pytest.mark.parametrize("where", ["plans/linked", "plans/a/linked", "Look-decisions/linked", "Look-decisions"])
def test_a_link_that_leads_nowhere_stops_the_deletes(tmp_path, monkeypatch, capsys, where):
    root, ops = world(tmp_path)
    link = ops / where
    link.parent.mkdir(parents=True, exist_ok=True)
    try:
        link.symlink_to(tmp_path / "gone", target_is_directory=True)
    except OSError:
        pytest.skip("this account may not make symlinks")
    assert_blocked(monkeypatch, capsys, root, ops, str(link))


def test_a_link_to_a_citation_file_is_read(tmp_path):
    root, ops = world(tmp_path)
    (tmp_path / "elsewhere.md").write_text("E:/mc2-live/proofs/old-lane/a.png")
    try:
        (ops / "plans/p.md").symlink_to(tmp_path / "elsewhere.md")
    except OSError:
        pytest.skip("this account may not make symlinks")
    unreadable = []
    assert "old-lane/a.png" in proof_gc.cited_paths(ops, unreadable) and unreadable == []


@pytest.mark.parametrize("where", ["old-lane", "box/job1", "box"])
def test_a_proof_unit_whose_type_cannot_be_read_stops_the_deletes(tmp_path, monkeypatch, capsys, unclassifiable, where):
    root, ops = world(tmp_path)
    unclassifiable(root / where)
    assert_blocked(monkeypatch, capsys, root, ops, where.split("/")[-1])


def test_an_entry_in_a_unit_whose_type_cannot_be_read_keeps_the_whole_unit(tmp_path, monkeypatch, capsys, unclassifiable):
    root, ops = world(tmp_path)
    mk(root / "old-lane/.final.part", 5000, 10)
    mk(root / "old-lane/private/KEEP", 1, 10)
    unclassifiable(root / "old-lane/private")
    assert run_main(monkeypatch, root, ops, "--apply") == 0
    assert "unreadable=1" in capsys.readouterr().out
    assert all((root / "old-lane" / n).exists() for n in ("a.png", "b.tga", ".final.part"))
    assert not (root / "box/job1/.final.part").exists()                                # the other units are swept


def test_a_linked_proof_unit_is_never_followed(tmp_path):
    """A link leads out of the proofs root, where nothing may be deleted."""
    root, ops = world(tmp_path)
    mk(tmp_path / "elsewhere/a.png", 100, 20)
    links = [root / "linked-lane", root / "box/linked-job", root / "old-lane/linked"]
    for link in links:
        if os.name == "nt":
            import _winapi
            _winapi.CreateJunction(str(tmp_path / "elsewhere"), str(link))
        else:
            link.symlink_to(tmp_path / "elsewhere", target_is_directory=True)
    proof_gc.sweep(root, ops, days=-1e9, apply=True, now=NOW)     # every file counts as old, also the new links
    assert (tmp_path / "elsewhere/a.png").exists() and all(os.path.lexists(link) for link in links)
    assert not (root / "old-lane/a.png").exists()


def test_citations_in_a_look_decision_folder_and_in_nested_plans_count(tmp_path):
    root, ops = world(tmp_path)
    mk(root / "nested-lane/a.png", 10, 20)
    (ops / "plans/a/b").mkdir(parents=True)
    (ops / "plans/a/b/p.TXT").write_text("E:/mc2-live/proofs/nested-lane/a.png")
    (ops / "Look-decisions").mkdir()
    (ops / "Look-decisions/trees.md").write_text("E:/mc2-live/proofs/old-lane/a.png")
    unreadable = []
    assert {"nested-lane/a.png", "old-lane/a.png", "cited-lane/a.png"} <= proof_gc.cited_paths(ops, unreadable)
    assert unreadable == []


def test_a_proof_folder_that_cannot_be_listed_keeps_its_unit(tmp_path, monkeypatch, capsys):
    root, ops = world(tmp_path)
    mk(root / "old-lane/private/KEEP", 1, 10)
    with unlistable(root / "old-lane/private"):
        assert run_main(monkeypatch, root, ops, "--apply") == 0
        assert "unreadable=1" in capsys.readouterr().out
    assert (root / "old-lane/a.png").exists() and (root / "old-lane/b.tga").exists()   # its KEEP marker could not be seen
    assert not (root / "box/job1/.final.part").exists()                                # the other units are swept


@pytest.mark.parametrize("folder", [".", "box"])
def test_a_proofs_root_or_container_that_cannot_be_listed_is_an_error_in_the_report(tmp_path, monkeypatch, capsys, folder):
    root, ops = world(tmp_path)
    with unlistable(root / folder):
        assert run_main(monkeypatch, root, ops) == 0
    assert "errors=1" in capsys.readouterr().out


def test_the_next_daily_run_reports_that_the_last_one_was_blocked(tmp_path, monkeypatch):
    """The daily run is detached and has no output of its own: a stop nobody sees fills the disk."""
    root, ops = world(tmp_path)
    (ops / "owner-directives.md").unlink()
    state = tmp_path / "state"
    monkeypatch.setattr(proof_gc.time, "time", lambda: NOW)

    def spawn(argv):
        proof_gc.main([*argv[2:argv.index("--symbols")], "--root", str(root), "--ops", str(ops)])
    assert "BLOCKED" not in proof_gc.proof_gc_launch(state, now=NOW, spawn=spawn)
    line = proof_gc.proof_gc_launch(state, now=NOW + DAY + 1, spawn=spawn)
    assert "BLOCKED" in line and "owner-directives.md" in line and "\n" not in line
    (ops / "owner-directives.md").write_text("back")
    proof_gc.proof_gc_launch(state, now=NOW + 2 * DAY + 2, spawn=spawn)
    assert "BLOCKED" not in proof_gc.proof_gc_launch(state, now=NOW + 3 * DAY + 3, spawn=spawn)
