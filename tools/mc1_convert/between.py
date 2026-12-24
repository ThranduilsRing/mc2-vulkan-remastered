"""What the player sees between two converted MC1 missions, in our own logistics screens.

``write(mc1_root, data, key, entries, texts, stock_root)`` replaces ``campaign_file_text``'s one-group-per-operation file
by one group per mission (MC1 plays its missions strictly in order) and adds, all made on the player's PC from the player's
own MC1 files: an operation map per mission (the operation's battlefields, the current one lit), the operation's film, the
purchase list (mechs, weapons, MechWarriors) MC1 offered at that point, and mission titles.
Run alone on a converted mod folder:  py -3 -m tools.mc1_convert.between --mc1 <MC1> --data <mod>/data --stock <install>
"""

from __future__ import annotations

import argparse
import csv
import io
import json
import re
import struct
from pathlib import Path

from .fst import Mc1Fst
from .fit import parse_fit
from .mission_src import read_mission
from .pilots import voices

# MC1 purchase list chassis -> the chassis files of this mod.
MECHS = {"100": ("commando",), "101": ("firestarter",), "102": ("raven",), "103": ("hollander",), "104": ("hunchback",), "105": ("centurion",),
         "106": ("catapult",), "107": ("jaegermech",), "108": ("awesome",), "109": ("atlas",), "110": ("assassin",), "111": ("bushwacker",), "112": ("mauler",)}
# MC1 purchase list vehicle -> our vehicle file. The Swiftwind is a light scout car; the missions' stand-in for it is a fuel truck.
VEHICLES = {"20000": "armoredcar", "21800": "hunter", "32300": "repairtruck", "22900": "minelayer", "22800": "mobilehq"}
# MC1 component id -> MC2 component id, by name (the two tables share most numbers, not all).
PARTS = {123: 124, 143: 156, 144: 144, 125: 125, 147: 155, 102: 102, 101: 101, 140: 140, 142: 142, 145: 145, 100: 100,
         120: 120, 103: 103, 141: 141, 146: 146, 104: 104, 13: 13, 14: 14, 15: 15, 37: 43, 38: 38}
CLAN_PARTS = {112: 109} | {i: i for i in (110, 111, 113, 130, 135, 150, 151, 152, 153, 154)}   # salvage only: a price, never on a list
ALWAYS = (7, 10, 13, 25)      # heat sink, jump jets, standard sensors, armour: never an item of its own in MC1
ELECTRONICS = ("Sensors", "Optics", "ECM", "Probe")
FIXED_PARTS = {1, 4, 5, 6, 22, 33, 34, 35, 255}
FILMS = {"base": "OPVID{}.SMK", "dm": "MCXVID{}.SMK"}
FINAL = {"base": "CLOSING.SMK", "dm": "MCXVID4.SMK"}
ARMOR_POINT, STRUCTURE_POINT = 40, 50   # RP; with the chassis and its parts they give the prices MC1's shop shows


def title(briefing: str) -> str:
    """'***RESCUE CAPTURED PILOTS***' -> 'Rescue Captured Pilots' (all starred headline lines before the first rule)."""
    top = re.split(r"FIRE SUPPORT| 1-", briefing)[0]
    heads = [h.strip() for h in re.findall(r"(?<!\*)\*{2,3}([^*]+)\*{2,3}(?!\*)", top)]
    return re.sub(r"[A-Za-z][A-Za-z']*", lambda m: m[0].capitalize(), " ".join(heads)).replace("'mech", "'Mech")


def purchase_entry(text: str) -> tuple[list[str], list[int], list[str]]:
    """(units, component ids, warrior profiles) MC1 offers in one purchase file."""
    doc = parse_fit(text)
    mechs, parts, pilots = [], [], []
    for i in range(64):
        name = doc.get(f"Mech{i}", "TypeAFile", None)
        if name and any(int(doc.get(f"Mech{i}", f"Type{t}Available", 0) or 0) for t in "AWJ"):
            mechs += [m for m in MECHS.get(str(name).upper()[2:5], ()) if m not in mechs]
        cid = doc.get(f"Componant{i}", "ComponantID", None)
        if cid is not None and int(doc.get(f"Componant{i}", "NumAvailable", 0) or 0) and int(cid) in PARTS:
            parts.append(PARTS[int(cid)])
        who = doc.get(f"Warrior{i}", "Profile", None)
        if who and int(doc.get(f"Warrior{i}", "Status", 4) or 0) == 0:
            pilots.append(str(who).lower())
        car = VEHICLES.get(str(doc.get(f"Vehicle{i}", "Filename", "")))
        if car and int(doc.get(f"Vehicle{i}", "NumAvailable", 0) or 0):
            mechs.append(car)
    return mechs, parts, pilots


def chassis_parts(roots: list[Path], mechs: list[str]) -> set[int]:
    """Component ids the chassis carry: the game offers a chassis only when every part of it is on the list."""
    out: set[int] = set()
    from tools.mission_codec import Install
    installs = [Install(r) for r in roots]
    for m in mechs:
        rel = f"data/objects/{m}.csv"
        raw = next((i.read(rel)[0] for i in installs if i.has(rel)), None)
        for row in csv.reader(io.StringIO((raw or b"").decode("latin-1"))):
            if row and re.match(r"Item\d+MasterId", row[0]) and len(row) > 4 and row[4].strip().isdigit():
                out.add(int(row[4]))
    return {p for p in out - FIXED_PARTS if p < 200 or p in (197, 198)}


def cars() -> dict:
    """The vehicles for sale beside the 'Mech variants, for their pictures."""
    return {f"pv{number}": {"csv": name, "variant": 0, "car": True} for number, name in VEHICLES.items()}


def purchase_variants(text: str, objects: Path, variants: dict) -> list[str]:
    """The variant names one MC1 purchase file sells: TypeA, TypeW and TypeJ of a chassis are the profiles ..100, ..400 and ..300."""
    doc, out = parse_fit(text), []
    for i in range(64):
        name = str(doc.get(f"Mech{i}", "TypeAFile", "") or "").upper()
        for kind, number in (("A", "100"), ("W", "400"), ("J", "300")):
            own = variants.get(name[:5] + number) or next((v for k, v in sorted(variants.items()) if name and k.startswith(name[:5])), None)
            if own and int(doc.get(f"Mech{i}", f"Type{kind}Available", 0) or 0):
                names = [ln.split(",")[1] for ln in (objects / f"{own['csv']}.csv").read_text(encoding="latin-1").splitlines() if ln.startswith("VariantName,")]
                out.append(names[own["variant"]])
    return out


def purchase_text(mechs: list[str], parts, pilots: list[str], variants=()) -> str:
    def block(name, key, vals):
        return [f"[{name}]", ""] + {"Components": ["b AllComponents = FALSE"], "Mechs": ["b OnlyThese = TRUE"]}.get(name, []) + \
            [f"{key[0]} {key[1]}{i} = {v}" for i, v in enumerate(vals)] + [""]
    return "\r\n".join(["FITini", ""] + block("Components", ("l", "Component"), sorted(set(parts))) +
                       block("Mechs", ("st", "Mech"), [f'"{m}"' for m in mechs]) +
                       block("Variants", ("st", "Variant"), [f'"{v}"' for v in variants]) +
                       block("Pilots", ("st", "Pilot"), [f'"{p}"' for p in pilots])) + "FITend\r\n"


def tga(img) -> bytes:
    """32-bit top-left TGA, the form the game's own operation pictures have."""
    w, h = img.size
    r, g, b, a = img.convert("RGBA").split()
    from PIL import Image
    return struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, w, h, 32, 0x28) + Image.merge("RGBA", (b, g, r, a)).tobytes()


def cells(count: int) -> list[tuple[int, int, int, int]]:
    """Places of an operation's battlefields on its 256x256 map; the bottom 26 rows stay free for the caption."""
    cols = 2 if count <= 4 else 3
    rows = -(-count // cols)
    w, h = 256 // cols, 226 // rows
    s = min(w, h) - 6
    return [((i % cols) * w + (w - s) // 2, (i // cols) * h + (h - s) // 2, s, s) for i in range(count)]


def operation_map(pictures: list, current: int):
    """The operation's battlefields as one map, the coming mission lit, those behind it dim, those ahead dark."""
    from PIL import Image, ImageDraw, ImageEnhance
    out = Image.new("RGB", (256, 256), (8, 14, 18))
    draw = ImageDraw.Draw(out)
    places = cells(len(pictures))
    mid = [(x + w // 2, y + h // 2) for x, y, w, h in places]
    draw.line(mid, fill=(70, 110, 120), width=2)
    for i, (pic, (x, y, w, h)) in enumerate(zip(pictures, places)):
        view = ImageEnhance.Brightness(pic.convert("RGB").resize((w, h), Image.LANCZOS)).enhance(
            1.0 if i == current else 0.45 if i < current else 0.18)
        out.paste(view, (x, y))
        draw.rectangle((x - 1, y - 1, x + w, y + h), outline=(230, 60, 40) if i == current else (70, 110, 120))
    return out


_BUTTON = """l ID = XXX
l Width = 51
l Height = 59
l HelpCaption = 0
l HelpDesc = 0
st FileName = "mcl_cm_5.tga"
l UWidth = 51
l VHeight = 59
l UNormal = 51
l VNormal = 0
l UPressed = 0
l VPressed = 0
l UHighlight = 51
l VHighlight = 0
l UDisabled = 51
l VDisabled = 0
b AnimateBmp = 1
b AnimateText = 1
l NormalAnimationTimeStamps = 2
b NormalAnimationLoops = FALSE
f NormalTime0 = 0.0
l NormalColor0 = 0xffFF0000
f NormalTime1 = 7.0
l NormalColor1 = 0xffFF0000
l PressedAnimationTimeStamps = 2
b PressedAnimationLoops = FALSE
f PressedTime0 = 0.0
l PressedColor0 = 0x47ff0000
f PressedTime1 = 0.5
l PressedColor1 = 0xffFF0000
l HighlightAnimationTimeStamps = 3
b HighlightAnimationLoops = TRUE
f HighlightTime0 = 0.0
l HighlightColor0 = 0x47ff0000
f HighlightTime1 = 0.3
l HighlightColor1 = 0xffFF0000
f HighlightTime2 = 0.6
l HighlightColor2 = 0x47ff0000
l DisabledAnimationTimeStamps = 2
b DisabledAnimationLoops = FALSE
f DisabledTime0 = 0.0
l DisabledColor0 = 0xff546380
f DisabledTime1 = 0.5
l DisabledColor1 = 0xff546380"""


def operation_fit(picture: str, x: int, y: int) -> str:
    """The MCL_CM_op file of one mission: the map, its marker at (x, y) = the middle of the battlefield, the caption line."""
    bx, by = max(0, min(205, x - 25)), max(0, min(171, y - 29))
    return "\r\n".join(["FITini", "", "b ChildCoordinatesAreRelative = 1", "", "[Buttons]", "l Buttoncount = 1", "",
                        "[Button0]", f"l XLocation = {bx}", f"l YLocation = {by}", *_BUTTON.split("\n"), "",
                        "[Statics]", "l Staticcount = 1", "", "[Static0]", "l XLocation = 0", "l YLocation = 0", "l Width = 256",
                        "l Height = 256", "l UNormal = 0", "l VNormal = 0", "l UWidth = 256", "l VHeight = 256",
                        f'st FileName = "{picture}"', "", "[Texts]", "l Textcount = 1", "", "[Text0]", "l XLocation = 4",
                        "l YLocation = 230", "l Width = 248", "l Height = 22", "l Color = 0xffff0000", "b outline = FALSE",
                        "l Font = 27656", "l TextID = 27654", "l Alignment = 3", ""]) + "FitEnd\r\n"


# Missions without bay and shop before them. MC1 has none: even 0401 (15 t) lets the player choose vehicles.
NO_BAY: set[str] = set()


def campaign_text(display: str, final_film: str, cbills: int, rows: list[dict]) -> str:
    """One group per mission; a row is stem, op_file, film, purchase, tune."""
    lines = ["FITini", "", "[Campaign]", "", f"l GroupCount = {len(rows)}", f"l CBills = {cbills}",
             f'st CampaignName = "{display}"', f'st FinalVideo = "{final_film}"', "", "[Linear]", "", "b VehiclesOnce = TRUE", ""]
    for g, r in enumerate(rows):
        bay = int(r["stem"] not in NO_BAY)
        lines += [f"[Group{g}]", "", "l NumberToComplete = 1", "l MissionCount = 1", f'st OperationFile = "{r["op_file"]}"',
                  f'st Video = "{r["film"]}"', f"l Tune = {r.get('tune', 22)}", "",
                  f"[Group{g}Mission0]", f'st FileName = "{r["stem"]}"', "b Mandatory = TRUE",
                  f'st PurchaseFile = "{r["purchase"]}"', f"b PlayLogistics = {bay}", "b PlaySalvage = 1",
                  "b PlayPilotPromotion = 1", f"b PlayPurchasing = {bay}", f"l Places = {r['places']}", ""]
    return "\r\n".join(lines) + "FITend\r\n"


def _put(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def _film(mc1_root: Path, data: Path, name: str) -> str:
    """Copy an MC1 film under the name our player opens (<stem>.bik; it goes by content, not by name). '' when missing."""
    src = mc1_root / "DATA" / "MOVIES" / name
    if not src.is_file():
        return ""
    stem = f"mc1_{Path(name).stem.lower()}"
    _put(data / "movies" / f"{stem}.bik", src.read_bytes())
    return stem


def _pilots(data: Path, roots: list[Path], mfst: Mc1Fst, wanted: list[str]) -> None:
    """Every purchase-list warrior as a mc1_ warrior file and a pilots.csv that adds them to the stock roster."""
    from tools.mission_codec import Install

    from . import pilots
    stock = {n: Install(roots[-1]).read(n)[0].decode("latin-1") for n in ("data/objects/pilots.csv", "data/missions/warriors/pmwregular.fit")}
    names = [ln.strip() for ln in stock["data/objects/pilots.csv"].splitlines() if ln.strip()]
    for who in wanted:
        src = mfst.read(f"data/missions/warriors/{who}.fit").decode("latin-1")
        text = pilots.convert(src, stock["data/missions/warriors/pmwregular.fit"], who)
        _put(data / "missions" / "warriors" / f"{pilots.profile_name(who)}.fit", text.encode("latin-1", "replace"))
        names.append(pilots.profile_name(who))
    _put(data / "objects" / "pilots.csv", ("\r\n".join(names) + "\r\n").encode("latin-1"))


def vehicles(mfst: Mc1Fst, objects: Path, stock_root: Path, part: dict[int, int], cost: dict[int, int]) -> dict[str, str]:
    """MC1's five vehicles for sale: tonnage and the Pegasus' own launchers in the mod's object2.pak, the price per ton in its vehicle_prices.fit."""
    import zlib

    from tools.mission_codec import Install
    from tools.pak_append import ST_RAW, make_zlib_payload, read_packets, write_pak

    from .install_pool import vehicle_fit
    pak, out, rates = objects / "object2.pak", {}, []
    if not pak.is_file():
        _put(pak, Install(Path(stock_root)).read("data/objects/object2.pak")[0])
    packets, wanted = read_packets(pak), {name: number for number, name in VEHICLES.items()}
    for p in packets:
        try:
            text = (p.payload if p.storage_type == ST_RAW else zlib.decompress(p.payload[4:])).decode("latin-1")
        except zlib.error:
            continue
        name = re.search(r'(?m)^st AppearanceName\s*=\s*"([^"]+)"', text)
        number = wanted.pop(name[1].lower(), None) if name else None
        if not number:
            continue
        mc1 = re.sub(r"//[^\r\n]*", "", mfst.read(f"data/missions/profiles/pv{number}.fit").decode("latin-1")).replace("\r\n", "\n")
        get = lambda key: re.search(rf"\b{key}\s*=\s*\"?([^\"\n]*)", mc1)[1].strip()
        if int(get("NumWeapons")):
            text = vehicle_fit(text, mc1)
        tons = int(float(get("CurTonnage")))
        text = re.sub(r"(?m)^(f CurTonnage\s*=\s*)[\d.]+", rf"\g<1>{tons}.0", text)
        p.payload = text.encode("latin-1") if p.storage_type == ST_RAW else make_zlib_payload(text.encode("latin-1"))
        ids = [int(i) for i in re.findall(r"MasterID\s*=\s*(\d+)", text)]
        fixed = int(re.search(r"NumOther\s*=\s*(\d+)", text)[1])
        guns = int(re.search(r"NumWeapons\s*=\s*(\d+)", text)[1])
        price = int(get("ResourcePoints")) + sum(part.get(int(i), 0) for i in re.findall(r"MasterID\s*=\s*(\d+)", mc1))
        rate = max(1, round((price - sum(cost.get(i, 0) for i in ids[fixed:fixed + guns])) / tons))
        rates.append(f"l {name[1].lower()} = {rate}")
        out[name[1].lower()] = f"{tons} t {price}"
    write_pak(packets, pak)
    _put(objects.parent / "defs" / "purchase" / "vehicle_prices.fit", "\r\n".join(
        ["FITini", "", "[VehiclePrices]", "l PerTon = 40", "l Minimum = 0", *rates, "", "FITend", ""]).encode("latin-1"))
    return out | {f"missing {n}": "" for n in wanted}


def own_chassis(objects: Path, variants: dict, stock_root: Path) -> list[str]:
    """The mod's 'Mech files with their type in its object2.pak, for the game's catalog (stock's table knows only MC2's own chassis)."""
    import zlib

    from tools.pak_append import ST_RAW, read_packets
    want, types = {v["csv"] for v in variants.values()}, {}
    for n, p in enumerate(read_packets(objects / "object2.pak")):
        try:
            text = (p.payload if p.storage_type == ST_RAW else zlib.decompress(p.payload[4:])).decode("latin-1")
        except zlib.error:
            continue
        name = re.search(r'(?m)^st AppearanceName\s*=\s*"([^"]+)"', text)
        if name and re.search(r"(?m)^l ObjectTypeNum\s*=\s*2\b|ObjectClass\s*=\s*2\b", text):
            types.setdefault(name[1].lower(), n)
    rows = [(stem, types[stem.lower()]) for stem in sorted(want) if stem.lower() in types]
    _put(objects.parent / "defs" / "purchase" / "chassis.fit", "\r\n".join(
        ["FITini", "", "[Chassis]", *[x for i, (stem, n) in enumerate(rows) for x in (f'st Unit{i} = "{stem}"', f"l FitID{i} = {n}")], "", "FITend", ""]).encode("latin-1"))
    # The game's own table too: compat-core's numbers belong to its own object2.pak and would name another pack's 'Mech in ours.
    from tools.mission_codec import Install
    left, table = {stem.lower(): (stem, n) for stem, n in rows}, []
    for line in Install(Path(stock_root)).read("data/art/buildings.csv")[0].decode("latin-1").splitlines():
        cell = line.split(",")
        if len(cell) > 4 and cell[3] == "MECH" and cell[0].lower() in left:
            cell[4] = str(left.pop(cell[0].lower())[1])
        table.append(",".join(cell))
    while table and not table[-1].strip(", "):
        table.pop()
    named = lambda stem: re.search(r"(?m)^MechName,([^,]+)", (objects / f"{stem}.csv").read_text(encoding="latin-1"))[1]
    table += [f"{stem},4,{named(stem)},MECH,{n},,1,1,0,0,,1" for stem, n in left.values()]
    _put(objects.parent / "art" / "buildings.csv", ("\r\n".join(table) + "\r\n").encode("latin-1"))
    return sorted(want - {stem for stem, _ in rows})


def sell_own_variants(objects: Path, variants: dict) -> None:
    """The shop shows no hidden variant: MC1's own are open, those of MC2 and MC2X that share the chassis file are hidden (they stay for saves)."""
    for stem in sorted({v["csv"] for v in variants.values()}):
        path = objects / f"{stem}.csv"
        lines = path.read_bytes().decode("latin-1").split("\n")
        for i in range(len(lines) - 1):
            if lines[i].startswith("Identification") and lines[i + 1].startswith("VariantID"):
                cell = lines[i].rstrip("\r").split(",")
                cell += [""] * (4 - len(cell))
                cell[2:4] = ["", ""] if lines[i + 1].rstrip("\r").split(",")[2:3] == ["mc1"] else ["hidden", "1"]
                lines[i] = ",".join(cell) + "\r" * lines[i].endswith("\r")
        path.unlink()
        path.write_bytes("\n".join(lines).encode("latin-1"))


def lock_packs(data: Path, mods: Path) -> int:
    """Only the mission's own list sells: every chassis of a mod, MC1's own too, opens at a mission no campaign has. The engine offers an
    unlisted one at once, whatever the mission's list says."""
    tables = {p.stem.lower() for d in (data, *(m / "data" for m in mods.iterdir())) for p in (d / "objects").glob("*.csv")} - {"pilots", "compbas"}
    stems = sorted(tables | {m[1] for f in mods.glob("*/data/defs/chassis/*/*/chassisdef.fit")
                    if (m := re.search(r'(?m)^st Stem\s*=\s*"([^"]+)"', f.read_text(encoding="latin-1")))})
    _put(data / "defs" / "purchase" / "unlocks.fit", "\r\n".join(
        ["FITini", "", "[Unlocks]", *[x for i, s in enumerate(stems) for x in (f'st Unit{i} = "{s}"', f"l Mission{i} = 9999")], "", "FITend", ""]).encode("latin-1"))
    return len(stems)


def portraits(data: Path, read_art, faces: dict[str, str]) -> None:
    """MC1's own faces: a small one per warrior file, and the large one of the pilot page by the pilot's name."""
    from PIL import Image
    done = {}
    for who, face in faces.items():
        raw = read_art(face)
        if raw is None:
            continue
        img = Image.open(io.BytesIO(raw)).convert("RGB")
        if face not in done:
            done[face] = f"data/art/pilots/mc1_campaign/{face}.png"
            path = data.parent / done[face]
            path.parent.mkdir(parents=True, exist_ok=True)
            img.resize((90, 90), Image.LANCZOS).save(path)
        fit = data / "missions" / "warriors" / f"{who}.fit"
        name = re.search(r'(?m)^st Name\s*=\s*"([^"]+)"', fit.read_text(encoding="latin-1")) if fit.is_file() else None
        if name:
            sheet = Image.new("RGB", (128, 128))
            sheet.paste(img.resize((92, 92), Image.LANCZOS), (0, 18))
            _put(data / "art" / f"mcl_pr_{name[1].lower()}.tga", tga(sheet))
    _put(data / "art" / "pilots" / "manifest.mc1_campaign.json", json.dumps(
        {"pilots": {who: done[face] for who, face in faces.items() if face in done}}, indent=1).encode())


def _mc1_part_prices(mc1_root: Path) -> dict[int, int]:
    raw = Mc1Fst.open(mc1_root / "MISC.FST").read("data/objects/compbas.csv").decode("latin-1")
    return {int(c[0]): int(float(c[7] or 0)) for c in csv.reader(io.StringIO(raw)) if len(c) > 7 and c[0].isdigit()}


def prices(mc1_root: Path, mfst: Mc1Fst, objects: Path, variants: dict, stock_root: Path) -> dict[str, int]:
    """MC1's part prices as lines of the mod's compbas_changes.csv, and in each 'Mech file the chassis price that gives MC1's shop price.

    Returns variant -> our price minus MC1's. The armour differs between A, W and J and our chassis has one price: the one that makes the A right."""
    from tools.mission_codec import Install
    part = _mc1_part_prices(mc1_root)
    ours = {our: part[i] for i, our in (PARTS | CLAN_PARTS).items() if i in part} | {10: part[11]}   # one jet of ours for its three
    table = Install(Path(stock_root)).read("data/objects/compbas.csv")[0]
    lines, cost, kind = table.decode("latin-1").splitlines(), {}, {}
    for line in lines:
        c = line.split(",")
        if len(c) > 9 and c[0].isdigit():
            pid = int(c[0])
            if pid in ours:
                c[9] = str(ours[pid])
            cost[pid], kind[pid] = int(float(c[9])) if c[9].replace(".", "").isdigit() else 0, c[1]
    # Only the changed cells ("id,column,value"): a whole table would hide the parts of every pack the player has on. Lines of others stay.
    changes = objects / "compbas_changes.csv"
    kept = [ln for ln in (changes.read_text(encoding="latin-1").splitlines() if changes.is_file() else []) if ln.strip() and ln.split(",")[1:2] not in (["9"], ["23"], ["24"])]
    # The game leaves a part without a picture out of every 'Mech: MC2's own table has none for the SRM2, though the picture is there.
    bare = {int(c[0]) for c in (ln.split(",") for ln in lines) if len(c) > 24 and c[0].isdigit() and int(c[0]) in ours and not c[23].strip()}
    if bare - {124}:
        raise SystemExit(f"parts {sorted(bare - {124})} have no picture in compbas.csv: the 'Mechs would lose them")
    drawn = [line for pid in sorted(bare) for line in (f"{pid},23,MCL_MC_SRMPack.tga", f"{pid},24,MCL_MC_SRMPack")]
    _put(changes, ("\r\n".join(kept + [f"{pid},9,{ours[pid]}" for pid in sorted(ours) if pid in cost] + drawn) + "\r\n").encode("latin-1"))

    def worth(text: str) -> list[int]:
        """The parts of each variant as the game adds them up (LogisticsVariant::getCost): fixed electronics belong to the chassis."""
        sums: list[int] = []
        for row in csv.reader(io.StringIO(text)):
            if row and row[0] == "VariantName":
                sums.append(0)
            if sums and row and re.match(r"Item\d+MasterId", row[0]) and row[4].strip().isdigit():
                pid = int(row[4])
                sums[-1] += 0 if row[2].strip().startswith("-") and kind.get(pid) in ELECTRONICS else cost.get(pid, 0)
        return sums
    print("vehicles", vehicles(mfst, objects, stock_root, part, cost))
    off: dict[str, int] = {}
    for name in sorted({v["csv"] for v in variants.values()}):
        path = objects / f"{name}.csv"
        if not path.is_file():
            continue
        text = path.read_bytes().decode("latin-1")
        sums = worth(text)
        want, plain = {}, []
        for profile, v in sorted(variants.items()):
            if v["csv"] == name:
                t = re.sub(r"//[^\r\n]*", "", mfst.read(f"data/missions/profiles/{profile.lower()}.fit").decode("latin-1"))
                armor = re.search(r"\[CurArmorPoints\]([^\[]*)", t)[1]
                want[v["variant"]] = (int(re.search(r"ResourcePoints\s*=\s*(\d+)", t)[1])
                                      + sum(part.get(int(i), 0) for i in re.findall(r"MasterID\s*=\s*(\d+)", t))
                                      + ARMOR_POINT * sum(map(int, re.findall(r"=\s*(\d+)", armor)))
                                      + STRUCTURE_POINT * sum(map(int, re.findall(r"CurInternalStructure\s*=\s*(\d+)", t))))
                plain += [v["variant"]] if profile.endswith("100") else []
        gaps = sorted(want[k] - sums[k] for k in plain[:1] or want)
        base = max(0, gaps[len(gaps) // 2])
        path.write_bytes(re.sub(r"(ChassisC-Bills,)\s*\d+", lambda m: m[1] + str(base), text, count=1).encode("latin-1"))
        off |= {f"{name}#{k} {w}": base + sums[k] - w for k, w in want.items()}
    return off


def _face(profile: str) -> str:
    """The portrait of an MC1 warrior, as its file stem."""
    hit = re.search(r'Picture\s*=\s*"([^"]+)"', profile)
    return Path(hit[1].lower()).stem if hit else "pilotx"


def set_title(fit: Path, stem: str, name: str) -> None:
    """The mission file's name when the converter left the file stem there."""
    if fit.is_file() and name:
        raw = fit.read_bytes()
        new = raw.replace(f'st MissionName = "{stem}"'.encode(), f'st MissionName = "{name}"'.encode("latin-1", "replace"))
        if new != raw:
            fit.write_bytes(new)


def write(mc1_root: Path, data: Path, keys: list[str], stock_root: Path, mods: Path | None = None) -> dict:
    """Everything between the missions for the campaign keys ('base', 'dm') into the mod folder's data directory."""
    from PIL import Image

    from . import campaign_emit as ce
    from . import shell
    mc1_root, data, roots = Path(mc1_root), Path(data), [Path(data).parent, Path(stock_root)]
    mfst, tfst = Mc1Fst.open(mc1_root / "MISSION.FST"), Mc1Fst.open(mc1_root / "TERRAIN.FST")
    team = {"dm" if k.startswith("mc1dm") else "base": [p for *_, p in force] for k, (_, force) in shell.START.items()}
    warriors = [p for force in team.values() for p in force]   # first in the roster: the pilots a new campaign starts with
    known = data / "objects" / "mc1_variants.json"
    briefings: dict[str, tuple[str, int]] = {}
    report, maps = {}, {}
    for key in keys:
        chain = [e for e in ce.campaign_entries(mc1_root, key) if e.in_campaign]
        info = {e.stem: read_mission(parse_fit(ce._read_text(mfst, f"data/missions/{e.scenario}.fit"))) for e in chain}
        pics = {}
        for e in chain:
            name = f"data/terrain/{info[e.stem].map_file.lower()}"
            hit = next((n for n in (f"{name}.log.tga", f"{name}.tga") if mfst is not None and tfst.has(n)), None)
            pics[e.stem] = Image.open(io.BytesIO(tfst.read(hit))).convert("RGB") if hit else Image.new("RGB", (64, 64), (20, 30, 30))
        maps |= pics
        rows, seen_mechs, seen_parts, seen_variants = [], [], set(ALWAYS), []
        own = json.loads(known.read_text(encoding="utf-8")) if known.is_file() else {}
        prefix = "x" if key == "dm" else ""
        for i, e in enumerate(chain):
            text = mfst.read(f"data/missions/{prefix}purchase{i:02d}.fit").decode("latin-1")
            mechs, parts, pilots = purchase_entry(text)
            seen_variants += [v for v in purchase_variants(text, data / "objects", own) if v not in seen_variants]
            pilots = team[key] + [p for p in pilots if p not in team[key]]   # the start save's pilots are on no list
            seen_mechs += [m for m in mechs if m not in seen_mechs]
            seen_parts |= set(parts)
            offered = seen_parts | chassis_parts(roots, seen_mechs)
            warriors += [p for p in pilots if p not in warriors]
            buy = f"{ce.KEYS[key]}_purchase{i + 1:02d}"
            _put(data / "missions" / f"{buy}.fit",
                 purchase_text(seen_mechs, offered, [f"mc1_{p}" for p in pilots], seen_variants).encode("latin-1"))
            op = [x for x in chain if x.operation == e.operation]
            here = op.index(e)
            opname = f"mcl_cm_{e.stem}"
            _put(data / "art" / f"{opname}.tga", tga(operation_map([pics[x.stem] for x in op], here)))
            x, y, w, h = cells(len(op))[here]
            _put(data / "art" / f"{opname}.fit", operation_fit(f"{opname}.tga", x + w // 2, y + h // 2).encode("latin-1"))
            brief = ce._mission_texts(mfst, e.scenario)[0]
            set_title(data / "missions" / f"{e.stem}.fit", e.stem, title(brief))
            raw = info[e.stem].briefing_file.lower()
            briefings[e.stem] = (mfst.read(f"data/missions/{raw}").decode("latin-1") if raw and mfst.has(f"data/missions/{raw}") else brief, e.operation)
            film = _film(mc1_root, data, FILMS[key].format(e.operation)) if here == 0 else ""
            rows.append({"stem": e.stem, "op_file": opname, "film": film, "purchase": buy,
                         "places": min(12, sum(int(z["numslots"].value) for z in info[e.stem].drop_zones)) or 12})
        final = _film(mc1_root, data, FINAL[key])
        _put(data / "campaign" / f"{ce.KEYS[key]}.fit",
             campaign_text(ce.DISPLAY[key], f"{final}.bik" if final else "", shell.START[rows[0]["stem"]][0], rows).encode("latin-1"))
        report[key] = len(rows)
    _pilots(data, roots, mfst, warriors)
    report["voices"] = voices(data, mc1_root, mfst)
    if known.is_file():
        sell_own_variants(data / "objects", json.loads(known.read_text(encoding="utf-8")))
        report["chassis_missing"] = own_chassis(data / "objects", json.loads(known.read_text(encoding="utf-8")), stock_root)
        report["prices"] = prices(mc1_root, mfst, data / "objects", json.loads(known.read_text(encoding="utf-8")), stock_root)
    art = Mc1Fst.open(mc1_root / "ART.FST")

    def read_art(stem: str):
        return next((art.read(n) for n in (f"data/art/logart/{stem}.tga", f"data/art/{stem}.tga") if art.has(n)), None)
    # every warrior of MC1: pilots placed in a mission are on no purchase list
    everyone = sorted({Path(e.name).stem.lower() for e in mfst.entries if e.name.lower().startswith("data/missions/warriors/pmw") and e.name.lower().endswith(".fit")})
    faces = {f"mc1_{p}": _face(mfst.read(f"data/missions/warriors/{p}.fit").decode("latin-1")) for p in everyone}
    portraits(data, read_art, faces)
    report["packs_locked"] = lock_packs(data, mods or Path(stock_root) / "mods")
    report["shell_missing"] = shell.write(read_art, faces, briefings, data / "ui" / "shell",
                                         (json.loads(known.read_text(encoding="utf-8")) if known.is_file() else {}) | cars(),
                                         maps=maps, art=art, misc=Mc1Fst.open(mc1_root / "MISC.FST"), missions=mfst)
    return report


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mc1", type=Path, required=True)
    ap.add_argument("--data", type=Path, required=True, help="the converted mod's data folder")
    ap.add_argument("--stock", type=Path, required=True, help="an install with misc.fst and mission.fst (read only)")
    ap.add_argument("--keys", default="base,dm")
    a = ap.parse_args(argv)
    print(write(a.mc1, a.data, a.keys.split(","), a.stock))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
