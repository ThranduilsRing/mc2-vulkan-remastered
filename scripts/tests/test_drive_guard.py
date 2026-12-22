"""drive_guard: G: needs the SSD marker, E: (archive HDD) takes bulk output only under E:/mc2-live, fast roots never on a network or huge drive."""
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from smoke_lib import drive_guard as g  # noqa: E402
from smoke_lib.paths import SCRATCH_ROOT  # noqa: E402

TB = 2**40


def probes(drive_type=3, total=1 * TB, media="SSD", marker=True):
    return dict(is_windows=True, drive_type=lambda d: drive_type, total_bytes=lambda d: total, media_type=lambda d: media,
                exists=lambda p: marker)


def test_g_unmounted_refused_with_new_homes():
    with pytest.raises(g.DriveRefused) as ex:
        g.check("G:/mc2-tmp/dispatch", g.FAST, **probes(drive_type=1))
    assert "not mounted" in str(ex.value) and SCRATCH_ROOT in str(ex.value) and "E:/mc2-live" in str(ex.value)
    assert isinstance(ex.value, OSError)   # dispatch's launch-failed path catches OSError


def test_g_without_marker_refused_even_for_bulk():
    assert "marker" in g.refusal("G:/mc2-proofs/x", g.BULK, **probes(marker=False))


def test_g_archive_hdd_refused_even_with_marker():
    assert "TiB" in g.refusal("G:/mc2-tmp", g.FAST, **probes(total=16 * TB))
    assert "HDD" in g.refusal("G:/mc2-tmp", g.FAST, **probes(media="HDD"))


def test_g_replacement_ssd_with_marker_allowed():
    assert g.check("G:/mc2-tmp/slot01", g.FAST, **probes()) == "G:/mc2-tmp/slot01"


def test_e_hdd_fast_refused_bulk_only_under_live():
    p = probes(total=16 * TB, media="HDD", marker=False)
    assert "archive HDD" in g.refusal("E:/mc2-tmp", g.FAST, **p)
    assert g.refusal("E:/mc2-live/proofs/lane", g.BULK, **p) is None
    assert g.refusal("e:\\mc2-live", g.BULK, **p) is None
    assert "mc2-live" in g.refusal("E:/Movies/x", g.BULK, **p)
    assert g.refusal("E:/mc2-live-other", g.BULK, **p) is not None


def test_fast_refused_on_network_or_huge_drive_bulk_allowed():
    assert "network" in g.refusal("N:/mc2-tmp", g.FAST, **probes(drive_type=4))
    assert g.refusal("N:/mc2-proofs", g.BULK, **probes(drive_type=4)) is None
    assert "TiB" in g.refusal("H:/mc2-tmp", g.FAST, **probes(total=16 * TB))


def test_ssd_homes_and_relative_paths_allowed():
    for path in ("D:/mc2-tmp/wt-pool-01", "A:/mc2-tmp/x", "relative/dir"):
        assert g.refusal(path, g.FAST, **probes(marker=False)) is None


def test_non_windows_never_refused_and_bad_kind_raises():
    assert g.refusal("G:/mc2-tmp", g.FAST, is_windows=False) is None
    with pytest.raises(ValueError):
        g.refusal("A:/x", "slow")


@pytest.mark.skipif(os.name != "nt", reason="live Windows drive probe")
def test_live_probe_runs(monkeypatch):
    monkeypatch.setenv("MC2_DRIVE_GUARD_LIVE", "1")
    assert g.refusal("G:/mc2-tmp", g.FAST) is not None or os.path.exists("G:/" + g.MARKER)
    assert g.refusal("A:/mc2-tmp", g.FAST) is None or "TiB" in g.refusal("A:/mc2-tmp", g.FAST)
