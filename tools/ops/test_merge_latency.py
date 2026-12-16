import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import merge_latency  # noqa: E402


def test_finish_flips_ready_line_and_records(tmp_path):
    q = tmp_path / "merge-queue.txt"
    q.write_text("DONE(aaaa) 12-14 old b1 x\nREADY 12-14 item-a br-a 1234 (s)\nREADY 12-14 item-b br-b 5678 (s)\n", encoding="utf-8")
    assert merge_latency.flip_done(tmp_path, ["item-a"], "0123456789abcdef") == ["item-a"]
    assert q.read_text(encoding="utf-8").splitlines() == [
        "DONE(aaaa) 12-14 old b1 x", "DONE(0123456789ab) 12-14 item-a br-a 1234 (s)", "READY 12-14 item-b br-b 5678 (s)"]
    assert merge_latency.flip_done(tmp_path, ["item-a"], "ff") == []   # already DONE: nothing open
    assert merge_latency.main(["--ops-dir", str(tmp_path), "finish", "--sha", "deadbeef0000", "item-b"]) == 0
    assert "DONE(deadbeef0000) 12-14 item-b" in q.read_text(encoding="utf-8")
    assert len(merge_latency.rows(tmp_path)) == 1


def test_selector_item_sha_gets_its_ready_time_and_backfills_old_rows(tmp_path):
    import json
    (tmp_path / "state").mkdir()
    seen = {"a": {"item": "x-1", "first": 1000.0, "line": "READY 12-16 x-1 br aaaaaaaaaaaa11"}, "b": {"item": "x-1", "first": 5000.0, "line": "READY 12-16 x-1 br bbbbbbbbbbbb22"},
            "c": {"item": "y-2", "first": 2000.0, "line": "READY 12-16 y-2 br cccccccccccc33"}}
    (tmp_path / "state" / "dispatch.json").write_text(json.dumps({"ready_seen": seen}), encoding="utf-8")
    assert merge_latency.ready_ts_for(tmp_path, "x-1:bbbbbbbbbbbb22") == 5000.0     # requeue: the line with that sha
    assert merge_latency.ready_ts_for(tmp_path, "x-1") == 1000.0
    assert merge_latency.ready_ts_for(tmp_path, "y-2:deadbeefdead") == 2000.0       # unknown sha: falls back to the item
    row = merge_latency.record(tmp_path, "x-1:bbbbbbbbbbbb22", "pushsha00000", now=5600.0)
    assert row["item"] == "x-1" and row["minutes"] == "10.0"
    # an old blank row written by the selector bug is counted, not dropped
    import csv
    with merge_latency.csv_path(tmp_path).open("a", newline="", encoding="utf-8") as f:
        csv.writer(f).writerow(["2026-12-16", "y-2:cccccccccccc33", "", "3200", "", "p"])
    st = merge_latency.stats(tmp_path, now=5600.0)
    assert st["n"] == 1   # date filter uses local today of now=5600 (1970): only same-date rows
    st = merge_latency.stats(tmp_path, now=5600.0, since_s=10 ** 9)
    assert st["n"] == 2 and sorted(round(x) for x in [st["median"] * 2 - st["max"], st["max"]]) == [10, 20]
