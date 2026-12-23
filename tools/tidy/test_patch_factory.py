"""What: tests for patch_factory.py - the accept/reject steps for model-drafted one-file diffs, with fake answers and a fake object digest.
Why: a script, not a person, decides which drafts are kept; each rejection step must fire on its own bad answer and a good answer must pass all steps."""
import os, sys

import pytest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import patch_factory as pf

SRC = ("#include <map>\n"            # 1
       "int f(std::map<int,int>& m) {\n"   # 2
       "    int t = 0;\n"            # 3
       "    for (auto& p : m) t += p.second;\n"   # 4
       "    return t;\n"             # 5
       "}\n"                         # 6
       "int g(int a) {\n"            # 7
       "    return a;\n"             # 8
       "}\n")                        # 9
PATH = "src/a.cpp"

GOOD = """Here you go:
```diff
--- a/src/a.cpp
+++ b/src/a.cpp
@@ -2,5 +2,5 @@
 int f(std::map<int,int>& m) {
     int t = 0;
-    for (auto& p : m) t += p.second;
+    for (auto& [k, v] : m) t += v;
     return t;
 }
```
"""


def run(wt, *a):
    pf.git(a, wt)


@pytest.fixture
def wt(tmp_path):
    d = str(tmp_path)
    run(d, "init", "-q")
    run(d, "config", "user.email", "t@t")
    run(d, "config", "user.name", "t")
    run(d, "config", "core.autocrlf", "false")
    os.makedirs(os.path.join(d, "src"))
    open(os.path.join(d, PATH), "w", newline="\n").write(SRC)
    run(d, "add", "-A")
    run(d, "commit", "-qm", "base")
    return d


def job(wt, idiom="LG08", lines=(4,)):
    return {"name": "cxx-test", "path": PATH, "idiom": idiom, "lines": list(lines), "blob": pf.head_blob(PATH, wt)}


def same_digest(wt, path):
    return "D"


def changing_digest(wt, path):
    return "D" + str(len(open(os.path.join(wt, path)).read()))


def test_good_diff_is_accepted_and_the_tree_is_restored(wt):
    r = pf.evaluate(job(wt), GOOD, wt, same_digest)
    assert r["verdict"] == "ACCEPT", r
    assert (r["sites_before"], r["sites_after"]) == (1, 0)
    assert b"[k, v]" in r["new"]
    assert open(os.path.join(wt, PATH)).read() == SRC


def test_diff_touching_an_unlisted_line_is_rejected_at_c(wt):
    bad = GOOD.replace("     int t = 0;\n-", "-    int t = 0;\n+    long t = 0;\n-", 1)
    r = pf.evaluate(job(wt), bad, wt, same_digest)
    assert r["verdict"] == "REJECT" and r["step"].startswith("c:"), r


def test_diff_that_changes_the_object_is_rejected_at_e(wt):
    r = pf.evaluate(job(wt), GOOD, wt, changing_digest)
    assert r["verdict"] == "REJECT" and r["step"].startswith("e:"), r
    assert open(os.path.join(wt, PATH)).read() == SRC


def test_stale_blob_is_stale(wt):
    j = job(wt)
    open(os.path.join(wt, PATH), "a").write("// x\n")
    run(wt, "commit", "-qam", "edit")
    assert pf.evaluate(j, GOOD, wt, same_digest)["verdict"] == "STALE"


def test_diff_that_does_not_apply_is_rejected_at_b(wt):
    bad = GOOD.replace("int t = 0;", "int t = 1;")
    r = pf.evaluate(job(wt), bad, wt, same_digest)
    assert r["verdict"] == "REJECT" and r["step"].startswith("b:"), r


def test_skip_line_is_honoured_and_an_all_skip_answer_is_not_a_patch(wt):
    r = pf.evaluate(job(wt), "SKIP 4 lambda parameter, no single statement\n", wt, same_digest)
    assert r["verdict"] == "REJECT" and r["step"] == "b-all-skipped" and r["skips"] == {4: "lambda parameter, no single statement"}
    diff, skips = pf.parse_answer(GOOD + "SKIP 9 unsafe\n")
    assert skips == {9: "unsafe"} and "SKIP" not in diff


def test_a_patch_that_does_not_lower_the_idiom_count_is_rejected_at_f(wt):
    same_pair = GOOD.replace("for (auto& [k, v] : m) t += v;", "for (auto& p : m) t += p.second + 0;")
    r = pf.evaluate(job(wt), same_pair, wt, same_digest)
    assert r["verdict"] == "REJECT" and r["step"].startswith("f:"), r


def test_changed_line_cap(wt):
    many = "@@ -1,3 +1,3 @@\n" + "".join("-l%d\n+m%d\n" % (i, i) for i in range(80))
    assert pf.check_changed(many, list(range(1, 200))) == "over 150 changed lines"


def test_batch_branch_gets_one_commit_per_file(wt):
    r = pf.evaluate(job(wt), GOOD, wt, same_digest)
    sha = pf.commit_files([(job(wt), r["new"])], "tidy/test", wt)
    assert pf.git(["rev-parse", "tidy/test"], wt).stdout.decode().strip() == sha
    assert b"[k, v]" in pf.git(["show", "tidy/test:" + PATH], wt).stdout
    assert open(os.path.join(wt, PATH)).read() == SRC


def test_never_touch_prefix_and_file():
    rules = ["code/net/", "code/x.cpp"]
    assert pf.never_touched("code/net/a.cpp", rules) and pf.never_touched("code/x.cpp", rules) and not pf.never_touched("code/netx.cpp", rules)


def test_a_never_touch_list_that_is_missing_or_unreadable_stops_the_worklist(tmp_path, monkeypatch):
    """os.path.exists says False for a file it may not look at: the list was then empty and every protected file was offered."""
    assert pf.load_never_touch()                                    # the tracked list
    with pytest.raises(FileNotFoundError):
        pf.load_never_touch(str(tmp_path / "absent.txt"))
    listed = tmp_path / "list.txt"
    listed.write_text("code/x.cpp\n")
    monkeypatch.setattr(os.path, "exists", lambda path: False)      # what it returns when the stat is denied
    assert pf.load_never_touch(str(listed)) == ["code/x.cpp"]


CASTS = SRC.replace("    return a;\n", "    return (int)a;\n")    # one LG08 site (line 4) and one LG09 site (line 8)
CAST_FIX = """```diff
--- a/%s
+++ b/%s
@@ -6,4 +6,4 @@
 }
 int g(int a) {
-    return (int)a;
+    return static_cast<int>(a);
 }
```
"""


@pytest.fixture
def batch(wt, tmp_path_factory):
    """A repo with src/a.cpp and src/b.cpp (both idioms in each) and collect() on it: batch(answer keys) -> (rows, accepted, sha).
    Every answer is judged on its own against HEAD, as a real one is."""
    for name in ("a.cpp", "b.cpp"):
        open(os.path.join(wt, "src", name), "w", newline="\n").write(CASTS)
    run(wt, "add", "-A")
    run(wt, "commit", "-qm", "casts")
    answers = tmp_path_factory.mktemp("answers")

    def collect(*keys, digest=same_digest, max_files=20):
        jobs = []
        for idiom, name in keys:
            path = "src/" + name
            jobs.append({"name": pf.job_name(idiom, path), "path": path, "idiom": idiom, "lines": [4 if idiom == "LG08" else 8],
                         "blob": pf.head_blob(path, wt)})
            text = GOOD.replace(PATH, path) if idiom == "LG08" else CAST_FIX % (path, path)
            (answers / (jobs[-1]["name"] + ".md")).write_text(text)
        return pf.collect(jobs, "tidy/test", wt, digest, str(answers), max_files, str(answers / "log.csv"))
    collect.csv = answers / "log.csv"
    return collect


def tip(wt, ref="tidy/test"):
    return pf.git(["rev-parse", "--verify", "-q", ref], wt, check=False).stdout.decode().strip()


def shown(wt, path, ref="tidy/test"):
    return pf.git(["show", "%s:%s" % (ref, path)], wt).stdout.decode()


def commits(wt):
    return pf.git(["rev-list", "--count", "HEAD..tidy/test"], wt).stdout.decode().strip()


def no_build(wt, path):
    raise AssertionError("built " + path)


def test_a_second_collect_on_the_same_branch_keeps_the_first_batch(wt, batch):
    first = batch(("LG08", "a.cpp"))[2]
    second = batch(("LG08", "b.cpp"))[2]
    assert tip(wt) == second and commits(wt) == "2"
    assert pf.git(["merge-base", "--is-ancestor", first, "tidy/test"], wt, check=False).returncode == 0
    assert "[k, v]" in shown(wt, "src/a.cpp") and "[k, v]" in shown(wt, "src/b.cpp")


def test_a_second_batch_never_takes_back_an_edit_in_the_same_file(wt, batch, capsys):
    first = batch(("LG08", "a.cpp"))[2]
    rows, accepted, sha = batch(("LG09", "a.cpp"), digest=no_build)
    assert (rows, accepted, sha) == ([], [], "") and tip(wt) == first
    assert "held: cxx-LG09-src_a.cpp" in capsys.readouterr().out
    assert shown(wt, "src/a.cpp") == CASTS.replace("auto& p : m) t += p.second", "auto& [k, v] : m) t += v")


def test_two_idioms_of_one_file_in_one_batch_do_not_undo_each_other(wt, batch):
    rows, accepted, _ = batch(("LG08", "a.cpp"), ("LG09", "a.cpp"), ("LG09", "b.cpp"))
    assert [(r[0], r[1], r[4]) for r in rows] == [("src/a.cpp", "LG08", "ACCEPT"), ("src/b.cpp", "LG09", "ACCEPT")]
    assert commits(wt) == "2" and len(accepted) == 2
    assert "[k, v]" in shown(wt, "src/a.cpp") and "return (int)a" in shown(wt, "src/a.cpp")
    assert "static_cast<int>(a)" in shown(wt, "src/b.cpp")


def test_a_held_answer_can_be_queued_again_when_the_batch_is_merged(wt, batch):
    batch(("LG08", "a.cpp"))
    run(wt, "merge", "-q", "--ff-only", "tidy/test")
    batch(("LG09", "a.cpp"))
    assert "[k, v]" in shown(wt, "src/a.cpp") and "static_cast<int>(a)" in shown(wt, "src/a.cpp")


def test_collecting_the_same_answers_again_adds_no_commit_and_no_row(wt, batch):
    first = batch(("LG08", "a.cpp"))[2]
    log = batch.csv.read_text()
    batch(("LG08", "a.cpp"), digest=no_build)
    assert tip(wt) == first and batch.csv.read_text() == log


def test_commit_files_refuses_a_file_that_the_branch_has_changed(wt, batch):
    first = batch(("LG08", "a.cpp"))[2]
    stale = {"path": "src/a.cpp", "idiom": "LG09", "blob": pf.head_blob("src/a.cpp", wt)}
    with pytest.raises(SystemExit) as e:
        pf.commit_files([(stale, b"judged against HEAD\n")], "tidy/test", wt)
    assert "src/a.cpp" in str(e.value) and "tidy/test" in str(e.value)
    assert tip(wt) == first


def test_a_branch_that_does_not_hold_head_stops_before_any_build(wt, batch):
    before = batch(("LG08", "a.cpp"))[2]
    log = batch.csv.read_text()
    open(os.path.join(wt, "src/b.cpp"), "a").write("// x\n")
    run(wt, "commit", "-qam", "edit")                        # HEAD moves on; the branch no longer holds it
    with pytest.raises(SystemExit) as e:
        batch(("LG09", "b.cpp"), digest=no_build)
    assert "tidy/test" in str(e.value) and "\n" not in str(e.value)
    assert tip(wt) == before and batch.csv.read_text() == log


def test_a_branch_that_is_checked_out_is_not_moved(wt, batch):
    run(wt, "checkout", "-q", "-b", "tidy/test")
    before = tip(wt)
    with pytest.raises(SystemExit) as e:
        batch(("LG08", "a.cpp"), digest=no_build)
    assert "tidy/test" in str(e.value)
    assert tip(wt) == before


@pytest.mark.parametrize("exists", [False, True])
def test_commits_that_another_process_adds_meanwhile_are_not_lost(wt, batch, monkeypatch, exists):
    if exists:
        batch(("LG08", "a.cpp"))
    other = pf.git(["commit-tree", (tip(wt) or "HEAD") + "^{tree}", "-p", tip(wt) or "HEAD", "-m", "other"], wt).stdout.decode().strip()
    real = pf.git

    def git(args, *a, **k):
        if args[0] == "update-ref":
            real(["update-ref", "refs/heads/tidy/test", other], wt)
        return real(args, *a, **k)
    monkeypatch.setattr(pf, "git", git)
    log = batch.csv.read_text() if exists else None
    with pytest.raises(RuntimeError):
        batch(("LG08", "b.cpp"))
    assert tip(wt) == other
    assert (batch.csv.read_text() if batch.csv.exists() else None) == log     # no row claims an ACCEPT that is on no branch


@pytest.mark.parametrize("build", ["base", "patched"])
def test_an_edit_made_during_a_build_is_left_alone(wt, batch, build):
    full = os.path.join(wt, "src/a.cpp")
    typed = CASTS.encode() + b"// typed during the build\n"   # the patch would still apply to it

    def digest(wt, path):
        if (b"[k, v]" in open(full, "rb").read()) == (build == "patched"):
            open(full, "wb").write(typed)
        return "D"
    with pytest.raises(SystemExit) as e:
        batch(("LG08", "a.cpp"), digest=digest)
    assert "src/a.cpp" in str(e.value) and tip(wt) == ""
    assert open(full, "rb").read() == typed


def test_a_build_that_is_stopped_puts_the_file_back(wt, batch):
    def digest(wt, path):
        if "[k, v]" in open(os.path.join(wt, path)).read():
            raise KeyboardInterrupt
        return "D"
    with pytest.raises(KeyboardInterrupt):
        batch(("LG08", "a.cpp"), digest=digest)
    assert open(os.path.join(wt, "src/a.cpp"), newline="").read() == CASTS


def test_a_second_run_and_a_changed_file_at_the_start_refuse_the_run(wt, batch):
    def digest(wt, path):
        with pytest.raises(SystemExit, match="another tidy tool"):
            batch(("LG08", "b.cpp"), digest=no_build)
        return "D"
    assert batch(("LG08", "a.cpp"), digest=digest)[1]      # the lock is gone after the run
    full = os.path.join(wt, "src/a.cpp")
    open(full, "ab").write(b"// wip\n")
    wip = open(full, "rb").read()
    with pytest.raises(SystemExit, match="src/a.cpp"):
        batch(("LG08", "b.cpp"), digest=no_build)         # a changed file anywhere in the tree refuses, no build is made
    assert open(full, "rb").read() == wip


@pytest.mark.parametrize("when", ["after the uncommitted check", "while the patch is applied"])
def test_a_save_before_the_base_build_is_neither_committed_nor_lost(wt, batch, monkeypatch, when):
    full = os.path.join(wt, "src/a.cpp")
    wip = CASTS.encode() + b"// wip, comment only: the digest stays the same\n"
    save = lambda: open(full, "wb").write(wip)
    if when == "after the uncommitted check":
        real_check = pf.check_changed
        monkeypatch.setattr(pf, "check_changed", lambda *a: save() and real_check(*a))
    else:
        real_patch = pf.patch_text
        monkeypatch.setattr(pf, "patch_text", lambda *a, **k: (save(), real_patch(*a, **k))[1])
    with pytest.raises(SystemExit) as e:
        batch(("LG08", "a.cpp"), digest=same_digest)
    assert "src/a.cpp" in str(e.value) and tip(wt) == ""
    assert open(full, "rb").read() == wip


def test_a_checkout_with_autocrlf_true_names_it_as_the_reason(wt):
    run(wt, "config", "core.autocrlf", "true")
    full = os.path.join(wt, PATH)
    raw = open(full, "rb").read()
    open(full, "wb").write(raw.replace(b"\n", b"\r\n"))   # what such a checkout writes
    assert b"\r\n" in open(full, "rb").read()
    r = pf.evaluate(job(wt), GOOD, wt, no_build)       # evaluate() alone: collect() would refuse the changed-looking tree first
    assert r["verdict"] == "STALE" and "core.autocrlf=true" in r["step"]


def test_the_old_bytes_put_back_during_the_patched_build_are_not_accepted(wt, batch):
    full = os.path.join(wt, "src/a.cpp")

    def digest(wt, path):
        if "[k, v]" in open(full).read():
            open(full, "w", newline="").write(CASTS)   # an editor reloads the file: the compiler reads the old bytes, same digest
        return "D"
    with pytest.raises(SystemExit) as e:
        batch(("LG08", "a.cpp"), digest=digest)
    assert "src/a.cpp" in str(e.value) and tip(wt) == ""
    assert open(full, newline="").read() == CASTS


@pytest.mark.parametrize("stop_on", [1, 2])               # 1: writing the patched bytes, 2: putting the old bytes back
def test_a_stop_while_the_file_is_written_leaves_whole_bytes(wt, monkeypatch, stop_on):
    full = os.path.join(wt, "src/a.cpp")
    before = open(full, "rb").read()
    real, opens = os.fdopen, []

    def cut(fd, mode):                                    # the stop lands after the file is opened, before a byte is written
        opens.append(1)
        if len(opens) == stop_on:
            real(fd, mode).close()
            raise KeyboardInterrupt
        return real(fd, mode)
    monkeypatch.setattr(pf.os, "fdopen", cut)
    with pytest.raises(KeyboardInterrupt):
        pf.evaluate(job(wt), GOOD, wt, same_digest)
    now = open(full, "rb").read()
    assert now == before if stop_on == 1 else (b"[k, v]" in now and now.endswith(before[-20:]))   # whole old or whole patched bytes
    assert sorted(os.listdir(os.path.dirname(full))) == ["a.cpp"]


@pytest.mark.parametrize("on_call", [1, 2])               # 1: writing the patched bytes, 2: putting the old bytes back
def test_a_save_made_while_the_file_is_written_is_not_overwritten(wt, monkeypatch, on_call):
    full, real, calls = os.path.join(wt, PATH), os.chmod, []
    saved = b"saved by hand\n"

    def save_then_chmod(path, mode):                     # after the check of the file, before the swap
        calls.append(1)
        if len(calls) == on_call:
            open(full, "wb").write(saved)
        real(path, mode)
    monkeypatch.setattr(pf.tidy_lock.os, "chmod", save_then_chmod)
    with pytest.raises(SystemExit):
        pf.evaluate(job(wt), GOOD, wt, same_digest)
    assert open(full, "rb").read() == saved and [f for f in os.listdir(os.path.dirname(full)) if f != "a.cpp"] == []
