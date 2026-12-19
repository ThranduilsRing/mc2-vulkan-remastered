"""merge-queue.txt transitions READY -> CLAIMED -> DONE/HANDBACK keyed by item + reviewed sha, one parser for inventory/dispatch/latency (item 4)."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
import dispatch as dp  # noqa: E402
import merge_latency as ml  # noqa: E402
import merge_queue as mq  # noqa: E402

A1 = "READY 12-13 lane-a claude/lane-a aaaa1111 (first attempt)"
A2 = "READY 12-14 lane-a claude/lane-a bbbb2222 (re-queued)"
B = "READY 12-14 lane-b claude/lane-b cccc3333 (b)"


def put(tmp, *lines):
    (tmp / "merge-queue.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


def lines(tmp):
    return (tmp / "merge-queue.txt").read_text(encoding="utf-8").splitlines()


def test_parser_states_and_open_rules():
    e = mq.parse_line("CLAIMED(merge-1214-1200) 12-14 x claude/x abc1234 (s)")
    assert (e.state, e.detail, e.item, e.sha) == ("CLAIMED", "merge-1214-1200", "x", "abc1234") and e.open and not e.launchable
    assert mq.parse_line(A1).launchable
    for closed in ("DONE(abc) 12-14 x b s", "HANDBACK(conflict) 12-14 x b s", "HOLD 12-14 x b s", "SKIP 12-14 x", "READY 12-14 x b s (LOOK owner)"):
        assert not mq.parse_line(closed).open, closed
    assert mq.parse_line("# comment") is None and mq.parse_line("   ") is None


def test_superseded_and_terminal_states_are_never_open():
    """12-17 regression: a SUPERSEDED(...) line was the watchdog merge_head ('waiting 40 min') while merges flowed."""
    for closed in ("SUPERSEDED(owner-11:49-gpu-contention-warn) 12-17 198-x claude/x 7ac2514 (s)",
                   "SUPERSEDED-BY-19 12-14 17-x claude/x 1e528870cb (s)", "SUPERSEDED 12-17 x b s",
                   "NO-OP 12-17 x b s", "HOLD-OWNER-LOOK 12-17 x b s", "HANDBACK(r) 12-17 x b s", "DONE(abc) 12-17 x b s"):
        e = mq.parse_line(closed)
        assert not e.open and not e.launchable and mq.is_closed_state(e.state), closed
    import watchdog  # noqa: PLC0415  the watchdog merge_head picks from the same parser
    q = ["SUPERSEDED(owner-11:49-gpu-contention-warn) 12-17 198-x claude/x 7ac2514 (s)", "NO-OP 12-17 n b s", "READY 12-17 r claude/r abc1234 (s)"]
    assert watchdog.open_merge_items(q) == [q[-1]]


def test_transitions_are_keyed_by_item_and_reviewed_sha(tmp_path):
    put(tmp_path, A1, A2, B)
    got = mq.claim(tmp_path, "merge-w", ["lane-a:bbbb2222"])
    assert [e.sha for e in got] == ["bbbb2222"]
    assert lines(tmp_path)[0] == A1 and lines(tmp_path)[1].startswith("CLAIMED(merge-w) 12-14 lane-a")
    assert [e.item for e in mq.open_ready(tmp_path)] == ["lane-a", "lane-b"]
    assert mq.inventory(tmp_path) == 3                                   # CLAIMED still counts: not merged yet
    assert [e.item for e in mq.done(tmp_path, "9999999999aa", ["lane-a:bbbb2222"])] == ["lane-a"]
    assert lines(tmp_path)[1].startswith("DONE(9999999999aa) 12-14 lane-a") and lines(tmp_path)[0] == A1
    assert mq.inventory(tmp_path) == 2
    assert mq.handback(tmp_path, "receipt failed (pre)", ["lane-b"])
    assert lines(tmp_path)[2].startswith("HANDBACK(receipt-failed-pre) ") and mq.inventory(tmp_path) == 1


def test_claim_without_names_takes_all_open_ready_lines_once(tmp_path):
    put(tmp_path, A1, B, "DONE(x) 12-12 old claude/old zzzz")
    assert len(mq.claim(tmp_path, "w")) == 2
    assert mq.claim(tmp_path, "w2") == []                                # a second session finds nothing to claim


def test_reconcile_abandoned_claim_back_to_ready_or_done_when_on_main(tmp_path):
    put(tmp_path, "CLAIMED(dead-window) 12-14 lane-a claude/lane-a aaaa1111 (s)", "CLAIMED(dead-window) 12-14 lane-b claude/lane-b cccc3333 (s)",
        "CLAIMED(live-window) 12-14 lane-c claude/lane-c dddd4444 (s)")
    rep = mq.reconcile(tmp_path, lambda w: w == "live-window", landed=lambda sha: "feedfeedfeedfeed" if sha.startswith("cccc") else None)
    out = lines(tmp_path)
    assert out[0].startswith("READY 12-14 lane-a") and out[1].startswith("DONE(feedfeedfeed) 12-14 lane-b") and out[2].startswith("CLAIMED(live-window)")
    assert len(rep) == 2


def test_inventory_dispatch_and_latency_share_the_parser(tmp_path):
    put(tmp_path, A1, "CLAIMED(w) 12-14 lane-b claude/lane-b cccc3333 (b)", "HANDBACK(x) 12-14 lane-c claude/lane-c dddd4444", "HOLD 12-14 lane-d b e")
    q = dp.Q(tmp_path)
    assert dp.merge_inventory(q) == 2 and dp.merge_ready_lines(q) == [A1]
    flipped = ml.flip_done(tmp_path, ["lane-a", "lane-b:cccc3333"], "0123456789abcdef")   # latency flips READY and CLAIMED alike
    assert flipped == ["lane-a", "lane-b"] and dp.merge_inventory(q) == 0
    assert lines(tmp_path)[0].startswith("DONE(0123456789ab) 12-13 lane-a")


# ------------------------------------------------------------------------------------------------------------- `ready` (lane hand-back)
import subprocess  # noqa: E402


def _git(wt, *a):
    mq.console_child.run_console(subprocess.run, ["git", "-C", str(wt), *a], check=True, capture_output=True)


def _repo(tmp, branch="claude/lane-x", commits=1):
    wt = tmp / "wt"
    wt.mkdir()
    _git(wt, "init", "-q", "-b", "main")
    _git(wt, "config", "user.email", "t@t")
    _git(wt, "config", "user.name", "t")
    (wt / "a.txt").write_text("a")
    _git(wt, "add", "a.txt")
    _git(wt, "commit", "-qm", "base")
    _git(wt, "update-ref", "refs/remotes/origin/main", "HEAD")
    _git(wt, "checkout", "-qb", branch)
    for i in range(commits):
        (wt / "a.txt").write_text(f"a{i}")
        _git(wt, "commit", "-qam", f"c{i}")
    return wt


def _report(tmp, wt, lint="0"):
    sha = mq.console_child.run_console(subprocess.run, ["git", "-C", str(wt), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    rows = tmp / "proofs" / wt.name / sha[:8] / "n1" / "rows.tsv"
    rows.parent.mkdir(parents=True, exist_ok=True)
    rows.write_text(f"unit\t0\nlint\t{lint}\n")
    return sha, rows


def test_ready_writes_ready_from_head_with_lint_report_and_finishes_the_brief(tmp_path):
    ops = tmp_path / "ops"
    ops.mkdir()
    wt = _repo(tmp_path)
    sha, rows = _report(tmp_path, wt)
    done = []
    code, line = mq.ready(ops, "lane-x", "did it", str(wt), proofs=str(tmp_path / "proofs"), finish=lambda o, i: done.append(i))
    assert code == 0 and done == ["lane-x"]
    e = mq.parse_line(lines(ops)[-1])
    assert (e.state, e.item, e.branch, e.sha) == ("READY", "lane-x", "claude/lane-x", sha) and e.launchable
    assert rows.as_posix() in line and "MEASURED" in line


def test_ready_refuses_dirty_tree_missing_or_failed_lint(tmp_path):
    ops = tmp_path / "ops"
    ops.mkdir()
    wt = _repo(tmp_path)
    nofin = lambda o, i: (_ for _ in ()).throw(AssertionError("finished"))   # noqa: E731
    code, why = mq.ready(ops, "lane-x", "s", str(wt), proofs=str(tmp_path / "proofs"), finish=nofin)
    assert code == 1 and "lint PASS" in why
    _report(tmp_path, wt, lint="1")
    assert mq.ready(ops, "lane-x", "s", str(wt), proofs=str(tmp_path / "proofs"), finish=nofin)[0] == 1
    (wt / "a.txt").write_text("dirty")
    code, why = mq.ready(ops, "lane-x", "s", str(wt), proofs=str(tmp_path / "proofs"), finish=nofin)
    assert code == 1 and "dirty" in why and not (ops / "merge-queue.txt").exists()


def test_ready_zero_commit_branch_is_no_op_and_never_open(tmp_path):
    ops = tmp_path / "ops"
    ops.mkdir()
    wt = _repo(tmp_path, commits=0)
    code, line = mq.ready(ops, "lane-x", "", str(wt), proofs=str(tmp_path / "none"), finish=lambda o, i: None)
    e = mq.parse_line(lines(ops)[-1])
    assert code == 0 and e.state == "NO-OP" and not e.open and not e.launchable


def test_ready_holds_not_for_main_briefs_and_mc1_port_branches(tmp_path):
    ops = tmp_path / "ops"
    (ops / "queue" / "running").mkdir(parents=True)
    (ops / "queue" / "running" / "lane-x.md").write_text("status: READY\n\nNOT FOR MAIN: look sheet only\n")
    wt = _repo(tmp_path)
    _report(tmp_path, wt)
    assert mq.ready(ops, "lane-x", "s", str(wt), proofs=str(tmp_path / "proofs"), finish=lambda o, i: None)[0] == 0
    assert mq.parse_line(lines(ops)[-1]).state == "HOLD-OWNER-LOOK" and not mq.parse_line(lines(ops)[-1]).open
    ops2 = tmp_path / "ops2"
    ops2.mkdir()
    wt2 = tmp_path / "wt2"
    wt2.mkdir()
    wt2 = _repo(wt2, branch="claude/mc1-port-wave9")
    _report(tmp_path, wt2)
    assert mq.ready(ops2, "mc1", "s", str(wt2), proofs=str(tmp_path / "proofs"), finish=lambda o, i: None)[0] == 0
    assert mq.parse_line(lines(ops2)[-1]).state == "HOLD-OWNER-LOOK"


def test_not_for_main_must_be_a_directive_line_not_a_mention():
    assert mq.NOT_FOR_MAIN.search("status: READY\n\nNOT FOR MAIN: look sheet only\n")
    assert mq.NOT_FOR_MAIN.search("- **NOT FOR MAIN** (owner look)")
    assert not mq.NOT_FOR_MAIN.search("writes HOLD-OWNER-LOOK for a branch whose brief says NOT FOR MAIN")


def test_claim_cap_takes_oldest_runtime_tips_and_all_tooling_tips(tmp_path):
    rt = [f"READY 12-15 rt{i} claude/rt{i} aa{i}{i}{i}{i} (r)" for i in range(5)]
    tool = "READY 12-15 tool claude/tool tttt9999 (t)"
    put(tmp_path, rt[0], rt[1], tool, rt[2], rt[3], rt[4])
    got = mq.claim(tmp_path, "w", None, 3, is_runtime=lambda e: e.item.startswith("rt"))
    assert [e.item for e in got] == ["rt0", "rt1", "tool", "rt2"]
    assert [e.item for e in mq.open_ready(tmp_path)] == ["rt3", "rt4"]
    assert len(mq.claim(tmp_path, "w2")) == 2                            # max_runtime None: unchanged, takes everything


def test_frozen_stack_round_trip_and_fallbacks(tmp_path):
    put(tmp_path, "CLAIMED(w) 12-15 a claude/a aaaa1111 (x)", "CLAIMED(w) 12-15 b claude/b bbbb2222 (x)")
    rec = mq.freeze(tmp_path, "w", "claude/stack-w", "feed1234", "G:/r")
    assert rec["specs"] == ["a:aaaa1111", "b:bbbb2222"] and mq.resumable_frozen(tmp_path) is None   # live merge: not yet orphaned
    assert mq.orphan_frozen(tmp_path, "other") is None and mq.orphan_frozen(tmp_path, "w")["orphaned"]
    assert mq.resumable_frozen(tmp_path) is None                                                    # lines still CLAIMED: nothing back at READY
    mq.transition(tmp_path, ("CLAIMED",), "READY", ["a:aaaa1111"])
    assert mq.resumable_frozen(tmp_path)["specs"] == ["a:aaaa1111"]
    mq.unfreeze(tmp_path)
    assert mq.resumable_frozen(tmp_path) is None
    (tmp_path / "state").mkdir(exist_ok=True)
    (tmp_path / "state" / "frozen-stack.json").write_text("garbage")
    assert mq.resumable_frozen(tmp_path) is None


def test_cli_unfreeze_accepts_window(tmp_path):
    mq.freeze(tmp_path, "merge-x", "b", "abc123")
    assert mq.main(["--ops-dir", str(tmp_path), "unfreeze", "--window", "merge-x"]) == 0
    assert mq.resumable_frozen(tmp_path, lambda s: False) is None


def test_default_stack_cap_is_five_runtime_tips():
    assert mq.MAX_RUNTIME_DEFAULT == 5


def test_transition_never_drops_a_ready_line_appended_during_its_write(tmp_path, monkeypatch):
    """#132: a lane appended READY after transition's snapshot check and before its os.replace; the replace wrote the old snapshot back and the
    lane's line was gone. All queue writes now hold one interprocess lock (the append waits), and each writer uses its own temp file."""
    import threading
    put(tmp_path, A1, B)
    late = "READY 12-19 lane-c claude/lane-c dddd4444 (late)"

    def raw_append(ops, ln):
        with (tmp_path / "merge-queue.txt").open("ab") as f:
            f.write((ln + "\n").encode("utf-8"))
    append = getattr(mq, "append_line", None) or raw_append   # origin/main had no locked append: the lane wrote the file directly
    real, tmps, threads = os.replace, [], []

    def racing_replace(src, dst):
        tmps.append(str(src))
        t = threading.Thread(target=append, args=(tmp_path, late))
        t.start()
        t.join(0.5)   # unlocked: the append lands now, before the replace; locked: it waits for this writer to finish
        threads.append(t)
        real(src, dst)
    monkeypatch.setattr(mq.os, "replace", racing_replace)
    assert [e.item for e in mq.transition(tmp_path, ("READY",), "CLAIMED(w)", ["lane-b"])] == ["lane-b"]
    threads[0].join(10)
    monkeypatch.setattr(mq.os, "replace", real)
    got = {e.item: e.state for e in mq.entries(tmp_path)}
    assert got == {"lane-a": "READY", "lane-b": "CLAIMED", "lane-c": "READY"}
    assert not tmps[0].endswith("merge-queue.txt.tmp")   # a per-writer temp name, never the shared .tmp two transitions clobbered
