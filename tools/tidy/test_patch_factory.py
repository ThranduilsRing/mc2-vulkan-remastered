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



def test_the_acceptance_is_committed_in_the_worktree_bytes_as_they_are(wt):
    r = pf.evaluate(job(wt), GOOD, wt, same_digest)
    pf.git(["checkout", "-q", "-b", "tidy/test"], wt)
    sha = pf.commit_files([(job(wt), r["new"].replace(b"\n", b"\r\n"))], wt)
    assert pf.git(["rev-parse", "tidy/test"], wt).stdout.decode().strip() == sha
    assert b"[k, v]" in pf.git(["show", "tidy/test:" + PATH], wt).stdout and b"\r\n" in pf.git(["show", "tidy/test:" + PATH], wt).stdout
    assert pf.git(["status", "--porcelain", "-uno"], wt).stdout == b""


@pytest.fixture
def batch(wt, tmp_path_factory):
    """A repo with src/a.cpp and src/b.cpp (both idioms in each) and collect() on it: batch(answer keys) -> (rows, accepted, sha).
    The run's own worktree goes to a scratch folder; every answer is judged on its own against HEAD, as a real one is."""
    for name in ("a.cpp", "b.cpp"):
        open(os.path.join(wt, "src", name), "w", newline="\n").write(CASTS)
    run(wt, "add", "-A")
    run(wt, "commit", "-qm", "casts")
    answers = tmp_path_factory.mktemp("answers")
    scratch = str(tmp_path_factory.mktemp("scratch"))

    def collect(*keys, digest=same_digest, max_files=20):
        jobs = []
        for idiom, name in keys:
            path = "src/" + name
            jobs.append({"name": pf.job_name(idiom, path), "path": path, "idiom": idiom, "lines": [4 if idiom == "LG08" else 8],
                         "blob": pf.head_blob(path, wt)})
            text = GOOD.replace(PATH, path) if idiom == "LG08" else CAST_FIX % (path, path)
            (answers / (jobs[-1]["name"] + ".md")).write_text(text)
        return pf.collect(jobs, wt, "HEAD", digest, str(answers), max_files, str(answers / "log.csv"), scratch=scratch)
    collect.csv = answers / "log.csv"
    collect.scratch = scratch
    return collect


def snapshot(wt):
    """Every byte of the person's tree (not .git), the index, and the branches."""
    files = {}
    for dp, dn, fn in os.walk(wt):
        dn[:] = [d for d in dn if d != ".git"]
        for f in fn:
            files[os.path.join(dp, f)] = open(os.path.join(dp, f), "rb").read()
    return files, open(os.path.join(wt, ".git", "index"), "rb").read(), pf.git(["for-each-ref"], wt).stdout


def branches(wt):
    return pf.git(["branch", "--list", "tidy/*"], wt).stdout.decode().split()


def no_build(wt, path):
    raise AssertionError("built " + path)


def test_a_run_changes_nothing_in_the_persons_tree_and_leaves_one_new_branch(wt, batch):
    open(os.path.join(wt, "src", "a.cpp"), "a").write("// the person's uncommitted work\n")   # allowed: not part of the run
    open(os.path.join(wt, "src", "notes.txt"), "w").write("untracked\n")
    before = snapshot(wt)
    rows, accepted, sha = batch(("LG08", "a.cpp"), ("LG09", "b.cpp"))
    after = snapshot(wt)
    assert after[0] == before[0] and after[1] == before[1]                    # 0 changed bytes, 0 changed index entries
    assert [l for l in after[2].splitlines() if b"refs/heads/" in l and b"tidy/" not in l] == \
        [l for l in before[2].splitlines() if b"refs/heads/" in l]            # no branch that existed moved
    (new,) = branches(wt)
    assert pf.git(["rev-parse", new], wt).stdout.decode().strip() == sha
    assert pf.git(["rev-list", "--count", "HEAD.." + new], wt).stdout.decode().strip() == "2"
    assert "[k, v]" in pf.git(["show", new + ":src/a.cpp"], wt).stdout.decode()
    assert "static_cast<int>" in pf.git(["show", new + ":src/b.cpp"], wt).stdout.decode()
    assert not os.listdir(batch.scratch)                                       # the worktree is gone
    assert pf.git(["worktree", "list"], wt).stdout.decode().count("\n") == 1


def test_a_run_that_accepts_nothing_leaves_no_branch_and_no_worktree(wt, batch):
    before = snapshot(wt)
    batch(("LG08", "a.cpp"), digest=lambda w, p: "D" + str(len(open(os.path.join(w, p)).read())))   # patched object differs
    assert snapshot(wt) == before and branches(wt) == [] and not os.listdir(batch.scratch)


def test_a_stop_in_the_build_leaves_the_persons_tree_alone_and_removes_the_worktree(wt, batch):
    before = snapshot(wt)

    def stopped(w, p):
        raise SystemExit("stop")
    with pytest.raises(SystemExit):
        batch(("LG08", "a.cpp"), digest=stopped)
    assert snapshot(wt) == before and branches(wt) == [] and not os.listdir(batch.scratch)


def test_a_worktree_holding_uncommitted_results_is_kept_and_named(wt, tmp_path, capsys):
    with pytest.raises(SystemExit):
        with pf.tidy_lock.OwnWorktree(wt, "x", "HEAD", str(tmp_path / "s")) as own:
            open(os.path.join(own.path, PATH), "a").write("// result\n")
            raise SystemExit("stop")
    assert own.path in capsys.readouterr().out and os.path.isdir(own.path)
    assert open(os.path.join(wt, PATH)).read() == SRC


def test_two_answers_for_one_file_in_one_batch_do_not_undo_each_other(wt, batch, capsys):
    rows, accepted, sha = batch(("LG08", "a.cpp"), ("LG09", "a.cpp"))
    assert len(accepted) == 1 and "held" in capsys.readouterr().out


def test_a_checkout_with_autocrlf_true_names_it_as_the_reason(wt):
    run(wt, "config", "core.autocrlf", "true")
    full = os.path.join(wt, PATH)
    crlf = open(full, "rb").read().replace(b"\n", b"\r\n")   # what such a checkout writes
    open(full, "wb").write(crlf)
    assert crlf and open(full, "rb").read() == crlf and b"\r\n" in crlf
    r = pf.evaluate(job(wt), GOOD, wt, no_build)
    assert r["verdict"] == "STALE" and "autocrlf" in r["step"]
