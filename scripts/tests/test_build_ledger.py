"""build_ledger: one row per build with an auto-detected reason; cold/long builds without one are 'unknown' and alarm (owner 12-17 12:05)."""
import csv
import os
import sys
import time

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import build_ledger as bl  # noqa: E402
from configure_ninja import NINJA  # noqa: E402

CACHE = "CMAKE_CXX_COMPILER:FILEPATH=C:/VS/VC/Tools/MSVC/{v}/bin/Hostx64/x64/cl.exe\nCMAKE_CXX_FLAGS:STRING={f}\nCMAKE_BUILD_TYPE:STRING=RelWithDebInfo\n"
EXPLAIN_ERR = "\n".join(
    [f"ninja explain: output mclib/x{i}.obj older than most recent input A:/Games/mc2-slot04/mclib/gameos.h (1 vs 2)" for i in range(30)]
    + ["ninja explain: mc2.exe is dirty", "ninja explain: output gameos/y.obj older than most recent input A:/Games/mc2-slot04/gameos/y.cpp (1 vs 2)"])
EXPLAIN_OUT = "\n".join(f"[{i}/32] CXX x{i}" for i in range(1, 33))


def make_tree(tmp_path, cache=True, log=True, version="14.44.1", flags="/O2"):
    t = tmp_path / "tree"
    t.mkdir()
    (t / "build.ninja").write_text("rule x\n")
    if cache:
        (t / "CMakeCache.txt").write_text(CACHE.format(v=version, f=flags))
    if log:
        (t / ".ninja_log").write_text("# ninja log v6\n1\t2\t3\told.obj\tabc\n")
    return t


def test_parse_explain_names_the_fanout_header():
    ex = bl.parse_explain(EXPLAIN_OUT, EXPLAIN_ERR)
    assert ex["edges"] == 32 and ex["top"] == ("A:/Games/mc2-slot04/mclib/gameos.h", 30) and ex["missing"] == 0
    assert bl.parse_explain("ninja: no work to do.\n", "")["edges"] == 0
    spread = "\n".join(f"ninja explain: output o{i}.obj older than most recent input A:/Games/mc2-slot04/src/f{i % 10}.cpp (1 vs 2)" for i in range(40))
    ex = bl.parse_explain("[1/40] x\n[40/40] y", spread)
    why = bl.detect_reason(bl.snapshot(os.path.dirname(__file__)), None, "incremental", 40, ex, None)
    assert "40 edges from 10 changed inputs (most: src/f0.cpp x4)" in why


@pytest.mark.skipif(not os.path.isfile(NINJA), reason="needs ninja")
def test_explain_names_the_header_though_the_manifest_is_always_due(tmp_path, monkeypatch):
    """12-22: cmake's CONFIGURE_DEPENDS makes build.ninja due at every build; `ninja -n` stopped there and a header fan-out read as a cache fault."""
    monkeypatch.setenv("MC2_BUILD_EDGES", "1")   # conftest.py turns the probe off
    t = tmp_path / "tree"
    t.mkdir()
    (t / "build.ninja").write_text("rule r\n  command = never-run\nrule regen\n  command = never-run\n  generator = 1\n"
                                   "build build.ninja: regen always\nbuild always: phony\n"
                                   + "".join(f"build o{i}.obj: r x{i}.cpp | hub.h\n" for i in range(30)))
    for name in [f"x{i}.cpp" for i in range(30)] + [f"o{i}.obj" for i in range(30)]:
        (t / name).write_text("")
    (t / "hub.h").write_text("")
    os.utime(t / "hub.h", (time.time() + 60,) * 2)
    ex = bl.explain(t, [f"o{i}.obj" for i in range(30)])
    assert ex["top"] == ("hub.h", 30) and ex["edges"] == 30
    assert "header fan-out: 30 edges because hub.h changed" in bl.detect_reason(bl.snapshot(t), None, "incremental", 30, ex, 4.0)
    assert not (t / bl.EXPLAIN_MANIFEST).exists()


def test_header_fanout_reason_and_edges_from_the_log(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_BUILD_REASON", raising=False)
    t = make_tree(tmp_path)
    snap = bl.snapshot(t)
    with (t / ".ninja_log").open("a") as fh:
        fh.writelines(f"5\t9\t10\tmclib/x{i}.obj\th\n" for i in range(32))
    ledger = tmp_path / "ledger.csv"
    monkeypatch.setenv("MC2_BUILD_LEDGER", str(ledger))
    row = bl.finish_ninja(str(tmp_path), "tree", snap, bl.parse_explain(EXPLAIN_OUT, EXPLAIN_ERR), 0, "8", 0.0, 0.0, None, None)
    assert row["kind"] == "incremental" and row["edges"] == 32
    assert row["reason"] == "header fan-out: 32 edges because mclib/gameos.h changed"
    rows = list(csv.DictReader(ledger.open()))
    assert rows[0]["tree"].endswith("/tree") and rows[0]["reason"].startswith("header fan-out")
    assert (t / bl.STATE_NAME).is_file()   # signature saved for the next build's toolchain/flags check


def test_cold_reasons_new_tree_cache_missing_and_wiped_log(tmp_path):
    snap = bl.snapshot(tmp_path / "nope")
    assert bl.classify(snap, None, 900, {}) == "cold" and bl.detect_reason(snap, None, "cold", 900, {}, None) == "new tree"
    t = make_tree(tmp_path, cache=False)
    snap = bl.snapshot(t)
    assert bl.detect_reason(snap, None, "cold", 900, {}, None) == "CMakeCache missing"
    (t / "CMakeCache.txt").write_text(CACHE.format(v="1", f="x"))
    (t / ".ninja_log").unlink()
    snap = bl.snapshot(t)
    assert bl.classify(snap, None, 900, {}) == "cold"
    assert ".ninja_log missing" in bl.detect_reason(snap, None, "cold", 900, {}, None)


def test_toolchain_and_flag_changes_are_named(tmp_path):
    t = make_tree(tmp_path)
    bl.save_state(t, bl.cache_signature(CACHE.format(v="14.43.0", f="/O2")))
    snap = bl.snapshot(t)   # the tree's cache now says 14.44.1
    assert "compiler/toolchain changed (14.43.0 -> 14.44.1)" in bl.detect_reason(snap, None, "incremental", 900, {}, None)
    bl.save_state(t, bl.cache_signature(CACHE.format(v="14.44.1", f="/Od")))
    assert bl.detect_reason(bl.snapshot(t), None, "incremental", 900, {}, None) == "CMake flags changed"


def test_miss_storm_and_waits(tmp_path):
    snap = bl.snapshot(make_tree(tmp_path))
    assert bl.hit_pct((100, 10), (110, 100)) == 10.0
    why = bl.detect_reason(snap, None, "incremental", 100, {}, 10.0, lock_wait_s=120, token_wait_s=61)
    assert why == "sccache miss storm (10% hits); tree lock wait 120s; token pool wait 61s"
    assert bl.detect_reason(snap, None, "incremental", 5, {}, 0.0) == ""   # a small build needs no reason


def test_unknown_only_when_a_reason_is_needed_and_caller_reason_wins(tmp_path, monkeypatch):
    p = tmp_path / "l.csv"
    monkeypatch.delenv("MC2_BUILD_REASON", raising=False)
    assert bl.record({"kind": "cold", "wall_s": 20, "tree": "t"}, p)["reason"] == "unknown"
    assert bl.record({"kind": "incremental", "wall_s": bl.LONG_S + 1, "tree": "t"}, p)["reason"] == "unknown"
    assert bl.record({"kind": "incremental", "wall_s": 40, "tree": "t"}, p)["reason"] == "incremental"
    assert bl.record({"kind": "noop", "wall_s": 1, "tree": "t"}, p)["reason"] == "no-op"
    monkeypatch.setenv("MC2_BUILD_REASON", "new slot seeded")
    assert bl.record({"kind": "cold", "wall_s": 900, "tree": "t", "reason": "new tree"}, p)["reason"] == "caller: new slot seeded [auto: new tree]"


def test_unexplained_window_and_alarm_detail(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_BUILD_REASON", raising=False)
    p = tmp_path / "l.csv"
    now = time.time()
    old = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(now - 5 * 3600))
    bl.record({"time": old, "kind": "cold", "wall_s": 900, "tree": "A:/old"}, p)              # outside the window
    bl.record({"kind": "cold", "wall_s": 900, "tree": "A:/x/build64-ninja", "who": "lane:x"}, p)   # unknown
    bl.record({"kind": "cold", "wall_s": 900, "tree": "A:/y", "reason": "new tree"}, p)        # explained
    bl.record({"kind": "incremental", "wall_s": 30, "tree": "A:/z"}, p)                        # short: needs none
    bad = bl.unexplained(bl.read_rows(p), now, 4 * 3600)
    assert [r["tree"] for r in bad] == ["A:/x/build64-ninja"]
    assert "A:/x/build64-ninja" in bl.alarm_detail(bad) and "MC2_BUILD_REASON" in bl.alarm_detail(bad)


def test_record_never_raises_on_an_unwritable_ledger(tmp_path):
    (tmp_path / "dir.csv").mkdir()
    assert bl.record({"kind": "cold", "wall_s": 1, "tree": "t"}, tmp_path / "dir.csv")["reason"] == "unknown"


def test_deploy_steps_record_pack_and_cook_rows(tmp_path, monkeypatch):
    monkeypatch.delenv("MC2_BUILD_REASON", raising=False)
    monkeypatch.delenv("MC2_BOX_MERGE", raising=False)
    ledger = tmp_path / "l.csv"
    monkeypatch.setenv("MC2_BUILD_LEDGER", str(ledger))
    assert bl.pack_row("OK unchanged packed inputs (repack skipped)", True)["kind"] == "noop"
    assert bl.pack_row("OK packed 3 packs, 9 textures converted", True) == {"kind": "cold", "reason": "pack inputs changed (receipt key differs)"}
    assert bl.pack_row("OK packed 3 packs", False)["reason"] == "no pack receipt (first pack of this install)"
    with bl.step("pack-assets", str(tmp_path), "F:\\inst\\x") as row:
        row.update(bl.pack_row("OK packed 3 packs", True))
    with bl.step("tree-cook", str(tmp_path), "F:/inst/x"):
        pass
    rows = bl.read_rows(ledger)
    assert [(r["kind"], r["tree"], r["reason"]) for r in rows] == [("cold", "F:/inst/x", "pack inputs changed (receipt key differs)"),
                                                                   ("incremental", "F:/inst/x", "incremental")]
    assert rows[0]["who"].startswith("deploy:") and rows[0]["who"].endswith(" pack-assets")
