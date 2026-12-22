"""run_tidy_headers: the typedef check filter, the per-header bisect, and the lane exclusion (no clang-tidy, no ninja)."""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run_tidy_headers as rth  # noqa: E402
import run_tidy_safe as rts  # noqa: E402
import sys as _console_sys
from pathlib import Path as _ConsolePath
_console_sys.path.append(str(_ConsolePath(__file__).resolve().parents[2] / "scripts"))
import console_child  # noqa: E402


def test_typedef_aggregate_headers_skip_use_using():
    assert "modernize-use-using" not in rth.checks_for("typedef struct { int a; } T;\n")
    assert "modernize-use-using" not in rth.checks_for("typedef enum E { A } E;\n")
    assert "modernize-use-using" in rth.checks_for("typedef int (*Fn)(int);\n")
    assert "modernize-use-nullptr" in rth.checks_for("typedef struct { int a; } T;\n")


class _FakeProof(rth.Proof):
    """Objects that include a poisoned header fail whenever that header's edit is on disk."""

    poisoned: set = set()

    def bad_objects(self):
        bad = set()
        for h in self.headers:
            if self.on_disk[h] == self.edited[h] and h in self.poisoned:
                bad |= self.includers[h]
        return bad


def test_bisect_keeps_innocents_that_share_an_object_with_a_bad_header(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    includers = {"a.h": {"o1"}, "b.h": {"o2"}, "c.h": {"o2", "o3"}, "d.h": {"o4"}}
    orig = {h: b"old\n" for h in includers}
    edited = {h: b"new\n" for h in includers}
    for h in includers:
        (tmp_path / h).write_bytes(orig[h])
    proof = _FakeProof(str(tmp_path), includers, orig, edited, 1)
    proof.poisoned = {"c.h"}
    kept, rejected = proof.solve()
    assert sorted(kept) == ["a.h", "b.h", "d.h"]
    assert [h for h, _ in rejected] == ["c.h"]
    assert (tmp_path / "c.h").read_bytes() == b"old\n" and (tmp_path / "a.h").read_bytes() == b"new\n"


def test_bisect_with_nothing_wrong_keeps_everything(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    includers = {"a.h": {"o1"}, "b.h": {"o2"}}
    for h in includers:
        (tmp_path / h).write_bytes(b"old\n")
    proof = _FakeProof(str(tmp_path), includers, {h: b"old\n" for h in includers}, {h: b"new\n" for h in includers}, 1)
    kept, rejected = proof.solve()
    assert sorted(kept) == ["a.h", "b.h"] and not rejected


def _git(root, *a):
    console_child.run_console(subprocess.run, ["git", "-C", str(root), "-c", "user.email=t@t", "-c", "user.name=t", *a], check=True, capture_output=True)


def test_lane_changed_files_lists_only_what_the_branch_changed(tmp_path):
    _git(tmp_path, "init", "-q", "-b", "main")
    (tmp_path / "x.cpp").write_text("x\n")
    (tmp_path / "y.cpp").write_text("y\n")
    _git(tmp_path, "add", "-A")
    _git(tmp_path, "commit", "-q", "-m", "init")
    _git(tmp_path, "checkout", "-q", "-b", "lane")
    (tmp_path / "y.cpp").write_text("y2\n")
    (tmp_path / "z.cpp").write_text("z\n")
    _git(tmp_path, "add", "-A")
    _git(tmp_path, "commit", "-q", "-m", "lane work")
    _git(tmp_path, "checkout", "-q", "main")
    assert rts.lane_changed_files("lane", str(tmp_path)) == {"y.cpp", "z.cpp"}


def test_lane_files_are_excluded():
    rts.LANE_FILES.clear()
    rts.LANE_FILES.add("mclib/some_lane_file.cpp")
    try:
        assert rts.is_excluded("mclib/some_lane_file.cpp") and not rts.is_excluded("mclib/other.cpp")
    finally:
        rts.LANE_FILES.clear()


class _NoisyProof(_FakeProof):
    """o_noise differs on every compile whenever a header it includes is edited; find_noisy is the only thing that can clear it."""

    def bad_objects(self):
        edited = any(self.on_disk[h] == self.edited[h] for h in self.headers)
        return ({"o_noise"} if edited else set()) - self.noisy

    def find_noisy(self, bad):
        return {o for o in bad if o == "o_noise"}


def test_a_nondeterministic_object_does_not_revert_the_headers_it_includes(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    includers = {"a.h": {"o1", "o_noise"}, "b.h": {"o2", "o_noise"}}
    for h in includers:
        (tmp_path / h).write_bytes(b"old\n")
    proof = _NoisyProof(str(tmp_path), includers, {h: b"old\n" for h in includers}, {h: b"new\n" for h in includers}, 1)
    # without the detector both headers would be rejected; o1/o2 are clean, so only o_noise "differs"
    kept, rejected = proof.solve()
    assert sorted(kept) == ["a.h", "b.h"] and not rejected and "o_noise" in proof.noisy


def test_a_full_set_that_passes_is_built_once(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    includers = {"a.h": {"o1"}, "b.h": {"o2"}}
    for h in includers:
        (tmp_path / h).write_bytes(b"old\n")
    proof = _FakeProof(str(tmp_path), includers, {h: b"old\n" for h in includers}, {h: b"new\n" for h in includers}, 1)
    builds = []
    real = proof.bad_objects
    proof.bad_objects = lambda: builds.append(1) or real()
    kept, rejected = proof.solve()
    assert sorted(kept) == ["a.h", "b.h"] and not rejected and len(builds) == 1


def _git(repo, *a):
    subprocess.run(["git", "-C", str(repo), *a], check=True, capture_output=True, **console_child.child_kwargs(redirected=True))  # background-launch: allow test fixture git via console_child.child_kwargs, never the game


def test_guard_tu_keeps_uncommitted_edit_of_a_dirty_driver_tu(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    _git(tmp_path, "init", "-q")
    (tmp_path / "a.cpp").write_bytes(b"committed\n")
    _git(tmp_path, "add", "a.cpp")
    _git(tmp_path, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "x")
    (tmp_path / "a.cpp").write_bytes(b"user wip\n")                       # dirty before the run
    before, mt = b"user wip\n", os.stat(tmp_path / "a.cpp").st_mtime_ns
    rth.guard_tu("a.cpp", before, mt)                                      # tidy changed nothing
    assert (tmp_path / "a.cpp").read_bytes() == b"user wip\n"
    (tmp_path / "a.cpp").write_bytes(b"user wip\ntidy edit\n")             # tidy edited it
    rth.guard_tu("a.cpp", before, mt)
    assert (tmp_path / "a.cpp").read_bytes() == b"user wip\n"
    assert os.stat(tmp_path / "a.cpp").st_mtime_ns == mt


def test_guard_tu_reverts_a_tidy_edit_of_a_clean_tu(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    (tmp_path / "b.cpp").write_bytes(b"clean\n")
    rth.guard_tu("b.cpp", b"clean\n", 1)
    assert (tmp_path / "b.cpp").read_bytes() == b"clean\n"


def test_a_rejected_dirty_named_header_keeps_its_uncommitted_edit(tmp_path, monkeypatch):
    import types
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    monkeypatch.setattr(rts, "ROOT", str(tmp_path))
    _git(tmp_path, "init", "-q")
    (tmp_path / "a.h").write_bytes(b"committed\n")
    _git(tmp_path, "add", "a.h")
    _git(tmp_path, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "x")
    (tmp_path / "a.h").write_bytes(b"user wip\n")
    mt = 1_700_000_000_000_000_000
    os.utime(tmp_path / "a.h", ns=(mt, mt))

    class _Rejecting:
        def __init__(self, *a, **k):
            pass

        def baseline(self):
            return 0

        def solve(self):
            return [], [("a.h", "object differs")]

    def fake_rewrite(_cmd):
        def hook(_argv):
            (tmp_path / "a.h").write_bytes(b"tidy edit\n")
        return hook

    monkeypatch.setattr(rth, "includer_map", lambda tree: {"a.h": {"o1"}})
    monkeypatch.setattr(rth, "target_to_source", lambda tree: {})
    monkeypatch.setattr(rth, "Proof", _Rejecting)
    monkeypatch.setattr(rts, "dirty_files", lambda: {"a.h"})
    monkeypatch.setattr(rts, "clang_tidy_exe", lambda: "clang-tidy")
    monkeypatch.setattr(rts, "rewrite_hook", fake_rewrite)
    args = types.SimpleNamespace(tree="build", headers=["a.h"], done=None, dry_run=False, lane_excluded_note=None,
                                 rewrite="hook", build_jobs=1)
    rc, _ = rth.run_batch(args)
    assert rc == 1
    assert (tmp_path / "a.h").read_bytes() == b"user wip\n"
    assert os.stat(tmp_path / "a.h").st_mtime_ns == mt
