import subprocess
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import coverage_ledger as cl  # noqa: E402

if not (cl.OPS / "openrouterfree_sweeps.py").is_file():
    pytest.skip("ops repo (openrouterfree_sweeps.py) not on this host", allow_module_level=True)


def g(cwd, *a, date=None):
    env = {**__import__("os").environ, "GIT_AUTHOR_DATE": date, "GIT_COMMITTER_DATE": date} if date else None
    return subprocess.run(["git", "-c", "user.email=t@t", "-c", "user.name=t", *a], cwd=cwd, check=True, capture_output=True, text=True, env=env).stdout.strip()  # background-launch: allow test fixture git commands against tmp repos, never the game


def put(repo, rel, text):
    p = repo / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text, encoding="utf-8")


@pytest.fixture
def env(tmp_path, monkeypatch):
    repo = tmp_path / "repo"
    repo.mkdir()
    g(repo, "init", "-q", "-b", "main")
    put(repo, "code/a.cpp", '#include "a.h"\nint a() { return 1; }\n')
    put(repo, "code/a.h", "int a();\n")
    put(repo, "code/b.cpp", "int b() { long x = sizeof(long); return (int)x; }\n")
    put(repo, "code/plain.cpp", "int plain() { return 2; }\n")
    g(repo, "add", "-A"); g(repo, "commit", "-qm", "one", date="2026-12-01T10:00:00-06:00")
    full = tmp_path / "ops" / "reviews" / "full"
    full.mkdir(parents=True)
    (full / "c-001.txt").write_text("code/a.cpp\t40\ncode/b.cpp\t50\ncode/gone.cpp\t9\n", encoding="utf-8")
    ops = tmp_path / "ops"
    monkeypatch.setattr(cl, "REPO", str(repo)); monkeypatch.setattr(cl, "REF", "main")
    monkeypatch.setattr(cl, "FULLDIR", full)
    monkeypatch.setattr(cl, "COVDIR", ops / "coverage"); monkeypatch.setattr(cl, "LEDGER", ops / "coverage" / "ledger.csv")
    monkeypatch.setattr(cl, "SHARDS", ops / "coverage" / "shards")
    monkeypatch.setattr(cl, "OUT", ops / "reviews" / "ember")
    monkeypatch.setattr(cl, "QUEUE", tmp_path / "q" / "queue")
    cl.OUT.mkdir(parents=True)
    return repo


def states(pas=cl.DEFAULT_PASS):
    uni = cl.universe(cl.ls_tree(cl.REF))
    return cl.classify(uni, cl.read_ledger(), pas)


def test_seed_covered_stale_never(env):
    cl.seed()
    assert states() == {"code/a.cpp": "covered", "code/a.h": "never", "code/b.cpp": "covered", "code/plain.cpp": "never"}
    put(env, "code/a.cpp", '#include "a.h"\nint a() { return 3; }\n')   # edit on main: stale with no manual step
    g(env, "commit", "-qam", "edit", date="2026-12-12T10:00:00-06:00")
    assert states()["code/a.cpp"] == "stale" and states()["code/b.cpp"] == "covered"


def test_seed_uses_commit_before_cutoff_and_is_idempotent(env):
    put(env, "code/b.cpp", "int b() { return 0; }\n")
    g(env, "commit", "-qam", "late", date="2026-12-12T10:00:00-06:00")
    assert cl.seed() == 2
    assert states()["code/b.cpp"] == "stale"      # seeded at the blob from before 12-10
    assert cl.seed() == 0


def test_feed_orders_never_first_pairs_header_and_is_idempotent(env):
    cl.seed()
    assert cl.feed(cl.DEFAULT_PASS, 10, dry=True) == 1
    assert not list(cl.QUEUE.glob("*")) if cl.QUEUE.exists() else True
    assert cl.feed(cl.DEFAULT_PASS, 10, dry=False) == 1
    files = sorted(cl.QUEUE.glob("3-cov-defect-notools-*.md"))
    assert len(files) == 1
    text = files[0].read_text(encoding="utf-8")
    first = text.splitlines()[0]
    assert first.startswith("<!-- cov: ") and "code/a.h@" in first and "code/plain.cpp@" in first and "code/a.cpp@" not in first
    assert "C++23" in text and "C++20" not in text and "BULK defect-notools-0001" in text
    assert cl.feed(cl.DEFAULT_PASS, 10, dry=False) == 0   # second feed queues nothing
    assert len(list(cl.QUEUE.glob("*.md"))) == 1


def test_topic_pass_marks_no_match_n_a(env):
    assert cl.feed("lp64", 10, dry=False) == 1
    na = [r for r in cl.read_ledger() if r["result"] == "n/a"]
    assert {r["path"] for r in na} == {"code/a.cpp", "code/a.h", "code/plain.cpp"} and na[0]["pass"] == "lp64"
    hdr = next(cl.QUEUE.glob("3-cov-lp64-*.md")).read_text(encoding="utf-8")
    assert "code/b.cpp@" in hdr.splitlines()[0] and "code/plain.cpp@" not in hdr and "FOCUS (this pass)" in hdr
    assert cl.feed("lp64", 10, dry=False) == 0
    assert states("lp64")["code/plain.cpp"] == "covered"


def test_empty_answer_is_not_coverage_and_is_requeued(env):
    cl.feed(cl.DEFAULT_PASS, 10, dry=False)
    stem = next(cl.QUEUE.glob("3-cov-*.md")).stem
    (cl.OUT / f"{stem}.md").write_text("   \n", encoding="utf-8")
    cl.collect()
    assert {r["result"] for r in cl.read_ledger() if r["job"] == stem} == {"EMPTY"}
    assert set(states().values()) == {"never"}
    (cl.QUEUE / f"{stem}.md").unlink()
    assert cl.feed(cl.DEFAULT_PASS, 10, dry=False) == 1      # EMPTY shard is queued again, as a new number
    assert (cl.QUEUE / "3-cov-defect-notools-0002.md").is_file()


def test_real_answer_counts_and_edit_makes_it_stale(env):
    cl.feed(cl.DEFAULT_PASS, 10, dry=False)
    stem = next(cl.QUEUE.glob("3-cov-*.md")).stem
    (cl.OUT / f"{stem}.md").write_text(f"BULK defect-notools-0001: DEFECT=0 QUESTION=1\n- x\n", encoding="utf-8")
    cl.collect()
    assert set(states().values()) == {"covered"}
    put(env, "code/b.cpp", "int b() { return 7; }\n")
    g(env, "commit", "-qam", "edit")
    assert states()["code/b.cpp"] == "stale"


def test_large_file_splits_and_is_covered_only_when_all_parts_collected(env, monkeypatch):
    monkeypatch.setattr(cl, "SHARD_BYTES", 200)
    put(env, "code/big.cpp", "".join(f"int v{i} = {i};\n" for i in range(40)))
    g(env, "add", "code/big.cpp"); g(env, "commit", "-qm", "big")
    cl.feed(cl.DEFAULT_PASS, 100, dry=False)
    parts = [f for f in sorted(cl.SHARDS.glob("3-cov-*.txt")) if "code/big.cpp" in f.read_text(encoding="utf-8")]
    assert len(parts) >= 2
    for i, sc in enumerate(parts):
        (cl.OUT / f"{sc.stem}.md").write_text("BULK x: DEFECT=0 QUESTION=0\n", encoding="utf-8")
        if i < len(parts) - 1:
            cl.collect()
            assert states()["code/big.cpp"] != "covered"
    cl.collect()
    assert states()["code/big.cpp"] == "covered"


def test_long_line_text_is_never_dropped_and_every_part_is_required(env, monkeypatch):
    # Astra HIGH 12-19 #122: text past column 400 was cut before review yet the whole blob was credited
    tail = "DEFECT_AFTER_COL_400"
    line = "x" * 1000 + tail
    rows = "\n".join(cl.chunks_of("int a;\n" + line + "\nint b;\n")[k][2] for k in range(len(cl.chunks_of("int a;\n" + line + "\nint b;\n"))))
    assert tail in rows and "[cut]" not in rows
    assert "".join(r.split("|", 1)[1] for r in rows.splitlines() if r.startswith("2")) == line
    monkeypatch.setattr(cl, "SHARD_BYTES", 600)
    put(env, "code/long.cpp", "int a;\n" + line + "\n")
    g(env, "add", "code/long.cpp"); g(env, "commit", "-qm", "long")
    cl.feed(cl.DEFAULT_PASS, 100, dry=False)
    parts = [f for f in sorted(cl.SHARDS.glob("3-cov-*.txt")) if "code/long.cpp" in f.read_text(encoding="utf-8")]
    assert len(parts) >= 2
    for i, sc in enumerate(parts):
        (cl.OUT / f"{sc.stem}.md").write_text("BULK x: DEFECT=0 QUESTION=0\n", encoding="utf-8")
        if i < len(parts) - 1:
            cl.collect()
            assert states()["code/long.cpp"] != "covered"
    cl.collect()
    assert states()["code/long.cpp"] == "covered"
