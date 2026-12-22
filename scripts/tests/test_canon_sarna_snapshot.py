"""tools/canon_variants/sarna_snapshot.py: parse rules on inline page fragments (offline; never fetches)."""
from __future__ import annotations

import json
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "canon_variants"))

import make_table as mk  # noqa: E402
import sarna_snapshot as sn  # noqa: E402


def infobox(model, bv):
    return (f'<tr><th class="infobox-label">Model</th><td class="infobox-data">{model}<sup class="reference">[1]</sup></td></tr>'
            f'<tr><th class="infobox-label">B.V. (2.0)</th><td class="infobox-data">{bv}<sup>[2]</sup></td></tr>')


def head(level, ident):
    return f'<h{level}><span class="mw-headline" id="{ident}">{ident}</span></h{level}>'


def entry(label, text):
    return f"<ul><li><dl><dt>{label}</dt>\n<dd>{text}</dd></dl></li></ul>"


IS_PAGE = (infobox("AS7-D", "1,893") + head(2, "Variants")
           + entry("AS7-K", "An upgrade. BV (2.0) = 2,175<sup>[3]</sup>")
           + entry("AS7-D", "Listed again. BV (2.0) = 1,893")
           + entry("Dual cockpit refits", "A group heading. BV (2.0) = 1")
           + entry("AS7-X", "No battle value printed.")
           + head(3, "Custom_Variants") + entry("AS7-D-H", "Hero. BV (2.0) = 2,000")
           + head(3, "Apocryphal_Variants") + entry("AS7-GAME", "Video game. BV (2.0) = 9")
           + head(2, "Design_Quirks") + entry("NOT-A-VARIANT", "BV (2.0) = 5"))

OMNI_PAGE = (infobox("Prime", "2,737") + head(2, "Weapons_and_Equipment")
             + head(3, "Alternate_Configurations")
             + entry("Alternate Configuration A", "BV (2.0) = 2,854")
             + entry("Pryde", "BV (2.0) = 2,900")
             + head(2, "Design_Quirks"))


def test_inner_sphere_page_keeps_canon_and_custom_rows_only():
    rows = sn.parse_page("atlas", IS_PAGE, "Atlas")
    assert [(r["label"], r["bv"]) for r in rows] == [
        ("AS7-D", 1893), ("AS7-K", 2175), ("AS7-X", -1), ("AS7-D-H", 2000)]
    assert all(r["stem"] == "atlas" for r in rows)


def test_omni_configurations_take_the_mc2_name():
    rows = sn.parse_page("madcat", OMNI_PAGE, "Mad Cat")
    assert [(r["label"], r["bv"]) for r in rows] == [("Mad Cat Prime", 2737), ("Mad Cat A", 2854), ("Pryde", 2900)]


def test_inner_sphere_omni_configurations_and_base_label():
    page = infobox("(base)", "2,927") + head(2, "Variants") + entry("Alternate Configuration B", "BV (2.0) = 1,484")
    rows = sn.parse_page("kodiak", page, "Kodiak")
    assert [r["label"] for r in rows] == ["Kodiak", "Kodiak B"]


def test_snapshot_rows_feed_make_table(tmp_path):
    rows = sn.parse_page("atlas", IS_PAGE, "Atlas") + sn.parse_page("madcat", OMNI_PAGE, "Mad Cat")
    text = mk.build_table(json.loads(json.dumps(rows)))
    assert text.splitlines()[:3] == ["CanonVariants 1", "Count 7", "atlas|AS7-D|1893"]


def test_unmapped_and_vehicle_stems_are_skipped_not_invented(tmp_path, monkeypatch):
    monkeypatch.setattr(sn, "fetch", lambda title, cache: (_ for _ in ()).throw(AssertionError("no fetch expected")))
    out = tmp_path / "snap.json"
    assert sn.main([str(out), "--stems", "bulldog,nosuchstem"]) == 1
    assert json.loads(out.read_text(encoding="utf-8")) == []
    report = json.loads(out.with_suffix(".report.json").read_text(encoding="utf-8"))
    assert report["skipped"] == {"bulldog": "no canon BattleMech page", "nosuchstem": "unmapped"}


def test_checked_in_table_counts_match_its_header():
    lines = (REPO / "data" / "defs" / "ui" / "canon_variants.txt").read_text(encoding="utf-8").splitlines()
    assert lines[0] == "CanonVariants 1"
    assert int(lines[1].split()[1]) == len(lines) - 2
    stems = {line.split("|")[0] for line in lines[2:]}
    assert stems <= {stem for stem, page in sn.STEM_PAGES.items() if page}


def _pages(monkeypatch, failing):
    def fake(title, cache):
        if title in failing:
            raise TimeoutError("timed out")
        return IS_PAGE
    monkeypatch.setattr(sn, "fetch", fake)


def test_total_fetch_failure_keeps_the_existing_snapshot(tmp_path, monkeypatch):
    out = tmp_path / "snap.json"
    out.write_text('[{"stem": "atlas"}]\n', encoding="utf-8")
    _pages(monkeypatch, failing={sn.STEM_PAGES["atlas"][0]})
    assert sn.main([str(out), "--stems", "atlas"]) == 1
    assert out.read_text(encoding="utf-8") == '[{"stem": "atlas"}]\n'
    assert not out.with_suffix(".report.json").exists()


def test_partial_fetch_failure_fails_and_keeps_the_existing_snapshot(tmp_path, monkeypatch):
    out = tmp_path / "snap.json"
    out.write_text('[{"stem": "complete"}]\n', encoding="utf-8")
    _pages(monkeypatch, failing={sn.STEM_PAGES["anubis"][0]})
    assert sn.main([str(out), "--stems", "atlas,anubis"]) == 1
    assert out.read_text(encoding="utf-8") == '[{"stem": "complete"}]\n'
