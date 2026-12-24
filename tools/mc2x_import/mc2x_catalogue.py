#!/usr/bin/env python3
"""mc2x_catalogue.py -- the mc2x.net single-mission catalogue (MODDING-07.2).

  fetch     read https://mc2x.net/Gaming/Single-Missions/ (or a saved copy, --html) and write the index
            data/defs/ui/mc2x_catalogue.json: title, installer stem, the mod id the importer gives the
            extracted folder, download/readme/screenshot links and Wolfman's remark (adapted = tested on
            MC2X R20+, wip = known issues). Metadata only: no installer bytes are fetched or committed.
  download  fetch named installers (title or stem) into a NEW empty directory and print their sha256.
            Installers are untrusted: never run them; extract with cicdec (as docs/release-campaigns.md does) and copy the
            mission folder into mods/ under the catalogue mod_id (docs/modding/IMPORT-CAMPAIGNS.md).

  py -3 -I tools/mc2x_import/mc2x_catalogue.py fetch --out data/defs/ui/mc2x_catalogue.json
  py -3 -I tools/mc2x_import/mc2x_catalogue.py download Amber "Lone Pine" --dir D:/mc2-tmp/<lane>/mc2x-dl

Every listed mission needs the mc2x-compat base (the page: "adapted to MC2X (R20+)"). Pure stdlib.
"""
from __future__ import annotations

import argparse
import datetime as _dt
import hashlib
import json
import re
import sys
import urllib.parse
import urllib.request
from html.parser import HTMLParser
from pathlib import Path

SCHEMA = "mc2x-catalogue/1"
SINGLE_MISSIONS_URL = "https://mc2x.net/Gaming/Single-Missions/"
INSTALLER_HOST = "www.wolfman-x.net"
USER_AGENT = "mc2-remaster-catalogue/1"


def _clean(text: str) -> str:
    return re.sub(r"\s+", " ", text.replace("\xa0", " ")).strip()


class _Rows(HTMLParser):
    """Collect table rows as [cell] where cell = (text, [href])."""

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.rows: list[list[tuple[str, list[str]]]] = []
        self._row: list[tuple[str, list[str]]] | None = None
        self._text: list[str] | None = None
        self._links: list[str] = []

    def handle_starttag(self, tag, attrs):
        if tag == "tr":
            self._row = []
        elif tag == "td" and self._row is not None:
            self._text, self._links = [], []
        elif tag == "a" and self._text is not None:
            href = dict(attrs).get("href")
            if href:
                self._links.append(href)

    def handle_endtag(self, tag):
        if tag == "td" and self._row is not None and self._text is not None:
            self._row.append((_clean("".join(self._text)), self._links))
            self._text = None
        elif tag == "tr" and self._row is not None:
            self.rows.append(self._row)
            self._row = None

    def handle_data(self, data):
        if self._text is not None:
            self._text.append(data)


def mod_id(stem: str) -> str:
    """The folder name tools/mc2_import/import_tool.py:_campaign_mod_id derives for an extracted '<stem>' folder."""
    return re.sub(r"[^A-Za-z0-9_.-]", "_", stem) or "imported-campaign"


def check_installer_url(url: str) -> str:
    """The installer file name of a wolfman-x.net mission installer link; ValueError for anything else."""
    parts = urllib.parse.urlsplit(url)
    name = urllib.parse.unquote(parts.path.rsplit("/", 1)[-1])
    if parts.scheme not in ("http", "https") or parts.hostname != INSTALLER_HOST or not parts.path.startswith("/missions/") \
            or not name.lower().endswith(".exe") or "/" in name or "\\" in name or name.startswith("."):
        raise ValueError(f"not a wolfman-x.net installer: {url}")
    return name


def parse_single_missions(page: str) -> list[dict]:
    p = _Rows()
    p.feed(page)
    out = []
    for row in p.rows:
        if len(row) < 4 or not row[0][1]:
            continue
        try:
            name = check_installer_url(row[0][1][0])
        except ValueError:
            continue
        stem = name[:-4]
        out.append({
            "title": row[0][0] or stem, "stem": stem, "mod_id": mod_id(stem), "download": row[0][1][0],
            "readme": row[1][1][0] if row[1][1] else "", "screenshot": row[2][1][0] if row[2][1] else "",
            "status": row[3][0].lower(),
        })
    return out


def document(missions: list[dict], fetched: str) -> dict:
    return {"schema": SCHEMA, "source": SINGLE_MISSIONS_URL, "fetched": fetched, "requires": "mc2x-compat",
            "missions": sorted(missions, key=lambda m: m["title"].lower())}


def prepare_download_dir(path: Path) -> Path:
    path = Path(path)
    if path.exists() and any(path.iterdir()):
        raise ValueError(f"download dir must be new or empty: {path}")
    path.mkdir(parents=True, exist_ok=True)
    return path


def _get(url: str) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=60) as r:
        return r.read()


def cmd_fetch(a) -> int:
    page = Path(a.html).read_text(encoding="utf-8", errors="replace") if a.html else _get(SINGLE_MISSIONS_URL).decode("utf-8", "replace")
    missions = parse_single_missions(page)
    if not missions:
        print("[mc2x-catalogue] no installer rows found (page layout changed?)", file=sys.stderr)
        return 2
    doc = document(missions, a.fetched or _dt.date.today().isoformat())
    Path(a.out).parent.mkdir(parents=True, exist_ok=True)
    Path(a.out).write_text(json.dumps(doc, indent=1, ensure_ascii=True) + "\n", encoding="utf-8", newline="\n")
    print(f"[mc2x-catalogue] {len(missions)} missions -> {a.out}")
    return 0


def cmd_download(a) -> int:
    doc = json.loads(Path(a.catalogue).read_text(encoding="utf-8"))
    by = {}
    for m in doc["missions"]:
        by[m["title"].lower()] = by[m["stem"].lower()] = m
    wanted = [by.get(n.lower()) for n in a.names]
    missing = [n for n, m in zip(a.names, wanted) if m is None]
    if missing:
        print("[mc2x-catalogue] not in the catalogue: " + ", ".join(missing), file=sys.stderr)
        return 2
    out = prepare_download_dir(Path(a.dir))
    for m in wanted:
        name = check_installer_url(m["download"])
        data = _get(m["download"])
        (out / name).write_bytes(data)
        print(f"[mc2x-catalogue] {m['mod_id']} {name} {len(data)} bytes sha256={hashlib.sha256(data).hexdigest()}")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    f = sub.add_parser("fetch")
    f.add_argument("--out", required=True)
    f.add_argument("--html", help="parse this saved page instead of fetching")
    f.add_argument("--fetched", help="date stamp to record (default today)")
    d = sub.add_parser("download")
    d.add_argument("names", nargs="+")
    d.add_argument("--dir", required=True, help="new empty directory (untrusted downloads)")
    d.add_argument("--catalogue", default=str(Path(__file__).resolve().parents[2] / "data/defs/ui/mc2x_catalogue.json"))
    a = ap.parse_args(argv)
    return cmd_fetch(a) if a.cmd == "fetch" else cmd_download(a)


if __name__ == "__main__":
    sys.exit(main())
