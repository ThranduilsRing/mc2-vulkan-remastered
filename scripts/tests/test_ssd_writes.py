"""ssd_writes (SSD-WEAR-1215): 24 h write budget from the since-boot disk counters, reboot-safe, and the watchdog alarm it feeds."""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "ops"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import ssd_writes as sw  # noqa: E402
import watchdog as wd  # noqa: E402

NOW = 1_800_000_000.0
WMIC = ("Node,DiskWriteBytesPersec,Name\n\nPC,1475204464128,4 C:\n\nPC,1506504164352,1 A:\n\nPC,9677940173312,3 G:\n"
        "PC,34816,5 K:\nPC,12464192512,6\nPC,12844857614336,_Total\n")


def test_parse_wmic_maps_drive_letters_and_skips_total_and_unlettered():
    got = sw.parse_wmic(WMIC)
    assert got == {"C:": 1475204464128, "A:": 1506504164352, "G:": 9677940173312, "K:": 34816}
    assert sw.parse_wmic("Node,DiskWriteBytesPersec,Name\nPC,5,0 E: F:\n") == {"E:": 5, "F:": 5}


def test_totals_sum_deltas_inside_24h_and_survive_a_reboot(tmp_path):
    f = tmp_path / "ssd.json"
    gb = int(sw.GB)
    sw.record(f, NOW - 30 * 3600, {"G:": 0})               # outside the window: ignored
    sw.record(f, NOW - 20 * 3600, {"G:": 100 * gb})
    sw.record(f, NOW - 10 * 3600, {"G:": 700 * gb})       # +600
    s = sw.record(f, NOW, {"G:": 300 * gb})                # reboot: counter restarted, +300 since boot
    tot, cov = sw.totals(s, NOW)
    assert tot == {"G:": 900 * gb} and cov == 20 * 3600
    assert sw.over_budget(tot, cov, {"G:": 1500}) == {}
    assert sw.over_budget(tot, cov, {"G:": 800}) == {"G:": 900}


def test_short_history_is_scaled_and_less_than_an_hour_never_alarms():
    gb = int(sw.GB)
    assert sw.over_budget({"G:": 100 * gb}, 2 * 3600, {"G:": 1000}) == {"G:": 1200}   # 100 GB in 2 h = 1.2 TB/day
    assert sw.over_budget({"G:": 900 * gb}, 1800, {"G:": 1000}) == {}


def test_top_writers_names_recent_private_bytes_not_hardlinks(tmp_path):
    root = tmp_path / "installs"
    (root / "merge-x-sim").mkdir(parents=True)
    big = root / "merge-x-sim" / "loose.mc2pak"
    big.write_bytes(b"\0" * 2_000_000)
    os.link(big, root / "merge-x-sim" / "linked.bin")          # nlink 2: costs no write, never counted
    (root / "old").mkdir()
    os.utime(root / "old", (NOW - 3 * 86400, NOW - 3 * 86400))
    old_gb = sw.GB
    try:
        sw.GB = 1e6   # MB units so the fixture stays small
        top = sw.top_writers(NOW if NOW > big.stat().st_mtime else big.stat().st_mtime + 1, roots=[str(root)])
    finally:
        sw.GB = old_gb
    assert top == []   # both links of the pak have nlink 2 now: nothing private was written
    (root / "merge-x-sim" / "private.bin").write_bytes(b"\0" * 3_000_000)
    sw.GB = 1e6
    try:
        top = sw.top_writers(big.stat().st_mtime + 1, roots=[str(root)])
    finally:
        sw.GB = old_gb
    assert top == [(3.0, (root / "merge-x-sim").as_posix())]


def test_detail_names_the_overage_and_the_top_writer():
    over = {"gb": {"G:": 2000}, "covered_h": 24.0, "over": {"G:": 2000}, "top": [(532.0, "G:/mc2-installs/merge-x-sim")], "err": None}
    assert "OVER" in sw.detail(over) and "merge-x-sim 532.0 GB" in sw.detail(over)
    assert "OVER" not in sw.detail(dict(over, over={}, top=[]))


def test_collect_ssd_never_raises(monkeypatch, tmp_path):
    monkeypatch.setattr(sw, "collect", lambda *a, **k: (_ for _ in ()).throw(RuntimeError("boom")))
    r = wd.collect_ssd(wd.Paths(tmp_path), NOW)
    assert r["over"] == {} and "boom" in r["err"]
