"""run_tidy_headers: the typedef check filter, the per-header bisect, and the lane exclusion (no clang-tidy, no ninja)."""
import os
import subprocess
import sys

import pytest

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


def _tidy_tree(tmp_path, monkeypatch):
    pytest.importorskip("yaml", reason="PyYAML is needed to read clang-tidy's exported fix-its")
    import types
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    (tmp_path / "a.h").write_bytes(b"int* p = NULL;\r\n")
    for n, name in enumerate(("one.cpp", "two.cpp", "three.cpp"), 1):
        (tmp_path / name).write_bytes(b"x" * n)
    t2s = {"o1": "one.cpp", "o1b": "one.cpp", "o2": "two.cpp", "o3": "three.cpp"}
    return lambda: rth.propose("a.h", b"int* p = NULL;\r\n", types.SimpleNamespace(rewrite=None, tree="build"), "clang-tidy",
                               {"a.h": set(t2s)}, t2s)


def _export(cmd, text):
    out = next(c for c in cmd if c.startswith("--export-fixes=")).split("=", 1)[1]
    with open(out, "w", encoding="utf-8") as fh:
        fh.write(text)


def _diag(name="modernize-use-nullptr", text="nullptr", level="Warning", offset=9, length=4):
    return ("  - DiagnosticName: %s\n    DiagnosticMessage:\n      Replacements:\n        - FilePath: '.\\a.h'\n"
            "          Offset: %d\n          Length: %d\n          ReplacementText: %s\n    Level: %s\n    BuildDirectory: '{root}'\n"
            % (name, offset, length, text, level))


def _fixes(*diags):
    return "---\nMainSourceFile: 'x'\nDiagnostics:\n" + "".join(diags or (_diag(),)) + "...\n"


FIXES = _fixes()


def _clang_tidy(tmp_path, monkeypatch, exports, ran=None):
    """Fake clang-tidy: TU name -> (exit code, export text); a TU not listed exports nothing."""
    def tidy(cmd, **_k):
        assert "--fix" not in cmd
        tu = next(c for c in cmd if c.endswith(".cpp"))
        if ran is not None:
            ran.append(tu)
        rc, text = exports.get(tu, (0, None))
        if text is not None:
            _export(cmd, text.format(root=str(tmp_path)))
        return subprocess.CompletedProcess(cmd, rc, "", "")
    monkeypatch.setattr(rth.subprocess, "run", tidy)


def test_propose_writes_no_file_and_stops_at_the_first_tu_that_rewrites(tmp_path, monkeypatch):
    run = _tidy_tree(tmp_path, monkeypatch)
    ran = []
    _clang_tidy(tmp_path, monkeypatch, {"two.cpp": (0, FIXES)}, ran)
    assert run() == b"int* p = nullptr;\r\n" and ran == ["one.cpp", "two.cpp"]
    assert (tmp_path / "a.h").read_bytes() == b"int* p = NULL;\r\n"
    assert [(tmp_path / n).read_bytes() for n in ("one.cpp", "two.cpp", "three.cpp")] == [b"x", b"xx", b"xxx"]


def test_a_tu_that_does_not_compile_gives_no_fix_its(tmp_path, monkeypatch):
    run = _tidy_tree(tmp_path, monkeypatch)
    recovery = _diag("clang-diagnostic-error", "NULLX", "Error")            # clang's own "did you mean" fix-it of the broken parse
    _clang_tidy(tmp_path, monkeypatch, {"one.cpp": (1, _fixes(_diag(text="0"), recovery)), "two.cpp": (0, FIXES)})
    assert run() == b"int* p = nullptr;\r\n"                                 # one.cpp is skipped whole, as --fix would
    _clang_tidy(tmp_path, monkeypatch, {"one.cpp": (1, _fixes(_diag(text="0"))), "two.cpp": (1, _fixes(_diag(), recovery))})
    assert run() == b"int* p = NULL;\r\n"                                    # no includer compiles: no rewrite


def test_only_the_safe_checks_and_whole_utf8_text_are_applied(tmp_path, monkeypatch):
    run = _tidy_tree(tmp_path, monkeypatch)
    _clang_tidy(tmp_path, monkeypatch, {"one.cpp": (0, _fixes(_diag("clang-diagnostic-unused-value", "X"), _diag(text='"nul\ufffd"')))})
    assert run() == b"int* p = NULL;\r\n"   # a warning outside the checks, and text clang could not copy (a cp1252 byte), are left out


def test_fixes_keep_text_that_yaml_would_read_as_another_type_and_drop_a_conflicting_diagnostic_whole():
    text = b"abcdef"
    # the second diagnostic overlaps the first at 0: both its replacements go, as --fix drops it
    assert rth.apply_fixes(text, [((0, 1, b"0"),), ((0, 2, b"X"), (5, 1, b"Y")), ((3, 0, b"true"),)]) == b"0bctruedef"


def _git(repo, *a):
    return console_child.run_console(subprocess.run, ["git", "-C", str(repo), "-c", "user.name=t", "-c", "user.email=t@t", *a], check=True, capture_output=True)


def _snapshot(repo):
    """Every byte of the person's tree except .git, the index and the refs."""
    files = {}
    for dp, dn, fn in os.walk(repo):
        dn[:] = [d for d in dn if d != ".git"]
        for f in fn:
            files[os.path.join(dp, f)] = open(os.path.join(dp, f), "rb").read()
    return files, (repo / ".git" / "index").read_bytes(), [l for l in _git(repo, "for-each-ref").stdout.splitlines() if b"refs/heads/tidy/" not in l]


class _Edits(_FakeProof):
    """The real apply/solve; only the builds are faked. `mode` says what the proof does."""

    mode = "keep"

    def baseline(self):
        return 2 if self.mode == "base-fails" else 0

    def find_noisy(self, bad):
        return set()

    def bad_objects(self):
        if self.mode == "exit":
            raise SystemExit("stopped in the build")
        if self.mode == "ctrl-c":
            raise KeyboardInterrupt
        return {"o1"} if self.mode == "reject" else set()


@pytest.fixture
def person(tmp_path, monkeypatch):
    """The person's repo with uncommitted work in a tracked header, a staged one and an untracked file, and a scratch folder for the run's worktree."""
    repo = tmp_path / "person"
    repo.mkdir()
    for n in ("a.h", "b.h"):
        (repo / n).write_bytes(b"committed\n")
    _git(repo, "init", "-q", "-b", "main")
    _git(repo, "add", "-A")
    _git(repo, "commit", "-qm", "base")
    (repo / "a.h").write_bytes(b"user wip\n")
    (repo / "b.h").write_bytes(b"staged wip\n")
    _git(repo, "add", "b.h")
    (repo / "notes.txt").write_bytes(b"untracked\n")
    monkeypatch.setenv("MC2_TIDY_SCRATCH", str(tmp_path / "scratch"))
    monkeypatch.setattr(rth, "ROOT", str(repo))
    monkeypatch.setattr(rts, "ROOT", str(repo))
    monkeypatch.setattr(rts, "apply_lane_args", lambda a: setattr(a, "lane_excluded_note", None))
    monkeypatch.setattr(rth.tidy_lock, "prepare_tree", lambda wt, tree: os.makedirs(os.path.join(wt, tree), exist_ok=True))
    monkeypatch.setattr(rth, "includer_map", lambda tree: {"a.h": {"o1"}, "b.h": {"o1"}})
    monkeypatch.setattr(rth, "target_to_source", lambda tree: {})
    monkeypatch.setattr(rts, "clang_tidy_exe", lambda: "clang-tidy")
    monkeypatch.setattr(rth, "rewrite_bytes", lambda name, rel, before: before + b"tidy edit\n")
    monkeypatch.setattr(rth, "Proof", _Edits)
    return repo


def _run(person, mode, monkeypatch):
    monkeypatch.setattr(_Edits, "mode", mode)
    return rth.main(["--tree", "build", "--rewrite", "null-tokens", "a.h", "b.h"])


@pytest.mark.parametrize("mode, rc, stops", [("keep", 0, None), ("reject", 1, None), ("base-fails", 2, None), ("exit", None, SystemExit), ("ctrl-c", None, KeyboardInterrupt)])
def test_the_persons_tree_index_and_branches_are_untouched_by_every_kind_of_run(person, monkeypatch, tmp_path, mode, rc, stops):
    before = _snapshot(person)
    if stops:
        with pytest.raises(stops):
            _run(person, mode, monkeypatch)
    else:
        assert _run(person, mode, monkeypatch) == rc
    assert _snapshot(person) == before                                      # 0 changed bytes, 0 changed index entries, 0 moved branches
    branches = _git(person, "branch", "--list", "tidy/*").stdout.decode().split()
    if mode == "keep":
        (new,) = branches
        assert _git(person, "show", new + ":a.h").stdout == b"committed\ntidy edit\n"      # the commit holds the files as committed, not the person's work
        assert _git(person, "rev-list", "--count", "HEAD.." + new).stdout.strip() == b"1"
    else:
        assert branches == []
    assert not (tmp_path / "scratch").exists() or not os.listdir(tmp_path / "scratch")   # the run's worktree is gone
    assert _git(person, "worktree", "list").stdout.decode().count("\n") == 1


def test_the_run_names_the_branch_and_says_the_persons_work_is_not_part_of_it(person, monkeypatch, capsys):
    _run(person, "keep", monkeypatch)
    out = capsys.readouterr().out
    assert "uncommitted work in" in out and "is not part of this run" in out and "result is branch tidy/headers-" in out and "git merge --ff-only" in out


def test_a_run_stopped_with_uncommitted_results_keeps_the_worktree_and_prints_its_path(person, monkeypatch, capsys, tmp_path):
    class Left(_Edits):
        def bad_objects(self):
            raise SystemExit("stop")

        def apply(self, subset):           # the put-back fails too: the worktree then holds an uncommitted edit
            if not subset and self.on_disk["a.h"] == self.edited["a.h"]:
                raise OSError("disk full")
            super().apply(subset)
    monkeypatch.setattr(rth, "Proof", Left)
    with pytest.raises((SystemExit, OSError)):
        rth.main(["--tree", "build", "--rewrite", "null-tokens", "a.h"])
    kept = os.listdir(tmp_path / "scratch")
    assert len(kept) == 1 and str(tmp_path / "scratch" / kept[0]) in capsys.readouterr().out
    assert (person / "a.h").read_bytes() == b"user wip\n"


def test_a_test_that_writes_into_the_persons_tree_all_through_the_run_finds_every_byte_afterwards(person, monkeypatch):
    class Typing(_Edits):
        def bad_objects(self):
            (person / "a.h").write_bytes(b"typed during the build\n")
            return super().bad_objects()
    monkeypatch.setattr(rth, "Proof", Typing)
    assert rth.main(["--tree", "build", "--rewrite", "null-tokens", "a.h", "b.h"]) == 0
    assert (person / "a.h").read_bytes() == b"typed during the build\n" and (person / "notes.txt").read_bytes() == b"untracked\n"


def test_a_tree_that_is_not_a_plain_folder_name_is_refused_before_a_worktree_is_made(person, tmp_path):
    for tree in (str(tmp_path / "person-build"), "../x", "sub/build"):
        with pytest.raises(SystemExit):
            rth.main(["--tree", tree, "--rewrite", "null-tokens", "a.h"])
    assert not (tmp_path / "scratch").exists()


def test_removing_a_run_leaves_every_other_worktree_registration_alone(person, monkeypatch, tmp_path):
    import shutil
    gone = tmp_path / "unmounted"
    _git(person, "worktree", "add", "-q", "-b", "other", str(gone))
    shutil.rmtree(gone)                                     # a worktree on a drive that is not there right now
    _run(person, "keep", monkeypatch)
    assert "unmounted" in _git(person, "worktree", "list").stdout.decode()


def test_a_branch_with_commits_survives_a_worktree_folder_that_is_gone(person, tmp_path):
    with rth.tidy_lock.OwnWorktree(str(person), "x", "HEAD", str(tmp_path / "s")) as own:
        (tmp_path / "s" / os.path.basename(own.path) / "a.h").write_bytes(b"result\n")
        _git(own.path, "commit", "-qam", "result")
        import shutil
        shutil.rmtree(own.path)
    assert own.branch in _git(person, "branch", "--list", "tidy/*").stdout.decode()


def test_a_worktree_whose_status_cannot_be_read_is_kept(person, tmp_path, monkeypatch, capsys):
    real = rth.tidy_lock._git_util.git_out

    def failing(root, *a):
        if a[:1] == ("status",):
            raise rth.tidy_lock._git_util.GitError("status failed")
        return real(root, *a)
    with rth.tidy_lock.OwnWorktree(str(person), "x", "HEAD", str(tmp_path / "s")) as own:
        monkeypatch.setattr(rth.tidy_lock._git_util, "git_out", failing)
    assert os.path.isdir(own.path) and own.path in capsys.readouterr().out


def test_a_worktree_that_cannot_be_made_leaves_the_environment_and_branches_as_they_were(person, tmp_path):
    before = dict(os.environ)
    with pytest.raises(Exception):
        rth.tidy_lock.OwnWorktree(str(person), "x", "no-such-commit", str(tmp_path / "s")).__enter__()
    assert dict(os.environ) == before and _git(person, "branch", "--list", "tidy/*").stdout == b""


def test_the_build_tree_is_made_in_the_worktree_cold_and_by_name_only(tmp_path, monkeypatch):
    seen = []
    monkeypatch.setattr(rth.tidy_lock.console_child, "run_console", lambda run, cmd, **k: seen.append((cmd, k)) or subprocess.CompletedProcess(cmd, 0))
    with pytest.raises(SystemExit):                                 # the fake build makes no build.ninja
        rth.tidy_lock.prepare_tree(str(tmp_path), "build-alltargets")
    (cmd, kw), = seen
    assert kw["cwd"] == str(tmp_path) and kw["env"]["MC2_ALLOW_COLD"] == "1" and cmd[1].endswith("build_all_targets.py")
    with pytest.raises(SystemExit, match="every object built"):     # a tree that is not built whole would leave includers out of the proof
        rth.tidy_lock.prepare_tree(str(tmp_path), "build64-ninja")
    assert len(seen) == 1
    with pytest.raises(SystemExit, match="folder name"):
        rth.tidy_lock.prepare_tree(str(tmp_path), "/elsewhere/build")


def test_every_build_of_the_run_is_allowed_cold_and_the_environment_comes_back(person, tmp_path):
    before = dict(os.environ)
    with rth.tidy_lock.OwnWorktree(str(person), "x", "HEAD", str(tmp_path / "s")):
        assert os.environ["MC2_ALLOW_COLD"] == "1"                   # build_digest's ninja_build.py child inherits it
    assert dict(os.environ) == before


def test_a_build_that_fails_after_writing_build_ninja_is_no_tree(tmp_path, monkeypatch):
    def failing(run, cmd, **k):
        (tmp_path / "build-alltargets").mkdir()
        (tmp_path / "build-alltargets" / "build.ninja").write_text("x")
        return subprocess.CompletedProcess(cmd, 1)
    monkeypatch.setattr(rth.tidy_lock.console_child, "run_console", failing)
    with pytest.raises(SystemExit, match="could not be made"):
        rth.tidy_lock.prepare_tree(str(tmp_path), "build-alltargets")


def test_the_worktree_is_made_byte_for_byte_whatever_autocrlf_the_persons_config_says(person, tmp_path, monkeypatch):
    _git(person, "config", "core.autocrlf", "true")
    before = dict(os.environ)
    (person / "c.h").write_bytes(b"one\ntwo\n")
    _git(person, "add", "c.h")
    _git(person, "commit", "-qm", "lf file")
    with rth.tidy_lock.OwnWorktree(str(person), "x", "HEAD", str(tmp_path / "s")) as own:
        assert open(os.path.join(own.path, "c.h"), "rb").read() == b"one\ntwo\n"
    assert dict(os.environ) == before
