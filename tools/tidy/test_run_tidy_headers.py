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


def _git(repo, *a):
    subprocess.run(["git", "-C", str(repo), *a], check=True, capture_output=True, **console_child.child_kwargs(redirected=True))  # background-launch: allow test fixture git via console_child.child_kwargs, never the game


MT = 1_700_000_000_000_000_000


class _DirtyProof(_FakeProof):
    """The real apply/solve; only the builds are faked."""

    def baseline(self):
        return 0

    def find_noisy(self, bad):
        return set()


def _run_dirty(tmp_path, monkeypatch, proof, rewrite=None):
    """run_batch on a named header a.h whose committed bytes, uncommitted bytes and rewritten bytes all differ."""
    import types
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    monkeypatch.setattr(rts, "ROOT", str(tmp_path))
    _git(tmp_path, "init", "-q")
    (tmp_path / "a.h").write_bytes(b"committed\n")
    _git(tmp_path, "add", "a.h")
    _git(tmp_path, "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "x")
    (tmp_path / "a.h").write_bytes(b"user wip\n")
    os.utime(tmp_path / "a.h", ns=(MT, MT))

    def tidy_edit(_name, _rel, before):
        return before + b"tidy edit\n"

    monkeypatch.setattr(rth, "includer_map", lambda tree: {"a.h": {"o1"}})
    monkeypatch.setattr(rth, "target_to_source", lambda tree: {})
    monkeypatch.setattr(rth, "Proof", proof)
    monkeypatch.setattr(rts, "dirty_files", lambda: {"a.h"})
    monkeypatch.setattr(rts, "clang_tidy_exe", lambda: "clang-tidy")
    monkeypatch.setattr(rth, "rewrite_bytes", rewrite or tidy_edit)
    args = types.SimpleNamespace(tree="build", headers=["a.h"], done=None, dry_run=False, lane_excluded_note=None,
                                 rewrite="hook", build_jobs=1)
    return rth.run_batch(args)[0]


def test_a_rejected_dirty_named_header_keeps_its_uncommitted_edit(tmp_path, monkeypatch):
    class Rejecting(_DirtyProof):
        poisoned = {"a.h"}
    assert _run_dirty(tmp_path, monkeypatch, Rejecting) == 1
    assert (tmp_path / "a.h").read_bytes() == b"user wip\n"
    assert os.stat(tmp_path / "a.h").st_mtime_ns == MT


def test_a_kept_dirty_header_is_named_as_holding_the_users_edit_too(tmp_path, monkeypatch, capsys):
    assert _run_dirty(tmp_path, monkeypatch, _DirtyProof) == 0
    assert (tmp_path / "a.h").read_bytes() == b"user wip\ntidy edit\n"
    assert "uncommitted before the run: a.h" in capsys.readouterr().out


def test_a_run_stopped_in_the_proof_puts_the_uncommitted_edit_back(tmp_path, monkeypatch):
    class Stopped(_DirtyProof):
        def bad_objects(self):
            assert (tmp_path / "a.h").read_bytes() == b"user wip\ntidy edit\n"
            raise KeyboardInterrupt
    with pytest.raises(KeyboardInterrupt):
        _run_dirty(tmp_path, monkeypatch, Stopped)
    assert (tmp_path / "a.h").read_bytes() == b"user wip\n"
    assert os.stat(tmp_path / "a.h").st_mtime_ns != MT   # an object may hold the unproven text: ninja has to see a newer header


def test_a_save_made_while_the_rewrite_runs_survives_a_stop(tmp_path, monkeypatch):
    def saved_then_stopped(_name, _rel, _before):
        (tmp_path / "a.h").write_bytes(b"saved during the rewrite\n")
        raise KeyboardInterrupt
    with pytest.raises(KeyboardInterrupt):
        _run_dirty(tmp_path, monkeypatch, _DirtyProof, rewrite=saved_then_stopped)
    assert (tmp_path / "a.h").read_bytes() == b"saved during the rewrite\n"


def test_an_edit_made_during_the_proof_is_left_alone(tmp_path, monkeypatch):
    class EditedMeanwhile(_DirtyProof):
        def bad_objects(self):
            (tmp_path / "a.h").write_bytes(b"typed during the build\n")
            return {"o1"}
    with pytest.raises(SystemExit) as stop:
        _run_dirty(tmp_path, monkeypatch, EditedMeanwhile)
    assert "a.h" in str(stop.value)
    assert (tmp_path / "a.h").read_bytes() == b"typed during the build\n"


def test_the_original_bytes_put_back_during_a_build_prove_nothing(tmp_path, monkeypatch):
    class Reloaded(_DirtyProof):
        def bad_objects(self):
            (tmp_path / "a.h").write_bytes(b"user wip\n")   # an editor reloads the file: the compiler reads the old text, same objects
            return set()
    with pytest.raises(SystemExit) as stop:
        _run_dirty(tmp_path, monkeypatch, Reloaded)
    assert "a.h" in str(stop.value)
    assert (tmp_path / "a.h").read_bytes() == b"user wip\n"


def test_a_header_saved_during_the_base_build_stops_before_any_edit(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    (tmp_path / "a.h").write_bytes(b"old\n")

    def build(*_a):
        (tmp_path / "a.h").write_bytes(b"saved during the build\n")
        return 0, []
    monkeypatch.setattr(rts, "ninja_objects_targets", build)
    proof = rth.Proof(str(tmp_path), {"a.h": {"o1"}}, {"a.h": b"old\n"}, {"a.h": b"new\n"}, 1)
    with pytest.raises(SystemExit) as stop:
        proof.baseline()
    assert "a.h" in str(stop.value) and (tmp_path / "a.h").read_bytes() == b"saved during the build\n"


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
    real = rth.subprocess.run

    def saving(cmd, **k):
        (tmp_path / next(c for c in cmd if c.endswith(".cpp"))).write_bytes(b"saved by the user meanwhile")
        return real(cmd, **k)
    monkeypatch.setattr(rth.subprocess, "run", saving)
    assert run() == b"int* p = nullptr;\r\n" and ran == ["one.cpp", "two.cpp"]
    assert (tmp_path / "a.h").read_bytes() == b"int* p = NULL;\r\n"
    assert [(tmp_path / n).read_bytes() for n in ("one.cpp", "two.cpp", "three.cpp")] == [b"saved by the user meanwhile"] * 2 + [b"xxx"]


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


def test_a_driver_saved_while_clang_tidy_runs_keeps_the_save_when_stopped(tmp_path, monkeypatch):
    run = _tidy_tree(tmp_path, monkeypatch)

    def tidy(cmd, **_k):
        (tmp_path / "one.cpp").write_bytes(b"saved by the user meanwhile")
        raise KeyboardInterrupt
    monkeypatch.setattr(rth.subprocess, "run", tidy)
    with pytest.raises(KeyboardInterrupt):
        run()
    assert (tmp_path / "one.cpp").read_bytes() == b"saved by the user meanwhile"


def test_a_header_saved_while_clang_tidy_runs_stops_the_run_and_stays(tmp_path, monkeypatch):
    run = _tidy_tree(tmp_path, monkeypatch)
    _clang_tidy(tmp_path, monkeypatch, {"one.cpp": (0, FIXES)})
    real = rth.subprocess.run

    def saving(cmd, **k):
        (tmp_path / "a.h").write_bytes(b"saved by the user meanwhile")
        return real(cmd, **k)
    monkeypatch.setattr(rth.subprocess, "run", saving)
    with pytest.raises(SystemExit) as stop:
        run()
    assert "a.h" in str(stop.value)
    assert (tmp_path / "a.h").read_bytes() == b"saved by the user meanwhile"


def test_fixes_keep_text_that_yaml_would_read_as_another_type_and_drop_a_conflicting_diagnostic_whole():
    text = b"abcdef"
    # the second diagnostic overlaps the first at 0: both its replacements go, as --fix drops it
    assert rth.apply_fixes(text, [((0, 1, b"0"),), ((0, 2, b"X"), (5, 1, b"Y")), ((3, 0, b"true"),)]) == b"0bctruedef"


def _repo(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    (tmp_path / "a.h").write_bytes(b"old\n")
    for a in (("init", "-q"), ("add", "a.h"), ("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "x")):
        _git(tmp_path, *a)
    monkeypatch.setattr(rts, "apply_lane_args", lambda a: None)
    monkeypatch.setattr(rth, "run_batch", lambda a: (0, True))


def test_a_changed_file_at_the_start_refuses_the_run_and_stays(tmp_path, monkeypatch, capsys):
    _repo(tmp_path, monkeypatch)
    (tmp_path / "a.h").write_bytes(b"wip\n")
    assert rth.main(["--tree", "build", "a.h"]) == 3                 # unstaged
    _git(tmp_path, "add", "a.h")
    assert rth.main(["--tree", "build", "a.h"]) == 3                 # staged
    assert "a.h" in capsys.readouterr().err and (tmp_path / "a.h").read_bytes() == b"wip\n"


def test_a_second_run_in_the_same_tree_refuses(tmp_path, monkeypatch, capsys):
    _repo(tmp_path, monkeypatch)
    with rth.tidy_lock.tree_lock(str(tmp_path)):
        assert rth.main(["--tree", "build", "a.h"]) == 3
    assert "another tidy tool" in capsys.readouterr().err
    assert rth.main(["--tree", "build", "a.h"]) == 0          # the lock went with the first run


@pytest.mark.parametrize("scope, save", [("cpp", "bytes"), ("header", "bytes"), ("header", "mtime")])
def test_a_save_inside_the_noise_build_stops_the_run_never_noisy(tmp_path, monkeypatch, scope, save):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    src, edited = ("a.cpp", "a.cpp") if scope == "cpp" else ("s.cpp", "a.h")
    for n in ("a.cpp", "a.h", "s.cpp"):
        (tmp_path / n).write_bytes(b"old\n")
    proof = rth.Proof(str(tmp_path), {edited: {"o1"}}, {edited: b"old\n"}, {edited: b"new\n"}, 1, sources={"o1": src})
    builds = []

    def build(tree, objs, jobs):
        builds.append(1)
        if len(builds) == 4:                              # the second noise build (base, probe, noise 1, noise 2)
            (tmp_path / src).write_bytes(b"saved by hand\n")
            if save == "mtime":                           # the same bytes, a newer time: the compiler may have read the text between
                (tmp_path / src).write_bytes(b"old\n")
                os.utime(tmp_path / src, ns=(MT, MT))
        return 0, []
    monkeypatch.setattr(rts, "ninja_objects_targets", build)
    monkeypatch.setattr(rth.objhash, "obj_digest", lambda p: {"code_sha256": "x" if len(builds) < 2 else str(len(builds))})
    assert proof.baseline() == 0
    with pytest.raises(SystemExit) as stop:
        proof.solve()
    assert "edited by somebody" in str(stop.value) and not proof.noisy
    assert (tmp_path / src).read_bytes() == (b"saved by hand\n" if save == "bytes" else b"old\n")


def test_the_gate_putting_the_original_back_itself_is_not_somebody_elses_edit(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    inc = {"a.h": {"o1"}, "b.h": {"o2"}}
    for h in inc:
        (tmp_path / h).write_bytes(b"old\n")
    proof = _FakeProof(str(tmp_path), inc, {h: b"old\n" for h in inc}, {h: b"new\n" for h in inc}, 1)
    assert sorted(proof.solve()[0]) == ["a.h", "b.h"]
    (tmp_path / "a.h").write_bytes(b"old\n")       # batch_run: proof_ext.Gate.settle rejects a.h and restores it
    proof.apply({"b.h"})                            # batch_run.prove_batch then sets the kept set again
    assert (tmp_path / "a.h").read_bytes() == b"old\n" and (tmp_path / "b.h").read_bytes() == b"new\n"


def test_the_noise_check_touching_a_proven_source_is_not_somebody_elses_save(tmp_path, monkeypatch):
    monkeypatch.setattr(rth, "ROOT", str(tmp_path))
    (tmp_path / "a.cpp").write_bytes(b"old\n")
    proof = rth.Proof(str(tmp_path), {"a.cpp": {"o1"}}, {"a.cpp": b"old\n"}, {"a.cpp": b"new\n"}, 1, sources={"o1": "a.cpp"})
    monkeypatch.setattr(rts, "ninja_objects_targets", lambda tree, objs, jobs: (0, []))
    calls = []
    monkeypatch.setattr(rth.objhash, "obj_digest", lambda p: calls.append(p) or {"code_sha256": "base" if len(calls) == 1 else "edited"})
    assert proof.baseline() == 0
    kept, rejected = proof.solve()                        # cpp-scope rewrites prove sources: find_noisy touches a.cpp itself
    assert not kept and [h for h, _ in rejected] == ["a.cpp"] and (tmp_path / "a.cpp").read_bytes() == b"old\n"
