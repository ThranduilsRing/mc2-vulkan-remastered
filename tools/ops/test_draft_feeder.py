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
    assert g(df.WORK / "9-x", "status", "--porcelain") == ""  # rebase aborted cleanly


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
    row = df.draft_one("9-x", env["ops"], "ember", env["host"])
    job = (env["tmp"] / "q" / "3-draft-9-x.md").read_text()
    assert row["status"] == "QUEUED" and job.startswith("<!--agent cwd=") and "```diff" in job
    (env["ops"] / "reviews" / "ember").mkdir(parents=True)
    diff = "diff --git a/e.txt b/e.txt\nnew file mode 100644\n--- /dev/null\n+++ b/e.txt\n@@ -0,0 +1 @@\n+hello"
    (env["ops"] / "reviews" / "ember" / "3-draft-9-x.md").write_text(f"ok\n```diff\n{diff}\n```\n")
    done = df.collect(env["ops"], env["host"])
    assert done[0]["status"] == "OK" and (df.WORK / "9-x" / "e.txt").read_text().strip() == "hello"
    usage = (env["ops"] / "state" / "usage-calls.csv").read_text()
    assert ",ember,z-ai/glm-5.3:free,-,draft-queue-9-x,0" in usage


def test_age_staleness():
    now = datetime.datetime(2026, 12, 20, tzinfo=datetime.timezone.utc)
    assert df.stale_by_age({"at": "2026-12-16T00:00:00Z"}, now) and not df.stale_by_age({"at": "2026-12-19T00:00:00Z"}, now)
