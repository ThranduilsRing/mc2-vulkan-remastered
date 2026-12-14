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
