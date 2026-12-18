"""tools/mc2x_import/mc2x_catalogue.py: the mc2x.net single-mission catalogue (MODDING-07.2) and the checked-in
index data/defs/ui/mc2x_catalogue.json. Offline: inline HTML shaped like the live page; no network.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mc2x_import"))
sys.path.insert(0, str(ROOT / "tools" / "mc2_import"))
import mc2x_catalogue as cat  # noqa: E402
import import_tool  # noqa: E402

ROW = ('<tr class="cm_table"><td class="cm_table cm_firstcol"><p><a href="http://www.wolfman-x.net/missions/{f}.exe" '
       'class="cm_anchor">{t}</a></p></td><td class="cm_table"><p><a href="http://www.wolfman-x.net/infos/{f}_readme.txt">'
       '<span>{t}</span></a></p></td><td class="cm_table"><p><a href="http://www.wolfman-x.net/screenshots/{s}_screenshot.jpg">'
       '{t}</a></p></td><td class="cm_table cm_lastcol"><p><span>{r}</span></p></td></tr>')
HEAD = ('<table class="cm_table"><tbody><tr class="cm_table cm_firstrow"><td><h2><strong>Download</strong></h2></td>'
        '<td><h2>Information</h2></td><td><h2>Screenshot</h2></td><td><h2>Remarks*</h2></td></tr>')
PAGE = ("<html><body><a href=\"/Gaming/Single-Missions/\">Single Missions</a>" + HEAD
        + ROW.format(f="1%20Hour%202%20Fame", t="1 Hour 2 Fame", s="1h2fame", r="adapted")
        # the live page nests some titles in a span and pads with a non-breaking space
        + ROW.format(f="Amber", t="<span>Amber</span>", s="amber", r="adapted").replace('<p><a', '<p><span>\xa0</span><a', 1)
        + ROW.format(f="Kenron%20Xmore", t="Kenron  Xmore", s="kenron", r="wip")
        + "</tbody></table><p>* only those missions are listed that are not used in any campaign</p></body></html>")


def test_parse_reads_every_row_with_its_links_and_remark():
    rows = cat.parse_single_missions(PAGE)
    assert [r["title"] for r in rows] == ["1 Hour 2 Fame", "Amber", "Kenron Xmore"]
    first = rows[0]
    assert first == {
        "title": "1 Hour 2 Fame", "stem": "1 Hour 2 Fame", "mod_id": "1_Hour_2_Fame",
        "download": "http://www.wolfman-x.net/missions/1%20Hour%202%20Fame.exe",
        "readme": "http://www.wolfman-x.net/infos/1%20Hour%202%20Fame_readme.txt",
        "screenshot": "http://www.wolfman-x.net/screenshots/1h2fame_screenshot.jpg",
        "status": "adapted",
    }
    assert rows[2]["status"] == "wip"


def test_mod_id_is_what_the_importer_names_the_extracted_folder(tmp_path):
    for row in cat.parse_single_missions(PAGE):
        assert row["mod_id"] == import_tool._campaign_mod_id(str(tmp_path / row["stem"]))


def test_header_and_non_installer_rows_are_skipped():
    assert cat.parse_single_missions(HEAD + "</table>") == []
    assert cat.parse_single_missions("<table><tr><td><a href='http://x/readme.txt'>x</a></td></tr></table>") == []


def test_document_is_sorted_and_names_its_source_and_base():
    doc = cat.document(cat.parse_single_missions(PAGE)[::-1], fetched="2026-12-17")
    assert doc["schema"] == cat.SCHEMA and doc["source"] == cat.SINGLE_MISSIONS_URL
    assert doc["requires"] == "mc2x-compat" and doc["fetched"] == "2026-12-17"
    assert [m["title"] for m in doc["missions"]] == ["1 Hour 2 Fame", "Amber", "Kenron Xmore"]


def test_download_refuses_foreign_hosts_and_non_installers(tmp_path):
    with pytest.raises(ValueError, match="not a wolfman-x.net installer"):
        cat.check_installer_url("http://example.com/missions/Amber.exe")
    with pytest.raises(ValueError, match="not a wolfman-x.net installer"):
        cat.check_installer_url("http://www.wolfman-x.net/infos/Amber_readme.txt")
    assert cat.check_installer_url("https://www.wolfman-x.net/missions/Amber.exe") == "Amber.exe"


def test_download_dir_must_be_new_and_empty(tmp_path):
    (tmp_path / "x").mkdir()
    (tmp_path / "x" / "junk").write_text("1")
    with pytest.raises(ValueError, match="empty"):
        cat.prepare_download_dir(tmp_path / "x")
    assert cat.prepare_download_dir(tmp_path / "new").is_dir()


CHECKED_IN = ROOT / "data" / "defs" / "ui" / "mc2x_catalogue.json"


def test_checked_in_catalogue_is_well_formed():
    doc = json.loads(CHECKED_IN.read_text(encoding="utf-8"))
    missions = doc["missions"]
    assert doc["schema"] == cat.SCHEMA and doc["requires"] == "mc2x-compat"
    assert len(missions) == 61, "the 2026-12-17 page lists 61 single missions; refetch and update this pin together"
    titles = [m["title"] for m in missions]
    assert titles == sorted(titles, key=str.lower) and len(set(titles)) == len(titles)
    assert len({m["mod_id"] for m in missions}) == len(missions)
    for m in missions:
        cat.check_installer_url(m["download"])
        assert m["status"] in ("adapted", "wip")
