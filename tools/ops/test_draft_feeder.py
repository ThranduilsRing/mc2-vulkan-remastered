import datetime
import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import draft_feeder as df  # noqa: E402


def g(cwd, *a):
    return subprocess.run(["git", "-c", "user.email=t@t", "-c", "user.name=t", *a], cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()  # background-launch: allow test fixture git commands against tmp repos, never the game


@pytest.fixture
def env(tmp_path, monkeypatch):
    origin = tmp_path / "origin.git"
    subprocess.run(["git", "init", "-q", "--bare", "-b", "main", str(origin)], check=True)  # background-launch: allow test fixture git commands against tmp repos, never the game
    host = tmp_path / "host"
    subprocess.run(["git", "clone", "-q", str(origin), str(host)], check=True, capture_output=True)  # background-launch: allow test fixture git commands against tmp repos, never the game
    g(host, "config", "user.email", "t@t"); g(host, "config", "user.name", "t")
    (host / "a.txt").write_text("one\ntwo\nthree\n")
    g(host, "add", "a.txt"); g(host, "commit", "-qm", "base"); g(host, "push", "-q", "origin", "HEAD:main")
    ops = tmp_path / "ops"
    (ops / "queue" / "ready").mkdir(parents=True)
    (ops / "plans").mkdir()
    (ops / "state").mkdir()
    brief = ops / "queue" / "ready" / "9-x.md"
    brief.write_text("slot: \nstatus: READY\nmodel: sonnet\n\n# body\nPlan: none\n")
    monkeypatch.setattr(df, "WORK", tmp_path / "work")
    (tmp_path / "work").mkdir()
    return dict(ops=ops, host=host, origin=origin, brief=brief, tmp=tmp_path)


def writer(fname, content, commit=True):
    def run(wt, pf, name, ops):
        (Path(wt) / fname).write_text(content)
        if commit:
            g(wt, "add", fname); g(wt, "commit", "-qm", "model commit")
        return 0
    return run


def push_main(e, fname, content):
    (e["host"] / fname).write_text(content)
    g(e["host"], "add", fname); g(e["host"], "commit", "-qm", "main moves"); g(e["host"], "push", "-q", "origin", "HEAD:main")


def test_targets_list_briefs_and_plans_without_draft(env):
    (env["ops"] / "plans" / "P-1.md").write_text("plan")
    (env["ops"] / "drafts").mkdir()
    (env["ops"] / "drafts" / "targets.txt").write_text("# c\nP-1.md\nmissing.md\n")
    assert [t[0] for t in df.pending_targets(env["ops"])] == ["9-x", "P-1"]
    df.write_index(env["ops"], {"9-x": {"stem": "9-x", "status": "OK"}})
    assert [t[0] for t in df.pending_targets(env["ops"])] == ["P-1"]


def test_draft_commits_pushes_records_index_usage_and_brief_header(env):
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": writer("new.txt", "x")})
    assert row["status"] == "OK" and len(row["draft_sha"]) == 40
    assert g(env["origin"], "rev-parse", "draft/9-x") == row["draft_sha"]
    assert df.read_index(env["ops"])["9-x"]["draft_sha"] == row["draft_sha"]
    head = env["brief"].read_text().split("\n\n")[0]
    assert f"draft: draft/9-x@{row['draft_sha'][:12]} model=astra" in head and head.count("draft:") == 1
    df.set_brief_draft(env["brief"], row)  # idempotent
    assert env["brief"].read_text().count("draft:") == 1


def test_uncommitted_model_output_is_committed_and_empty_is_no_draft(env):
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": writer("n.txt", "x", commit=False)}, push=False)
    assert row["status"] == "OK"
    (env["ops"] / "queue" / "ready" / "9-y.md").write_text("status: READY\n\n# b\n")
    row2 = df.draft_one("9-y", env["ops"], "astra", env["host"], runners={"astra": lambda *a: 0}, push=False)
    assert row2["status"] == "NO-DRAFT" and row2["draft_sha"] == ""
    assert "draft:" not in (env["ops"] / "queue" / "ready" / "9-y.md").read_text()


def test_multiple_model_commits_are_squashed_to_one(env):
    def two(wt, pf, name, ops):
        for i in (1, 2):
            (Path(wt) / f"f{i}.txt").write_text("x"); g(wt, "add", "."); g(wt, "commit", "-qm", f"c{i}")
        return 0
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": two}, push=False)
    assert g(env["host"], "rev-list", "--count", f"{row['base_sha']}..{row['draft_sha']}") == "1"


def test_rebase_clean_moves_base_and_updates_header(env):
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": writer("new.txt", "x")})
    old = row["draft_sha"]
    push_main(env, "b.txt", "b")
    out = df.rebase_all(env["ops"], env["host"])
    assert out[0]["status"] == "OK" and out[0]["draft_sha"] != old
    assert out[0]["base_sha"] == g(env["origin"], "rev-parse", "main")
    assert g(env["origin"], "rev-parse", "draft/9-x") == out[0]["draft_sha"]
    assert f"@{out[0]['draft_sha'][:12]}" in env["brief"].read_text()
    assert df.rebase_all(env["ops"], env["host"])[0]["draft_sha"] == out[0]["draft_sha"]  # no move => no churn


def test_rebase_conflict_marks_stale_and_keeps_draft(env):
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": writer("a.txt", "one\nTWO-draft\nthree\n")})
    push_main(env, "a.txt", "one\nTWO-main\nthree\n")
    out = df.rebase_all(env["ops"], env["host"])[0]
    assert out["status"] == "STALE" and out["draft_sha"] == row["draft_sha"]
    assert env["brief"].read_text().split("\n\n")[0].rstrip().endswith("STALE")
    assert not (df.WORK / "9-x").exists()  # no checkout left behind
    assert g(env["host"], "rev-parse", "draft/9-x") == row["draft_sha"]  # branch untouched


def test_draft_and_rebase_leave_no_worktree_on_disk(env):
    """12-17: every draft and every rebase left a ~0.8 GB checkout under D:/mc2-tmp/drafts (13 GB in 15 min)."""
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": writer("new.txt", "x")})
    assert row["status"] == "OK" and not (df.WORK / "9-x").exists()
    assert g(env["host"], "show", f"{row['draft_sha']}:new.txt") == "x"
    push_main(env, "b.txt", "b")
    out = df.rebase_all(env["ops"], env["host"])[0]
    assert out["status"] == "OK" and not (df.WORK / "9-x").exists()
    assert g(env["host"], "rev-parse", f"{out['draft_sha']}^") == out["base_sha"]  # one commit on the new base
    assert g(env["host"], "show", f"{out['draft_sha']}:new.txt") == "x" and g(env["host"], "show", f"{out['draft_sha']}:b.txt") == "b"
    assert g(env["host"], "log", "-1", "--format=%s", out["draft_sha"]) == "model commit"
    assert "9-x" not in g(env["host"], "worktree", "list")


def test_gc_drops_done_worktrees_and_keeps_live_ones(env):
    for stem in ("9-x", "8-ok", "7-queued", "6-nodraft-new", "5-nodraft-old", "4-unindexed"):
        df.ensure_worktree(env["host"], stem, "HEAD")
    now = datetime.datetime(2026, 12, 17, 15, 0, tzinfo=datetime.timezone.utc)
    df.write_index(env["ops"], {
        "8-ok": {"stem": "8-ok", "status": "OK", "at": "2026-12-17T14:59:00Z"},
        "9-x": {"stem": "9-x", "status": "STALE", "at": "2026-12-17T14:59:00Z"},
        "7-queued": {"stem": "7-queued", "status": "QUEUED", "at": "2026-12-16T00:00:00Z"},
        "6-nodraft-new": {"stem": "6-nodraft-new", "status": "NO-DRAFT", "at": "2026-12-17T14:00:00Z"},
        "5-nodraft-old": {"stem": "5-nodraft-old", "status": "FAIL", "at": "2026-12-17T10:00:00Z"}})
    (df.WORK / "3-plain-dir").mkdir()  # not a git worktree, not indexed: left alone
    gone = df.gc_worktrees(env["ops"], env["host"], now=now)
    assert sorted(gone) == ["5-nodraft-old", "8-ok", "9-x"]
    left = sorted(p.name for p in df.WORK.iterdir() if p.is_dir())
    assert left == ["3-plain-dir", "4-unindexed", "6-nodraft-new", "7-queued"]
    assert "8-ok" not in g(env["host"], "worktree", "list")


def test_glm_only_inside_the_chicago_window(env):
    noon = datetime.datetime(2026, 12, 16, 18, 0, tzinfo=datetime.timezone.utc)   # 12:00 CST
    night = datetime.datetime(2026, 12, 16, 6, 0, tzinfo=datetime.timezone.utc)   # 00:00 CST
    assert df.in_glm_window(noon) and not df.in_glm_window(night)
    row = df.draft_one("9-x", env["ops"], "glm", env["host"], now=night, runners={"glm": writer("n.txt", "x")})
    assert row["status"] == "SKIP-WINDOW" and "9-x" not in df.read_index(env["ops"])


def test_dry_run_builds_prompt_without_model(env):
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], dry=True, runners={"astra": lambda *a: 1 / 0})
    p = (df.WORK / "9-x.prompt.md").read_text()
    assert row["status"] == "DRY" and "RED test" in p and "draft/9-x" in p and "Do NOT build" in p


def test_ember_queues_a_diff_job_and_collect_applies_it(env, monkeypatch):
    monkeypatch.setattr(df, "EMBER_Q", env["tmp"] / "q")
    row = df.draft_one("9-x", env["ops"], "openrouterfree", env["host"])
    job = (env["tmp"] / "q" / "3-draft-9-x.md").read_text()
    assert row["status"] == "QUEUED" and job.startswith("<!--agent cwd=") and "```diff" in job
    (env["ops"] / "reviews" / "ember").mkdir(parents=True)
    diff = "diff --git a/e.txt b/e.txt\nnew file mode 100644\n--- /dev/null\n+++ b/e.txt\n@@ -0,0 +1 @@\n+hello"
    (env["ops"] / "reviews" / "ember" / "3-draft-9-x.md").write_text(f"ok\n```diff\n{diff}\n```\n")
    done = df.collect(env["ops"], env["host"])
    assert done[0]["status"] == "OK" and g(env["host"], "show", "draft/9-x:e.txt") == "hello"
    assert not (df.WORK / "9-x").exists()
    usage = (env["ops"] / "state" / "usage-calls.csv").read_text()
    assert ",openrouterfree,z-ai/glm-5.3:free,-,draft-queue-9-x,0" in usage


def test_age_staleness():
    now = datetime.datetime(2026, 12, 20, tzinfo=datetime.timezone.utc)
    assert df.stale_by_age({"at": "2026-12-16T00:00:00Z"}, now) and not df.stale_by_age({"at": "2026-12-19T00:00:00Z"}, now)


def test_openrouterfree_name_and_old_ember_alias():
    """owner 12-17 19:03 Ember -> openRouterFree: new name is the model, 'ember' still maps to it."""
    assert "openrouterfree" in df.MODELS and df.MODEL_ALIASES["ember"] == "openrouterfree"
    assert df.RUNNERS["openrouterfree"] is df.RUNNERS["ember"]


def _concurrent_draft_row(ops, stem, status="OK"):
    """What a concurrent draft_one does to the index while another pass is between its read and its write."""
    with df.index_lock(ops):
        rows = df.read_index(ops)
        rows[stem] = {"stem": stem, "branch": f"draft/{stem}", "draft_sha": "c" * 40, "base_sha": "d" * 40, "model": "glm",
                      "at": "2026-12-19T10:00:00Z", "status": status, "source": "x"}
        df.write_index(ops, rows)


def test_rebase_all_keeps_rows_added_or_changed_while_it_ran(env, monkeypatch):
    """Astra #126: rebase_all wrote its stale snapshot of the index without index_lock, deleting a row a concurrent draft_one added
    and overwriting a row that changed under it."""
    df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": writer("new.txt", "x")})
    push_main(env, "b.txt", "b")
    real = df.rebase_one

    def racing(row, *a, **k):
        out = real(row, *a, **k)
        _concurrent_draft_row(env["ops"], "7-new")
        _concurrent_draft_row(env["ops"], "9-x", status="NO-DRAFT")   # a retry rewrote 9-x meanwhile: it wins over our rebase
        return out
    monkeypatch.setattr(df, "rebase_one", racing)
    df.rebase_all(env["ops"], env["host"])
    idx = df.read_index(env["ops"])
    assert "7-new" in idx and idx["9-x"]["status"] == "NO-DRAFT"


def test_collect_keeps_rows_added_while_it_ran(env, monkeypatch):
    """Astra #126: collect() also rewrote the whole index from its start-of-pass snapshot."""
    monkeypatch.setattr(df, "EMBER_Q", env["tmp"] / "q")
    df.draft_one("9-x", env["ops"], "openrouterfree", env["host"])
    (env["ops"] / "reviews" / "ember").mkdir(parents=True)
    diff = "diff --git a/e.txt b/e.txt\nnew file mode 100644\n--- /dev/null\n+++ b/e.txt\n@@ -0,0 +1 @@\n+hello"
    (env["ops"] / "reviews" / "ember" / "3-draft-9-x.md").write_text(f"ok\n```diff\n{diff}\n```\n")
    real = df.drop_worktree

    def racing(host, stem):
        real(host, stem)
        _concurrent_draft_row(env["ops"], "7-new")
    monkeypatch.setattr(df, "drop_worktree", racing)
    df.collect(env["ops"], env["host"], push=False)
    idx = df.read_index(env["ops"])
    assert "7-new" in idx and idx["9-x"]["status"] == "OK"


def test_gc_never_deletes_the_checkout_of_a_running_retry(env):
    """Astra #127: a retry left the old FAIL row (old timestamp) in place while the model ran; gc force-deleted its live checkout."""
    df.write_index(env["ops"], {"9-x": {"stem": "9-x", "branch": "draft/9-x", "draft_sha": "", "base_sha": "", "model": "astra",
                                        "at": "2026-12-01T00:00:00Z", "status": "FAIL", "source": str(env["brief"])}})
    seen = []

    def model(wt, pf, name, ops):
        (Path(wt) / "new.txt").write_text("x")
        df.gc_worktrees(ops, env["host"])   # a concurrent `gc` / `once` pass while the model works
        seen.append((Path(wt) / "new.txt").exists())
        return 0
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": model}, push=False)
    assert seen == [True] and row["status"] == "OK"


def test_rejected_push_is_a_retryable_failure_not_ok(env):
    """Astra #128: a rejected push still wrote OK and a brief header naming a sha the remote did not have; rebase never retried it."""
    g(env["host"], "remote", "set-url", "--push", "origin", str(env["tmp"] / "no-such-remote.git"))
    row = df.draft_one("9-x", env["ops"], "astra", env["host"], runners={"astra": writer("new.txt", "x")})
    assert row["status"] == "PUSH-FAIL" and df.read_index(env["ops"])["9-x"]["status"] == "PUSH-FAIL"
    assert "draft:" not in env["brief"].read_text()
    assert [t[0] for t in df.pending_targets(env["ops"])] == []   # the local draft is kept, not redrafted
    g(env["host"], "remote", "set-url", "--push", "origin", str(env["origin"]))
    out = df.rebase_all(env["ops"], env["host"])[0]   # main has not moved: the retry is the push alone
    assert out["status"] == "OK" and g(env["origin"], "rev-parse", "draft/9-x") == out["draft_sha"]
    assert f"@{out['draft_sha'][:12]}" in env["brief"].read_text()
