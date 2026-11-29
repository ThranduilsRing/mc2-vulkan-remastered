#!/usr/bin/env python3
"""compat_core.py -- split the MC2X and MCO compatibility packs into one shared core plus small extras.

Owner 11-28: "merge the two compats into a common core and then only switch on extras as needed".

  compat-core   every MC2X + MCO model and unit, with ONE object table (stock slots 0..1187 untouched, the
                families' own units appended after them, internal type and string references rewritten), so a
                stock campaign can mount it from the in-game MODS list.
  mc2x-compat   (extra) only the MC2X bytes the core does not carry identically: its own object numbering
  mco-compat    (object2.pak + buildings.csv, which its campaigns' missions and saves address), rules tables,
                strings, brains, GUI and the art the core took from the other family. Extras keep their ids so
                every campaign manifest still names them; they depend on compat-core and mount above it, so a
                campaign sees exactly the bytes of its old pack.

  py -3 tools/mco_import/compat_core.py inventory --mc2x <pack> --mco <pack>
  py -3 tools/mco_import/compat_core.py build --mc2x <pack> --mco <pack> --stock <install> --out <install>/mods
"""
import argparse, csv, hashlib, io, json, re, shutil, sys, zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "mc2x_import"))
from build_object2 import NUL, RAW, read_pak, write_pak, mech_stub  # noqa: E402

CORE_ID = "compat-core"
STOCK_SLOTS = 1188
TYPE_LIMIT = 4096 - 5 - 256          # ObjectTypeManager table (objtype.h) minus terrain handles and package chassis
STRING_BASE = 800000                 # fresh legacy string ids for core units (stock and families stay below)
TYPE_REF_KEYS = {"explosionobject", "destroyedobject", "lightobjectid"}
STRING_KEYS = {"buildingname", "buildingdescription", "encyclopediaid", "descindex", "abbrindex"}
TABLE = {"data/objects/object2.pak", "data/art/buildings.csv"}
FAMILIES = ("mco", "mc2x")           # core preference order: MCO wins a same-name unit or a differing asset


def classify(rel):
    """Where a pack file belongs: table (family numbering), art (models/textures), unit (objects dir), rules."""
    if rel in TABLE: return "table"
    if rel.startswith(("data/tgl/", "data/textures/")) or (rel.startswith("data/art/") and rel.endswith(".tga")): return "art"
    if rel.startswith("data/objects/") and rel.count("/") == 2: return "unit"
    return "rules"


def index(root):
    root = Path(root)
    return {p.relative_to(root).as_posix().lower(): p for p in sorted((root / "data").rglob("*")) if p.is_file()}


def sha(p):
    return hashlib.sha1(Path(p).read_bytes()).hexdigest()


def inventory(x, o):
    shared = sorted(set(x) & set(o))
    differ = [k for k in shared if sha(x[k]) != sha(o[k])]
    by = {}
    for k in differ: by[classify(k)] = by.get(classify(k), 0) + 1
    return {"mc2x_files": len(x), "mco_files": len(o), "shared": len(shared), "identical": len(shared) - len(differ),
            "differ": len(differ), "differ_by_class": dict(sorted(by.items())), "differ_list": differ,
            "mc2x_only": len(set(x) - set(o)), "mco_only": len(set(o) - set(x))}


# ---- object table ---------------------------------------------------------------------------------------------
def packet_text(slot):
    t, p = slot
    if t == NUL: return None
    return zlib.decompress(p[4:]) if t == 4 else p if t == RAW else None


def packet_name(slot):
    m = re.search(rb'\bName\s*=\s*"([^"]*)"', packet_text(slot) or b"")
    return m.group(1).decode("latin-1").lower() if m else None


def read_rows(path):
    """buildings.csv -> (header, [(cells, name_lower, type, fitid)])."""
    text = Path(path).read_bytes().replace(b"\x00", b"").decode("latin-1")
    lines = text.splitlines()
    rows = []
    for line in lines[1:]:
        cells = next(csv.reader([line]), [])
        if len(cells) > 4 and cells[0].strip() and cells[4].strip().lstrip("-").isdigit():
            rows.append((cells, cells[0].strip().lower(), cells[3].strip().upper(), int(cells[4])))
    return lines[0], rows


def read_strings(defs_dir):
    """legacy id -> text for a family's string fits (String{legacyId} and LegacyTextAlias forms)."""
    out = {}
    for f in sorted(Path(defs_dir).rglob("*.fit")) if Path(defs_dir).is_dir() else []:
        t = f.read_text(encoding="utf-8-sig", errors="replace")
        keys = dict(re.findall(r'key\s*=\s*"([^"]+)"\s*\n\s*text\s*=\s*"((?:[^"\\]|\\.)*)"', t))
        for text, i in re.findall(r'text\s*=\s*"((?:[^"\\]|\\.)*)"\s*\n\s*legacyId\s*=\s*(\d+)', t): out[int(i)] = text
        for i, k in re.findall(r'legacyId\s*=\s*(\d+)\s*\n\s*textKey\s*=\s*"([^"]+)"', t):
            if k in keys: out[int(i)] = keys[k]
    return out


class Family:
    def __init__(self, tag, root):
        self.tag, self.root, self.files = tag, Path(root), index(root)
        self.slots = read_pak(self.root / "data/objects/object2.pak")[1]
        self.header, self.rows = read_rows(self.root / "data/art/buildings.csv")
        self.strings = read_strings(self.root / "data/defs/text")
        self.typemap = {}             # family type id -> core type id


class Core:
    def __init__(self, stock_slots):
        self.stock = stock_slots
        self.stock_names = [packet_name(s) for s in stock_slots]
        self.slots = list(stock_slots)
        self.strings = {}             # core legacy id -> text
        self.string_ids = {}          # (family, family id) -> core id

    def string(self, fam, value):
        if value not in fam.strings: return value
        key = (fam.tag, value)
        if key not in self.string_ids:
            self.string_ids[key] = STRING_BASE + len(self.string_ids)
            self.strings[self.string_ids[key]] = fam.strings[value]
        return self.string_ids[key]

    def rewrite_packet(self, fam, text):
        def sub(m):
            key, value = m.group(2).decode().lower(), int(m.group(3))
            if key in TYPE_REF_KEYS and value > 0: value = self.type_ref(fam, value)
            elif key in STRING_KEYS and value > 0: value = self.string(fam, value)
            return m.group(1) + str(value).encode()
        return re.sub(rb'(\b(?:l|ul|s|us|c|uc)\s+(\w+)\s*=\s*)(-?\d+)', sub, text)

    def append(self, fam, text):
        core_id = len(self.slots)
        self.slots.append(None)       # reserve before recursing so self-references resolve
        self.slots[core_id] = (RAW, self.rewrite_packet(fam, text))
        return core_id

    def type_ref(self, fam, r):
        """Core id of a type a family packet references (explosions, wrecks, lights)."""
        if r in fam.typemap: return fam.typemap[r]
        slot = fam.slots[r] if r < len(fam.slots) else (NUL, b"")
        if slot[0] == NUL: return r
        if r < STOCK_SLOTS and packet_name(slot) == self.stock_names[r]:
            fam.typemap[r] = r
            return r
        fam.typemap[r] = len(self.slots)   # the append below takes exactly this slot
        return self.append(fam, packet_text(slot))


def unit_packet(fam, name, typ, fid):
    if 0 < fid < len(fam.slots) and fam.slots[fid][0] != NUL: return packet_text(fam.slots[fid])
    loose = fam.files.get(f"data/objects/{name}.fit")
    if loose: return loose.read_bytes()
    return mech_stub(name) if typ == "MECH" else None


def rewrite_unit_csv(core, fam, data):
    """Mech/vehicle csv: string-id cells (DescIndex, AbbrIndex, EncyclopediaID) follow their label cell."""
    out = io.StringIO(newline="")
    w = csv.writer(out, lineterminator="\r\n")
    changed = False
    for row in csv.reader(io.StringIO(data.decode("latin-1"), newline="")):
        for i in range(len(row) - 1):
            if row[i].strip().lower() in STRING_KEYS and row[i + 1].strip().isdigit():
                new = str(core.string(fam, int(row[i + 1])))
                changed |= new != row[i + 1].strip()
                row[i + 1] = new
        w.writerow(row)
    return out.getvalue().encode("latin-1") if changed else data


def merge(stock_slots, stock_rows, families):
    """One object table: stock untouched, then each family's units that stock lacks (MCO first, then MC2X)."""
    core = Core(stock_slots)
    _, rows = stock_rows
    names = {n for _, n, _, _ in rows}
    added, dropped = [], []
    for fam in families:
        for cells, name, typ, fid in fam.rows:
            if name in names: continue
            if fid in fam.typemap:        # another row (alias) already mapped this family slot
                core_id = fam.typemap[fid]
            else:
                text = unit_packet(fam, name, typ, fid)
                if text is None:
                    dropped.append(f"{fam.tag}:{name}:{fid}")
                    continue
                fam.typemap[fid] = len(core.slots)
                core_id = core.append(fam, text)
            names.add(name)
            cells = list(cells)
            cells[4] = str(core_id)
            if cells[2].strip().isdigit(): cells[2] = str(core.string(fam, int(cells[2])))
            added.append((fam, name, cells))
    if len(core.slots) >= TYPE_LIMIT: raise ValueError(f"merged object table has {len(core.slots)} types (limit {TYPE_LIMIT})")
    return core, added, dropped


def strings_fit(strings):
    parts = ["FITini\r\n\r\n// MC2X/MCO unit names for the merged core object table (written by compat_core.py).\r\n"]
    for i, text in sorted(strings.items()):
        parts.append(f'\r\nString {{\r\n    key = "compat.core.{i}"\r\n    text = "{text}"\r\n    legacyId = {i}\r\n    source = "compat_core"\r\n}}\r\n')
    return "".join(parts).encode("utf-8")


# ---- packs ----------------------------------------------------------------------------------------------------
def plan(families, core, added, stock_header):
    """rel -> bytes|Path for the core pack."""
    files = {}
    for fam in families:                          # art: MCO first, MC2X fills what MCO lacks
        for rel, p in fam.files.items():
            if classify(rel) == "art" and rel not in files: files[rel] = p
    out = io.StringIO(newline="")
    out.write(stock_header + "\r\n")
    for line in core.stock_rows_text: out.write(line + "\r\n")
    w = csv.writer(out, lineterminator="\r\n")
    for fam, name, cells in added:
        w.writerow(cells)
        src = fam.files.get(f"data/objects/{name}.csv")
        if src: files[f"data/objects/{name}.csv"] = rewrite_unit_csv(core, fam, src.read_bytes())
    files["data/art/buildings.csv"] = out.getvalue().encode("latin-1")
    files["data/objects/object2.pak"] = pak_bytes(core.slots)
    files["data/defs/text/en_us/x_compat_core_strings.fit"] = strings_fit(core.strings)
    return files


def pak_bytes(slots):
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        write_pak(Path(d) / "object2.pak", slots)
        return (Path(d) / "object2.pak").read_bytes()


def content(v):
    return v if isinstance(v, bytes) else Path(v).read_bytes()


def extra_files(fam, core_files):
    """Every family file whose bytes the core does not carry identically at the same path."""
    out = {}
    for rel, p in fam.files.items():
        c = core_files.get(rel)
        if c is None or (c != p and content(c) != p.read_bytes()): out[rel] = p
    return out


def write_pack(dst, manifest, files):
    if dst.exists(): shutil.rmtree(dst)
    for rel, v in sorted(files.items()):
        target = dst / rel
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content(v)) if isinstance(v, bytes) else shutil.copyfile(v, target)
    (dst / "mod.json").write_text(json.dumps(manifest, indent=2) + "\n")


def stock_tables(install, scratch):
    """(object2.pak path, buildings.csv path) of a stock install; buildings.csv comes out of art.fst."""
    import fst
    install, target = Path(install), Path(scratch) / "stock-buildings.csv"
    if not fst.extract_fst_file(str(install / "art.fst"), "data/art/buildings.csv", str(target)):
        raise ValueError("stock art.fst has no data/art/buildings.csv")
    return install / "data/objects/object2.pak", target


def build(mc2x, mco, stock_pak, stock_buildings, out):
    stock_slots = read_pak(stock_pak)[1]
    stock_rows = read_rows(stock_buildings)
    stock_lines = Path(stock_buildings).read_bytes().replace(b"\x00", b"").decode("latin-1").splitlines()
    families = [Family("mco", mco), Family("mc2x", mc2x)]
    core, added, dropped = merge(stock_slots, stock_rows, families)
    core.stock_rows_text = stock_lines[1:]
    core_files = plan(families, core, added, stock_lines[0])
    report = {"core_types": len(core.slots), "added_units": len(added), "dropped_rows": dropped,
              "core_strings": len(core.strings), "inventory": {k: v for k, v in inventory(families[1].files, families[0].files).items() if k != "differ_list"}}
    out = Path(out)
    extras = {f.tag: extra_files(f, core_files) for f in families}
    report["core_files"] = len(core_files)
    report["extra_files"] = {k: len(v) for k, v in extras.items()}
    write_pack(out / CORE_ID, {"id": CORE_ID, "name": "MC2X/MCO Mechs and Models", "type": "dependency", "version": "1.0",
                               "description": "Every MC2X and MCO mech, vehicle and model with one shared object table."}, core_files)
    (out / CORE_ID / "compat_core_report.json").write_text(json.dumps(report, indent=2) + "\n")
    for fam, pack_id, name in ((families[1], "mc2x-compat", "MC2X Campaign Rules"), (families[0], "mco-compat", "MCO Campaign Rules")):
        write_pack(out / pack_id, {"id": pack_id, "name": name, "type": "dependency", "version": "2.0", "hidden": True,
                                   "dependencies": [CORE_ID],
                                   "description": f"The {name.split()[0]} numbering, rules and strings its campaigns need over the shared core."},
                   extras[fam.tag])
    return report


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("inventory", "build"):
        p = sub.add_parser(name)
        p.add_argument("--mc2x", required=True)
        p.add_argument("--mco", required=True)
        if name == "build":
            p.add_argument("--stock", required=True, help="install with data/objects/object2.pak and art.fst")
            p.add_argument("--out", required=True, help="mods dir to write compat-core, mc2x-compat, mco-compat into")
    a = ap.parse_args(argv)
    if a.cmd == "inventory":
        print(json.dumps(inventory(index(a.mc2x), index(a.mco)), indent=2))
    else:
        if Path(a.out).resolve() in (Path(a.mc2x).resolve().parent, Path(a.mco).resolve().parent):
            sys.exit("--out must not be the mods dir the source packs live in (the extras replace them)")
        import tempfile
        with tempfile.TemporaryDirectory() as scratch:
            print(json.dumps(build(a.mc2x, a.mco, *stock_tables(a.stock, scratch), a.out), indent=2))


if __name__ == "__main__":
    main()
