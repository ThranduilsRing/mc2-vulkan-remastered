"""Fetch the owner-local Sarna snapshot that make_table.py turns into the canon variant table (GAMEPLAY-10).

For every MC2 chassis stem mapped in STEM_PAGES this reads the Sarna.net chassis page and keeps:
  - the infobox model (the page's primary design) with its infobox "B.V. (2.0)";
  - every <dt> entry of the canon variant sections (Variants, Alternate Configurations), with the first
    "BV (2.0) = N" of its <dd> text, or -1 when the entry prints none.
Custom/Apocryphal sections and everything after them are skipped. Omni configurations ("Prime",
"Alternate Configuration A") are labelled "<MC2 name> <config>" (e.g. "Mad Cat A") so they share the
stock MC2 names' key; Inner Sphere designations ("AS7-D") are kept as Sarna writes them.

Never invents a row: a stem without a page (vehicle, MC2-only design) is reported as skipped, and a page
that fails to fetch or parse is reported, not guessed.

Usage: py -3 tools/canon_variants/sarna_snapshot.py OUT.json [--cache DIR] [--stems a,b,...]
OUT.json is a plain list of {stem,label,bv} (make_table.py input); a "<OUT>.report.json" sidecar lists
the source, the per-stem counts and the skipped stems. Keep both outside the repo.
"""
from __future__ import annotations

import argparse
import html
import json
import re
import sys
import time
import urllib.parse
import urllib.request
from pathlib import Path

SOURCE = "https://www.sarna.net/wiki/"

# stem -> (Sarna page title, MC2 name used to prefix Omni configurations). None = no canon BattleMech page.
# RE-VERIFY each mapping on the page (mass/class) before trusting a row; this is the one hand-written table here.
STEM_PAGES: dict[str, tuple[str, str] | None] = {
    "anubis": ("Anubis", "Anubis"),
    "assassin": ("Assassin", "Assassin"),
    "atlas": ("Atlas", "Atlas"),
    "avatar": ("Avatar_(BattleMech)", "Avatar"),
    "awesome": ("Awesome", "Awesome"),
    "battlemaster": ("BattleMaster", "BattleMaster"),
    "bloodasp": ("Blood_Asp", "Blood Asp"),
    "bloodasp2": ("Blood_Asp", "Blood Asp"),
    "bushwacker": ("Bushwacker", "Bushwacker"),
    "catapult": ("Catapult", "Catapult"),
    "cauldron": ("Ebon_Jaguar_(Cauldron-Born)", "Cauldron-Born"),
    "centurion": ("Centurion_(BattleMech)", "Centurion"),
    "chimera": ("Chimera_(BattleMech)", "Chimera"),
    "cougar": ("Cougar", "Cougar"),
    "cyclops": ("Cyclops", "Cyclops"),
    "dragon": ("Dragon", "Dragon"),
    "enfield": ("Enfield", "Enfield"),
    "enforcer": ("Enforcer", "Enforcer"),
    "executioner": ("Executioner_(Gladiator)", "Executioner"),
    "firemoth": ("Fire_Moth_(Dasher)", "Fire Moth"),
    "firestarter": ("Firestarter_(BattleMech)", "Firestarter"),
    "flashman": ("Flashman", "Flashman"),
    "flea": ("Flea", "Flea"),
    "gargoyle": ("Gargoyle_(Man_O%27_War)", "Gargoyle"),
    "hellhound": ("Conjurer_(Hellhound)", "Hellhound"),
    "hellspawn": ("Hellspawn", "Hellspawn"),
    "highlander": ("Highlander", "Highlander"),
    "highlander2c": ("Highlander_IIC", "Highlander IIC"),
    "hollander": ("Hollander", "Hollander"),
    "hollander2": ("Hollander_II", "Hollander II"),
    "hunchback": ("Hunchback", "Hunchback"),
    "hunchbackiic": ("Hunchback_IIC", "Hunchback IIC"),
    "jaegermech": ("JagerMech", "JagerMech"),
    "jaegermech3": ("JagerMech_III", "JagerMech III"),
    "jenner": ("Jenner", "Jenner"),
    "jenner2c": ("Jenner_IIC", "Jenner IIC"),
    "jevelin": ("Javelin", "Javelin"),
    "kodiak": ("Kodiak", "Kodiak"),
    "laohu": ("Lao_Hu", "Lao Hu"),
    "locust": ("Locust", "Locust"),
    "loki": ("Hellbringer_(Loki)", "Loki"),
    "longbow": ("Longbow", "Longbow"),
    "madcat": ("Timber_Wolf_(Mad_Cat)", "Mad Cat"),
    "marauder": ("Marauder", "Marauder"),
    "marauder2c": ("Marauder_IIC", "Marauder IIC"),
    "menshen": ("Men_Shen", "Men Shen"),
    "orion": ("Orion", "Orion"),
    "orion2c": ("Orion_IIC", "Orion IIC"),
    "puma": ("Adder_(Puma)", "Puma"),
    "raven": ("Raven", "Raven"),
    "rifleman": ("Rifleman", "Rifleman"),
    "ryoken": ("Stormcrow_(Ryoken)", "Ryoken"),
    "shadowcat": ("Shadow_Cat", "Shadow Cat"),
    "shayu": ("Sha_Yu", "Shayu"),
    "shootist": ("Shootist", "Shootist"),
    "starslayer": ("Starslayer", "Starslayer"),
    "thor": ("Summoner_(Thor)", "Thor"),
    "uller": ("Kit_Fox_(Uller)", "Uller"),
    "urbanmech": ("UrbanMech", "UrbanMech"),
    "victor": ("Victor", "Victor"),
    "vulcan": ("Vulcan_(BattleMech)", "Vulcan"),
    "vulture": ("Mad_Dog_(Vulture)", "Vulture"),
    "warhawk": ("Warhawk_(Masakari)", "Warhawk"),
    "werewolf": ("Werewolf_(BattleMech)", "Werewolf"),
    "wolfhound": ("Wolfhound", "Wolfhound"),
    "wolfhound2c": ("Wolfhound_IIC", "Wolfhound IIC"),
    "zeus": ("Zeus", "Zeus"),
    # No canon BattleMech page: combat vehicles, or MC2/expansion-only designs (RE-VERIFY when the stem list is frozen).
    "bulldog": None, "call4strike": None, "clanlrmc": None, "condor": None, "hellcat": None, "hunter": None,
    "jfbroadsword": None, "lightning": None, "lrmc": None, "pegasus": None, "pollux": None, "rommel": None,
    "schrek": None, "shockmaster": None, "slayer1": None, "slayerhawk": None, "storm": None, "tantal": None,
    "thunderstorm": None, "undertaker": None,
}

# Sarna's "Custom" sections are canon one-off/hero designs from official sources; "Apocryphal" ones (video games) are not canon.
CANON_SECTIONS = ("Variants", "Alternate_Configurations", "Configurations", "Primary_Configuration",
                  "Custom_Variants", "Custom_Configurations")
STOP_SECTIONS = ("Apocryphal_Variants", "Apocryphal_Configurations")
# A <dt> that names a group of entries, not one design ("Dual cockpit refits", "Training variants").
GROUP_RE = re.compile(r"\b(refits|variants|configurations|models)\b", re.I)
BV_RE = re.compile(r"BV \(2\.0\)\s*=\s*([0-9][0-9,]*)")
TAG_RE = re.compile(r"<[^>]+>")
REF_RE = re.compile(r"<sup[^>]*>.*?</sup>", re.S)   # footnote markers: [1], [See Notes]
BRACKET_RE = re.compile(r"\[[^\]]*\]")
HEADLINE_RE = re.compile(r'<h([23])[^>]*>\s*<span class="mw-headline" id="([^"]+)"')
DT_RE = re.compile(r"<dt>(.*?)</dt>\s*<dd>(.*?)</dd>", re.S)
INFOBOX_RE = re.compile(r'infobox-label[^>]*>(.*?)</th>\s*<td[^>]*>(.*?)</td>', re.S)


def text_of(fragment: str) -> str:
    plain = html.unescape(TAG_RE.sub("", REF_RE.sub("", fragment)))
    return " ".join(BRACKET_RE.sub("", plain).split())


def bv_of(fragment: str) -> int:
    match = BV_RE.search(text_of(fragment))
    return int(match.group(1).replace(",", "")) if match else -1


def omni_label(raw: str, name: str) -> str | None:
    """'Prime' / 'Alternate Configuration A' -> '<name> Prime' / '<name> A'; None for a non-configuration label."""
    if raw == "Prime":
        return f"{name} Prime"
    match = re.fullmatch(r"Alternate Configuration (\S+)", raw)
    return f"{name} {match.group(1)}" if match else None


def canon_sections(page: str) -> list[str]:
    """HTML of each canon variant section, ending at the next headline (Custom/Apocryphal and later h2s excluded)."""
    heads = [(m.start(), m.group(1), m.group(2)) for m in HEADLINE_RE.finditer(page)]
    out = []
    for i, (start, level, ident) in enumerate(heads):
        if ident not in CANON_SECTIONS:
            continue
        end = len(page)
        for later_start, later_level, later_ident in heads[i + 1:]:
            if later_ident in CANON_SECTIONS:
                continue
            if later_ident in STOP_SECTIONS or later_level <= level or later_level == "2":
                end = later_start
                break
        out.append(page[start:end])
    return out


def parse_page(stem: str, page: str, name: str) -> list[dict]:
    rows: list[dict] = []
    infobox = {text_of(k): v for k, v in INFOBOX_RE.findall(page)}
    model = text_of(infobox.get("Model", ""))
    if model.lower() == "(base)":   # Kodiak: the infobox names its base design "(base)"
        model = name
    omni = model == "Prime"
    if model:
        bv_text = text_of(infobox.get("B.V. (2.0)", ""))
        bv = int(bv_text.replace(",", "")) if re.fullmatch(r"[0-9][0-9,]*", bv_text) else -1
        rows.append({"stem": stem, "label": omni_label(model, name) if omni else model, "bv": bv})
    for section in canon_sections(page):
        for dt, dd in DT_RE.findall(section):
            raw = text_of(dt)
            if not raw or '"' in raw or "|" in raw or GROUP_RE.search(raw):
                continue
            # Inner Sphere Omnis (Men Shen MS1-O) list "Alternate Configuration X" without a "Prime" model: name them the same way.
            label = omni_label(raw, name) if omni or raw.startswith("Alternate Configuration ") else None
            if raw.lower() == "(base)":   # Kodiak: the base design under its own heading
                label = name
            rows.append({"stem": stem, "label": label or raw, "bv": bv_of(dd)})
    # First row wins on a normalized-key repeat (the infobox model is often listed again under Variants).
    seen, unique = set(), []
    for row in rows:
        key = re.sub(r"[^a-z0-9]", "", row["label"].lower())
        if key and key not in seen:
            seen.add(key)
            unique.append(row)
    return unique


def fetch(title: str, cache: Path | None) -> str:
    if cache:
        hit = cache / (urllib.parse.quote(title, safe="") + ".html")
        if hit.exists():
            return hit.read_text(encoding="utf-8")
    request = urllib.request.Request(SOURCE + title, headers={"User-Agent": "mc2-canon-snapshot/1.0"})
    with urllib.request.urlopen(request, timeout=30) as response:
        page = response.read().decode("utf-8", errors="replace")
    if cache:
        cache.mkdir(parents=True, exist_ok=True)
        hit.write_text(page, encoding="utf-8")
    time.sleep(0.5)  # be polite to the wiki
    return page


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("out", type=Path)
    ap.add_argument("--cache", type=Path)
    ap.add_argument("--stems", help="comma-separated subset (default: every mapped stem)")
    args = ap.parse_args(argv)
    stems = args.stems.split(",") if args.stems else sorted(STEM_PAGES)
    rows, report = [], {"source": f"Sarna.net chassis pages ({SOURCE}), snapshot {time.strftime('%Y-%m-%d')}",
                        "counts": {}, "skipped": {}}
    failed = []
    for stem in stems:
        target = STEM_PAGES.get(stem)
        if target is None:
            report["skipped"][stem] = "unmapped" if stem not in STEM_PAGES else "no canon BattleMech page"
            continue
        title, name = target
        try:
            found = parse_page(stem, fetch(title, args.cache), name)
        except (OSError, ValueError) as exc:
            report["skipped"][stem] = f"fetch failed: {exc}"
            failed.append(stem)
            continue
        if not found:
            report["skipped"][stem] = f"no variants parsed from {title}"
            failed.append(stem)
            continue
        rows.extend(found)
        report["counts"][stem] = len(found)
    if failed:  # keep the existing snapshot: a partial or empty one would replace complete data
        print(f"sarna_snapshot: {len(failed)} mapped stems failed ({', '.join(failed)}); {args.out} left unchanged", file=sys.stderr)
        return 1
    args.out.write_text(json.dumps(rows, indent=1) + "\n", encoding="utf-8", newline="\n")
    args.out.with_suffix(".report.json").write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8", newline="\n")
    with_bv = sum(r["bv"] != -1 for r in rows)
    print(f"sarna_snapshot: {len(rows)} rows, {len(report['counts'])} chassis, {with_bv} with BV, "
          f"{len(report['skipped'])} skipped -> {args.out}")
    return 0 if rows else 1


if __name__ == "__main__":
    sys.exit(main())
