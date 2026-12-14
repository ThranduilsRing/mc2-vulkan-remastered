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
