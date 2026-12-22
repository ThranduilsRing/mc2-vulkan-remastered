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


def test_a_second_collect_on_the_same_branch_keeps_the_first_batch(wt):
    r = pf.evaluate(job(wt), GOOD, wt, same_digest)
    first = pf.commit_files([(job(wt), r["new"])], "tidy/test", wt)
    second = pf.commit_files([(job(wt), r["new"] + b"// more\n")], "tidy/test", wt)
    assert pf.git(["rev-parse", "tidy/test"], wt).stdout.decode().strip() == second
    assert pf.git(["merge-base", "--is-ancestor", first, "tidy/test"], wt, check=False).returncode == 0
    assert pf.git(["rev-list", "--count", "HEAD..tidy/test"], wt).stdout.decode().strip() == "2"


def test_a_branch_that_does_not_hold_head_stops_with_its_name(wt):
    r = pf.evaluate(job(wt), GOOD, wt, same_digest)
    pf.commit_files([(job(wt), r["new"])], "tidy/test", wt)
    open(os.path.join(wt, PATH), "a").write("// x\n")
    run(wt, "commit", "-qam", "edit")                        # HEAD moves on; the branch no longer holds it
    before = pf.git(["rev-parse", "tidy/test"], wt).stdout.decode().strip()
    with pytest.raises(SystemExit) as e:
        pf.commit_files([(job(wt), r["new"])], "tidy/test", wt)
    assert "tidy/test" in str(e.value)
    assert pf.git(["rev-parse", "tidy/test"], wt).stdout.decode().strip() == before
