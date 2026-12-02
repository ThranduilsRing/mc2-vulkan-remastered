"""MC2X's second support page (call-in tab) is written from the mc2xres prices; no prices means no page (stock = one page)."""
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "mc2x_import"))
import mc2x_import  # noqa: E402


def _pages(text):
    """Pages a support tab shows: page 1 is always the stock 8; page 2 exists only when the data file lists entries."""
    if text is None:
        return 1, []
    count = int(re.search(r"l Count = (\d+)", text).group(1))
    entries = re.findall(r"\[Entry(\d+)\]\s+st Label = \"(.+?)\"\s+st Pilot = \"(.+?)\"\s+l Cost = (\d+)\s+l ObjectNumber = (\d+)", text)
    assert len(entries) == count
    return 2, entries


def _table():
    return {desc: f"Purchase and deploy a thing for {cost} CBILLS  to a specified location."
            for (_l, _p, _o, desc), cost in zip(mc2x_import.SUPPORT_PAGE2, (80000, 5000, 20000, 250000, 40000, 25000, 220000, 15000, 20000, 20000))}


def test_mc2x_data_gives_two_pages_with_prices():
    pages, entries = _pages(mc2x_import.build_support_page(_table()))
    assert pages == 2 and len(entries) == 10
    assert {e[1]: int(e[3]) for e in entries}["LCAC"] == 250000
    assert {e[1]: int(e[4]) for e in entries}["STINGER"] == 1420


def test_no_prices_means_one_page():
    assert _pages(mc2x_import.build_support_page({}))[0] == 1
    assert _pages(mc2x_import.build_support_page({30691: "no price here"}))[0] == 1
