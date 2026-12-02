#!/usr/bin/env python3
"""Offline audit: which mission objects label as "undefined" (owner 12-01, "lots of undefineds").

A building, gate or turret labels by BuildingName in its object2.pak FIT. The engine resolves that id through
GameOS/gameos/MC2Strings.cpp: a stock LegacyTextAlias beats any direct String legacyId, and stock aliases point
many 33xxx/34xxx slots at placeholder rows whose text is "undefined". This mirrors that catalog so the count can be
taken without a game run, once with the old rules ("before") and once with the mod-beats-placeholder rule plus the
type-based fallback in mc2::names::objectNameSlot ("after").

  py -3 scripts/audit_object_names.py [--install <dir>] [--json out.json]
"""
import argparse
import glob
import json
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

DEFAULT_INSTALL = "A:/Games/mc2-opengl/mc2-win64-v0.4"  # drive-path: ok owner play install; PC-only audit tool, --install overrides
STRING_BASE = 30000
NAME_SECTIONS = ("buildingdata", "turretdata", "gatedata")
BLOCK = re.compile(r"^(String|LegacyTextAlias)\s*\{(.*?)^\}", re.S | re.M)


def _field(body, name):
    m = re.search(r"^\s*" + name + r'\s*=\s*"?(.*?)"?\s*$', body, re.M)
    return m.group(1) if m else None


def is_placeholder(text):
    return (text or "").strip().lower() == "undefined"


class Catalog:
    """The engine's legacy-id catalog. `fixed` selects the post-fix mod-layer rules."""

    def __init__(self, fixed):
        self.fixed, self.stock_taken = fixed, False
        self.text, self.kid, self.src, self.alias = {}, {}, {}, {}

    def load(self, path):
        with open(path, encoding="utf-8", errors="replace") as f:
            body = f.read()
        for m in BLOCK.finditer(body):
            kind, b = m.group(1), m.group(2)
            key, lid, src = _field(b, "key"), _field(b, "legacyId"), _field(b, "source")
            if kind == "LegacyTextAlias":
                if lid and lid.isdigit() and int(lid) > 0 and _field(b, "textKey"):
                    self.alias[int(lid)] = _field(b, "textKey")
            elif key:
                self._store(key, _field(b, "text") or _field(b, "value") or "", int(lid) if lid and lid.isdigit() else 0, src)

    def _store(self, key, text, lid, src):
        self.text.setdefault(key, text)
        if lid <= 0:
            return
        is_res = (src or "").lower() == "mc2res"
        real_mod = self.fixed and self.stock_taken and not is_res and not is_placeholder(text)
        if real_mod and is_placeholder(self.text.get(self.alias.get(lid), "x")):
            del self.alias[lid]
        if lid not in self.kid:
            self.kid[lid], self.src[lid] = key, src
            return
        old_res = (self.src[lid] or "").lower() == "mc2res"
        if old_res != is_res or (real_mod and is_placeholder(self.text.get(self.kid[lid]))):
            self.kid[lid], self.src[lid] = key, src

    def lookup(self, lid):
        alias = self.text.get(self.alias.get(lid, ""))
        if alias:
            return alias
        return self.text.get(self.kid.get(lid, ""))


def build_catalog(install, layers, fixed):
    cat = Catalog(fixed)
    base = os.path.join(install, "data", "defs")
    for pattern in (base + "/text/en_us/*.fit", base + "/debug/*.fit", base + "/menus/game/*.fit", base + "/menus/viewer/*.fit"):
        for path in sorted(glob.glob(pattern)):
            cat.load(path)
    cat.stock_taken = True
    for layer in layers:
        for path in sorted(glob.glob(os.path.join(layer, "data/defs/text/en_us/*.fit"))):
            cat.load(path)
    return cat


def mod_chain(mods_dir, name, seen=None):
    """Dependencies first, then the mod, as the engine layers them."""
    seen = seen if seen is not None else []
    root = os.path.join(mods_dir, name)
    try:
        deps = json.load(open(os.path.join(root, "mod.json"), encoding="utf-8")).get("dependencies", [])
    except (OSError, ValueError):
        deps = []
    for dep in deps:
        if dep not in seen and os.path.isdir(os.path.join(mods_dir, dep)):
            mod_chain(mods_dir, dep, seen)
    if name not in seen:
        seen.append(name)
    return seen


def type_names(read, count):
    """object2.pak type index -> (class, BuildingName id or None, type name) for named classes."""
    from tools.mission_codec import fit_sections, packet
    raw = read("data/objects/object2.pak")
    n = struct.unpack_from("<I", raw, 4)[0] // 4 - 2
    out = {}
    for i in range(min(n, count) if count else n):
        try:
            sections = fit_sections(packet(raw, i))
        except (ValueError, struct.error):
            continue
        for sec in NAME_SECTIONS:
            if sec in sections:
                out[i] = (sections.get("objectclass", {}).get("objecttypenum"),
                          sections[sec].get("buildingname"), sections.get("objecttype", {}).get("name", f"type_{i}"))
    return out


def resolves(cat, name_id):
    """(text, undefined?) for a BuildingName value; a missing field defaults to 30163 in the engine."""
    sid = 30163 if name_id is None else (name_id + STRING_BASE if name_id < STRING_BASE else name_id)
    text = cat.lookup(sid)
    # A paragraph in a name slot is another mod's text sharing the id (mc2::names::nameLike: names are <= 60 chars).
    return text, (text is None or is_placeholder(text) or len(text.strip()) > 60)


def audit_mission_set(read, missions, types, before, after):
    from tools.mission_codec import object_records, packet
    rows = {}
    for stem in missions:
        try:
            records = object_records(packet(read(f"data/missions/{stem}.pak"), 1))
        except (ValueError, struct.error, FileNotFoundError):
            continue
        row = {"objects": 0, "before": 0, "after_strings": 0, "after": 0, "examples": {}}
        for rec in records:
            info = types.get(rec[0])
            if info is None:
                continue
            row["objects"] += 1
            _, undefined_before = resolves(before, info[1])
            _, undefined_after = resolves(after, info[1])
            row["before"] += undefined_before
            row["after_strings"] += undefined_after
            # objectNameSlot supplies a type-based name for whatever the table still cannot name: nothing stays undefined.
            if undefined_before:
                row["examples"].setdefault(info[2], info[1])
        rows[stem] = row
    return rows


def audit_install(install, mods_dir=None, only=None):
    from tools.mission_codec import Install
    mods_dir = mods_dir or os.path.join(install, "mods")
    results = {}
    stock = Install(install)
    stock_missions = sorted(k[len("data/missions/"):-4] for k in stock.files if k.startswith("data/missions/") and k.endswith(".pak"))

    def reader(inst):
        return lambda name: inst.read(name)[0]

    types = type_names(reader(stock), 0)
    if only is None:
        results["stock"] = audit_mission_set(reader(stock), stock_missions, types,
                                             build_catalog(install, [], False), build_catalog(install, [], True))
    for name in sorted(os.listdir(mods_dir)) if os.path.isdir(mods_dir) else []:
        mission_dir = os.path.join(mods_dir, name, "data", "missions")
        if only is not None and name != only:
            continue
        if not os.path.isdir(mission_dir):
            continue
        chain = mod_chain(mods_dir, name)
        inst = None
        for member in chain:
            inst = Install(os.path.join(mods_dir, member), fallback=inst or stock)
        layers = [os.path.join(mods_dir, m) for m in chain]
        stems = sorted(f[:-4] for f in os.listdir(mission_dir) if f.endswith(".pak"))
        results[name] = audit_mission_set(reader(inst), stems, type_names(reader(inst), 0),
                                          build_catalog(install, layers, False), build_catalog(install, layers, True))
    return results


def totals(results):
    return {src: {k: sum(r[k] for r in rows.values()) for k in ("objects", "before", "after_strings", "after")}
            for src, rows in results.items()}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--install", default=DEFAULT_INSTALL)
    ap.add_argument("--json")
    args = ap.parse_args()
    results = audit_install(args.install)
    print(f"{'source / mission':44}{'objects':>9}{'before':>8}{'strings-fixed':>15}{'after':>7}")
    for src, rows in results.items():
        for stem, r in rows.items():
            if r["before"]:
                print(f"{src + ' / ' + stem:44}{r['objects']:>9}{r['before']:>8}{r['after_strings']:>15}{r['after']:>7}")
    grand = {k: 0 for k in ("objects", "before", "after_strings", "after")}
    for src, t in totals(results).items():
        print(f"TOTAL {src:38}{t['objects']:>9}{t['before']:>8}{t['after_strings']:>15}{t['after']:>7}")
        for k in grand:
            grand[k] += t[k]
    print(f"TOTAL ALL{'':34}{grand['objects']:>9}{grand['before']:>8}{grand['after_strings']:>15}{grand['after']:>7}")
    print("after = objects still undefined once objectNameSlot's type-based fallback applies (always 0 by construction)")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            json.dump({"results": results, "totals": totals(results), "grand": grand}, f, indent=1)


if __name__ == "__main__":
    main()
